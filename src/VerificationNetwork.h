// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "VerificationFeed.h"
#include <winsock2.h>
#include <ws2tcpip.h>

namespace setup::programs::feed {
inline bool PublicAddress(const BYTE* p,int family) {
    if (family==AF_INET6) {
        if ((p[0]&0xe0)!=0x20 || (p[0]==0x20 && p[1]==2)) return false; // exclude tunnels
        if (p[0]==0x20 && p[1]==1 && (p[2]<2 || (p[2]==13 && p[3]==184))) return false;
        return !(p[0]==0x3f && (p[1]&0xf0)==0xf0);
    }
    return family==AF_INET && p[0]>0 && p[0]<224 && p[0]!=10 && p[0]!=127 &&
        !(p[0]==100 && (p[1]&192)==64) && !(p[0]==169 && p[1]==254) &&
        !(p[0]==172 && (p[1]&240)==16) && !(p[0]==192 && (p[1]==0 || p[1]==168 || p[1]==88)) &&
        !(p[0]==198 && (p[1]==18 || p[1]==19 || p[1]==51)) && !(p[0]==203 && p[1]==0 && p[2]==113);
}
inline std::wstring Resolve(const std::wstring& host, DWORD ms) {
    WSADATA wsa{};
    Check(!WSAStartup(MAKEWORD(2,2),&wsa));
    struct Results {
        PADDRINFOEXW first{};
        ~Results() { if (first) FreeAddrInfoExW(first); WSACleanup(); }
    } results;
    ADDRINFOEXW hints{};
    hints.ai_socktype=SOCK_STREAM;
    hints.ai_protocol=IPPROTO_TCP;
    automation::Handle done(CreateEventW(nullptr,TRUE,FALSE,nullptr));
    Check(static_cast<bool>(done));
    OVERLAPPED io{};
    io.hEvent=done.value;
    HANDLE cancel{};
    const auto name=host+L".";
    const auto pending=GetAddrInfoExW(name.c_str(),nullptr,NS_DNS,nullptr,&hints,&results.first,nullptr,&io,nullptr,&cancel);
    if (pending==WSA_IO_PENDING) {
        if (WaitForSingleObject(done.value,ms)!=WAIT_OBJECT_0) {
            GetAddrInfoExCancel(&cancel);
            WaitForSingleObject(done.value,INFINITE); // The overlapped operation owns references to this stack.
            throw automation::IoError(ERROR_TIMEOUT);
        }
        Check(GetAddrInfoExOverlappedResult(&io)==0);
    } else Check(!pending);
    std::wstring target;
    for (auto* item=results.first;item;item=item->ai_next) {
        const auto* socketAddress=item->ai_addr;
        if (!socketAddress || (item->ai_family!=AF_INET && item->ai_family!=AF_INET6) ||
            item->ai_addrlen<(item->ai_family==AF_INET ? sizeof(SOCKADDR_IN) : sizeof(SOCKADDR_IN6)) ||
            socketAddress->sa_family!=item->ai_family)
            throw automation::Invalid("invalid-address");
        const auto* address=item->ai_family==AF_INET ?
            reinterpret_cast<const BYTE*>(&reinterpret_cast<const SOCKADDR_IN*>(socketAddress)->sin_addr) :
            reinterpret_cast<const BYTE*>(&reinterpret_cast<const SOCKADDR_IN6*>(socketAddress)->sin6_addr);
        Check(PublicAddress(address,item->ai_family));
        if (target.empty() || item->ai_family==AF_INET) {
            wchar_t buf[64]{};
            Check(InetNtopW(item->ai_family,address,buf,_countof(buf))!=nullptr);
            target=buf;
        }
    }
    Check(!target.empty());
    return target;
}
inline std::string Download(Runtime& runtime,const Ticket& ticket) {
    const auto& s=ticket.settings;
    const auto url=s.Url();
    const auto endpoint=Endpoint(url);
    runtime.Limit(url,false);
    const auto end=GetTickCount64()+1000ULL*s.seconds;
    const bool custom=s.mode==L"custom";
    // A custom server is resolved locally and pinned to a public address for this request.
    // An HTTP proxy would perform a second, unchecked DNS lookup.
    const auto target=custom ? Resolve(endpoint.host,2500) : std::wstring{};
    const auto proxy=custom ? std::wstring{} : github::ProgramProxy();
    auto ensure=[&](bool ok) { if (!ok || *ticket.cancelled || GetTickCount64()>=end) throw automation::IoError(ERROR_TIMEOUT); };
    ensure(true);
    github::Internet session(WinHttpOpen(L"ChatGPT-Launcher-Directory/1",
        proxy.empty()?WINHTTP_ACCESS_TYPE_NO_PROXY:WINHTTP_ACCESS_TYPE_NAMED_PROXY,
        proxy.empty()?WINHTTP_NO_PROXY_NAME:proxy.c_str(),WINHTTP_NO_PROXY_BYPASS,0));
    github::Internet connection(WinHttpConnect(session.value,endpoint.host.c_str(),443,0));
    github::Internet request(WinHttpOpenRequest(connection.value,L"GET",endpoint.path.c_str(),nullptr,
        WINHTTP_NO_REFERER,WINHTTP_DEFAULT_ACCEPT_TYPES,WINHTTP_FLAG_SECURE|WINHTTP_FLAG_REFRESH));
    const auto h=request.value;
    const auto bound=[&] {
        const auto now=GetTickCount64();
        ensure(now<end);
        const auto timeout=static_cast<int>((std::min)(end-now,3000ULL));
        ensure(WinHttpSetTimeouts(h,timeout,timeout,timeout,timeout)!=FALSE);
    };
    if (custom) Check(WinHttpSetOption(h,WINHTTP_OPTION_RESOLUTION_HOSTNAME,const_cast<wchar_t*>(target.c_str()),
        static_cast<DWORD>(target.size()*sizeof(wchar_t)))!=FALSE);
    DWORD off=WINHTTP_DISABLE_REDIRECTS|WINHTTP_DISABLE_COOKIES|WINHTTP_DISABLE_AUTHENTICATION;
    DWORD on=WINHTTP_ENABLE_SSL_REVOCATION;
    Check(WinHttpSetOption(h,WINHTTP_OPTION_DISABLE_FEATURE,&off,sizeof(off)) &&
        WinHttpSetOption(h,WINHTTP_OPTION_ENABLE_FEATURE,&on,sizeof(on)));
    bound();
    constexpr wchar_t headers[]=L"Accept: application/json\r\nCache-Control: no-cache\r\n";
    ensure(WinHttpSendRequest(h,headers,_countof(headers)-1,nullptr,0,0,0)!=FALSE);
    bound();
    ensure(WinHttpReceiveResponse(h,nullptr)!=FALSE);
    DWORD status{},length=sizeof(status);
    ensure(WinHttpQueryHeaders(h,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,nullptr,&status,&length,nullptr)!=FALSE);
    if (status==403 || status==429) {
        runtime.Limit(url,true);
        throw automation::Invalid("limited");
    }
    ensure(status==200);
    std::string body;
    for (;;) {
        char block[4096]; DWORD got{};
        bound();
        ensure(WinHttpReadData(h,block,sizeof(block),&got)!=FALSE);
        ensure(true);
        if (!got) return body;
        Check(got<=github::MaxDocument-body.size());
        body.append(block,got);
    }
}
} // namespace setup::programs::feed
