// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "SocketIo.h"
#include <cstring>

namespace route::rtc {
// RFC 1928. One loopback UDP socket per association. Keep its TCP control
// channel open for exactly the same lifetime. Never resolve a relay name.
struct Association {
    relay::Net control, data;
    bool open(USHORT port,HANDLE cancel=nullptr) {
        if (!port || control != INVALID_SOCKET || data != INVALID_SOCKET) return false;
        control.s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        data.s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        sockaddr_in local{};
        local.sin_family = AF_INET;
        local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        int size = sizeof(local);
        auto sa = reinterpret_cast<sockaddr*>(&local);
        u_long nonblocking = 1;
        if (control == INVALID_SOCKET || data == INVALID_SOCKET ||
            ioctlsocket(data,FIONBIO,&nonblocking) ||
            bind(data,sa,size) || getsockname(data,sa,&size)) return false;
        BYTE request[] = {5,3,0,1,127,0,0,1,0,0};
        memcpy(request+8,&local.sin_port,2);
        SocketIo io(control,cancel,ProxyEvents);
        const auto limit=GetTickCount64()+900;
        BYTE msg[22];
        if (!io.dial(htons(port),limit) || !io.greet(limit) ||
            !io.exact(request,sizeof(request),true,limit) || !io.exact(msg,4,false,limit) ||
            msg[0]!=5 || msg[1]!=0 || msg[2]!=0) return false;
        const int len = msg[3]==1 ? 4 : msg[3]==4 ? 16 : 0;
        if (!len || !io.exact(msg+4,len+2,false,limit)) return false;
        // A wildcard means the same local proxy. Never forward a datagram
        // to an off-machine address supplied in a SOCKS reply.
        if (len==4) {
            IN_ADDR v4{};
            memcpy(&v4,msg+4,4);
            if (v4.s_addr && v4.s_addr!=htonl(INADDR_LOOPBACK)) return false;
        } else {
            const IN6_ADDR any{};
            if (memcmp(msg+4,&any,16)) return false;
        }
        memcpy(&local.sin_port,msg+4+len,2);
        return local.sin_port && !connect(data,sa,size);
    }
};
} // namespace route::rtc
