// SPDX-License-Identifier: GPL-3.0-only
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <tlhelp32.h>
#include <shellapi.h>
#include <objbase.h>
#include <bcrypt.h>
#include <appmodel.h>
#include <sddl.h>
#include <cstdio>
#include "../../src/NativeMemory.h"
#include "Context.h"
#include "Session.h"
#include "SocksUdp.h"

namespace route {
namespace {
std::wstring Self() {
    std::wstring path(32768, L'\0');
    DWORD n = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (!n || n >= path.size()) throw Invalid("image");
    path.resize(n);
    return path;
}
std::wstring SessionName(const std::wstring& sid) {
#ifdef CHATROUTE_FIXTURE
    return L"Local\\ChatRoute.fixture." + sid + L"." + Env(L"ROUTE_TEST_SCOPE");
#else
    return L"Local\\ChatRoute.v1." + sid;
#endif
}
struct Shared {
    Handle mapping;
    Session* data = nullptr;
    bool existing = false;
    explicit Shared(bool create) {
        std::wstring sid;
        if (automation::CurrentUserSid(sid)) throw Invalid("user");
        const auto name = SessionName(sid);
        if (create) {
            const auto acl = L"D:P(A;;GA;;;SY)(A;;GA;;;" + sid + L")";
            PSECURITY_DESCRIPTOR sd = nullptr;
            if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(acl.c_str(), SDDL_REVISION_1, &sd, nullptr)) return;
            native::LocalPtr<void> owned(sd);
            SECURITY_ATTRIBUTES security{sizeof(security),sd,FALSE};
            mapping.Reset(CreateFileMappingW(INVALID_HANDLE_VALUE,&security,PAGE_READWRITE,0,sizeof(Session),name.c_str()));
            existing = GetLastError()==ERROR_ALREADY_EXISTS;
        } else {
            mapping.Reset(OpenFileMappingW(FILE_MAP_READ|FILE_MAP_WRITE,FALSE,name.c_str()));
            existing = true;
        }
        if (mapping) data=static_cast<Session*>(MapViewOfFile(mapping.value,FILE_MAP_READ|FILE_MAP_WRITE,0,0,sizeof(Session)));
    }
    ~Shared() { if (data) UnmapViewOfFile(data); }
};
bool SameUser(HANDLE process) {
    Handle theirs, ours;
    if (!OpenProcessToken(process,TOKEN_QUERY,&theirs.value) ||
        !OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&ours.value)) return false;
    alignas(void*) BYTE a[sizeof(TOKEN_USER)+SECURITY_MAX_SID_SIZE]{}, b[sizeof(a)]{};
    DWORD n;
    return GetTokenInformation(theirs.value,TokenUser,a,sizeof(a),&n) &&
           GetTokenInformation(ours.value,TokenUser,b,sizeof(b),&n) &&
           EqualSid(reinterpret_cast<TOKEN_USER*>(a)->User.Sid,reinterpret_cast<TOKEN_USER*>(b)->User.Sid);
}
bool InSession(DWORD pid) {
    DWORD a,b;
    return ProcessIdToSessionId(pid,&a) && ProcessIdToSessionId(GetCurrentProcessId(),&b) && a==b;
}
bool Controller(Session& s, Handle& h) {
    const DWORD pid=s.owner;
    h.Reset(OpenProcess(SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid));
    if (!h || !InSession(pid) || !SameUser(h.value) || !s.created || Birth(h.value)!=s.created) return false;
    std::wstring path(32768, L'\0');
    DWORD n=static_cast<DWORD>(path.size());
    if (!QueryFullProcessImageNameW(h.value,0,path.data(),&n)) return false;
    path.resize(n);
    return automation::SamePath(path,Self()) && WaitForSingleObject(h.value,0)==WAIT_TIMEOUT;
}
bool ChatOpen(Handle& process) {
#ifdef CHATROUTE_FIXTURE
    return GetFileAttributesW(Env(L"ROUTE_TEST_HOST").c_str())!=INVALID_FILE_ATTRIBUTES && !process;
#else
    DWORD status=0;
    if (process && GetExitCodeProcess(process.value,&status) && status==STILL_ACTIVE) return true;
    process.Reset();
    Handle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0));
    PROCESSENTRY32W entry{}; entry.dwSize=sizeof(entry);
    if (!snapshot || !Process32FirstW(snapshot.value,&entry)) return false;
    do {
        if (_wcsicmp(entry.szExeFile,L"ChatGPT.exe") || !InSession(entry.th32ProcessID)) continue;
        Handle candidate(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,entry.th32ProcessID));
        wchar_t family[PACKAGE_FAMILY_NAME_MAX_LENGTH]{};
        UINT32 n=ARRAYSIZE(family);
        if (candidate && GetPackageFamilyName(candidate.value,&n,family)==ERROR_SUCCESS &&
            !_wcsicmp(family,L"OpenAI.Codex_2p2nqsd0c76g0") && SameUser(candidate.value) &&
            GetExitCodeProcess(candidate.value,&status) && status==STILL_ACTIVE) {
            std::swap(process.value,candidate.value);
            return true;
        }
    } while (Process32NextW(snapshot.value,&entry));
    return false;
