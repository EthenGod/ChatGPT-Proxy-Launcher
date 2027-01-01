// SPDX-License-Identifier: GPL-3.0-only
// Optional SDK test. Evaluate synthetic packets in memory without opening a driver.
#include "../extensions/chatroute/Worker.cpp"
#include "../extensions/chatroute/Context.h"
#include <chrono>
#include <cstdio>

using namespace route::relay;
#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "Packet test failed at line %d\n", __LINE__); return false; } } while (0)
static bool CheckLibraryLifetime() {
    constexpr auto name=L"WinDivert.dll";
    CHECK(!GetModuleHandleW(name));
    // A restart probes twice. Neither probe should leave the DLL resident
    // or publish pointers to the worker's dispatch table.
    for(int i=0;i<2;++i) {
        CHECK(route::LibraryAvailable());
        CHECK(!GetModuleHandleW(name) && !api.module && !api.Open);
    }
    CHECK(api.loadChecked() && api.module && GetModuleHandleW(name)==api.module);
    CHECK(!api.loadChecked() && GetModuleHandleW(name)==api.module);
    return true;
}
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
    // A Windows outbound SYN can report IPChecksum=1 even with a zero
    // placeholder. A reflected inbound packet cannot rely on transmit offload.
    if(!v6) {
        for(bool reply : {false,true}) for(bool tcpReady : {false,true}) {
            for(bool stale : {false,true}) {
                memcpy(source,local,width); memcpy(dest,remote,width);
                tcp->SrcPort=htons(reply ? 55000 : 54123);
                tcp->DstPort=htons(reply ? 54123 : 443);
                tcp->Ack=reply;
                p.addr.Outbound=TRUE;
                CHECK(api.HelperCalcChecksums(p.raw,p.n,&p.addr,0));
                CHECK(p.addr.IPChecksum && p.addr.TCPChecksum && p.ip->Checksum);
                p.ip->Checksum=stale ? static_cast<USHORT>(p.ip->Checksum^1u) : 0;
                if(!tcpReady) { p.addr.TCPChecksum=0; tcp->Checksum=0; }
                CHECK(p.reflect(htons(55000)) && !p.addr.Outbound && p.addr.IPChecksum && p.addr.TCPChecksum);
                const auto ipSum=p.ip->Checksum, tcpSum=tcp->Checksum;
                CHECK(api.HelperCalcChecksums(p.raw,p.n,&p.addr,0));
                CHECK(ipSum==p.ip->Checksum && tcpSum==tcp->Checksum);
            }
        }
        tcp->Ack=0;
    }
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
        tcp->SrcPort=htons(443); tcp->DstPort=htons(54123);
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
            if(1+i/2==54123)continue; // exclusive listener cannot use the client's port
            if(i%5==3) {p.addr.TCPChecksum=0;tcp->Checksum=0;}
            if(!v6 && i%7==4) {p.addr.IPChecksum=0;p.ip->Checksum=0;}
            const auto proxy=htons(static_cast<USHORT>(1+i/2));
            CHECK(step(proxy));
            CHECK(i%2 ? tcp->SrcPort==htons(443) && tcp->DstPort==htons(54123) :
                        tcp->SrcPort==htons(54123) && tcp->DstPort==proxy);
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
static bool CheckTcpEdges(bool v6) {
    auto storage=std::make_unique<Packet>();
    auto& p=*storage;
    CHECK(!p.reflect(htons(55000)));
    const UINT header=v6 ? 40 : 20;
    p.addr.IPv6=v6;
    memset(p.raw+header+20,0xff,sizeof(p.raw)-header-20);
    if(v6) {
        p.raw[0]=0x60; p.raw[6]=IPPROTO_TCP;
        memset(p.raw+8,0xfe,32);
    } else {
        p.raw[0]=0x45; p.raw[1]=0xff; p.raw[6]=0x40; // DF
        p.raw[8]=255; p.raw[9]=IPPROTO_TCP;
        memset(p.raw+12,0xfe,8);
    }
    auto tcp=reinterpret_cast<PWINDIVERT_TCPHDR>(p.raw+header);
    tcp->HdrLength=5;
    for(UINT size : {header+20,header+21,v6 ? 65575u : 65535u}) {
        p.n=size;
        const auto length=htons(static_cast<USHORT>(v6 ? size-header : size));
        memcpy(p.raw+(v6 ? 4 : 2),&length,2);
        p.parse();
        CHECK(p.plain && p.tcp==tcp);
        if(!v6) {
            p.ip->Id=0;
            CHECK(api.HelperCalcChecksums(p.raw,size,&p.addr,0));
            p.ip->Id=p.ip->Checksum; // A legitimate zero header checksum.
        }
        for(bool reply : {false,true}) for(auto placeholder : {0,0x5a3c,0xffff}) {
            // Both directions have destination 443 when the client binds 443.
            tcp->SrcPort=htons(reply ? 55000 : 443);
            tcp->DstPort=htons(443);
            p.addr.Outbound=TRUE;
            CHECK(api.HelperCalcChecksums(p.raw,size,&p.addr,0));
            if(!v6) {
                CHECK(!p.ip->Checksum);
                p.ip->Checksum=0xffff;
            }
            if(placeholder) {p.addr.TCPChecksum=FALSE;tcp->Checksum=static_cast<USHORT>(placeholder);}
            CHECK(p.reflect(htons(55000)) && p.addr.TCPChecksum && !p.addr.Outbound);
            CHECK(tcp->SrcPort==htons(443) && tcp->DstPort==htons(reply ? 443 : 55000));
            const auto sum=tcp->Checksum;
            CHECK((v6 || !p.ip->Checksum) && api.HelperCalcChecksums(p.raw,size,&p.addr,0));
            CHECK(tcp->Checksum==sum);
        }
    }
    // IP options and extension headers must reach the full SDK path.
    const UINT offset=v6 ? 48 : 24;
    p.n=offset+20;
    memset(p.raw,0,p.n);
    if(v6) {
        p.raw[0]=0x60; p.raw[5]=28; p.raw[6]=IPPROTO_DSTOPTS;
        p.raw[40]=IPPROTO_TCP;
    } else {
        p.raw[0]=0x46; p.raw[3]=44; p.raw[9]=IPPROTO_TCP;
    }
    tcp=reinterpret_cast<PWINDIVERT_TCPHDR>(p.raw+offset);
    tcp->HdrLength=5; tcp->SrcPort=htons(54123); tcp->DstPort=htons(443);
    p.addr.Outbound=TRUE;
    p.parse();
    CHECK(!p.plain && p.tcp==tcp && p.reflect(htons(55000)));
    CHECK(tcp->DstPort==htons(55000) && tcp->Checksum && !p.addr.Outbound);
    const auto sum=tcp->Checksum;
    CHECK(api.HelperCalcChecksums(p.raw,p.n,&p.addr,0) && tcp->Checksum==sum);
    const auto calculate=api.HelperCalcChecksums;
    api.HelperCalcChecksums=[](void*,UINT,WINDIVERT_ADDRESS*,UINT64)->BOOL {return FALSE;};
    const bool sent=p.reflect(htons(55000));
    api.HelperCalcChecksums=calculate;
    CHECK(!sent);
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
    rows.releasePeak(512*1024);
    CHECK(!rows.data && !rows.capacity && rows.hint==need);
    CHECK(rows.read(16,table) && rows.capacity==need && calls==3 && !rows.hint);
    need=4096;
    for(int i=0;i<32;++i)CHECK(rows.read(16,table));
    CHECK(rows.capacity==1024*1024);
    CHECK(rows.read(16,table) && rows.capacity==8192);
    need=1024*1024;
    CHECK(rows.read(16,table));
    rows.releasePeak(512*1024);
    need=4096;
    CHECK(rows.read(16,table));
    rows.releasePeak(512*1024);
    CHECK(!rows.hint && rows.read(16,table) && rows.capacity==8192);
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
    CHECK(!rows.read(16,[](BYTE*,DWORD*) -> DWORD {return NO_ERROR;}));
    CHECK(!rows.read(0,table));
    // Grow twice, including a failed allocation. The old table must be
    // gone before allocation, and the next read must recover from scratch.
    OwnerRows burst(8192,1024*1024);
    need=600*1024;
    CHECK(burst.read(16,table));
    need=1024*1024;
    bool released=false;
    CHECK(!burst.read(16,table,[&](DWORD bytes) -> BYTE* {
        released=bytes==need && !burst.data && !burst.capacity;
        return nullptr;
    }));
    CHECK(released && burst.read(16,table) && burst.capacity==need);
    need=4096;
    for(int i=0;i<32;++i)CHECK(burst.read(16,table));
    const auto old=burst.data.get();
    bool attempted=false;
    CHECK(burst.read(16,table,[&](DWORD bytes) -> BYTE* {
        attempted=bytes==burst.floor;
        return nullptr;
    }));
    CHECK(attempted && burst.data.get()==old && burst.capacity==1024*1024);
    for(int i=0;i<31;++i)CHECK(burst.read(16,table));
    CHECK(burst.read(16,table) && burst.capacity==8192);
    return true;
}
static bool CheckMonitorUdpOwners() {
    MonitorUdpOwners udp;
    const auto local=endpoint(AF_INET6,&in6addr_loopback,htons(51700));
    DWORD need=udp.rows.keep-4096,pid=17;
    unsigned calls=0,allocations=0;
    const auto lookup=[&](const Endpoint&,OwnerRows& rows)->DWORD {
        const auto ok=rows.read(sizeof(MIB_UDP6ROW_OWNER_PID),[&](BYTE* data,DWORD* size)->DWORD {
            ++calls;
            if(*size<need){*size=need;return ERROR_INSUFFICIENT_BUFFER;}
            const DWORD count=(need-sizeof(DWORD))/sizeof(MIB_UDP6ROW_OWNER_PID);
            memcpy(data,&count,sizeof(count));
            return NO_ERROR;
        },[&](DWORD bytes){++allocations;return OwnerRows::allocate(bytes);});
        return ok ? pid : 0;
    };
    CHECK(!udp.lookup(Endpoint{}) && !udp.rows.capacity);
    CHECK(udp.lookup(local,lookup)==pid && udp.rows.capacity==udp.rows.keep);
    for(unsigned i=0;i<udp.grace*2;++i)udp.pulse();
    CHECK(udp.rows.capacity==udp.rows.keep && !udp.remaining);
    need=udpOwnerLimit;
    CHECK(udp.lookup(local,lookup)==pid && udp.rows.capacity==need);
    const auto peak=allocations;
    for(int i=0;i<256;++i){
        for(unsigned j=1;j<udp.grace;++j)udp.pulse();
        const auto before=calls;
        ++pid;
        CHECK(udp.lookup(local,lookup)==pid && calls==before+1 && allocations==peak);
    }
    // The last heartbeat must not wait for a slow table query or free its storage.
    for(unsigned i=1;i<udp.grace;++i)udp.pulse();
    automation::Handle busy(CreateEventW(nullptr,TRUE,FALSE,nullptr));
    automation::Handle resume(CreateEventW(nullptr,TRUE,FALSE,nullptr));
    CHECK(busy && resume);
    DWORD owner{};
    std::thread reader([&] {
        owner=udp.lookup(local,[&](const Endpoint& ep,OwnerRows& rows)->DWORD {
            if(!SetEvent(busy.value) || WaitForSingleObject(resume.value,2000)!=WAIT_OBJECT_0)return 0;
            return lookup(ep,rows);
        });
    });
    const auto started=WaitForSingleObject(busy.value,2000);
    udp.pulse();
    SetEvent(resume.value);
    reader.join();
    CHECK(started==WAIT_OBJECT_0 && owner==pid && allocations==peak && udp.remaining==udp.grace);
    for(unsigned i=0;i<udp.grace;++i)udp.pulse();
    CHECK(!udp.rows.data && !udp.rows.capacity && udp.rows.hint==need && !udp.remaining);
    // Only the size hint survived. A new owner must be queried again.
    const auto before=calls;
    ++pid;
    CHECK(udp.lookup(local,lookup)==pid && calls==before+1 && allocations==peak+1);
    ++need;
    CHECK(!udp.lookup(local,lookup));
    for(unsigned i=0;i<udp.grace;++i)udp.pulse();
    CHECK(!udp.rows.capacity && !udp.remaining);
    // A small IPv6 veto table after a large IPv4 table must not cause
    // another undersized query after every idle gap.
    IN_ADDR host{};
    host.s_addr=htonl(INADDR_LOOPBACK);
    const auto v4=endpoint(AF_INET,&host,portOf(local));
    const auto both=[&](const Endpoint& ep,OwnerRows& rows)->DWORD {
        if(!lookup(ep,rows))return 0;
        need=udpOwnerFloor;
        return lookup(ep,rows);
    };
    need=udpOwnerLimit;
    CHECK(udp.lookup(v4,both)==pid);
    for(unsigned i=0;i<udp.grace;++i)udp.pulse();
    CHECK(udp.rows.hint==udpOwnerLimit);
    const auto first=calls;
    need=udpOwnerLimit;
    CHECK(udp.lookup(v4,both)==pid && calls==first+2);
    CHECK(udp.lookup(v4,both)==pid); // Both tables are now small.
    for(unsigned i=0;i<udp.grace;++i)udp.pulse();
    CHECK(!udp.rows.capacity && !udp.rows.hint);

    // Each idle flow sheds only oversized storage once. Normal tables
    // sleep to the original deadline and never wake for periodic cleanup.
    UdpOwnerRows flow;
    constexpr DWORD idle=90000;
    CHECK(flow.flowWait(idle)==idle);
    need=flow.keep-4096;
    CHECK(flow.lookup(local,lookup)==pid && flow.capacity==flow.keep && flow.flowWait(idle)==idle);
    need=udpOwnerLimit;
    CHECK(flow.lookup(v4,both)==pid && flow.capacity==udpOwnerLimit);
    CHECK(flow.flowWait(idle)==flow.trimMs && flow.flowWait(1)==1 && !flow.flowWait(0));
    const auto firstTrim=flow.trimMs;
    flow.trimFlow();
    CHECK(!flow.data && !flow.capacity && flow.hint==udpOwnerLimit);
    CHECK(flow.flowWait(idle-firstTrim)==idle-firstTrim);
    const auto prior=calls;
    ++pid;
    need=udpOwnerLimit;
    CHECK(flow.lookup(v4,both)==pid && calls==prior+2);
    CHECK(flow.flowWait(idle)>firstTrim && flow.flowWait(idle)<idle);
    CHECK(flow.flowWait(firstTrim)==firstTrim);
    return true;
}
static bool CheckTcpOwners() {
    TcpOwners owners;
    IN_ADDR ip{}; ip.s_addr=htonl(INADDR_LOOPBACK);
    const auto a=endpoint(AF_INET,&ip,htons(60000)), b=endpoint(AF_INET,&ip,htons(443));
    const auto x=endpoint(AF_INET6,&in6addr_loopback,portOf(a)), y=endpoint(AF_INET6,&in6addr_loopback,portOf(b));
    DWORD pid=42, status=NO_ERROR, calls=0;
    auto query=[&](BYTE* raw,DWORD*,BOOL,ULONG family,TCP_TABLE_CLASS kind,ULONG) -> DWORD {
        ++calls;
        if(status || kind!=TCP_TABLE_OWNER_PID_CONNECTIONS)return ERROR_NO_DATA;
        if(family==AF_INET) {
            auto t=reinterpret_cast<MIB_TCPTABLE_OWNER_PID*>(raw);
            t->dwNumEntries=1;
            auto& row=t->table[0];
            row.dwLocalAddr=row.dwRemoteAddr=ip.s_addr;
            row.dwLocalPort=portOf(a);row.dwRemotePort=portOf(b);
            row.dwState=MIB_TCP_STATE_SYN_SENT;row.dwOwningPid=pid;
        } else {
            auto t=reinterpret_cast<MIB_TCP6TABLE_OWNER_PID*>(raw);
            t->dwNumEntries=1;
            auto& row=t->table[0];
            row={};
            memcpy(row.ucLocalAddr,&in6addr_loopback,16);
            memcpy(row.ucRemoteAddr,&in6addr_loopback,16);
            row.dwLocalPort=portOf(x);row.dwRemotePort=portOf(y);
            row.dwState=MIB_TCP_STATE_ESTAB;row.dwOwningPid=pid;
        }
        return NO_ERROR;
    };
    for(unsigned i=0;i<Ingress::limit;++i)CHECK(owners.lookup(a,b,query)==pid);
    CHECK(calls==1 && !owners.lookup(b,a,query) && !owners.lookup(a,y,query));
    pid=43; // An ownership change between screening and redirect vetoes it.
    CHECK(!owners.confirm(a,b,42,query) && calls==2);
    CHECK(owners.lookup(a,b,query)==43 && calls==3);
    CHECK(owners.lookup(x,y,query)==43 && calls==4);
    status=ERROR_NO_DATA;
    CHECK(!owners.confirm(x,y,43,query) && calls==5);
    CHECK(!owners.lookup(x,y,query) && calls==6);
    status=NO_ERROR;
    CHECK(owners.lookup(x,y,query)==43 && owners.confirm(x,y,43,query) && calls==8);
    CHECK(owners.lookup(x,y,query)==43 && calls==8);
    pid=44;
    CHECK(!owners.confirm(x,y,43,query) && calls==9);
    for(bool selected : {false,true}) {
        owners.beforeReceive();
        calls=0;
        for(UINT i=0;i<Ingress::limit;++i) {
            const auto& from=i%2 ? x : a;
            const auto& to=i%2 ? y : b;
            CHECK(owners.lookup(from,to,query)==pid);
            if(selected)CHECK(owners.confirm(from,to,pid,query));
        }
        CHECK(calls==2+(selected ? Ingress::limit : 0));
    }
    ++pid;
    CHECK(!owners.confirm(a,b,pid-1,query));
    CHECK(owners.lookup(x,y,query)==pid); // a mismatch invalidates the other family too
    status=ERROR_NO_DATA;
    CHECK(!owners.lookup(a,b,query) && !owners.lookup(x,y,query));
    status=NO_ERROR;
    CHECK(owners.lookup(a,b,query)==pid && owners.lookup(x,y,query)==pid);
    ++pid;
    owners.beforeReceive();
    CHECK(owners.lookup(x,y,query)==pid && owners.lookup(a,b,query)==pid);

    // A dual-stack burst must not double the former scratch or idle limits.
    DWORD need=TcpOwners::keep/2;
    auto expanded=[&](BYTE* raw,DWORD* size,BOOL order,ULONG af,TCP_TABLE_CLASS kind,ULONG reserved)->DWORD {
        if(*size<need){*size=need;return ERROR_INSUFFICIENT_BUFFER;}
        return query(raw,size,order,af,kind,reserved);
    };
    TcpOwners burst;
    auto bytes=[&]{return burst.v4.rows.capacity+burst.v6.rows.capacity;};
    CHECK(burst.lookup(a,b,expanded)==pid && burst.lookup(x,y,expanded)==pid && bytes()>TcpOwners::keep);
    burst.beforeReceive();
    CHECK(bytes()<=TcpOwners::keep);
    CHECK(burst.lookup(x,y,expanded)==pid);
    const auto active=burst.v6.rows.data.get();
    burst.beforeReceive();
    CHECK(bytes()<=TcpOwners::keep && burst.v6.rows.data.get()==active);
    need=TcpOwners::limit;
    CHECK(burst.lookup(x,y,expanded)==pid && bytes()==TcpOwners::limit && !burst.v4.fresh);
    need=4096;
    CHECK(burst.lookup(a,b,expanded)==pid && bytes()<=TcpOwners::limit && !burst.v6.fresh);
    ++pid;
    CHECK(burst.lookup(x,y,expanded)==pid && bytes()<=TcpOwners::limit);
    burst.beforeReceive();
    CHECK(bytes()<=TcpOwners::keep);
    return true;
}
// Both strategies use the same real, distinct TCP tuples. No driver, no
// external traffic. "selected" includes the mandatory final lookup per SYN.
static bool BenchTcpOwners(bool v6,bool mixed=false) {
    WSADATA wsa{};
    CHECK(!WSAStartup(MAKEWORD(2,2),&wsa));
    struct Cleanup { ~Cleanup(){WSACleanup();} } cleanup;
    IN_ADDR ip{}; ip.s_addr=htonl(INADDR_LOOPBACK);
    Endpoint peers[]={endpoint(AF_INET,&ip,0),endpoint(AF_INET6,&in6addr_loopback,0)};
    Net listeners[2];
    CHECK(listenAt(listeners[v6],peers[v6]));
    if(mixed)CHECK(listenAt(listeners[!v6],peers[!v6]));
    auto family=[&](UINT i){return mixed ? bool(i%2) : v6;};
    Net clients[Ingress::limit],servers[Ingress::limit];
    Endpoint local[Ingress::limit]{};
    const auto pid=GetCurrentProcessId();
    for(UINT i=0;i<Ingress::limit;++i) {
        auto& peer=peers[family(i)];
        clients[i].s=socket(peer.si_family,SOCK_STREAM,0);
        int length=family(i)?sizeof(sockaddr_in6):sizeof(sockaddr_in);
        CHECK(!connect(clients[i],reinterpret_cast<sockaddr*>(&peer),length));
        servers[i].s=accept(listeners[family(i)],nullptr,nullptr);
        CHECK(servers[i].s!=INVALID_SOCKET && !getsockname(clients[i],reinterpret_cast<sockaddr*>(&local[i]),&length));
    }
    TcpOwners table;
    CHECK(table.lookup(local[0],peers[family(0)])==pid);
    using Clock=std::chrono::steady_clock;
    constexpr unsigned rounds=48;
    for(bool selected : {false,true}) {
        for(UINT width : {1u,4u,Ingress::limit}) {
            for(bool batch : {false,true}) {
                unsigned calls=0;
                auto query=[&](BYTE* raw,DWORD* size,BOOL order,ULONG af,TCP_TABLE_CLASS kind,ULONG reserved) {
                    ++calls;
                    return GetExtendedTcpTable(raw,size,order,af,kind,reserved);
                };
                ULONG64 first{},last{};
                CHECK(QueryThreadCycleTime(GetCurrentThread(),&first));
                auto start=Clock::now();
                for(unsigned i=0;i<rounds;++i) {
                    table.beforeReceive();
                    for(UINT j=0;j<width;++j) {
                        const auto& peer=peers[family(j)];
                        if(!batch)table.invalidate();
                        CHECK(table.lookup(local[j],peer,query)==pid);
                        if(selected)CHECK(table.confirm(local[j],peer,pid,query));
                    }
                }
                auto elapsed=std::chrono::duration<double,std::micro>(Clock::now()-start).count();
                CHECK(QueryThreadCycleTime(GetCurrentThread(),&last));
                printf("TCP %s %s n=%u %s us=%.3f cycles=%llu calls/batch=%.2f\n",mixed?"mixed":v6?"IPv6":"IPv4",
                    selected?"selected":"screen",width,batch?"batch":"single",elapsed/(width*rounds),
                    (last-first)/(width*rounds),double(calls)/rounds);
            }
        }
    }
    return true;
}

