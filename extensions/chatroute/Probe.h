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
    relay::Net s(socket(AF_INET,SOCK_STREAM,IPPROTO_TCP));
    SocketIo io(s,nullptr,ProxyEvents);
    return io.dial(htons(port),GetTickCount64()+600) && io.greet(GetTickCount64()+450);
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
