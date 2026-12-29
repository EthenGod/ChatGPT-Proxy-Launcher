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
#include "SocketIo.h"

namespace route::relay {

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
inline bool connectProxy(SocketIo& io,std::string_view host){
    if(host.empty() || host.size()>255 || !io.dial(proxyPort,GetTickCount64()+800))return false;
    const auto deadline=GetTickCount64()+3500;
    if(!io.greet(deadline))return false;
    BYTE msg[262]={5,1,0,3,static_cast<BYTE>(host.size())};
    memcpy(msg+5,host.data(),host.size());
    msg[5+host.size()]=1; msg[6+host.size()]=187;
    if(!io.exact(msg,static_cast<int>(host.size())+7,true,deadline) ||
       !io.exact(msg,4,false,deadline) || msg[0]!=5 || msg[1] || msg[2])return false;
    int bytes=msg[3]==1?4:msg[3]==4?16:0;
    if(msg[3]==3 && io.exact(msg,1,false,deadline))bytes=msg[0];
    return bytes>0 && io.exact(msg,bytes+2,false,deadline);
}

constexpr int capacity=tlsroute::MaxHello+5*tlsroute::MaxRecords;
struct Buffer {
    static constexpr int small=2048,bulk=65536;
    std::unique_ptr<char[]> bytes;
    int length=0;
};
// Short exchanges use the worker's stack and need no idle cleanup timer.
// Only a growing ClientHello or a blocked small send must retain local bytes.
struct Scratch {
    static constexpr unsigned shrinkAfter=16,repeatedShrinkAfter=4*shrinkAfter;
    char local[Buffer::small];
    Buffer heap;
    unsigned shortWrites=0,mediumWrites=0,mediumThreshold=shrinkAfter;
    char* data() {return heap.bytes ? heap.bytes.get() : local;}
    int length() const {return heap.bytes ? heap.length : Buffer::small;}
    bool resize(int wanted,int keep=0) {
        if(keep<0 || keep>Buffer::small || keep>wanted)return false;
        auto next=new(std::nothrow) char[wanted];
        if(!next)return false;
        if(keep)memcpy(next,local,keep);
        heap.bytes.reset(next);
        heap.length=wanted;
        return true;
    }
    void prepare(int previous) {
        // Preserve the smaller allocation if an optional upgrade fails.
        if(!heap.bytes) {
            if(previous>=Buffer::small)resize(previous>capacity ? Buffer::bulk : capacity);
        } else if(previous==heap.length && heap.length<Buffer::bulk)
            resize(heap.length==Buffer::small ? capacity : Buffer::bulk);
    }
    bool retain(Buffer& queued,int size) {
        if(queued.bytes || size<=0 || size>length())return false;
        if(!heap.bytes && !resize(Buffer::small,size))return false;
        queued=std::move(heap);
        shortWrites=mediumWrites=0;
        return true;
    }
    void discard() {
        heap.bytes.reset();
        shortWrites=mediumWrites=0;
        mediumThreshold=shrinkAfter;
    }
    // Report a sustained drop in transfer size so both read hints can shrink.
    bool sent(Buffer& queued,int size) {
        // A retry owns its bytes until the last successful send. Do not
        // discard a larger reverse-path buffer just to retry a short write.
        if(queued.bytes) {
            if(queued.length>length())heap=std::move(queued);
            else queued.bytes.reset();
        }
        // Continuous small messages never trigger the idle timeout. Return
        // to the stack once a burst has ended, without a clock read per send.
        if(!heap.bytes)return false;
        if(heap.length==Buffer::small){discard();return false;}
        if(size>=Buffer::small)shortWrites=0;
        else if(++shortWrites>=shrinkAfter){discard();return true;}
        // A stream of ordinary TLS records also needs much less than 64 KiB.
        // Keep the working buffer on allocation failure, and retry only after
        // another sustained run. Never downsize on a full medium read.
        if(heap.length<=capacity || size>=capacity)mediumWrites=0;
        else if(++mediumWrites>=mediumThreshold){
            // If bulk reads resume, wait longer before shrinking again.
            // Alternating bursts must not resize the heap on every turn.
            mediumThreshold=repeatedShrinkAfter;
            mediumWrites=0;
            return resize(capacity);
        }
        return false;
    }
};

// Both directions share the normal buffer. Only a blocked send retains a
// private block. Keep servicing the reverse path, even through a half-close.
struct Direction {
    Buffer queued;
    int offset=0, size=0;
    ULONGLONG deadline=0;
    bool eof=false;