static bool CheckIngress() {
    auto p=std::make_unique<Packet>();
    Ingress in;
    static unsigned pass;
    pass=0;
    const auto recv=api.RecvEx;
    api.RecvEx=[](HANDLE,void* raw,UINT,UINT* n,UINT64,WINDIVERT_ADDRESS* addr,UINT* len,OVERLAPPED*)->BOOL {
        auto bytes=static_cast<BYTE*>(raw);
        const unsigned attempt=++pass;
        *n=0;
        if(attempt==2) *len=sizeof(*addr);
        else if(attempt==3) { *n=20; *len=1; return TRUE; }
        else if(attempt==4) { *n=20; *len+=sizeof(*addr); return TRUE; }
        else if(attempt==5) { *n=40; *len=2*sizeof(*addr);return TRUE; }
        else if(attempt>5)return FALSE;
        const auto count=*len/sizeof(*addr);
        for(unsigned i=0;i<count;++i) {
            const bool v6=i%2!=0;
            // An odd-length UDP datagram followed by an unaligned IPv6 SYN.
            const auto size=v6?60u:29u;
            memset(bytes,0,size);
            bytes[0]=v6?0x60:0x45;
            bytes[v6?5:3]=v6?20:29;
            bytes[v6?6:9]=static_cast<BYTE>(v6?IPPROTO_TCP:IPPROTO_UDP);
            if(v6){bytes[52]=0x50;bytes[53]=2;}
            else bytes[25]=9;
            bytes[size-1]=static_cast<BYTE>(i);
            addr[i]={};
            addr[i].IPv6=v6;
            addr[i].Timestamp=100+i;
            bytes+=size;
            *n+=size;
        }
        return TRUE;
    };
    for(unsigned i=0;i<Ingress::limit;++i) {
        CHECK(in.next(nullptr,*p) && pass==1 && p->addr.Timestamp==100+i);
        CHECK((i%2 ? p->ip6 && p->tcp && p->n==60 : p->ip && p->udp && p->n==29));
        CHECK(p->raw[p->n-1]==i);
        memset(p->raw,0xaa,p->n); // rewriting a member must not touch its successor
    }
    in.tcp.v4.fresh=in.tcp.v6.fresh=true;
    CHECK(in.next(nullptr,*p) && pass==2 && p->n==29 && !in.tcp.v4.fresh && !in.tcp.v6.fresh);
    CHECK(!in.next(nullptr,*p) && pass==3);
    CHECK(!in.next(nullptr,*p) && pass==4);
    CHECK(!in.next(nullptr,*p) && pass==5);
    p->abortRead=true;
    CHECK(!in.next(nullptr,*p) && pass==5);
    api.RecvEx=recv;
    return true;
}
static bool CheckFailures() {
    {
        Kernel process(CreateEventW(nullptr,TRUE,FALSE,nullptr));
        Kernel stop(CreateEventW(nullptr,TRUE,FALSE,nullptr));
        Kernel control(CreateEventW(nullptr,TRUE,FALSE,nullptr));
        Kernel incoming(CreateEventW(nullptr,TRUE,TRUE,nullptr));
        Kernel outgoing(CreateEventW(nullptr,TRUE,FALSE,nullptr));
        CHECK(process.h && stop.h && control.h && incoming.h && outgoing.h);
        HANDLE events[]={process.h,stop.h,control.h,incoming.h,outgoing.h};
        auto wake=[&]{return WaitForMultipleObjects(ARRAYSIZE(events),events,FALSE,0);};
        CHECK(dataWake(events,wake())==incoming.h && dataWake(events,wake())==incoming.h);
        CHECK(SetEvent(outgoing.h));
        for(int i=0;i<64;++i)CHECK(dataWake(events,wake())==outgoing.h && dataWake(events,wake())==incoming.h);
        // Both directions stay ready while more important events accumulate.
        for(DWORD i : {2UL,1UL,0UL}) {
            CHECK(SetEvent(events[i]));
            const auto result=wake();
            CHECK(result==WAIT_OBJECT_0+i && !dataWake(events,result));
            CHECK(events[0]==process.h && events[1]==stop.h && events[2]==control.h);
        }
        CHECK(ResetEvent(process.h) && ResetEvent(stop.h) && ResetEvent(control.h));
        CHECK(dataWake(events,wake())==outgoing.h);
        CHECK(ResetEvent(incoming.h) && ResetEvent(outgoing.h));
        CHECK(!dataWake(events,wake()) && !dataWake(events,WAIT_FAILED));
    }
    volatile LONG n=LONG_MAX-1;
    route::Count(n);
    route::Count(n);
    CHECK(n==LONG_MAX);
    for(LONG initial : {0L,LONG_MAX-12000}){
        volatile LONG total=initial;
        std::thread writers[8];
        for(auto& t:writers)t=std::thread([&] {
            for(int i=0;i<8000;++i)route::Count(total);
        });
        const auto value=route::ReadShared(total);
        for(auto& t:writers)t.join();
        CHECK(value>=initial && value<=route::ReadShared(total));
        CHECK(route::ReadShared(total)==(initial?LONG_MAX:64000));
    }
    // Both the worker and restart handoff use one-shot ready events. The
    // signal must survive closing the sender, and a message cannot be repeated.
    {
        route::Signals signals;
        route::Context context;
        automation::Handle receiver(CreateEventW(nullptr,TRUE,FALSE,nullptr));
        const auto sender = [&](automation::Handle& h) {
            return DuplicateHandle(GetCurrentProcess(),receiver.value,GetCurrentProcess(),&h.value,
                EVENT_MODIFY_STATE,FALSE,0);
        };
        CHECK(receiver && sender(signals.ready) && signals.SignalReady() && !signals.ready);
        CHECK(!signals.SignalReady() && WaitForSingleObject(receiver.value,0)==WAIT_OBJECT_0);
        CHECK(ResetEvent(receiver.value) && sender(context.restartReady));
        context.input=automation::Json::Object();
        context.input[L"config"]=automation::Json::Object();
        context.response[L"token"]=automation::Json(std::wstring(64,L'a'));
        context.reply=std::wstring(128,L'b');
        CHECK(context.Send(L"ready"));
        context.ReleaseStartup();
        CHECK(WaitForSingleObject(receiver.value,0)==WAIT_OBJECT_0 && ResetEvent(receiver.value));
        CHECK(context.sent && !context.restartReady && context.reply.empty() &&
            context.input.object.empty() && context.response.object.empty());
        CHECK(!context.Send(L"ready") && WaitForSingleObject(receiver.value,0)==WAIT_TIMEOUT);
        // A signalled process handle trumps an otherwise fresh heartbeat.
        route::Session online{};
        route::Set(online,route::Online);
        route::Pulse(online);
        CHECK(route::LiveSession(online,receiver.value));
        CHECK(SetEvent(receiver.value) && !route::LiveSession(online,receiver.value));
        CHECK(ResetEvent(receiver.value));
        route::Set(online,route::Closing);
        CHECK(!route::LiveSession(online,receiver.value));
    }
    CHECK(!route::HeartbeatRemaining(0,100) && !route::HeartbeatRemaining(-1,100));
    CHECK(!route::HeartbeatRemaining(101,100) && !route::HeartbeatRemaining(1,ULLONG_MAX));
    CHECK(route::HeartbeatRemaining(100,100)==2500);
    CHECK(route::HeartbeatRemaining(100,2599)==1 && !route::HeartbeatRemaining(100,2600));
    // Model 1 hour of a steady 900 ms worker. Every wake must be within the
    // stale threshold, independent of the initial phase between processes.
    for (unsigned offset=0;offset<900;++offset) {
        ULONGLONG now=offset;
        unsigned wakes=0;
        while (now<3600000) {
            const auto last=now-now%900;
            const auto left=route::HeartbeatRemaining(1000+last,1000+now);
            CHECK(left && now+left==last+2500);
            now+=left;
            ++wakes;
        }
        CHECK(wakes==2000);
    }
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
    CHECK(!packet->read(nullptr));
    api.Recv=[](HANDLE,void*,UINT capacityBytes,UINT* size,WINDIVERT_ADDRESS*) -> BOOL {
        *size=capacityBytes+1; return TRUE;
    };
    CHECK(!packet->read(nullptr));
    api.Recv=[](HANDLE,void* raw,UINT,UINT* size,WINDIVERT_ADDRESS*) -> BOOL {
        *size=20; memset(raw,0,*size); return TRUE;
    };
    api.Send=[](HANDLE,const void*,UINT,UINT*,const WINDIVERT_ADDRESS*) -> BOOL {
        SetLastError(ERROR_NETWORK_UNREACHABLE);
        return FALSE;
    };
    failed.forward(*packet);
    CHECK(!ending && WaitForSingleObject(failed.cancel.value,0)==WAIT_OBJECT_0);
    CHECK(WaitForSingleObject(other.cancel.value,0)==WAIT_TIMEOUT);
    static int attempts;
    attempts=0;
    const auto recvEx=api.RecvEx;
    api.RecvEx=[](HANDLE,void* raw,UINT,UINT* size,UINT64,WINDIVERT_ADDRESS* addr,UINT* len,OVERLAPPED*)->BOOL {
        *size=20;*len=sizeof(*addr);*addr={};
        memset(raw,0,*size);
        return attempts<10;
    };
    api.Send=[](HANDLE,const void*,UINT,UINT*,const WINDIVERT_ADDRESS*) -> BOOL {
        SetLastError(ERROR_NETWORK_UNREACHABLE);
        return ++attempts==3;
    };
    MonitorUdpOwners udp;
    watch(INVALID_HANDLE_VALUE,*packet,session,0,0,udp);
    api.Recv=recv;
    api.RecvEx=recvEx;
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
    const auto recvEx=api.RecvEx;
    api.RecvEx=TestChannel::read;
    auto datagram=std::make_unique<UdpPacket>();
    {
        Pending read{channel,*datagram};
        datagram->n=20;
        CHECK(!read.finish()); // missing address metadata
        read.addressSize=sizeof(datagram->addr);
        datagram->n=0;
        CHECK(!read.finish());
        datagram->n=sizeof(datagram->raw)+1;
        CHECK(!read.finish());
        CHECK(read.begin() && read.pending);
        CHECK(!read.begin() && read.pending);
        CHECK(CancelIoEx(channel,&read.ov) && !read.finish() && !read.pending);
        CHECK(read.begin() && read.pending);
        // The destructor cancels this second read before releasing the event.
    }
    api.RecvEx=recvEx;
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
static bool CheckStoreIdentity() {
    StoreImage update;
    CHECK(!update.matches(L"",L""));
    update.package=L"example_2.0.0.0_x64__example";
    update.path=L"X:\\example\\app\\resources\\skydive\\Skydive.exe";
    CHECK(!update.matches(update.package.c_str(),update.path.c_str()));
    update.size=100;
    CHECK(update.matches(update.package.c_str(),update.path.c_str()));
    CHECK(!update.matches(L"example_1.0.0.0_x64__example",update.path.c_str()));
    CHECK(!update.matches(update.package.c_str(),L"X:\\other\\Skydive.exe"));
    CHECK(!update.matches(nullptr,update.path.c_str()) && !update.matches(update.package.c_str(),nullptr));
    CHECK(!updatedSkydive(0,SkySize,SkyHash).size);
    return true;
}
// Explicit read-only test. Simulate an earlier baseline without changing any
// local package, reading process data, starting the app, or opening the driver.
static bool CheckInstalledSkydive() {
    using Clock=std::chrono::steady_clock;
    const auto start=Clock::now();
    // Force the full verification path even when built from this exact file.
    const auto image=updatedSkydive(1,0,SkyHash);
    const auto elapsed=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
    CHECK(image.size && image.matches(image.package.c_str(),image.path.c_str()));
    alignas(PACKAGE_ID) BYTE bytes[1024];
    UINT32 n=sizeof(bytes);
    CHECK(PackageIdFromFullName(image.package.c_str(),PACKAGE_INFORMATION_BASIC,&n,bytes)==ERROR_SUCCESS);
    const auto version=reinterpret_cast<const PACKAGE_ID*>(bytes)->version.Version;
    CHECK(version>1 && !updatedSkydive(version,0,SkyHash).size && !updatedSkydive(UINT64_MAX,0,SkyHash).size);
    if(version==SkyVersion)CHECK(image.size==SkySize && !memcmp(image.hash,SkyHash,64));
    Kernel file(CreateFileW(image.path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr));
    CHECK(matchFile(file.h,image.size,image.hash)==Match::Exact);
    char wrong[65];
    memcpy(wrong,image.hash,sizeof(wrong));
    wrong[0]=wrong[0]=='0'?'1':'0';
    CHECK(SetFilePointerEx(file.h,{},nullptr,FILE_BEGIN) && matchFile(file.h,image.size,wrong)==Match::Different);
    const auto sameStart=Clock::now();
    CHECK(!updatedSkydive(1,image.size,image.hash).size);
    const auto same=std::chrono::duration<double,std::milli>(Clock::now()-sameStart).count();
    const auto changed=updatedSkydive(1,image.size,wrong);
    CHECK(changed.matches(image.package.c_str(),image.path.c_str()) && changed.size==image.size &&
          !memcmp(changed.hash,image.hash,sizeof(image.hash)));
    printf("PASS Store package, publisher, signed block map, rollback and equal-size change "
           "(full %.2f ms, unchanged %.2f ms).\n",elapsed,same);
    return true;
}
int main(int argc,char** argv) {
    if(!SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32))return 1;
    if(argc==2 && !strcmp(argv[1],"--check-installed-skydive")) return CheckInstalledSkydive()?0:1;
    if (!CheckLibraryLifetime()) return 1;
    if (argc==2 && !strcmp(argv[1],"--bench-owner")) return CheckOwner(true) ? 0 : 1;
    if (argc==2 && !strcmp(argv[1],"--bench-tcp-owner")) return BenchTcpOwners(false) && BenchTcpOwners(true) ? 0 : 1;
    if (argc==2 && !strcmp(argv[1],"--bench-mixed-owner")) return BenchTcpOwners(false,true) ? 0 : 1;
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
    if (!CheckFamily(false) || !CheckFamily(true) || !CheckTcpEdges(false) || !CheckTcpEdges(true) ||
        !CheckUdpEdges() || !CheckRtcFamily(false) || !CheckRtcFamily(true) ||
        !CheckLifetime() || !CheckFailures() || !CheckOwnerRows() || !CheckMonitorUdpOwners() || !CheckTcpOwners() ||
        !CheckIngress() || !CheckOwner() || !CheckReaderStop() || !CheckStoreIdentity()) return 1;
    puts("PASS ChatRoute TCP and opt-in STUN/TURN and QUIC v1/v2 IPv4/IPv6 filters, peer checks and packet headers (offline).");
    return 0;
}
