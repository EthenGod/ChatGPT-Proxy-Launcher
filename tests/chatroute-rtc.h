// SPDX-License-Identifier: GPL-3.0-only
// Only the explicit public QUIC test modes use a non-loopback peer.
// Never open a WinDivert handle.
namespace {
constexpr BYTE binding[20]={0,1,0,0,0x21,0x12,0xa4,0x42,1,2,3,4,5,6,7,8,9,10,11,12};
// Keep the repeated parse in the timing loop even under /O2.
__declspec(noinline) unsigned ParseDatagram(UdpPacket& p) {
    Endpoint a{},b{};
    p.parse();
    return datagram(p,a,b) ? portOf(a)+portOf(b) : 0;
}
bool CheckUdpEdges() {
    RtcPeer flow;
    auto storage=std::make_unique<UdpPacket>();
    auto& p=*storage;
    // Recycle one slot across families, addresses and ports.
    for(int i=0;i<4;++i) {
        const bool v6=i%2!=0;
        const ADDRESS_FAMILY family=v6 ? AF_INET6 : AF_INET;
        BYTE local[16]{192,0,2,1},remote[16]{198,51,100,2};
        remote[3]+=static_cast<BYTE>(i);
        auto a=endpoint(family,local,htons(51000));
        auto b=endpoint(family,remote,htons(static_cast<USHORT>(3478+i)));
        flow.set(a,b);
        BYTE wire[25]{};
        memcpy(wire,flow.prefix,flow.length);
        wire[flow.length+2]=0xff;
        const UINT header=v6 ? 40 : 20;
        p.addr={}; p.addr.IPv6=v6;
        p.n=flow.reply(wire,flow.length+3,p.raw,p.addr);
        CHECK(p.n==header+11 && p.raw[p.n-1]==0xff);
        BYTE expected[51]{};
        memcpy(expected,p.raw,p.n);
        CHECK(api.HelperCalcChecksums(p.raw,p.n,&p.addr,0) && !memcmp(p.raw,expected,p.n));
        p.parse();
        Endpoint src{},dst{};
        CHECK(p.plain && p.udp && !p.tcp && !datagram(p,src,dst));
        p.addr.Outbound=TRUE;
        CHECK(datagram(p,src,dst) && samePeer(src,b) && samePeer(dst,a));
        p.addr.Loopback=TRUE; CHECK(!datagram(p,src,dst)); p.addr.Loopback=FALSE;
        const auto size=p.n;
        for(p.n=0;p.n<size;++p.n) {
            p.parse();
            CHECK(!p.plain && !datagram(p,src,dst));
        }
        auto rejected=[&](UINT offset,BYTE replacement) {
            const auto saved=p.raw[offset];
            p.raw[offset]=replacement;
            p.parse();
            const bool refused=!p.plain && !datagram(p,src,dst);
            p.raw[offset]=saved;
            return refused;
        };
        CHECK(rejected(v6 ? 5 : 3,0) && rejected(header+5,7) && rejected(header+5,12));
        if(v6) CHECK(rejected(6,IPPROTO_FRAGMENT) && rejected(6,IPPROTO_DSTOPTS));
        else CHECK(rejected(0,0x46) && rejected(6,0x20) && rejected(7,1));
        p.raw[header]=p.raw[header+1]=0;
        p.parse();
        CHECK(p.plain && !datagram(p,src,dst));
        p.n=sizeof(p.raw)+1; p.parse();
        CHECK(!p.plain && !p.udp && !p.ip && !p.ip6 && !p.tcp);
    }
    return true;
}
bool CheckRtcFamily(bool v6,bool measure=false) {
    const int family=v6?AF_INET6:AF_INET;
    BYTE source[16]{},dest[16]{};
    CHECK(inet_pton(family,v6?"2001:db8::1":"192.0.2.1",source)==1);
    CHECK(inet_pton(family,v6?"2001:db8::2":"198.51.100.2",dest)==1);
    auto app=endpoint(static_cast<ADDRESS_FAMILY>(family),source,htons(51700));
    auto peer=endpoint(static_cast<ADDRESS_FAMILY>(family),dest,htons(3478));
    RtcPeer remote;
    remote.set(peer,app); // generate a packet from the app to the server
    auto pkt=std::make_unique<UdpPacket>();
    auto& p=*pkt;
    p.addr.IPv6=v6;
    BYTE wire[42]{};
    memcpy(wire,remote.prefix,remote.length);
    memcpy(wire+remote.length,binding,20);
    const int n=remote.length+20;
    p.n=remote.reply(wire,n,p.raw,p.addr);
    CHECK(p.n==(v6?68u:48u));
    p.addr.Outbound=TRUE;
    p.parse();
    Endpoint a{},b{};
    CHECK(datagram(p,a,b) && samePeer(a,app) && samePeer(b,peer));
    RtcPeer outbound;
    outbound.set(a,b);
    char exact[384];
    CHECK(outbound.filter(exact));
    decltype(&WinDivertHelperEvalFilter) evaluate{};
    CHECK(resolve(evaluate,api.module,"WinDivertHelperEvalFilter"));
    auto selected=[&](bool enabled){return evaluate(initialFilter(enabled).c_str(),p.raw,p.n,&p.addr);};
    CHECK(selected(true) && !selected(false) && evaluate(exact,p.raw,p.n,&p.addr));
    auto data=reinterpret_cast<BYTE*>(p.udp+1);
    CHECK(rtcRequest(data,20));
    data[1]=3; CHECK(selected(true) && rtcRequest(data,20));
    data[2]=1; CHECK(!rtcRequest(data,20)); data[2]=0;
    data[4]=1; CHECK(!selected(true) && !rtcRequest(data,20)); data[4]=0x21;
    p.udp->DstPort=htons(443); CHECK(selected(true) && !evaluate(exact,p.raw,p.n,&p.addr));
    data[0]=0xc0; CHECK(!selected(true) && !rtcRequest(data,20)); data[0]=0;
    p.udp->DstPort=htons(80); CHECK(!selected(true));
    p.udp->DstPort=htons(3478);
    p.addr.Loopback=TRUE; CHECK(!selected(true)); p.addr.Loopback=FALSE;
    CHECK(inet_pton(family,v6?"fd00::1":"198.18.1.1",
        v6?static_cast<void*>(p.ip6->DstAddr):static_cast<void*>(&p.ip->DstAddr))==1 && !selected(true));
    wire[2]=1; CHECK(!remote.reply(wire,n,p.raw,p.addr)); wire[2]=0;
    wire[4]^=1; CHECK(!remote.reply(wire,n,p.raw,p.addr)); wire[4]^=1;
    wire[remote.length-1]^=1; CHECK(!remote.reply(wire,n,p.raw,p.addr));
    CHECK(!remote.reply(wire,3,p.raw,p.addr));
    BYTE truncated[24]={0,1,0,4,0x21,0x12,0xa4,0x42};
    truncated[23]=1;
    CHECK(!rtcRequest(truncated,sizeof(truncated)));
    BYTE large[22+1200]{};
    memcpy(large,remote.prefix,remote.length);
    auto initial=large+remote.length;
    initial[0]=0xc1; initial[4]=1; initial[5]=8;
    initial[16]=0x44; initial[17]=0x9e; // 1182 bytes follow
    auto quicSelected=[&](bool rtc,bool quic) {
        p.n=remote.reply(large,remote.length+1200,p.raw,p.addr);
        p.addr.Outbound=TRUE;
        p.parse();
        p.udp->DstPort=htons(443);
        return evaluate(initialFilter(rtc,quic).c_str(),p.raw,p.n,&p.addr);
    };
    CHECK(quicInitial(initial,1200) && !quicInitial(initial,1199));
    CHECK(!quicSelected(false,false) && !quicSelected(true,false));
    CHECK(quicSelected(false,true) && quicSelected(true,true));
    p.udp->DstPort=htons(3478);
    CHECK(!evaluate(initialFilter(true,true).c_str(),p.raw,p.n,&p.addr));
    initial[0]=0xd0;
    CHECK(!quicInitial(initial,1200) && !quicSelected(true,true));
    memcpy(initial+1,"\x6b\x33\x43\xcf",4);
    CHECK(quicInitial(initial,1200) && quicSelected(false,true));
    p.addr.Loopback=TRUE;
    CHECK(!evaluate(initialFilter(true,true).c_str(),p.raw,p.n,&p.addr));
    p.addr.Loopback=FALSE;
    CHECK(inet_pton(family,v6?"fd00::1":"198.18.1.1",
        v6?static_cast<void*>(p.ip6->DstAddr):static_cast<void*>(&p.ip->DstAddr))==1);
    CHECK(!evaluate(initialFilter(false,true).c_str(),p.raw,p.n,&p.addr));
    initial[4]=0; CHECK(!quicInitial(initial,1200) && !quicSelected(true,true)); initial[4]=0xcf;
    initial[5]=7; CHECK(!quicInitial(initial,1200)); initial[5]=8;
    initial[14]=21; CHECK(!quicInitial(initial,1200)); initial[14]=0;
    initial[15]=0xff; CHECK(!quicInitial(initial,1200)); initial[15]=0;
    initial[17]=0xff; CHECK(!quicInitial(initial,1200));
    initial[16]=0; CHECK(!quicInitial(initial,1200));
    initial[15]=0x44; initial[16]=0x9f; // token leaves no length field
    CHECK(!quicInitial(initial,1200));
    initial[16]=0x9e; initial[1199]=0xc0; // truncated 8-byte length
    CHECK(!quicInitial(initial,1200));
    initial[15]=1; initial[17]=20;
    CHECK(quicInitial(initial,1200)); // token and coalesced packets
    BYTE maximum[rtcMax+22+1]{};
    memcpy(maximum,remote.prefix,remote.length);
    maximum[remote.length+rtcMax-1]=0x5a;
    const int limit=rtcMax+remote.length;
    CHECK(!remote.reply(maximum,limit+1,p.raw,p.addr));
    p.n=remote.reply(maximum,limit,p.raw,p.addr);
    CHECK(p.n==rtcMax+(v6?48u:28u) && p.raw[p.n-1]==0x5a);
    p.addr.Outbound=TRUE;
    p.parse();
    CHECK(datagram(p,a,b) && samePeer(a,app) && samePeer(b,peer));
    // Check all accepted lengths with the in-place layout used by the relay.
    const UINT header=v6?40:20;
    auto payload=p.raw+header+8;
    auto frame=payload-remote.length;
    memcpy(frame,remote.prefix,remote.length);
    memset(payload,0,2);
    CHECK(remote.reply(frame,remote.length+2,p.raw,p.addr)==header+10);
    const auto complement=p.udp->Checksum;
    memcpy(frame,remote.prefix,remote.length);
    memcpy(payload,&complement,2);
    CHECK(remote.reply(frame,remote.length+2,p.raw,p.addr)==header+10 && p.udp->Checksum==0xffff);
    for(UINT size=1;size<=rtcMax;++size) {
        memcpy(frame,remote.prefix,remote.length);
        payload[size-1]=static_cast<BYTE>(size*37+3);
        const auto total=remote.reply(frame,remote.length+size,p.raw,p.addr);
        CHECK(total==header+8+size && p.addr.UDPChecksum && p.udp->Checksum);
        const auto udp=p.udp->Checksum;
        const auto ip=v6 ? 0 : p.ip->Checksum;
        CHECK(api.HelperCalcChecksums(p.raw,total,&p.addr,0) && p.udp->Checksum==udp &&
              (v6 || (p.addr.IPChecksum && p.ip->Checksum==ip)));
    }
    if(measure) {
        using Clock=std::chrono::steady_clock;
        for(int size : {80,1200,8192}) {
            unsigned total=0;
            const int loops=100000;
            const auto start=Clock::now();
            for(int i=0;i<loops;++i) {
                memcpy(frame,remote.prefix,remote.length);
                payload[0]=static_cast<BYTE>(i);
                total+=remote.reply(frame,remote.length+size,p.raw,p.addr);
                total+=p.udp->Checksum;
            }
            const auto ns=std::chrono::duration<double,std::nano>(Clock::now()-start).count()/loops;
            printf("udp_reply IPv%d size=%d ns=%.2f check=%u\n",v6?6:4,size,ns,total);
            p.addr.Outbound=TRUE;
            p.n=header+8+size;
            total=0;
            const auto readStart=Clock::now();
            for(int i=0;i<loops;++i)total+=ParseDatagram(p);
            const auto readNs=std::chrono::duration<double,std::nano>(Clock::now()-readStart).count()/loops;
            CHECK(total==static_cast<unsigned>(loops)*(portOf(app)+portOf(peer)));
            printf("udp_parse IPv%d size=%d ns=%.2f check=%u\n",v6?6:4,size,readNs,total);
        }
    }
    return true;
}
bool CheckLifetime() {
    CHECK(route::SameUser(GetCurrentProcess()) && route::InSession(GetCurrentProcessId()));
    ProcessPin entry;
    entry.id=1234;
    CHECK(!entry.live(entry.id));
    // A signaled process handle must never authorize a recycled PID.
    entry.process.h=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    CHECK(entry.process.h && entry.live(entry.id) && !entry.live(entry.id+1));
    Kernel copy,unused;
    CHECK(!entry.copyForWait(entry.id+1,unused) && entry.copyForWait(entry.id,copy));
    CHECK(WaitForSingleObject(copy.h,0)==WAIT_TIMEOUT);
    CHECK(SetEvent(entry.process.h) && !entry.live(entry.id) && !entry.copyForWait(entry.id,unused));
    CHECK(WaitForSingleObject(copy.h,0)==WAIT_OBJECT_0);

    TargetCache cache;
    const auto pid=GetCurrentProcessId();
    CHECK(!cache.authorized(0) && !cache.authorized(pid) && !cache.next);
    // The packet fixture itself is not a target. Simulate an expired cache
    // entry with the same PID, then force ring wrap and verify eviction.
    cache.mismatch[0].take(pid,entry.process);
    CHECK(!cache.classify(pid) && cache.next==1 && cache.other[0].live(pid));
    CHECK(!cache.classify(pid) && cache.next==1);
    for(unsigned i=0;i<std::size(cache.other);++i) {
        for(auto& pin:cache.other)pin.id=0;
        CHECK(!cache.classify(pid));
    }
    CHECK(cache.next==std::size(cache.other)+1 && cache.other[0].live(pid));

    WCHAR path[2048];
    const auto n=GetModuleFileNameW(nullptr,path,ARRAYSIZE(path));
    CHECK(n && n<ARRAYSIZE(path));
    Kernel image(CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr));
    LARGE_INTEGER length{},offset{};
    CHECK(GetFileSizeEx(image.h,&length) && length.QuadPart>0);
    CHECK(matchFile(image.h,length.QuadPart+1,LibHash)==Match::Different);
    CHECK(SetFilePointerEx(image.h,{},&offset,FILE_CURRENT) && !offset.QuadPart);
    CHECK(matchFile(image.h,length.QuadPart,LibHash)==Match::Different);
    // A short read at EOF must not become a cached digest rejection.
    CHECK(matchFile(image.h,length.QuadPart,LibHash)==Match::Unavailable);
    CHECK(matchFile(INVALID_HANDLE_VALUE,length.QuadPart,LibHash)==Match::Unavailable);
    HANDLE stop=udpStopEvent();
    CHECK(stop && WaitForSingleObject(stop,0)==WAIT_TIMEOUT);
    stopUdp();
    CHECK(WaitForSingleObject(stop,0)==WAIT_OBJECT_0 && WaitForSingleObject(stop,0)==WAIT_OBJECT_0);
    return true;
}
bool bindLocal(SOCKET s,Endpoint& ep,bool v6=false) {
    IN_ADDR host{};
    host.s_addr=htonl(INADDR_LOOPBACK);
    ep=v6 ? endpoint(AF_INET6,&in6addr_loopback,0) : endpoint(AF_INET,&host,0);
    auto sa=reinterpret_cast<sockaddr*>(&ep);
    int n=v6?sizeof(sockaddr_in6):sizeof(sockaddr_in);
    return !bind(s,sa,n) && !getsockname(s,sa,&n);
}
bool CheckOwner(bool measure=false) {
    WSADATA ws{};
    CHECK(!WSAStartup(MAKEWORD(2,2),&ws));
    struct Cleanup { ~Cleanup(){WSACleanup();} } cleanup;
    const auto pid=GetCurrentProcessId();
    Net app,other;
    UdpOwnerRows owners;
    Endpoint local{},v6{};
    // Pick a free port in both families, without assuming a quiet host.
    for(int attempt=0;attempt<8;++attempt) {
        app.s=socket(AF_INET,SOCK_DGRAM,0);
        other.s=socket(AF_INET6,SOCK_DGRAM,0);
        DWORD yes=1;
        CHECK(bindLocal(app,local) && !setsockopt(other,IPPROTO_IPV6,IPV6_V6ONLY,
            reinterpret_cast<const char*>(&yes),sizeof(yes)));
        v6=endpoint(AF_INET6,&in6addr_loopback,portOf(local));
        if(owners.lookup(local)==pid && !bind(other,reinterpret_cast<sockaddr*>(&v6),sizeof(sockaddr_in6)))break;
        app.close();
        other.close();
    }
    CHECK(app.s!=INVALID_SOCKET && !owners.lookup(local) && owners.lookup(v6)==pid);
    other.close();
    CHECK(owners.lookup(local)==pid && !owners.lookup(v6));
    if(!measure) {
        app.close();
        CHECK(!owners.lookup(local) && !owners.lookup(Endpoint{}));
        return true;
    }
    TargetCache cache;
    CHECK(!cache.classify(pid));
    LARGE_INTEGER rate{},begin{},end{};
    QueryPerformanceFrequency(&rate);
    QueryPerformanceCounter(&begin);
    for (int i=0;i<1000;++i) CHECK(owners.lookup(local)==GetCurrentProcessId());
    QueryPerformanceCounter(&end);
    printf("ChatRoute UDP owner mean %.1f us (1000 loopback checks)\n",
        (end.QuadPart-begin.QuadPart)*1000.0/rate.QuadPart);
    QueryPerformanceCounter(&begin);
    for(int i=0;i<10000;++i)CHECK(!cache.classify(pid));
    QueryPerformanceCounter(&end);
    CHECK(cache.next==1);
    printf("ChatRoute repeated non-target mean %.3f us (10000 checks)\n",
        (end.QuadPart-begin.QuadPart)*100.0/rate.QuadPart);
    printf("UDP receive storage: %zu bytes per flow; %zu bytes at capacity\n",
        sizeof(UdpPacket::raw),rtcLimit*sizeof(UdpPacket::raw));
    return true;
}
// Replace only driver operations. ReadFile on an overlapped loopback socket
// exercises both the pending receive and its cancellation at shutdown.
struct TestChannel {
    SOCKET writer{};
    Endpoint input{},app{},server{};
    UINT replies=0;
    static inline TestChannel* active=nullptr;
    static BOOL read(HANDLE h,VOID* bytes,UINT size,UINT* received,UINT64,WINDIVERT_ADDRESS* addr,
                     UINT*,OVERLAPPED* ov) {
        addr->Outbound=TRUE;
        DWORD n{};
        if (!ReadFile(h,bytes,size,&n,ov)) return FALSE;
        *received=n;
        return TRUE;
    }
    static BOOL send(HANDLE,const VOID* data,UINT n,UINT*,const WINDIVERT_ADDRESS* addr) {
        auto& t=*active;
        if (n!=48 || addr->Outbound || ++t.replies>2) return FALSE;
        auto ip=static_cast<const WINDIVERT_IPHDR*>(data);
        auto udp=reinterpret_cast<const WINDIVERT_UDPHDR*>(ip+1);
        BYTE expected[20];
        memcpy(expected,binding,20);
        if (t.replies==2) expected[0]=0x40;
        if (ip->SrcAddr!=t.server.Ipv4.sin_addr.s_addr || ip->DstAddr!=t.app.Ipv4.sin_addr.s_addr ||
            udp->SrcPort!=portOf(t.server) || udp->DstPort!=portOf(t.app) || !ip->Checksum ||
            !udp->Checksum || memcmp(udp+1,expected,20)) return FALSE;
        if (t.replies==2) { ending=true; return TRUE; }
        BYTE next[48];
        memcpy(next,data,n);
        auto u=reinterpret_cast<PWINDIVERT_UDPHDR>(next+20);
        std::swap(u->SrcPort,u->DstPort);
        next[28]=0x40; // opaque follow-up on the same tuple
        return sendto(t.writer,reinterpret_cast<char*>(next),sizeof(next),0,
            reinterpret_cast<sockaddr*>(&t.input),sizeof(sockaddr_in))==sizeof(next);
    }
};
enum class Fixture { Ice, Quic, Google, Cloudflare, AdGuard };
// The simulated packet source is local. Public tests pin one IP endpoint,
// independent of packet bytes, and send only through the local SOCKS5 port.
bool IceLoop(USHORT socks,USHORT dest,USHORT bridge,Fixture mode,bool v6) {
    WSADATA ws{};
    CHECK(!WSAStartup(MAKEWORD(2,2),&ws));
    struct Cleanup { ~Cleanup(){WSACleanup();} } cleanup;
    Net device(socket(v6?AF_INET6:AF_INET,SOCK_DGRAM,0));
    Endpoint app{};
    CHECK(bindLocal(device,app,v6));
    Endpoint gateway=endpoint(app.si_family,ipOf(app),htons(bridge));
    Endpoint peer=endpoint(app.si_family,ipOf(app),htons(dest));
    if (mode==Fixture::Google || mode==Fixture::Cloudflare || mode==Fixture::AdGuard) {
        CHECK(dest==443);
        if (v6) {
            const char* ip=mode==Fixture::Google ? "2001:4860:4860::8888" : "2606:4700:4700::1111";
            CHECK(inet_pton(AF_INET6,ip,&peer.Ipv6.sin6_addr)==1);
        } else {
            const char* ip=mode==Fixture::Google ? "8.8.8.8" : mode==Fixture::AdGuard ? "94.140.14.14" : "1.1.1.1";
            CHECK(inet_pton(AF_INET,ip,&peer.Ipv4.sin_addr)==1);
        }
    }
    CHECK(!connect(device,reinterpret_cast<sockaddr*>(&gateway),v6?sizeof(sockaddr_in6):sizeof(sockaddr_in)));
    printf("%u\n",static_cast<unsigned>(ntohs(portOf(app))));
    fflush(stdout);
    RtcFlow flow;
    flow.peer.set(app,peer);
    auto pkt=std::make_unique<UdpPacket>();
    WSAPOLLFD fd{device.s,POLLRDNORM,0};
    CHECK(WSAPoll(&fd,1,3500)==1);
    const int length=recv(device,reinterpret_cast<char*>(pkt->raw),sizeof(pkt->raw),0);
    const int head=v6?48:28;
    CHECK(length>head && (mode==Fixture::Ice ? rtcRequest(pkt->raw+head,length-head) :
        quicInitial(pkt->raw+head,length-head)));
    pkt->n=length;
    pkt->addr.Outbound=TRUE;
    pkt->addr.IPv6=v6;
    pkt->parse();
    api.RecvEx=TestChannel::read;
    api.Send=[](HANDLE channel,const VOID* b,UINT n,UINT*,const WINDIVERT_ADDRESS* addr)->BOOL {
        const UINT offset=addr->IPv6?48:28;
        if (addr->Outbound || n<=offset) return FALSE;
        const int size=static_cast<int>(n-offset);
        return send(reinterpret_cast<SOCKET>(channel),static_cast<const char*>(b)+offset,size,0)==size;
    };
    Kernel live(OpenProcess(SYNCHRONIZE,FALSE,GetCurrentProcessId()));
    CHECK(live.h);
    route::RtcCounts counts{};
    std::thread stop([] { (void)getchar(); ending=true; stopUdp(); });
    bool ok=false;
    try { ok=flow.run(reinterpret_cast<HANDLE>(device.s),*pkt,live.h,GetCurrentProcessId(),socks,counts); }
    catch (...) {}
    stop.join();
    printf("associated=%ld sent=%ld received=%ld\n",counts.associated,counts.sent,counts.received);
    CHECK(ok && counts.sent>=3 && counts.received>=3);
    return true;
}
bool LoopRtc(USHORT port) {
    WSADATA ws{};
    CHECK(!WSAStartup(MAKEWORD(2,2),&ws));
    struct Cleanup { ~Cleanup(){WSACleanup();} } cleanup;
    TestChannel t;
    Net app(socket(AF_INET,SOCK_DGRAM,0)), echo(socket(AF_INET,SOCK_DGRAM,0)), input(socket(AF_INET,SOCK_DGRAM,0));
    CHECK(bindLocal(app,t.app) && bindLocal(echo,t.server) && bindLocal(input,t.input));
    CHECK(UdpOwnerRows{}.lookup(t.app)==GetCurrentProcessId());
    t.writer=app;
    TestChannel::active=&t;
    api.RecvEx=TestChannel::read;
    api.Send=TestChannel::send;
    RtcFlow flow;
    flow.peer.set(t.app,t.server);
    RtcPeer reverse;
    reverse.set(t.server,t.app);
    BYTE frame[30]{};
    memcpy(frame,reverse.prefix,10);
    memcpy(frame+10,binding,20);
    auto first=std::make_unique<UdpPacket>();
    first->n=reverse.reply(frame,sizeof(frame),first->raw,first->addr);
    first->addr.Outbound=TRUE;
    first->parse();
    CHECK(first->n==48 && first->udp);
    route::RtcCounts counters{};
    Kernel owner(OpenProcess(SYNCHRONIZE,FALSE,GetCurrentProcessId()));
    CHECK(owner.h);
    std::thread loop([&]{
        const auto end=GetTickCount64()+4500;
        while (!ending && GetTickCount64()<end) {
            WSAPOLLFD f{echo.s,POLLRDNORM,0};
            if (WSAPoll(&f,1,30)!=1) continue;
            char buf[20];
            sockaddr_in peer{};
            int len=sizeof(peer);
            const int n=recvfrom(echo,buf,sizeof(buf),0,reinterpret_cast<sockaddr*>(&peer),&len);
            if (n!=sizeof(buf) || peer.sin_addr.s_addr!=htonl(INADDR_LOOPBACK)) break;
            if (sendto(echo,buf,n,0,reinterpret_cast<sockaddr*>(&peer),len)!=n) break;
        }
        ending=true;
        stopUdp();
    });
    bool ok=false;
    try { ok=flow.run(reinterpret_cast<HANDLE>(input.s),*first,owner.h,GetCurrentProcessId(),port,counters); }
    catch (...) {}
    ending=true;
    loop.join();
    printf("RTC loopback: associated=%ld sent=%ld received=%ld\n",counters.associated,counters.sent,counters.received);
    CHECK(ok && counters.associated==1 && counters.sent==2 && counters.received==2 && t.replies==2);
    return true;
}
}