    void clearHint() { if(!queued.bytes)size=0; }
    void complete(Scratch& scratch,Direction& reverse) {
        // A stale bulk hint would immediately undo the shrink. While
        // blocked, that same field is the real length of the pending write.
        if(scratch.sent(queued,size))reverse.clearHint();
        deadline=0;
    }
    bool pump(SocketIo& src,SocketIo& dst,Scratch& scratch,ULONGLONG& drain,Direction& reverse) {
        if(eof || (queued.bytes ? !(dst.ready&FD_WRITE) : !(src.ready&(FD_READ|FD_CLOSE))))return true;
        // Require a previous full send. A lone bulk message or the first
        // reply (including a blocked retry) must return to the event loop.
        const bool batch=size==Buffer::bulk && !queued.bytes;
        unsigned blocks=0;
        do {
            // Retry with the original block. Park any reverse-direction scratch
            // in its place until we can either restore or release that block.
            if(queued.bytes)std::swap(scratch.heap,queued);
            else {
                scratch.prepare(size);
                src.ready&=~FD_READ;
                size=recv(src.socket,scratch.data(),scratch.length(),0);
                if(size<0)return WSAGetLastError()==WSAEWOULDBLOCK && !(src.ready&FD_CLOSE);
                if(!size){
                    if(drain || shutdown(dst.socket,SD_SEND))return false;
                    eof=true;
                    drain=GetTickCount64()+3500;
                    return true;
                }
                offset=0;
            }
            while(offset<size){
                const int n=send(dst.socket,scratch.data()+offset,size-offset,0);
                if(n==SOCKET_ERROR && WSAGetLastError()==WSAEWOULDBLOCK){
                    dst.ready&=~FD_WRITE;
                    if(queued.bytes)std::swap(scratch.heap,queued);
                    else if(!scratch.retain(queued,size))return false;
                    if(!deadline)deadline=GetTickCount64()+3500;
                    return true;
                }
                if(n<=0)return false;
                offset+=n;
            }
            complete(scratch,reverse);
            // Only a full bulk read justifies another nonblocking recv.
            // Bound work between event checks. Never batch past a pending
            // write or half-close deadline, or wait for a batch to fill.
        } while(size==Buffer::bulk && batch && ++blocks<4 && !drain && !reverse.deadline && !ending);
        // FD_CLOSE is delivered only once. Resume a deferred read even if
        // its notification was collected while the other end was blocked.
        return !(src.ready&(FD_CLOSE|FD_READ)) || SetEvent(src.event);
    }
};

void forwardTls(SOCKET client,Counts& counters,HANDLE cancel){
    Count(counters.accepted);
    SocketIo app(client,cancel);
    if(!app.event)return;
    tlsroute::Hello hello;
    tlsroute::Result r{tlsroute::State::More};
    Scratch buffer;
    int used=0;
    const auto deadline=GetTickCount64()+7000;
    while(used<capacity && r.state==tlsroute::State::More && !ending && GetTickCount64()<deadline){
        app.ready&=~FD_READ;
        if(used==buffer.length() && !buffer.resize(capacity,used))return;
        const int n=recv(client,buffer.data()+used,buffer.length()-used,0);
        if(n==SOCKET_ERROR && WSAGetLastError()==WSAEWOULDBLOCK &&
           app.wait(FD_READ,std::min(deadline,GetTickCount64()+3500)))continue;
        if(n<=0)break;
        r=hello.Feed({buffer.data()+used,static_cast<size_t>(n)});
        used+=n;
    }
    if(r.state!=tlsroute::State::Selected){ Count(counters.rejected); return; }
    Net upstream(socket(AF_INET,SOCK_STREAM,IPPROTO_TCP));
    SocketIo proxy(upstream,cancel,ProxyEvents);
    if(!connectProxy(proxy,r.host) || !proxy.exact(buffer.data(),used,true,GetTickCount64()+3500))return;
    Count(counters.upstream);
    HANDLE events[]={cancel,app.event,proxy.event};
    Direction request,response;
    bool responded=false;
    ULONGLONG drain=0;
    while(!ending){
        if(!request.pump(app,proxy,buffer,drain,response) || !response.pump(proxy,app,buffer,drain,request))return;
        if(!responded && response.size>0 && !response.queued.bytes){ Count(counters.response); responded=true; }
        ULONGLONG limit=drain;
        for(auto stalled : {request.deadline,response.deadline})
            if(stalled && (!limit || stalled<limit))limit=stalled;
        DWORD wait=buffer.heap.bytes?1000:INFINITE;
        if(limit){
            const auto now=GetTickCount64();
            if(now>=limit)return;
            wait=static_cast<DWORD>(limit-now);
        }
        const auto wake=WaitForMultipleObjects(ARRAYSIZE(events),events,FALSE,wait);
        if(wake==WAIT_TIMEOUT && !limit){
            // A later keepalive must not allocate another bulk buffer just
            // because the last read before this idle period was large.
            buffer.discard();
            request.clearHint();
            response.clearHint();
            continue;
        }
        const auto ready=dataWake(events,wake);
        if(!ready || !(ready==app.event ? app : proxy).collect())return;
    }
}
} // namespace route::relay
