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
#include "Probe.h"

#ifdef CHATROUTE_UDP_POLICY
extern "C" void* chatroute_udp_open(const char*,size_t,USHORT,BYTE,USHORT*,BYTE*);
extern "C" HANDLE chatroute_udp_handle(const void*);
extern "C" void chatroute_udp_close(void*);
#endif

namespace route {
namespace {
std::wstring Self() {
    wchar_t local[512];
    DWORD n = GetModuleFileNameW(nullptr, local, ARRAYSIZE(local));
    if (!n) throw Invalid("image");
    if (n < ARRAYSIZE(local)) return {local,n};
    std::wstring path(32768, L'\0');
    n = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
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
std::wstring SignalName(LONG64 nonce,bool ready) {
    return (ready ? L"Local\\ChatRoute.ready." : L"Local\\ChatRoute.stop.")+std::to_wstring(nonce);
}
struct Shared {
    Handle mapping;
    Signals signals;
    Session* data = nullptr;
    bool existing = false;
    explicit Shared(bool create) {
        std::wstring sid;
        if (automation::CurrentUserSid(sid)) throw Invalid("user");
        const auto name = SessionName(sid);
        LONG64 nonce=0;
        if (create) {
            const auto acl = L"D:P(A;;GA;;;SY)(A;;GA;;;" + sid + L")";
            PSECURITY_DESCRIPTOR sd = nullptr;
            if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(acl.c_str(), SDDL_REVISION_1, &sd, nullptr)) return;
            native::LocalPtr<void> owned(sd);
            SECURITY_ATTRIBUTES security{sizeof(security),sd,FALSE};
            mapping.Reset(CreateFileMappingW(INVALID_HANDLE_VALUE,&security,PAGE_READWRITE,0,sizeof(Session),name.c_str()));
            existing = GetLastError()==ERROR_ALREADY_EXISTS;
            if (mapping && !existing) {
                if (BCryptGenRandom(nullptr,reinterpret_cast<BYTE*>(&nonce),sizeof(nonce),
                                    BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0 || !nonce) return;
                const auto signal=[&](Handle& handle,bool ready) {
                    const auto key=SignalName(nonce,ready);
                    const auto event=CreateEventW(&security,TRUE,FALSE,key.c_str());
                    const bool fresh=event && GetLastError()!=ERROR_ALREADY_EXISTS;
                    handle.Reset(event);
                    return fresh;
                };
                if (!signal(signals.ready,true) || !signal(signals.stop,false)) return;
            }
        } else {
            mapping.Reset(OpenFileMappingW(FILE_MAP_READ|FILE_MAP_WRITE,FALSE,name.c_str()));
            existing = true;
        }
        if (mapping) data=static_cast<Session*>(MapViewOfFile(mapping.value,FILE_MAP_READ|FILE_MAP_WRITE,0,0,sizeof(Session)));
        if (data && !existing) data->nonce=nonce;
    }
    ~Shared() { if (data) UnmapViewOfFile(data); }
};
bool Controller(Session& s, Handle& h) {
    const DWORD pid=s.owner;
    h.Reset(OpenProcess(SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid));
    if (!h || !InSession(pid) || !SameUser(h.value) || !s.created || Birth(h.value)!=s.created) return false;
    // Only an exact installation match can succeed. Keep room for the terminator.
    const auto image=Self();
    std::wstring path(image.size()+1, L'\0');
    DWORD n=static_cast<DWORD>(path.size());
    if (!QueryFullProcessImageNameW(h.value,0,path.data(),&n) || n!=image.size()) return false;
    path.resize(n);
    return automation::SamePath(path,image) && WaitForSingleObject(h.value,0)==WAIT_TIMEOUT;
}
bool ChatOpen(Handle& process) {
#ifdef CHATROUTE_FIXTURE
    return GetFileAttributesW(Env(L"ROUTE_TEST_HOST").c_str())!=INVALID_FILE_ATTRIBUTES && !process;
#else
    if (process && WaitForSingleObject(process.value,0)==WAIT_TIMEOUT) return true;
    process.Reset();
    Handle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0));
    PROCESSENTRY32W entry{}; entry.dwSize=sizeof(entry);
    if (!snapshot || !Process32FirstW(snapshot.value,&entry)) return false;
    do {
        if (_wcsicmp(entry.szExeFile,L"ChatGPT.exe") || !InSession(entry.th32ProcessID)) continue;
        Handle candidate(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,FALSE,entry.th32ProcessID));
        wchar_t family[PACKAGE_FAMILY_NAME_MAX_LENGTH]{};
        UINT32 n=ARRAYSIZE(family);
        if (candidate && GetPackageFamilyName(candidate.value,&n,family)==ERROR_SUCCESS &&
            !_wcsicmp(family,L"OpenAI.Codex_2p2nqsd0c76g0") && SameUser(candidate.value) &&
            WaitForSingleObject(candidate.value,0)==WAIT_TIMEOUT) {
            std::swap(process.value,candidate.value);
            return true;
        }
    } while (Process32NextW(snapshot.value,&entry));
    return false;
#endif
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
    const LONG64 nonce=s.nonce;
    if (ReadShared(s.state)!=Starting || Stopped(s) || !port || port>65535 || !nonce ||
        std::to_wstring(nonce)!=key || s.deadline<=GetTickCount64() || !Controller(s,owner) ||
        InterlockedCompareExchange(&s.worker,static_cast<LONG>(GetCurrentProcessId()),0)!=0) return 4;
    auto& signals=shared.signals;
    signals.ready.Reset(OpenEventW(EVENT_MODIFY_STATE,FALSE,SignalName(nonce,true).c_str()));
    signals.stop.Reset(OpenEventW(SYNCHRONIZE,FALSE,SignalName(nonce,false).c_str()));
    if (!signals.ready || !signals.stop) return 4;
    if (!DriverRunning()) { Set(s,DriverFailed); return 5; }
    return Serve(s,owner.value,static_cast<USHORT>(port),signals);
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
        const auto hr=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
        const DWORD error=ShellExecuteExW(&info) ? ERROR_SUCCESS : GetLastError();
        if (SUCCEEDED(hr)) CoUninitialize();
        if (error) return error;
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
// Only the unelevated controller may open a node configuration. The worker never receives it.
struct UdpChoice {
    std::string policy;
    void* core=nullptr;
    HANDLE process=nullptr;
    USHORT port=0;
    BYTE replaced=0;
    UdpChoice()=default;
    UdpChoice(const UdpChoice&)=delete;
    ~UdpChoice(){
#ifdef CHATROUTE_UDP_POLICY
        if(core) chatroute_udp_close(core);
#endif
    }
    bool Prepare(Context& c){
        if(c.udpRoute.empty())return true;
        if(!port) {
            policy=UdpToken(c.udpRoute);
#ifdef CHATROUTE_UDP_POLICY
            if(Elevated())return false;
            const BYTE enabled=static_cast<BYTE>((c.rtcPort?1:0)|(c.quicPort?2:0));
            core=chatroute_udp_open(policy.data(),policy.size(),c.port,enabled,&port,&replaced);
            if(core)process=chatroute_udp_handle(core);
#endif
        }
        if(!port || (process&&WaitForSingleObject(process,0)!=WAIT_TIMEOUT))return false;
        if(replaced&1)c.rtcPort=port;
        if(replaced&2)c.quicPort=port;
        return true;
    }
};
int Start(Context& c, UdpChoice& choice) {
    try { c.Configure(); } catch (const Invalid&) { return c.Fail(L"invalid-config"); }
    Shared shared(true);
    if (!shared.data) return c.Fail(L"session-unavailable");
    auto& s=*shared.data;
    if (shared.existing) {
        Handle controller;
        if (!Controller(s,controller) || !HealthWindow(s)) return c.Fail(L"instance-busy");
        const auto wanted=UdpToken(c.udpRoute);
        if (s.port!=c.port || wanted.size()>=sizeof(s.udpPolicy) ||
            memcmp(s.udpPolicy,wanted.c_str(),wanted.size()+1) ||
            (wanted.empty() ? (s.rtcPort!=c.rtcPort || s.quicPort!=c.quicPort) :
              (!!s.rtcPort!=!!c.rtcPort || !!s.quicPort!=!!c.quicPort))) return c.Fail(L"config-conflict");
        if (auto error=UdpFailure(s.rtcPort,s.quicPort)) return c.Fail(error);
        if (!Socks(c.port)) return c.Fail(L"proxy-unavailable");
        if (!LiveSession(s,controller.value)) return c.Fail(L"instance-busy");
        return c.Send(L"already-running",nullptr,s.owner,s.created) ? 0 : 1;
    }
    Handle host, child;
    if (!ChatOpen(host)) return c.Fail(L"chat-unavailable");
    if (!DriverRunning()) return c.Fail(L"driver-unavailable");
    if (!LibraryAvailable()) return c.Fail(L"library-invalid");
    if (!Socks(c.port)) return c.Fail(L"proxy-unavailable");
    if (!choice.Prepare(c)) return c.Fail(c.rtcPort?L"rtc-proxy-unavailable":L"quic-proxy-unavailable");
    if (auto error=UdpFailure(c.rtcPort,c.quicPort)) return c.Fail(error);
    if (GetTickCount64()+1500>=c.deadline) return c.Fail(L"deadline-too-short");
    s.owner=GetCurrentProcessId(); s.created=Birth(GetCurrentProcess()); s.port=c.port;
    s.rtcPort=c.rtcPort;
    s.quicPort=c.quicPort;
    memcpy(s.udpPolicy,choice.policy.c_str(),choice.policy.size()+1);
    const auto deadline=c.deadline-1200;
    s.deadline=deadline;
    if (!s.created || Stopped(s)) return c.Fail(L"session-unavailable");
    auto& signals=shared.signals;
    struct Stop {
        Session& session; Handle& child; HANDLE event;
        ~Stop() {
            InterlockedExchange(&session.stop,1);
            SetEvent(event);
            if (child) WaitForSingleObject(child.value,5000);
        }
    } stop{s,child,signals.stop.value};
    const DWORD err=Spawn(s,c.requestElevation,child);
    if (err) return c.Fail(err==ERROR_CANCELLED ? L"elevation-cancelled" :
        err==ERROR_ELEVATION_REQUIRED || err==ERROR_ACCESS_DENIED ? L"permission-denied" : L"worker-start-failed");
    const HANDLE startup[]={child.value,signals.stop.value,signals.ready.value};
    const auto now=GetTickCount64();
    if (now>=deadline) return c.Fail(L"worker-timeout");
    const auto startupWake=WaitForMultipleObjects(3,startup,FALSE,static_cast<DWORD>(deadline-now));
    if (startupWake==WAIT_TIMEOUT || GetTickCount64()>=deadline)
        return c.Fail(L"worker-timeout");
    // A wakeup is not proof of readiness. Check the process and heartbeat as before.
    const auto state=ReadShared(s.state);
    if (state==LibraryFailed) return c.Fail(L"library-invalid");
    if (state==DriverFailed) return c.Fail(L"driver-unavailable");
    if (startupWake!=WAIT_OBJECT_0+2 || !LiveSession(s,child.value) ||
        static_cast<DWORD>(ReadShared(s.worker))!=GetProcessId(child.value)) return c.Fail(L"worker-not-ready");
    if (!ChatOpen(host)) return c.Fail(L"chat-unavailable");
    if (!Socks(c.port)) return c.Fail(L"proxy-unavailable");
    if (auto error=UdpFailure(c.rtcPort,c.quicPort)) return c.Fail(error);
    if (!LiveSession(s,child.value)) return c.Fail(L"worker-not-ready");
    if (GetTickCount64()>=s.deadline) return c.Fail(L"worker-timeout");
    if (!c.Send(L"ready")) return 1;
    c.ReleaseStartup();
    signals.ready.Reset();
    // Child, stop and host handles wake the controller immediately. Only
    // re-read the heartbeat when the last observed one could actually expire.
    while (const auto left=HealthWindow(s)) {
        const HANDLE running[]={child.value,signals.stop.value,host?host.value:choice.process,choice.process};
        const DWORD delay=host ? left : std::min<DWORD>(left,1000); // File-based test host.
        const DWORD count=(host?3u:2u)+(choice.process?1u:0u);
        const auto wake=WaitForMultipleObjects(count,running,FALSE,delay);
        if (wake==WAIT_TIMEOUT && host) continue;
        if (wake!=WAIT_TIMEOUT && (!host || wake!=WAIT_OBJECT_0+2)) break;
        if (!HealthWindow(s) || !ChatOpen(host)) break;
    }
    return 0;
}
int Stats(Session& session) {
    char buffer[512];
    HANDLE output=GetStdHandle(STD_OUTPUT_HANDLE);
    if (!output || output==INVALID_HANDLE_VALUE) return 2;
    for (int i=0; i<2; ++i) {
        auto& c=session.targets[i];
        const auto n=sprintf_s(buffer,
            "%s ipv4=%ld ipv6=%ld accepted=%ld rejected=%ld upstream=%ld response=%ld skipped=%ld\n",
            i ? "meetings" : "skydive", ReadShared(c.ipv4),ReadShared(c.ipv6),ReadShared(c.accepted),
            ReadShared(c.rejected),ReadShared(c.upstream),ReadShared(c.response),ReadShared(c.skipped));
        DWORD written=0;
        if (n<=0 || !WriteFile(output,buffer,static_cast<DWORD>(n),&written,nullptr) ||
            written!=static_cast<DWORD>(n)) return 2;
        const auto printUdp=[&](const char* key,RtcCounts& u,DWORD port){
            const auto len=sprintf_s(buffer,"%s %sSelected=%ld %sAssociated=%ld %sSent=%ld %sReceived=%ld %sFailed=%ld %sFallback=%d\n",
                i ? "meetings" : "skydive",key,ReadShared(u.selected),key,ReadShared(u.associated),
                key,ReadShared(u.sent),key,ReadShared(u.received),key,ReadShared(u.failed),
                key,session.udpPolicy[0] && port!=session.port ? 1 : 0);
            return len>0 && WriteFile(output,buffer,static_cast<DWORD>(len),&written,nullptr) &&
                written==static_cast<DWORD>(len);
        };
        if (session.rtcPort && !printUdp("rtc",session.rtc[i],session.rtcPort)) return 2;
        if (session.quicPort && !printUdp("quic",session.quic[i],session.quicPort)) return 2;
    }
    return 0;
}
// A restart can only replace a live controller from this exact installation.
// Do not ask for elevation or disconnect a session until the new route passes preflight.
int Restart(int argc,wchar_t** argv) {
    Context c;
    UdpChoice choice;
    const std::wstring token=argv[5];
    GUID guid{};
    if (token.size()!=38 || FAILED(CLSIDFromString(token.c_str(),&guid))) return 2;
    c.restartReady.Reset(OpenEventW(EVENT_MODIFY_STATE,FALSE,(L"Local\\ChatRoute.restart."+token).c_str()));
    if (!c.restartReady) return 2;
    c.input=Json::Object();
    c.input[L"arguments"]=Json::Array();
    c.input[L"arguments"].array.emplace_back(L"--chain");
    auto& cfg=c.input[L"config"]=Json::Object();
    for (int i=2;i<=4;++i) {
        const std::wstring text=argv[i];
        if (text.empty() || text.size()>5 || text.find_first_not_of(L"0123456789")!=text.npos) return 2;
        const auto value=std::stoul(text);
        if (i==2) cfg[L"socksPort"]=Json::Number(value);
        else {
            if (value>1) return 2;
            cfg[i==3 ? L"rtc" : L"quic"]=Json(value!=0);
        }
    }
    cfg[L"requestElevation"]=Json(true);
    if(argc==7)cfg[L"udpRoute"]=Json(std::wstring(argv[6]));
    c.Configure();
    {
        Shared shared(false);
        Handle host, owner;
        if (!shared.mapping && !shared.data) return 3;
        if (!shared.data || !Controller(*shared.data,owner) || !HealthWindow(*shared.data) ||
            !ChatOpen(host) || !LibraryAvailable() || !DriverRunning() || !Socks(c.port) ||
            !choice.Prepare(c) || UdpFailure(c.rtcPort,c.quicPort)) return 4;
        Handle stop(OpenEventW(EVENT_MODIFY_STATE,FALSE,SignalName(shared.data->nonce,false).c_str()));
        if (!stop || !LiveSession(*shared.data,owner.value)) return 4;
        InterlockedExchange(&shared.data->stop,1);
        SetEvent(stop.value);
        if (WaitForSingleObject(owner.value,7000)!=WAIT_OBJECT_0) return 4;
    }
    c.deadline=GetTickCount64()+30000;
    return Start(c,choice);
}
int Main(int argc, wchar_t** argv) {
    if ((argc==6||argc==7) && !wcscmp(argv[1],L"--restart")) return Restart(argc,argv);
    if (argc==3 && !wcscmp(argv[1],L"--worker")) return Worker(argv[2]);
    if (argc==2 && (!wcscmp(argv[1],L"--stop") || !wcscmp(argv[1],L"--status") || !wcscmp(argv[1],L"--stats"))) {
        Shared shared(false);
        Handle owner;
        if (!shared.data || !Controller(*shared.data,owner)) return 3;
        if (!wcscmp(argv[1],L"--stats")) return Stats(*shared.data);
        if (!wcscmp(argv[1],L"--status")) {
            // Local proxy probes can outlive the instance or its heartbeat.
            auto& s=*shared.data;
            return HealthWindow(s) && Socks(static_cast<USHORT>(s.port)) && !UdpFailure(s.rtcPort,s.quicPort) &&
                LiveSession(s,owner.value) ? 0 : 4;
        }
        InterlockedExchange(&shared.data->stop,1);
        Handle stop(OpenEventW(EVENT_MODIFY_STATE,FALSE,SignalName(shared.data->nonce,false).c_str()));
        if (stop) SetEvent(stop.value);
        return WaitForSingleObject(owner.value,7000)==WAIT_OBJECT_0 ? 0 : 4;
    }
    if (argc==2 && !wcscmp(argv[1],L"--check")) {
        if (!LibraryAvailable()) return 5;
        if (!DriverRunning()) return 6;
        Context context;
        const auto manifest=automation::ParseJson(automation::ReadBytes(automation::ParentPath(Self())+L"\\companion.json"));
        context.input=Json::Object();
        context.input[L"config"]=manifest.At(L"config");
        if (manifest.Has(L"settings")) for (const auto& field : manifest.At(L"settings").array)
            context.input[L"config"][field.At(L"key").String().c_str()]=field.At(L"default");
        context.input[L"arguments"]=manifest.At(L"entry").At(L"arguments");
        context.Configure();
        if (!Socks(context.port)) return 7;
        // --check is an offline preflight of the configured local ports.
        // Only the explicit UI test or an opted-in new session may probe outside.
        if (!UdpAvailable(context.rtcPort)) return 8;
        return context.quicPort==context.rtcPort || UdpAvailable(context.quicPort) ? 0 : 9;
    }
    if (argc!=2 || wcscmp(argv[1],L"--chain")) return 2;
    Context context;
    context.Read();
    for (auto key : {L"CGL_CONTEXT_FILE", L"CGL_CHAIN_PROTOCOL", L"CGL_RUN_ID", L"CGL_ENTRY_ID",
                     L"CGL_LAUNCHER_PATH", L"CGL_LAUNCHER_VERSION", L"CGL_ATTEMPT"})
        SetEnvironmentVariableW(key,nullptr);
    UdpChoice choice;
    try { return Start(context,choice); } catch (...) { return context.Fail(L"worker-start-failed"); }
}
}
}
int wmain(int argc,wchar_t** argv) {
    if(!SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32))return 2;
    const bool network=argc!=2 || (wcscmp(argv[1],L"--stop") && wcscmp(argv[1],L"--stats"));
    WSADATA data{};
    if (network && WSAStartup(MAKEWORD(2,2),&data)) return 2;
    int result=2;
    try { result=route::Main(argc,argv); } catch (...) {}
    if (network) WSACleanup();
    return result;
}
