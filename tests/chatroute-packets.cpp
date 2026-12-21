// SPDX-License-Identifier: GPL-3.0-only
// Optional SDK test. Evaluate synthetic packets in memory without opening a driver.
#include "../extensions/chatroute/Worker.cpp"
#include <cstdio>

using namespace route::relay;
#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "Packet test failed at line %d\n", __LINE__); return false; } } while (0)
static bool CheckFamily(bool v6) {
    auto storage = std::make_unique<Packet>();
    auto& p = *storage;
    p.addr.Layer = WINDIVERT_LAYER_NETWORK;
    p.addr.Outbound = TRUE;
    p.addr.IPv6 = v6;
    const auto family = v6 ? AF_INET6 : AF_INET;
    const char* a = v6 ? "2001:db8:1::cafe" : "192.0.2.30";
    const char* b = v6 ? "2001:db8:2::abcd" : "198.51.100.5";
    const auto width = v6 ? 16U : 4U;
    const auto header = v6 ? sizeof(WINDIVERT_IPV6HDR) : sizeof(WINDIVERT_IPHDR);
    p.n = static_cast<UINT>(header + sizeof(WINDIVERT_TCPHDR));
    void *source, *dest;
    if (v6) {
        auto ip = reinterpret_cast<WINDIVERT_IPV6HDR*>(p.raw);
        ip->Version=6; ip->Length=htons(sizeof(WINDIVERT_TCPHDR)); ip->NextHdr=IPPROTO_TCP; ip->HopLimit=64;
        source=ip->SrcAddr; dest=ip->DstAddr;
    } else {
        auto ip = reinterpret_cast<WINDIVERT_IPHDR*>(p.raw);
        ip->Version=4; ip->HdrLength=5; ip->Length=htons(static_cast<USHORT>(p.n)); ip->Protocol=IPPROTO_TCP; ip->TTL=64;
        source=&ip->SrcAddr; dest=&ip->DstAddr;
    }
    CHECK(inet_pton(family,a,source)==1 && inet_pton(family,b,dest)==1);
    BYTE local[16]{}, remote[16]{};
    memcpy(local,source,width); memcpy(remote,dest,width);
    auto tcp = reinterpret_cast<WINDIVERT_TCPHDR*>(p.raw+header);
    tcp->HdrLength=5; tcp->Syn=1; tcp->SrcPort=htons(54123); tcp->DstPort=htons(443);
    decltype(&WinDivertHelperEvalFilter) evaluate{};
    CHECK(resolve(evaluate,api.module,"WinDivertHelperEvalFilter"));
    auto selected = [&]{ return evaluate(initialFilter(false).c_str(),p.raw,p.n,&p.addr); };
    CHECK(selected());
    tcp->Ack=1; CHECK(!selected()); tcp->Ack=0;
    tcp->DstPort=htons(80); CHECK(!selected()); tcp->DstPort=htons(443);
    p.addr.Loopback=TRUE; CHECK(!selected()); p.addr.Loopback=FALSE;
    CHECK(inet_pton(family,v6?"fd00::1":"192.168.1.1",dest)==1 && !selected());
    CHECK(inet_pton(family,v6?"fe80::1":"169.254.1.1",dest)==1 && !selected());
    memcpy(dest,remote,width);
    CHECK(api.HelperParsePacket(p.raw,p.n,&p.ip,&p.ip6,nullptr,nullptr,nullptr,&p.tcp,nullptr,nullptr,nullptr,nullptr,nullptr));
    CHECK(p.tcp==tcp && (v6 ? p.ip6 && !p.ip : p.ip && !p.ip6));
    p.reflect(htons(55000));
    CHECK(!p.addr.Outbound && !memcmp(source,remote,width) && !memcmp(dest,local,width));
    CHECK(tcp->SrcPort==htons(54123) && tcp->DstPort==htons(55000) && tcp->Checksum);
    p.addr.Outbound=TRUE;
    memcpy(source,local,width); memcpy(dest,remote,width);
    tcp->SrcPort=htons(55000); tcp->DstPort=htons(54123);
    p.reflect(htons(55000));
    CHECK(!p.addr.Outbound && !memcmp(source,remote,width) && !memcmp(dest,local,width));
    CHECK(tcp->SrcPort==htons(443) && tcp->DstPort==htons(54123) && tcp->Checksum);
    return true;
}
#include "chatroute-rtc.h"
int main(int argc,char** argv) {
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!route::LibraryAvailable()) return 1;
    if (argc==2 && !strcmp(argv[1],"--bench-owner")) return BenchOwner() ? 0 : 1;
    const bool v6=argc==6 && !strcmp(argv[5],"--ipv6");
    if ((argc==3 && !strcmp(argv[1],"--rtc-loopback")) || argc==5 || v6) {
        USHORT ports[3]{};
        for(int i=2;i<(v6?5:argc);++i){
            char* end{};
            auto port=strtoul(argv[i],&end,10);
            if (*end || !port || port>65535) return 2;
            ports[i-2]=static_cast<USHORT>(port);
        }
        if (argc==3) return LoopRtc(ports[0]) ? 0 : 1;
        Fixture mode{};
        if (!strcmp(argv[1],"--rtc-ice")) mode=Fixture::Ice;
        else if (!strcmp(argv[1],"--quic-loop")) mode=Fixture::Quic;
        else if (!strcmp(argv[1],"--quic-google")) mode=Fixture::Google;
        else if (!strcmp(argv[1],"--quic-cloudflare")) mode=Fixture::Cloudflare;
        else if (!strcmp(argv[1],"--quic-adguard")) mode=Fixture::AdGuard;
        else return 2;
        if (v6 && (mode==Fixture::Ice || mode==Fixture::AdGuard)) return 2;
        return IceLoop(ports[0],ports[1],ports[2],mode,v6) ? 0 : 1;
    }
    if (argc!=1) return 2;
    if (!CheckFamily(false) || !CheckFamily(true) || !CheckRtcFamily(false) || !CheckRtcFamily(true) ||
        !CheckLifetime()) return 1;
    puts("PASS ChatRoute TCP and opt-in STUN/TURN and QUIC v1/v2 IPv4/IPv6 filters, peer checks and packet headers (offline).");
    return 0;
}
