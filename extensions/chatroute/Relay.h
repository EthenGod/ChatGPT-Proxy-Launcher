// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <atomic>
#include <algorithm>
#include <array>
#include <thread>
#include <memory>
#include <cstdio>
#include <string>
#include "../../tests/TlsRoute.h"
#include "Session.h"

namespace route::relay {

struct Net {
    SOCKET s=INVALID_SOCKET;
    explicit Net(SOCKET v=INVALID_SOCKET):s(v){}
    Net(const Net&)=delete;
    ~Net(){if (s!=INVALID_SOCKET) closesocket(s);}
    operator SOCKET() const {return s;}
};
std::atomic_bool ending{false};
USHORT proxyPort;
bool listenHere(Net& server,sockaddr_in& here){
    server.s=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
    BOOL yes=TRUE;int len=sizeof(here);
    return server.s!=INVALID_SOCKET &&
        !setsockopt(server,SOL_SOCKET,SO_EXCLUSIVEADDRUSE,reinterpret_cast<char*>(&yes),sizeof(yes)) &&
        !bind(server,reinterpret_cast<sockaddr*>(&here),len) &&
        !getsockname(server,reinterpret_cast<sockaddr*>(&here),&len) && !listen(server,2);
}
// All sockets in the relay are nonblocking. A slow SOCKS peer cannot reset
// a handshake deadline by trickling a byte just before each receive timeout.
struct TcpIo {
    HANDLE cancel;
    bool stopped() const { return ending || WaitForSingleObject(cancel,0)!=WAIT_TIMEOUT; }
    bool wait(SOCKET s,short events,ULONGLONG limit) const {
        WSAPOLLFD p{s,events,0};
        while (!stopped()) {
            const auto now=GetTickCount64();
            if (now>=limit) return false;
            const int n=WSAPoll(&p,1,static_cast<int>(std::min<ULONGLONG>(limit-now,150)));
            if(n) return n>0 && (p.revents&events)!=0;
        }
        return false;
    }
    bool exact(SOCKET s,char* data,int length,bool write,ULONGLONG limit) const {
        while(length && !ending && GetTickCount64()<limit) {
            const int n=write?send(s,data,length,0):recv(s,data,length,0);
            if(n==SOCKET_ERROR && WSAGetLastError()==WSAEWOULDBLOCK) {
                if(!wait(s,write?POLLWRNORM:POLLRDNORM,limit)) return false;
                continue;
            }
            if(n<=0)return false;
            length-=n; data+=n;
            if(length && stopped())return false;
        }
        return length==0;
    }
    bool connectProxy(SOCKET s,std::string_view host) const {
        sockaddr_in dest{}; dest.sin_family=AF_INET; dest.sin_port=proxyPort;
        dest.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        u_long nonblocking=1;
        if(ioctlsocket(s,FIONBIO,&nonblocking))return false;
        if(connect(s,reinterpret_cast<sockaddr*>(&dest),sizeof(dest))){
            int error=0, size=sizeof(error);
            if(WSAGetLastError()!=WSAEWOULDBLOCK || !wait(s,POLLWRNORM,GetTickCount64()+800) ||
               getsockopt(s,SOL_SOCKET,SO_ERROR,reinterpret_cast<char*>(&error),&size) || error)return false;
        }
        const auto deadline=GetTickCount64()+3500;
        char msg[272]={5,1,0};
        const auto io=[&](int length,bool write){return exact(s,msg,length,write,deadline);};
        if(!io(3,true)||!io(2,false)||msg[0]!=5||msg[1]!=0)return false;
        msg[0]=5; msg[1]=1; msg[2]=0; msg[3]=3; msg[4]=static_cast<char>(host.size());
        memcpy(msg+5,host.data(),host.size());
        msg[5+host.size()]=1; msg[6+host.size()]=static_cast<char>(187);
        if(!io(static_cast<int>(host.size())+7,true)||!io(4,false)||
           msg[0]!=5||msg[1]!=0||msg[2]!=0)return false;
        int bytes=msg[3]==1?4:msg[3]==4?16:0;
        if(msg[3]==3 && io(1,false))bytes=static_cast<unsigned char>(msg[0]);
        return bytes>0 && io(bytes+2,false);
    }
};

void forwardTls(SOCKET client,Counts& counters,HANDLE cancel){
    Count(counters.accepted);
    TcpIo io{cancel};
    u_long nonblocking=1;
    if(ioctlsocket(client,FIONBIO,&nonblocking))return;
    tlsroute::Hello hello;
    tlsroute::Result r{tlsroute::State::More};
    constexpr int capacity=tlsroute::MaxHello+5*tlsroute::MaxRecords;
    std::unique_ptr<char[]> buffer(new(std::nothrow) char[capacity]);
    if(!buffer)return;
    int used=0;
    const auto deadline=GetTickCount64()+7000;
    while(used<capacity && r.state==tlsroute::State::More && !io.stopped() && GetTickCount64()<deadline){
        const int n=recv(client,buffer.get()+used,capacity-used,0);
        if(n==SOCKET_ERROR && WSAGetLastError()==WSAEWOULDBLOCK &&
           io.wait(client,POLLRDNORM,std::min(deadline,GetTickCount64()+3500)))continue;
        if(n<=0)break;
        r=hello.Feed({buffer.get()+used,static_cast<size_t>(n)});
        used+=n;
    }
    if(r.state!=tlsroute::State::Selected){ Count(counters.rejected); return; }
    Net upstream(socket(AF_INET,SOCK_STREAM,IPPROTO_TCP));
    if(upstream.s==INVALID_SOCKET || !io.connectProxy(upstream,r.host) ||
       !io.exact(upstream,buffer.get(),used,true,GetTickCount64()+3500))return;
    Count(counters.upstream);
    bool responded=false;
    const SOCKET sockets[]={client,upstream.s};
    automation::Handle a(CreateEventW(nullptr,TRUE,FALSE,nullptr)),b(CreateEventW(nullptr,TRUE,FALSE,nullptr));
    HANDLE events[]={cancel,a.value,b.value};
    struct Detach {
        SOCKET client,proxy;
        ~Detach(){WSAEventSelect(client,nullptr,0); WSAEventSelect(proxy,nullptr,0);}
    } detach{client,upstream.s};
    if(!a || !b || WSAEventSelect(client,a.value,FD_READ|FD_CLOSE) ||
       WSAEventSelect(upstream,b.value,FD_READ|FD_CLOSE))return;
    ULONGLONG drain=0;
    bool closing[2]{};
    while(!ending){
        // Drop the bulk buffer once on idle, then wait without a polling timer.
        DWORD wait=buffer?1000:INFINITE;
        if(drain){
            const auto now=GetTickCount64();
            if(now>=drain)return;
            wait=static_cast<DWORD>(drain-now);
        }
        const auto wake=WaitForMultipleObjects(ARRAYSIZE(events),events,FALSE,wait);
        if(wake==WAIT_TIMEOUT && !drain){buffer.reset();continue;}
        if(wake!=WAIT_OBJECT_0+1 && wake!=WAIT_OBJECT_0+2)return;
        if(!buffer)buffer.reset(new(std::nothrow) char[capacity]);
        if(!buffer)return;
        // Service both ready directions before waiting again.
        const DWORD first=wake-WAIT_OBJECT_0-1;
        for(DWORD i=first;i<2;++i){
            if(i!=first && WaitForSingleObject(events[i+1],0)!=WAIT_OBJECT_0)continue;
            WSANETWORKEVENTS state{};
            if(WSAEnumNetworkEvents(sockets[i],events[i+1],&state))return;
            // FD_CLOSE is delivered once, possibly several reads before EOF.
            if(state.lNetworkEvents&FD_CLOSE)closing[i]=true;
            const int n=recv(sockets[i],buffer.get(),capacity,0);
            if(n==SOCKET_ERROR && WSAGetLastError()==WSAEWOULDBLOCK && !closing[i])continue;
            if(!n){
                // A clean FIN ends just this direction. Allow a bounded final response.
                if(drain || shutdown(sockets[1-i],SD_SEND))return;
                drain=GetTickCount64()+3500;
                if(WSAEventSelect(sockets[i],nullptr,0) || !ResetEvent(events[i+1]))return;
                continue;
            }
            if(n<0 || !io.exact(sockets[1-i],buffer.get(),n,true,drain?drain:GetTickCount64()+3500))return;
            if(closing[i] && !SetEvent(events[i+1]))return;
            if(i && !responded){ Count(counters.response); responded=true; }
        }
    }
}

} // namespace route::relay
