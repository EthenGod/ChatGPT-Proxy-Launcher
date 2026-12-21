// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "SocksUdp.h"

// Preflight never opens the packet driver or contacts a public endpoint.
namespace route {
inline bool DriverRunning() {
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
inline bool Socks(USHORT port) {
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
inline bool UdpAvailable(DWORD port) {
    return !port || (port<=65535 && rtc::Association().open(static_cast<USHORT>(port)));
}
inline PCWSTR UdpFailure(DWORD rtcPort,DWORD quicPort) {
    if (!UdpAvailable(rtcPort)) return L"rtc-proxy-unavailable";
    if (quicPort!=rtcPort && !UdpAvailable(quicPort)) return L"quic-proxy-unavailable";
    return nullptr;
}

} // namespace route
