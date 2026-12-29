// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <utility>

namespace route {
namespace relay {
struct Net {
    SOCKET s;
    explicit Net(SOCKET v=INVALID_SOCKET):s(v){}
    Net(const Net&)=delete;
    Net& operator=(const Net&)=delete;
    ~Net(){ close(); }
    void close(){
        if(s!=INVALID_SOCKET){closesocket(s);s=INVALID_SOCKET;}
    }
    operator SOCKET() const {return s;}
};

// Only the last two events carry data. Rotate the winner behind its peer
// so a busy direction cannot starve it. Stop and control keep priority.
template<size_t N> HANDLE dataWake(HANDLE (&events)[N],DWORD wake) noexcept {
    static_assert(N>=2);
    if(wake==WAIT_OBJECT_0+N-2)std::swap(events[N-2],events[N-1]);
    else if(wake!=WAIT_OBJECT_0+N-1)return nullptr;
    return events[N-1];
}
}

// One owner per socket. Detach the event before closing or reusing the socket.
// Keep unread flags across waits: FD_CLOSE can arrive with the last data.
struct SocketIo {
    const SOCKET socket;
    const HANDLE cancel;
    HANDLE event=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    long ready=0;
    SocketIo(SOCKET s,HANDLE stop,long mask=FD_READ|FD_WRITE|FD_CLOSE):socket(s),cancel(stop) {
        if(event && WSAEventSelect(socket,event,mask)) {
            CloseHandle(event);
            event=nullptr;
        }
    }
    SocketIo(const SocketIo&)=delete;
    ~SocketIo() { detach(); }
    void detach() {
        if(event) {
            WSAEventSelect(socket,nullptr,0);
            CloseHandle(event);
            event=nullptr;
        }
    }
    bool collect() {
        WSANETWORKEVENTS e{};
        if(WSAEnumNetworkEvents(socket,event,&e))return false;
        ready|=e.lNetworkEvents;
        if(e.lNetworkEvents&FD_CLOSE)ready|=FD_READ;
        return !(e.lNetworkEvents&FD_CONNECT) || !e.iErrorCode[FD_CONNECT_BIT];
    }
    bool wait(long mask,ULONGLONG deadline) {
        const HANDLE events[]={cancel,event};
        while(!(ready&mask)) {
            const auto now=GetTickCount64();
            if(!event || (ready&FD_CLOSE) || now>=deadline)return false;
            const DWORD ms=static_cast<DWORD>(deadline-now);
            const auto wake=cancel ? WaitForMultipleObjects(2,events,FALSE,ms) : WaitForSingleObject(event,ms);
            if(wake!=WAIT_OBJECT_0+(cancel?1u:0u) || !collect())return false;
        }
        ready&=~mask;
        return true;
    }
    bool dial(USHORT networkPort,ULONGLONG deadline) {
        if(!event || !networkPort || (cancel && WaitForSingleObject(cancel,0)!=WAIT_TIMEOUT))return false;
        sockaddr_in dest{};
        dest.sin_family=AF_INET;
        dest.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        dest.sin_port=networkPort;
        return !connect(socket,reinterpret_cast<sockaddr*>(&dest),sizeof(dest)) ||
            (WSAGetLastError()==WSAEWOULDBLOCK && wait(FD_CONNECT,deadline));
    }
    bool exact(void* data,int length,bool write,ULONGLONG deadline) {
        auto bytes=static_cast<char*>(data);
        const long mask=write ? FD_WRITE : FD_READ;
        while(length>0) {
            if(GetTickCount64()>=deadline || (cancel && WaitForSingleObject(cancel,0)!=WAIT_TIMEOUT))return false;
            ready&=~mask;
            const int n=write ? send(socket,bytes,length,0) : recv(socket,bytes,length,0);
            if(n==SOCKET_ERROR && WSAGetLastError()==WSAEWOULDBLOCK && wait(mask,deadline))continue;
            if(n<=0)return false;
            length-=n;
            bytes+=n;
        }
        return true;
    }
    bool greet(ULONGLONG deadline) {
        BYTE hello[]={5,1,0};
        return exact(hello,3,true,deadline) && exact(hello,2,false,deadline) && hello[0]==5 && !hello[1];
    }
};
inline constexpr long ProxyEvents=FD_CONNECT|FD_READ|FD_WRITE|FD_CLOSE;
} // namespace route
