// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Included after the checked WinDivert dispatch table and packet type in Worker.cpp.
namespace route::relay {
constexpr UINT rtcMax = 8192;
constexpr unsigned rtcLimit = 8;
// The largest accepted UDP payload plus ordinary IPv6 and UDP headers.
using UdpPacket = PacketBuffer<rtcMax+48>;

// Admit only an RFC 8489 Binding request or a TURN Allocate request.
inline bool rtcRequest(const BYTE* bytes, UINT length) {
    if (length<20 || length>rtcMax || (length&3) || bytes[0] || (bytes[1]!=1 && bytes[1]!=3) ||
        20u+bytes[2]*256u+bytes[3]!=length || memcmp(bytes+4,"\x21\x12\xa4\x42",4)) return false;
    for (UINT at=20;at<length;) {
        at+=4+((bytes[at+2]*256u+bytes[at+3]+3u)&~3u);
        if (at>length) return false;
    }
    return true;
}
// RFC 9000 sections 14 and 17, RFC 9369 section 3. Only read public
// Initial fields. The application and server retain the entire TLS session.
inline bool quicInitial(const BYTE* bytes,UINT length) {
    if (length<1200 || length>rtcMax) return false;
    const auto type=bytes[0]&0xf0;
    if (!((type==0xc0 && !memcmp(bytes+1,"\x00\x00\x00\x01",4)) ||
          (type==0xd0 && !memcmp(bytes+1,"\x6b\x33\x43\xcf",4)))) return false;
    if (bytes[5]<8 || bytes[5]>20) return false;
    UINT pos=6u+bytes[5];
    if (bytes[pos]>20) return false;
    pos+=1u+bytes[pos];
    auto boundedLength=[&](UINT& value) {
        if (pos>=length) return false;
        const auto width=1u<<(bytes[pos]>>6);
        if (width>length-pos) return false;
        ULONGLONG n=bytes[pos++]&63;
        for (UINT i=1;i<width;++i) n=(n<<8)|bytes[pos++];
        if (n>length-pos) return false;
        value=static_cast<UINT>(n);
        return true;
    };
    UINT token{},body{};
    if (!boundedLength(token)) return false;
    pos+=token;
    return boundedLength(body) && body>=20;
}
template<UINT N> bool datagram(const PacketBuffer<N>& p,Endpoint& src,Endpoint& dst) {
    // Only the ordinary parser verifies both lengths and excludes fragments
    // and extension headers. Never admit the SDK fallback on this path.
    if (!p.plain || !p.udp || !p.addr.Outbound || p.addr.Loopback || !p.udp->SrcPort) return false;
    if (p.ip6) {
        src=endpoint(AF_INET6,p.ip6->SrcAddr,p.udp->SrcPort);
        dst=endpoint(AF_INET6,p.ip6->DstAddr,p.udp->DstPort);
    } else {
        src=endpoint(AF_INET,&p.ip->SrcAddr,p.udp->SrcPort);
        dst=endpoint(AF_INET,&p.ip->DstAddr,p.udp->DstPort);
    }
    return true;
}
inline const void* ipOf(const Endpoint& e) {
    if (e.si_family==AF_INET) return &e.Ipv4.sin_addr;
    return &e.Ipv6.sin6_addr;
}
struct RtcPeer {
    Endpoint local{},remote{};
    BYTE prefix[22]{};
    int length{};
    alignas(4) BYTE replyHeader[48]{};
    UINT ipSeed{},udpSeed{};
    UINT ipLength() const { return remote.si_family==AF_INET6 ? 40 : 20; }
    void set(const Endpoint& from,const Endpoint& to) {
        local=from; remote=to;
        const bool v6=remote.si_family==AF_INET6;
        prefix[3]=v6 ? 4 : 1;
        length=v6 ? 22 : 10;
        memcpy(prefix+4,ipOf(remote),length-6);
        auto port=portOf(remote);
        memcpy(prefix+length-2,&port,2);

        // This association has fixed addresses and ports. Rebuild the
        // template on every reuse, with lengths and checksums still zero.
        memset(replyHeader,0,sizeof(replyHeader));
        const UINT header=ipLength();
        if (v6) {
            auto ip=reinterpret_cast<PWINDIVERT_IPV6HDR>(replyHeader);
            ip->Version=6; ip->NextHdr=IPPROTO_UDP; ip->HopLimit=64;
            memcpy(ip->SrcAddr,ipOf(remote),16); memcpy(ip->DstAddr,ipOf(local),16);
        } else {
            auto ip=reinterpret_cast<PWINDIVERT_IPHDR>(replyHeader);
            ip->Version=4; ip->HdrLength=5; ip->Protocol=IPPROTO_UDP; ip->TTL=64;
            ip->SrcAddr=remote.Ipv4.sin_addr.s_addr; ip->DstAddr=local.Ipv4.sin_addr.s_addr;
            ipSeed=ipv4Checksum(*ip)^0xffffu;
        }
        auto udp=reinterpret_cast<PWINDIVERT_UDPHDR>(replyHeader+header);
        udp->SrcPort=port; udp->DstPort=portOf(local);
        const UINT start=v6 ? 8 : 12;
        udpSeed=checksum(replyHeader+start,header+8-start,htons(IPPROTO_UDP))^0xffffu;
    }
    bool filter(char (&out)[384]) const {
        char a[INET6_ADDRSTRLEN], b[INET6_ADDRSTRLEN];
        const auto family=local.si_family==AF_INET ? "ip" : "ipv6";
        if (!inet_ntop(local.si_family,ipOf(local),a,sizeof(a)) ||
            !inet_ntop(remote.si_family,ipOf(remote),b,sizeof(b))) return false;
        return sprintf_s(out,"outbound and !loopback and %s and udp and %s.SrcAddr == %s and "
            "%s.DstAddr == %s and udp.SrcPort == %u and udp.DstPort == %u",
            family,family,a,family,b,static_cast<unsigned>(ntohs(portOf(local))),
            static_cast<unsigned>(ntohs(portOf(remote))))>0;
    }
    bool sendPacket(SOCKET socket,const UdpPacket& p) const {
        Endpoint src{},dst{};
        if (!datagram(p,src,dst) || !samePeer(local,src) || !samePeer(remote,dst)) return false;
        const auto size=ntohs(p.udp->Length)-8u;
        if (size>rtcMax) return false;
        WSABUF parts[2]={{static_cast<ULONG>(length),reinterpret_cast<char*>(const_cast<BYTE*>(prefix))},
                         {size,reinterpret_cast<char*>(p.udp+1)}};
        DWORD n{};
        return !WSASend(socket,parts,2,&n,0,nullptr,nullptr) && n==size+length;
    }
    // Check RSV, FRAG, family, exact remote IP and port. Only the associated
    // loopback socket can deliver data. Recreate only ordinary IP/UDP headers.
    UINT reply(const BYTE* wire,int n,BYTE* packet,WINDIVERT_ADDRESS& addr) const {
        if (n<=length || n>length+static_cast<int>(rtcMax) || memcmp(wire,prefix,length)) return 0;
        const UINT header=ipLength();
        const UINT size=static_cast<UINT>(n-length)+8;
        const auto netSize=htons(static_cast<USHORT>(size));
        if (header==40) {
            memcpy(packet,replyHeader,48);
            reinterpret_cast<PWINDIVERT_IPV6HDR>(packet)->Length=netSize;
        } else {
            memcpy(packet,replyHeader,28);
            auto ip=reinterpret_cast<PWINDIVERT_IPHDR>(packet);
            ip->Length=htons(static_cast<USHORT>(size+header));
            ip->Checksum=finishChecksum(ipSeed+ip->Length);
            addr.IPChecksum=TRUE;
        }
        auto udp=reinterpret_cast<PWINDIVERT_UDPHDR>(packet+header);
        udp->Length=netSize;
        if (wire+length!=packet+header+8) memcpy(udp+1,wire+length,size-8);
        // The length occurs in both the pseudo-header and the UDP header.
        const auto sum=checksum(packet+header+8,size-8,udpSeed+2u*netSize);
        udp->Checksum=sum ? sum : 0xffff; // UDP reserves zero for an absent checksum.
        addr.UDPChecksum=TRUE;
        addr.Outbound=FALSE;
        return header+size;
    }
};

// The heap packet and address remain pinned until overlapped I/O is reaped.
struct Pending {
    HANDLE channel;
    UdpPacket& packet;
    Kernel event{CreateEventW(nullptr,TRUE,FALSE,nullptr)};
    OVERLAPPED ov{};
    UINT addressSize{};
    bool pending=false;
    bool begin() {
        if (pending || !event.h || !ResetEvent(event.h)) return false;
        ov={}; ov.hEvent=event.h;
        addressSize=sizeof(packet.addr);
        if (api.RecvEx(channel,packet.raw,sizeof(packet.raw),&packet.n,0,&packet.addr,&addressSize,&ov))
            return SetEvent(event.h)!=FALSE;
        pending=GetLastError()==ERROR_IO_PENDING;
        return pending;
    }
    bool finish() {
        if (pending) {
            DWORD bytes{};
            const auto completed=GetOverlappedResult(channel,&ov,&bytes,TRUE);
            // A cancelled request is already reaped. Never cancel or wait a
            // second time after a terminal completion.
            if (!completed && GetLastError()==ERROR_IO_INCOMPLETE) return false;
            pending=false;
            if (!completed) return false;
            packet.n=bytes;
        }
        if (!packet.n || packet.n>sizeof(packet.raw) || addressSize!=sizeof(packet.addr)) return false;
        packet.parse();
        return true;
    }
    ~Pending() {
        if (pending) {
            CancelIoEx(channel,&ov);
            DWORD bytes{};
            GetOverlappedResult(channel,&ov,&bytes,TRUE);
        }
    }
};
// One manual-reset event for all UDP workers. Each worker process serves
// exactly one session. Wake outstanding waits before joining the threads.
inline HANDLE udpStopEvent() {
    static Kernel event(CreateEventW(nullptr,TRUE,FALSE,nullptr));
    return event.h;
}
inline void stopUdp() {
    if (auto event=udpStopEvent()) SetEvent(event);
}
struct RtcFlow {
    std::atomic_bool done{true};
    std::thread worker;
    RtcPeer peer;
    void finish() { if (worker.joinable()) worker.join(); }
    bool run(HANDLE channel,UdpPacket& packet,HANDLE process,DWORD pid,USHORT port,RtcCounts& counts) const {
        Kernel data{CreateEventW(nullptr,TRUE,FALSE,nullptr)}, ctrl{CreateEventW(nullptr,TRUE,FALSE,nullptr)};
        rtc::Association proxy;
        const HANDLE stop=udpStopEvent();
        if (!stop || !data.h || !ctrl.h || !proxy.open(port,stop)) return false;
        Count(counts.associated);
        // The table query may be slow. Validate the original process handle
        // after the lookup, as close to the actual send as possible.
        UdpOwnerRows owners;
        const auto owned=[&] {return owners.lookup(peer.local)==pid &&
                                    WaitForSingleObject(process,0)==WAIT_TIMEOUT;};
        if (WSAEventSelect(proxy.data,data.h,FD_READ|FD_CLOSE) ||
            WSAEventSelect(proxy.control,ctrl.h,FD_CLOSE|FD_READ)) return false;
        WINDIVERT_ADDRESS addr=packet.addr;
        if (ending || !owned() || !peer.sendPacket(proxy.data,packet)) return false;
        Count(counts.sent);
        Pending read{channel,packet};
        if (!read.begin()) return false;
        HANDLE events[]={process,stop,ctrl.h,data.h,read.event.h};
        // Align the SOCKS payload with the final UDP payload. Replacing the
        // envelope then costs no extra buffer or media copy per datagram.
        alignas(8) BYTE reply[rtcMax+48];
        auto wire=reply+peer.ipLength()+8-peer.length;
        constexpr DWORD idleMs=90000;
        auto deadline=GetTickCount64()+idleMs;
        while (!ending) {
            const auto now=GetTickCount64();
            if (now>=deadline) break;
            const auto left=static_cast<DWORD>(deadline-now);
            const auto wait=owners.flowWait(left);
            const auto wake=WaitForMultipleObjects(ARRAYSIZE(events),events,FALSE,wait);
            if (wake==WAIT_TIMEOUT && wait<left) {
                // One wake for a large table only. Keep the pending read and
                // the original idle deadline. Recheck ownership on every I/O.
                owners.trimFlow();
                continue;
            }
            if (wake==WAIT_TIMEOUT || wake==WAIT_OBJECT_0 || wake==WAIT_OBJECT_0+1 || ending) return true;
            const auto ready=dataWake(events,wake);
            if (!ready) return false;
            if (ready==data.h) {
                WSANETWORKEVENTS ev{};
                if (WSAEnumNetworkEvents(proxy.data,data.h,&ev) || (ev.lNetworkEvents&FD_CLOSE)) return false;
                const int n=recv(proxy.data,reinterpret_cast<char*>(wire),static_cast<int>(rtcMax)+peer.length,0);
                if (n<0) {
                    const int error=WSAGetLastError();
                    // A truncated datagram is discarded. Do not tear down the association.
                    if (error!=WSAEWOULDBLOCK && error!=WSAEMSGSIZE) return false;
                }
                const auto size=peer.reply(wire,n,reply,addr);
                if (size) {
                    if (!owned()) return true;
                    if (!api.Send(channel,reply,size,nullptr,&addr)) return false;
                    Count(counts.received);
                    deadline=GetTickCount64()+idleMs;
                }
            } else {
                if (!read.finish()) return false;
                if (!owned()) return packet.sendTo(channel);
                if (!peer.sendPacket(proxy.data,packet)) return false;
                Count(counts.sent);
                deadline=GetTickCount64()+idleMs;
                if (!read.begin()) return false;
            }
        }
        return true;
    }
    bool start(const Packet& first,const Endpoint& from,const Endpoint& to,Kernel& process,
               DWORD pid,USHORT port,RtcCounts& counts) {
        finish();
        peer.set(from,to);
        char filter[384];
        auto pkt=std::unique_ptr<UdpPacket>(new(std::nothrow) UdpPacket);
        if (!pkt || first.n>sizeof(pkt->raw) || !peer.filter(filter)) return false;
        memcpy(pkt->raw,first.raw,first.n);
        pkt->n=first.n; pkt->addr=first.addr; pkt->parse();
        if (!process.h || WaitForSingleObject(process.h,0)!=WAIT_TIMEOUT) return false;
        HANDLE channel=api.Open(filter,WINDIVERT_LAYER_NETWORK,105,WINDIVERT_FLAG_NO_INSTALL);
        if (channel==INVALID_HANDLE_VALUE) return false;
        done=false;
        const auto handle=process.h;
        try {
            worker=std::thread([this,channel,pid,port,handle,&counts,pkt=std::move(pkt)] {
                Kernel live(handle);
                bool ok=false;
                try { ok=run(channel,*pkt,live.h,pid,port,counts); } catch (...) {}
                if (!ok) Count(counts.failed);
                api.Close(channel);
                done=true;
            });
            process.h=nullptr;
        } catch (...) {
            done=true;
            api.Close(channel);
            return false;
        }
        return true;
    }
};
} // namespace route::relay