#endif
}
bool DriverRunning() {
#ifdef CHATROUTE_FIXTURE
    return true;
#else
    SC_HANDLE scm=OpenSCManagerW(nullptr,nullptr,SC_MANAGER_CONNECT);
    if (!scm) return false;
    SC_HANDLE svc=OpenServiceW(scm,L"WinDivert",SERVICE_QUERY_STATUS);
    SERVICE_STATUS state{};
    bool ok=svc && QueryServiceStatus(svc,&state) && state.dwCurrentState==SERVICE_RUNNING &&
            state.dwServiceType==SERVICE_KERNEL_DRIVER;
    if (svc) CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return ok;
#endif
}
// Negotiate no-auth SOCKS5 locally. Never open an outbound connection for a health check.
bool Socks(USHORT port) {
    struct Socket {
        SOCKET value=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
        ~Socket(){ if (value!=INVALID_SOCKET) closesocket(value); }
    } s;
    if (s.value==INVALID_SOCKET) return false;
    u_long nonblocking=1;
    if (ioctlsocket(s.value,FIONBIO,&nonblocking)) return false;
    sockaddr_in address{}; address.sin_family=AF_INET;
    address.sin_addr.s_addr=htonl(INADDR_LOOPBACK); address.sin_port=htons(port);
    if (connect(s.value,reinterpret_cast<sockaddr*>(&address),sizeof(address))) {
        if (WSAGetLastError()!=WSAEWOULDBLOCK) return false;
        WSAPOLLFD fd{s.value,POLLWRNORM,0};
        if (WSAPoll(&fd,1,600)!=1 || !(fd.revents&POLLWRNORM) || (fd.revents&POLLERR)) return false;
    }
    nonblocking=0;
    DWORD limit=450;
    if (ioctlsocket(s.value,FIONBIO,&nonblocking) ||
        setsockopt(s.value,SOL_SOCKET,SO_RCVTIMEO,reinterpret_cast<char*>(&limit),sizeof(limit)) ||
        setsockopt(s.value,SOL_SOCKET,SO_SNDTIMEO,reinterpret_cast<char*>(&limit),sizeof(limit))) return false;
    char answer[2]{};
    return send(s.value,"\5\1\0",3,0)==3 && recv(s.value,answer,2,MSG_WAITALL)==2 &&
           answer[0]==5 && answer[1]==0;
}
bool UdpAvailable(DWORD port) {
    return !port || (port<=65535 && rtc::Association().open(static_cast<USHORT>(port)));
}
PCWSTR UdpFailure(DWORD rtcPort,DWORD quicPort) {
    if (!UdpAvailable(rtcPort)) return L"rtc-proxy-unavailable";
    if (quicPort!=rtcPort && !UdpAvailable(quicPort)) return L"quic-proxy-unavailable";
    return nullptr;
}
bool Healthy(Session& s) {
    const auto beat=InterlockedCompareExchange64(&s.heartbeat,0,0);
    return !Stopped(s) && s.state==Online && beat>0 && GetTickCount64()-static_cast<ULONGLONG>(beat)<2500;
}
#ifndef CHATROUTE_FIXTURE
bool Elevated() {
    Handle token;
    TOKEN_ELEVATION e{}; DWORD n;
    return OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token.value) &&
        GetTokenInformation(token.value,TokenElevation,&e,sizeof(e),&n) && e.TokenIsElevated;
}
#endif
int Worker(const wchar_t* key) {
    Shared shared(false);
    if (!shared.data) return 3;
    auto& s=*shared.data;
    Handle owner;
    const DWORD port=s.port;
    if (s.state!=Starting || Stopped(s) || !port || port>65535 || !s.nonce ||
        std::to_wstring(s.nonce)!=key || s.deadline<=GetTickCount64() || !Controller(s,owner) ||
        InterlockedCompareExchange(&s.worker,static_cast<LONG>(GetCurrentProcessId()),0)!=0) return 4;
    if (!DriverRunning()) { Set(s,DriverFailed); return 5; }
    return Serve(s,owner.value,static_cast<USHORT>(port));
}
DWORD Spawn(Session& s, bool ask, Handle& child) {
    const auto image=Self(), args=L"--worker "+std::to_wstring(s.nonce);
    automation::CheckPlainPath(image);
#ifndef CHATROUTE_FIXTURE
    if (!Elevated()) {
        if (!ask) return ERROR_ELEVATION_REQUIRED;
        SHELLEXECUTEINFOW info{}; info.cbSize=sizeof(info);
        info.fMask=SEE_MASK_NOCLOSEPROCESS|SEE_MASK_NOASYNC|SEE_MASK_FLAG_NO_UI;
        info.lpVerb=L"runas"; info.lpFile=image.c_str(); info.lpParameters=args.c_str(); info.nShow=SW_HIDE;
        if (!ShellExecuteExW(&info)) return GetLastError();
        child.Reset(info.hProcess);
        return child ? ERROR_SUCCESS : ERROR_INVALID_HANDLE;
    }
#else
    if (!ask) return ERROR_ELEVATION_REQUIRED;
#endif
    auto command=automation::Quote(image)+L" "+args;
    STARTUPINFOW si{}; si.cb=sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(image.c_str(),command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&si,&pi))
        return GetLastError();
    CloseHandle(pi.hThread);
    child.Reset(pi.hProcess);
    return ERROR_SUCCESS;
}
int Start(Context& c) {
    try { c.Configure(); } catch (const Invalid&) { return c.Fail(L"invalid-config"); }
    Shared shared(true);
    if (!shared.data) return c.Fail(L"session-unavailable");
    auto& s=*shared.data;
    if (shared.existing) {
        Handle controller;
        if (!Controller(s,controller) || !Healthy(s)) return c.Fail(L"instance-busy");
        if (s.port!=c.port || s.rtcPort!=c.rtcPort || s.quicPort!=c.quicPort) return c.Fail(L"config-conflict");
        if (auto error=UdpFailure(c.rtcPort,c.quicPort)) return c.Fail(error);
        if (!Socks(c.port) || !Healthy(s)) return c.Fail(L"proxy-unavailable");
        return c.Send(L"already-running",nullptr,s.owner,s.created) ? 0 : 1;
    }
    Handle host, child;
    if (!ChatOpen(host)) return c.Fail(L"chat-unavailable");
    if (!DriverRunning()) return c.Fail(L"driver-unavailable");
    if (!LibraryAvailable()) return c.Fail(L"library-invalid");
    if (!Socks(c.port)) return c.Fail(L"proxy-unavailable");
    if (auto error=UdpFailure(c.rtcPort,c.quicPort)) return c.Fail(error);
    if (GetTickCount64()+1500>=c.deadline) return c.Fail(L"deadline-too-short");
    s.owner=GetCurrentProcessId(); s.created=Birth(GetCurrentProcess()); s.port=c.port;
    s.rtcPort=c.rtcPort;
    s.quicPort=c.quicPort;
    s.deadline=c.deadline-1200;
    if (!s.created || BCryptGenRandom(nullptr,reinterpret_cast<BYTE*>(&s.nonce),sizeof(s.nonce),
                                     BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0 || !s.nonce) return c.Fail(L"session-unavailable");
    struct Stop {
        Session& session; Handle& child;
        ~Stop() {
            InterlockedExchange(&session.stop,1);
            if (child) WaitForSingleObject(child.value,5000);
        }
    } stop{s,child};
    const DWORD err=Spawn(s,c.requestElevation,child);
    if (err) return c.Fail(err==ERROR_CANCELLED ? L"elevation-cancelled" :
        err==ERROR_ELEVATION_REQUIRED || err==ERROR_ACCESS_DENIED ? L"permission-denied" : L"worker-start-failed");
    while (s.state==Starting && !Stopped(s) && GetTickCount64()<s.deadline &&
           WaitForSingleObject(child.value,40)==WAIT_TIMEOUT) {}
    if (GetTickCount64()>=s.deadline) return c.Fail(L"worker-timeout");
    if (s.state==LibraryFailed) return c.Fail(L"library-invalid");
    if (s.state==DriverFailed) return c.Fail(L"driver-unavailable");
    if (!Healthy(s) || static_cast<DWORD>(s.worker)!=GetProcessId(child.value) ||
        WaitForSingleObject(child.value,0)!=WAIT_TIMEOUT) return c.Fail(L"worker-not-ready");
    if (!ChatOpen(host)) return c.Fail(L"chat-unavailable");
    if (!Socks(c.port)) return c.Fail(L"proxy-unavailable");
    if (auto error=UdpFailure(c.rtcPort,c.quicPort)) return c.Fail(error);
    if (!Healthy(s) || GetTickCount64()>=s.deadline || !c.Send(L"ready")) return 1;
    while (WaitForSingleObject(child.value,400)==WAIT_TIMEOUT && Healthy(s) && ChatOpen(host)) {}
    return 0;
}
int Stats(Session& session) {
    char buffer[512];
    HANDLE output=GetStdHandle(STD_OUTPUT_HANDLE);
    if (!output || output==INVALID_HANDLE_VALUE) return 2;
    for (int i=0; i<2; ++i) {
        const auto& c=session.targets[i];
        const auto n=sprintf_s(buffer,
            "%s ipv4=%ld ipv6=%ld accepted=%ld rejected=%ld upstream=%ld response=%ld skipped=%ld\n",
            i ? "meetings" : "skydive", c.ipv4,c.ipv6,c.accepted,c.rejected,c.upstream,c.response,c.skipped);
        DWORD written=0;
        if (n<=0 || !WriteFile(output,buffer,static_cast<DWORD>(n),&written,nullptr) ||
            written!=static_cast<DWORD>(n)) return 2;
        const auto printUdp=[&](const char* key,const RtcCounts& u){
            const auto len=sprintf_s(buffer,"%s %sSelected=%ld %sAssociated=%ld %sSent=%ld %sReceived=%ld %sFailed=%ld\n",
                i ? "meetings" : "skydive",key,u.selected,key,u.associated,key,u.sent,key,u.received,key,u.failed);
            return len>0 && WriteFile(output,buffer,static_cast<DWORD>(len),&written,nullptr) &&
                written==static_cast<DWORD>(len);
        };
        if (session.rtcPort && !printUdp("rtc",session.rtc[i])) return 2;
        if (session.quicPort && !printUdp("quic",session.quic[i])) return 2;
    }
    return 0;
}
int Main(int argc, wchar_t** argv) {
    if (argc==3 && !wcscmp(argv[1],L"--worker")) return Worker(argv[2]);
    if (argc==2 && (!wcscmp(argv[1],L"--stop") || !wcscmp(argv[1],L"--status") || !wcscmp(argv[1],L"--stats"))) {
        Shared shared(false);
        Handle owner;
        if (!shared.data || !Controller(*shared.data,owner)) return 3;
        if (!wcscmp(argv[1],L"--stats")) return Stats(*shared.data);
        if (!wcscmp(argv[1],L"--status"))
            return Healthy(*shared.data) && Socks(static_cast<USHORT>(shared.data->port)) &&
                !UdpFailure(shared.data->rtcPort,shared.data->quicPort) ? 0 : 4;
        InterlockedExchange(&shared.data->stop,1);
        return WaitForSingleObject(owner.value,7000)==WAIT_OBJECT_0 ? 0 : 4;
    }
    if (argc==2 && !wcscmp(argv[1],L"--check")) {
        if (!LibraryAvailable()) return 5;
        if (!DriverRunning()) return 6;
        Context context;
        const auto manifest=automation::ParseJson(automation::ReadBytes(automation::ParentPath(Self())+L"\\companion.json"));
        context.input=Json::Object();
        context.input[L"config"]=manifest.At(L"config");
        context.input[L"arguments"]=manifest.At(L"entry").At(L"arguments");
        context.Configure();
        if (!Socks(context.port)) return 7;
        if (!UdpAvailable(context.rtcPort)) return 8;
        return context.quicPort==context.rtcPort || UdpAvailable(context.quicPort) ? 0 : 9;
    }
    if (argc!=2 || wcscmp(argv[1],L"--chain")) return 2;
    Context context;
    context.Read();
    for (auto key : {L"CGL_CONTEXT_FILE", L"CGL_CHAIN_PROTOCOL", L"CGL_RUN_ID", L"CGL_ENTRY_ID",
                     L"CGL_LAUNCHER_PATH", L"CGL_LAUNCHER_VERSION", L"CGL_ATTEMPT"})
        SetEnvironmentVariableW(key,nullptr);
    try { return Start(context); } catch (...) { return context.Fail(L"worker-start-failed"); }
}
}
}
int wmain(int argc,wchar_t** argv) {
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    WSADATA data{};
    if (WSAStartup(MAKEWORD(2,2),&data)) return 2;
    const auto hr=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    int result=2;
    try { result=route::Main(argc,argv); } catch (...) {}
    if (SUCCEEDED(hr)) CoUninitialize();
    WSACleanup();
    return result;
}
