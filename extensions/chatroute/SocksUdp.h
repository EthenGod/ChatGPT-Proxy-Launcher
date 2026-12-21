// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <cstring>

namespace route::rtc {
// RFC 1928. One loopback UDP socket per association. Keep its TCP control
// channel open for exactly the same lifetime. Never resolve a relay name.
struct Association {
    SOCKET control = INVALID_SOCKET, data = INVALID_SOCKET;
    Association() = default;
    Association(const Association&) = delete;
    Association& operator=(const Association&) = delete;
    ~Association() {
        if (data != INVALID_SOCKET) closesocket(data);
        if (control != INVALID_SOCKET) closesocket(control);
    }
    bool open(USHORT port) {
        if (!port || control != INVALID_SOCKET || data != INVALID_SOCKET) return false;
        control = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        data = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        sockaddr_in local{};
        local.sin_family = AF_INET;
        local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        int size = sizeof(local);
        auto sa = reinterpret_cast<sockaddr*>(&local);
        u_long nonblocking = 1;
        if (control == INVALID_SOCKET || data == INVALID_SOCKET ||
            ioctlsocket(control,FIONBIO,&nonblocking) || ioctlsocket(data,FIONBIO,&nonblocking) ||
            bind(data,sa,size) || getsockname(data,sa,&size)) return false;
        BYTE request[] = {5,3,0,1,127,0,0,1,0,0};
        memcpy(request+8,&local.sin_port,2);
        local.sin_port = htons(port);
        const auto limit = GetTickCount64()+900;
        if (connect(control,sa,size)) {
            if (WSAGetLastError()!=WSAEWOULDBLOCK || !wait(true,limit)) return false;
            int error=0, n=sizeof(error);
            if (getsockopt(control,SOL_SOCKET,SO_ERROR,reinterpret_cast<char*>(&error),&n) || error) return false;
        }
        BYTE msg[22] = {5,1,0};
        if (!io(msg,3,true,limit) || !io(msg,2,false,limit) || msg[0]!=5 || msg[1]!=0 ||
            !io(request,sizeof(request),true,limit) || !io(msg,4,false,limit) ||
            msg[0]!=5 || msg[1]!=0 || msg[2]!=0) return false;
        const int len = msg[3]==1 ? 4 : msg[3]==4 ? 16 : 0;
        if (!len || !io(msg+4,len+2,false,limit)) return false;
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
private:
    bool wait(bool writing, ULONGLONG limit) const {
        const auto now=GetTickCount64();
        if (now>=limit) return false;
        WSAPOLLFD fd{control,static_cast<SHORT>(writing?POLLWRNORM:POLLRDNORM),0};
        return WSAPoll(&fd,1,static_cast<int>(limit-now))==1 &&
               (fd.revents&fd.events) && !(fd.revents&(POLLERR|POLLHUP|POLLNVAL));
    }
    bool io(BYTE* p,int n,bool writing,ULONGLONG limit) const {
        while (n>0) {
            if (!wait(writing,limit)) return false;
            auto buf=reinterpret_cast<char*>(p);
            const int moved=writing ? send(control,buf,n,0) : recv(control,buf,n,0);
            if (moved<=0) return false;
            p+=moved;
            n-=moved;
        }
        return true;
    }
};
} // namespace route::rtc
