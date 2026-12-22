// SPDX-License-Identifier: GPL-3.0-only
// Optional SDK test. Evaluate synthetic packets in memory without opening a driver.
#include "../extensions/chatroute/Worker.cpp"
#include <chrono>
#include <cstdio>

using namespace route::relay;
#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "Packet test failed at line %d\n", __LINE__); return false; } } while (0)
static bool CheckFamily(bool v6,bool measure=false) {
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
    // Never use the ordinary-header path for truncated headers, fragments,
    // mismatching IP lengths, option headers or IPv6 extension chains.
    const auto original=p.n;
    for(UINT i=0;i<original;++i) {
        p.n=i;
        p.parse();
        CHECK(!p.plain);
    }
    p.n=original;
    tcp->HdrLength=6;
    p.parse();
    CHECK(!p.plain);
    tcp->HdrLength=5;
    if(v6) {
        p.raw[6]=IPPROTO_FRAGMENT;
        p.parse();
        CHECK(!p.plain);
        p.raw[6]=IPPROTO_TCP;
    } else {
        for(BYTE flag : {BYTE{0x20},BYTE{0x01}}) {
            p.raw[6]=flag;
            p.parse();
            CHECK(!p.plain);
        }
        p.raw[6]=0;
        p.raw[0]=0x46;
        p.parse();
        CHECK(!p.plain);
        p.raw[0]=0x45;
    }
    p.parse();
    CHECK(p.plain && p.reflect(htons(55000)));
    CHECK(!p.addr.Outbound && !memcmp(source,remote,width) && !memcmp(dest,local,width));
    CHECK(tcp->SrcPort==htons(54123) && tcp->DstPort==htons(55000) && tcp->Checksum);
    p.addr.Outbound=TRUE;
    memcpy(source,local,width); memcpy(dest,remote,width);
    tcp->SrcPort=htons(55000); tcp->DstPort=htons(54123);
    p.addr.TCPChecksum=0;
    CHECK(p.reflect(htons(55000)));
    CHECK(!p.addr.Outbound && !memcmp(source,remote,width) && !memcmp(dest,local,width));
    CHECK(tcp->SrcPort==htons(443) && tcp->DstPort==htons(54123) && tcp->Checksum);
    // Compare the ordinary header pointers and the checksum against the SDK.
    // Exercise every vector tail, odd lengths, TCP options and long carry chains.
    for(UINT size=static_cast<UINT>(header+20);size<=header+256;++size) {
        p.n=size;
        if(v6) p.ip6->Length=htons(static_cast<USHORT>(size-header));
        else p.ip->Length=htons(static_cast<USHORT>(size));
        tcp->HdrLength=size>=header+60 ? 15 : 5;
        memset(p.raw+header+20,0xff,size-header-20);
        p.addr.IPChecksum=p.addr.TCPChecksum=0;
        p.parse();
        CHECK(p.tcp==tcp && p.reflect(htons(55000)) && p.addr.TCPChecksum);
        const auto sum=tcp->Checksum;
        const auto ipSum=v6 ? 0 : p.ip->Checksum;
        CHECK(api.HelperCalcChecksums(p.raw,size,&p.addr,0) && sum==tcp->Checksum &&
              (v6 || ipSum==p.ip->Checksum));
    }
    tcp->HdrLength=5;
    // Changing direction by swapping the ports preserves the TCP checksum.
    // Compare both directions against an independent full SDK calculation.
    for (UINT size : {60u,61u,63u,64u,65u,119u,120u,121u,1500u,16384u,65535u}) {
        p.n=size;
        if(v6) p.ip6->Length=htons(static_cast<USHORT>(size-40));
        else p.ip->Length=htons(static_cast<USHORT>(size));
        for (UINT i=static_cast<UINT>(header+20);i<size;++i) p.raw[i]=static_cast<BYTE>(i*17+3);
        CHECK(api.HelperCalcChecksums(p.raw,size,&p.addr,0));
        CHECK(p.addr.TCPChecksum && (v6 || p.addr.IPChecksum));
        auto step=[&](USHORT port) {
            p.addr.Outbound=TRUE;
            p.parse();
            std::swap(p.tcp->SrcPort,p.tcp->DstPort);
            return p.reflect(port);
        };
        const unsigned checks=size==60 ? 2*65535 : 128;
        for (unsigned i=0;i<checks;++i) {
            if(i%5==3) {p.addr.TCPChecksum=0;tcp->Checksum=0;}
            if(!v6 && i%7==4) {p.addr.IPChecksum=0;p.ip->Checksum=0;}
            CHECK(step(htons(static_cast<USHORT>(1+i/2))));
            const auto expected=tcp->Checksum;
            const auto ipSum=v6 ? 0 : p.ip->Checksum;
            CHECK(api.HelperCalcChecksums(p.raw,size,&p.addr,0));
            CHECK(tcp->Checksum==expected && (v6 || p.ip->Checksum==ipSum));
        }
        if(!measure || (size>60 && size<1500)) continue;
        for (bool valid : {true,false}) {
            using Clock=std::chrono::steady_clock;
            const int loops=size>=16384 ? 20000 : 200000;
            const auto port=htons(55000);
            const auto start=Clock::now();
            for(int i=0;i<loops;++i) {
                if(!valid) p.addr.TCPChecksum=p.addr.IPChecksum=0;
                step(port);
            }
            const auto ns=std::chrono::duration<double,std::nano>(Clock::now()-start).count()/loops;
            printf("parse_reflect IPv%d size=%u valid=%d ns=%.2f\n",v6?6:4,size,valid,ns);
            const auto sum=tcp->Checksum;
            CHECK(api.HelperCalcChecksums(p.raw,size,&p.addr,0) && tcp->Checksum==sum);
        }
    }
    return true;
}
static bool CheckOwnerRows() {
    OwnerRows rows(8192,1024*1024);
    DWORD need=1024*1024;
    unsigned calls=0;
    auto table=[&](BYTE* bytes,DWORD* size) -> DWORD {
        ++calls;
        if(*size<need){*size=need;return ERROR_INSUFFICIENT_BUFFER;}
        DWORD n=(need-4)/16;
        memcpy(bytes,&n,sizeof(n));
        return NO_ERROR;
    };
    CHECK(rows.read(16,table) && rows.capacity==need && calls==2);
    need=4096;
    for(int i=0;i<32;++i)CHECK(rows.read(16,table));
    CHECK(rows.capacity==1024*1024);
    CHECK(rows.read(16,table) && rows.capacity==8192);
    need=1024*1024+1;
    CHECK(!rows.read(16,table) && rows.capacity==8192);
    calls=0;
    CHECK(!rows.read(16,[&](BYTE*,DWORD* size) -> DWORD {
        ++calls; ++*size;
        return ERROR_INSUFFICIENT_BUFFER;
    }) && calls==4);
    CHECK(!rows.read(16,[](BYTE* bytes,DWORD*) -> DWORD {
        memset(bytes,0xff,sizeof(DWORD));
        return NO_ERROR;
    }));
    return true;
}
static bool CheckFailures() {
    volatile LONG n=LONG_MAX-1;
    route::Count(n);
    route::Count(n);
    CHECK(n==LONG_MAX);
    route::Session session{};
    route::Pulse(session);
    CHECK(session.heartbeat>0 && static_cast<ULONGLONG>(session.heartbeat)<=route::ActiveMillis());

    Flow failed,other;
    failed.cancel.Reset(CreateEventW(nullptr,TRUE,FALSE,nullptr));
    other.cancel.Reset(CreateEventW(nullptr,TRUE,FALSE,nullptr));
    CHECK(failed.cancel && other.cancel);
    auto packet=std::make_unique<Packet>();
    const auto recv=api.Recv;
    const auto send=api.Send;
    api.Recv=[](HANDLE,void*,UINT,UINT*,WINDIVERT_ADDRESS*) -> BOOL {return FALSE;};
    failed.forward(*packet);
    CHECK(!ending && WaitForSingleObject(failed.cancel.value,0)==WAIT_OBJECT_0);
    CHECK(ResetEvent(failed.cancel.value));
    api.Recv=[](HANDLE,void*,UINT,UINT* size,WINDIVERT_ADDRESS*) -> BOOL {*size=0; return TRUE;};
    api.Send=[](HANDLE,const void*,UINT,UINT*,const WINDIVERT_ADDRESS*) -> BOOL {
        SetLastError(ERROR_NETWORK_UNREACHABLE);
        return FALSE;
    };
    failed.forward(*packet);
    CHECK(!ending && WaitForSingleObject(failed.cancel.value,0)==WAIT_OBJECT_0);
    CHECK(WaitForSingleObject(other.cancel.value,0)==WAIT_TIMEOUT);
    static int attempts;
    attempts=0;
    api.Recv=[](HANDLE,void*,UINT,UINT* size,WINDIVERT_ADDRESS*) -> BOOL {
        *size=0;
        return attempts<10;
    };
    api.Send=[](HANDLE,const void*,UINT,UINT*,const WINDIVERT_ADDRESS*) -> BOOL {
        SetLastError(ERROR_NETWORK_UNREACHABLE);
        return ++attempts==3;
    };
    watch(INVALID_HANDLE_VALUE,*packet,session,0,0);
    api.Recv=recv;
    api.Send=send;
    CHECK(ending && attempts==6);
    ending=false;
    return true;
}
#include "chatroute-rtc.h"
static bool CheckReaderStop() {
    WSADATA ws{};
    CHECK(!WSAStartup(MAKEWORD(2,2),&ws));
    struct Cleanup { ~Cleanup(){WSACleanup();} } cleanup;
    Net input(socket(AF_INET,SOCK_DGRAM,0));
    Endpoint address{};
    CHECK(bindLocal(input,address));
    Kernel signal(CreateEventW(nullptr,TRUE,FALSE,nullptr));
    CHECK(signal.h);
    auto packet=std::make_unique<Packet>();
    HANDLE channel=reinterpret_cast<HANDLE>(input.s);
    OVERLAPPED ov{};
    ov.hEvent=signal.h;
    DWORD size{};
    CHECK(!ReadFile(channel,packet->raw,sizeof(packet->raw),&size,&ov) && GetLastError()==ERROR_IO_PENDING);
    const auto shutdown=api.Shutdown;
    api.Shutdown=[](HANDLE,WINDIVERT_SHUTDOWN) -> BOOL {return FALSE;};
    DWORD result=0;
    std::thread reader([&]{
        if(WaitForSingleObject(signal.h,2000)!=WAIT_OBJECT_0)CancelIoEx(channel,&ov);
        if(!GetOverlappedResult(channel,&ov,&size,TRUE))result=GetLastError();
    });
    auto begin=GetTickCount64();
    packet->joinReader(channel,reader);
    api.Shutdown=shutdown;
    CHECK(GetTickCount64()-begin<1800 && result==ERROR_OPERATION_ABORTED && packet->abortRead);
    return true;
}
int main(int argc,char** argv) {
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!route::LibraryAvailable()) return 1;
    if (argc==2 && !strcmp(argv[1],"--bench-owner")) return CheckOwner(true) ? 0 : 1;
    if (argc==2 && !strcmp(argv[1],"--bench-packet")) return CheckFamily(false,true) && CheckFamily(true,true) &&
        CheckRtcFamily(false,true) && CheckRtcFamily(true,true) ? 0 : 1;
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
        !CheckLifetime() || !CheckFailures() || !CheckOwnerRows() || !CheckOwner() || !CheckReaderStop()) return 1;
    puts("PASS ChatRoute TCP and opt-in STUN/TURN and QUIC v1/v2 IPv4/IPv6 filters, peer checks and packet headers (offline).");
    return 0;
}
