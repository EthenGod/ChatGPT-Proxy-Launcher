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
bool timeout(SOCKET s){
    DWORD ms=3500;
    return !setsockopt(s,SOL_SOCKET,SO_SNDTIMEO,reinterpret_cast<char*>(&ms),sizeof(ms)) &&
           !setsockopt(s,SOL_SOCKET,SO_RCVTIMEO,reinterpret_cast<char*>(&ms),sizeof(ms));
}
bool transfer(SOCKET s,char* data,int length,bool write){
    while(length && !ending){
        int n=write?send(s,data,length,0):recv(s,data,length,0);
        if(n<=0)return false;
        length-=n;data+=n;
    }
    return length==0;
}
bool connectProxy(SOCKET s,std::string_view host){
    sockaddr_in dest{};dest.sin_family=AF_INET;dest.sin_port=proxyPort;
    dest.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    u_long nonblocking=1;
    if(ioctlsocket(s,FIONBIO,&nonblocking))return false;
    if(connect(s,reinterpret_cast<sockaddr*>(&dest),sizeof(dest))){
        if(WSAGetLastError()!=WSAEWOULDBLOCK)return false;
        WSAPOLLFD fd{s,POLLWRNORM,0};
        if(WSAPoll(&fd,1,800)!=1 || !(fd.revents&POLLWRNORM) || (fd.revents&POLLERR))return false;
    }
    nonblocking=0;
    if(ioctlsocket(s,FIONBIO,&nonblocking))return false;
    char msg[272]={5,1,0};
    if(!transfer(s,msg,3,true)||!transfer(s,msg,2,false)||msg[0]!=5||msg[1]!=0)return false;
    msg[0]=5;msg[1]=1;msg[2]=0;msg[3]=3;msg[4]=static_cast<char>(host.size());
    memcpy(msg+5,host.data(),host.size());
    msg[5+host.size()]=1;msg[6+host.size()]=static_cast<char>(187);
    if(!transfer(s,msg,static_cast<int>(host.size())+7,true)|| !transfer(s,msg,4,false) ||
       msg[0]!=5||msg[1]!=0||msg[2]!=0)return false;
    int bytes=msg[3]==1?4:msg[3]==4?16:0;
    if(msg[3]==3 && transfer(s,msg,1,false))bytes=static_cast<unsigned char>(msg[0]);
    return bytes>0 && transfer(s,msg,bytes+2,false);
}
void forwardTls(SOCKET client,Counts& counters){
    Count(counters.accepted);
    if(!timeout(client))return;
    tlsroute::Hello hello;
    tlsroute::Result r{tlsroute::State::More};
    // The initial bytes are no longer needed once the SOCKS connection is established.
    constexpr int capacity=tlsroute::MaxHello+5*tlsroute::MaxRecords;
    std::unique_ptr<char[]> buffer(new(std::nothrow) char[capacity]);
    if(!buffer)return;
    char* buf=buffer.get();
    int used=0;
    ULONGLONG deadline=GetTickCount64()+7000;
    while(!ending && r.state==tlsroute::State::More && GetTickCount64()<deadline){
        int n=recv(client,buf+used,capacity-used,0);
        if(n<=0)break;
        r=hello.Feed({buf+used,static_cast<size_t>(n)});
        used+=n;
    }
    if(r.state!=tlsroute::State::Selected){ Count(counters.rejected); return; }
    Net upstream(socket(AF_INET,SOCK_STREAM,IPPROTO_TCP));
    if(!timeout(upstream)||!connectProxy(upstream,r.host)||!transfer(upstream,buf,used,true))return;
    Count(counters.upstream);
    bool responded=false;
    while(!ending){
        fd_set reads;FD_ZERO(&reads);FD_SET(client,&reads);FD_SET(upstream.s,&reads);
        timeval tv{0,250000};
        if(select(0,&reads,nullptr,nullptr,&tv)<0)return;
        for(SOCKET from:{client,upstream.s}){
            if(!FD_ISSET(from,&reads))continue;
            int n=recv(from,buf,capacity,0);
            if(n<=0)return;
            bool inbound=from==upstream.s;
            if(!transfer(inbound?client:upstream.s,buf,n,true))return;
            if(inbound && !responded){ Count(counters.response); responded=true; }
        }
    }
}

} // namespace route::relay
