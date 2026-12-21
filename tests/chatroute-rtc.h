// SPDX-License-Identifier: GPL-3.0-only
// All destinations are synthetic or loopback. Never open a WinDivert handle.
namespace {
constexpr BYTE binding[20]={0,1,0,0,0x21,0x12,0xa4,0x42,1,2,3,4,5,6,7,8,9,10,11,12};
bool CheckRtcFamily(bool v6) {
    const int family=v6?AF_INET6:AF_INET;
    BYTE source[16]{},dest[16]{};
    CHECK(inet_pton(family,v6?"2001:db8::1":"192.0.2.1",source)==1);
    CHECK(inet_pton(family,v6?"2001:db8::2":"198.51.100.2",dest)==1);
    auto app=endpoint(static_cast<ADDRESS_FAMILY>(family),source,htons(51700));
    auto peer=endpoint(static_cast<ADDRESS_FAMILY>(family),dest,htons(3478));
    RtcPeer remote;
    remote.set(peer,app); // generate a packet from the app to the server
    auto pkt=std::make_unique<Packet>();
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
    return true;
}
bool bindLocal(SOCKET s,Endpoint& ep) {
    IN_ADDR host{};
    host.s_addr=htonl(INADDR_LOOPBACK);
    ep=endpoint(AF_INET,&host,0);
    auto sa=reinterpret_cast<sockaddr*>(&ep);
    int n=sizeof(sockaddr_in);
    return !bind(s,sa,n) && !getsockname(s,sa,&n);
}
bool BenchOwner() {
    WSADATA ws{};
    CHECK(!WSAStartup(MAKEWORD(2,2),&ws));
    struct Cleanup { ~Cleanup(){WSACleanup();} } cleanup;
    Net app(socket(AF_INET,SOCK_DGRAM,0));
    Endpoint local{};
    CHECK(bindLocal(app,local) && udpOwner(local)==GetCurrentProcessId());
    LARGE_INTEGER rate{},begin{},end{};
    QueryPerformanceFrequency(&rate);
    QueryPerformanceCounter(&begin);
    for (int i=0;i<1000;++i) CHECK(udpOwner(local)==GetCurrentProcessId());
    QueryPerformanceCounter(&end);
    printf("ChatRoute UDP owner mean %.1f us (1000 loopback checks)\n",
        (end.QuadPart-begin.QuadPart)*1000.0/rate.QuadPart);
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
// Python drives two real ICE clients. Both the simulated packet source and
// the remote ICE peer are forced to IPv4 loopback, independent of input bytes.
bool IceLoop(USHORT socks,USHORT dest,USHORT bridge) {
    WSADATA ws{};
    CHECK(!WSAStartup(MAKEWORD(2,2),&ws));
    struct Cleanup { ~Cleanup(){WSACleanup();} } cleanup;
    Net device(socket(AF_INET,SOCK_DGRAM,0));
    Endpoint app{};
    CHECK(bindLocal(device,app));
    Endpoint gateway=app,peer=app;
    gateway.Ipv4.sin_port=htons(bridge);
    peer.Ipv4.sin_port=htons(dest);
    CHECK(!connect(device,reinterpret_cast<sockaddr*>(&gateway),sizeof(sockaddr_in)));
    printf("%u\n",static_cast<unsigned>(ntohs(portOf(app))));
    fflush(stdout);
    RtcFlow flow;
    flow.peer.set(app,peer);
    auto pkt=std::make_unique<Packet>();
    WSAPOLLFD fd{device.s,POLLRDNORM,0};
    CHECK(WSAPoll(&fd,1,3500)==1);
    const int length=recv(device,reinterpret_cast<char*>(pkt->raw),sizeof(pkt->raw),0);
    CHECK(length>28 && rtcRequest(pkt->raw+28,length-28));
    pkt->n=length;
    pkt->addr.Outbound=TRUE;
    pkt->parse();
    api.RecvEx=TestChannel::read;
    api.Send=[](HANDLE channel,const VOID* b,UINT n,UINT*,const WINDIVERT_ADDRESS* addr)->BOOL {
        if (addr->Outbound || n<=28) return FALSE;
        const int size=static_cast<int>(n-28);
        return send(reinterpret_cast<SOCKET>(channel),static_cast<const char*>(b)+28,size,0)==size;
    };
    Kernel live(OpenProcess(SYNCHRONIZE,FALSE,GetCurrentProcessId()));
    CHECK(live.h);
    route::RtcCounts counts{};
    std::thread stop([] { (void)getchar(); ending=true; });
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
    CHECK(udpOwner(t.app)==GetCurrentProcessId());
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
    auto first=std::make_unique<Packet>();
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
