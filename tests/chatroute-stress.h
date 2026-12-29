// SPDX-License-Identifier: GPL-3.0-only
// Real TCP sockets on loopback. Neither WinDivert nor a user proxy is involved.
#include <psapi.h>
#include <chrono>
#include "../extensions/chatroute/SocksUdp.h"
namespace {
using Clock = std::chrono::steady_clock;
struct Snapshot {
    DWORD handles{};
    PROCESS_MEMORY_COUNTERS_EX mem{};
    ULONG64 cycles{};
    Snapshot() {
        const auto process=GetCurrentProcess();
        CHECK(GetProcessHandleCount(process,&handles));
        CHECK(GetProcessMemoryInfo(process,reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mem),sizeof(mem)));
        CHECK(QueryProcessCycleTime(process,&cycles));
    }
    void print(const char* phase) const {
        printf("%s handles=%lu privateKiB=%zu workingKiB=%zu\n",phase,handles,
            mem.PrivateUsage/1024,mem.WorkingSetSize/1024);
    }
};
struct TcpPair {
    Net app,server,client;
    route::Counts counts{};
    automation::Handle cancel{CreateEventW(nullptr,TRUE,FALSE,nullptr)};
    std::thread thread;
    void open(SOCKET proxy,bool v6,bool stall=false) {
        Net listener;
        IN_ADDR v4{}; v4.s_addr=htonl(INADDR_LOOPBACK);
        Endpoint local=v6 ? endpoint(AF_INET6,&in6addr_loopback,0) : endpoint(AF_INET,&v4,0);
        CHECK(listenAt(listener,local));
        app.s=socket(local.si_family,SOCK_STREAM,0);
        CHECK(timeout(app) && !connect(app,reinterpret_cast<sockaddr*>(&local),
              v6?sizeof(sockaddr_in6):sizeof(sockaddr_in)));
        client.s=accept(listener,nullptr,nullptr);
        CHECK(client.s!=INVALID_SOCKET && cancel);
        thread=std::thread([this]{forwardTls(client,counts,cancel.value);shutdown(client,SD_BOTH);});
        auto hello=Record(Message(Name("chatgpt.com")));
        SendBytes(app,hello);
        WSAPOLLFD fd{proxy,POLLRDNORM,0};
        CHECK(WSAPoll(&fd,1,4000)==1);
        server.s=accept(proxy,nullptr,nullptr);
        CHECK(timeout(server));
        ExpectBytes(server,"\5\1\0"s);
        if(stall)return;
        SendBytes(server,"\5\0"s);
        ExpectBytes(server,"\5\1\0\3"s+Field("chatgpt.com",1)+"\1\xbb"s);
        SendBytes(server,"\5\0\0\1\x7f\0\0\1\0\1"s);
        ExpectBytes(server,hello);
    }
    void join(DWORD limit=2000) {
        CHECK(WaitForSingleObject(thread.native_handle(),limit)==WAIT_OBJECT_0);
        thread.join();
    }
    void exchange(const std::string& data) {
        SendBytes(app,data);
        ExpectBytes(server,data);
        SendBytes(server,data);
        ExpectBytes(app,data);
    }
    void close() {
        shutdown(app,SD_SEND);
        shutdown(server,SD_SEND);
        join();
        CHECK(counts.accepted==1 && counts.upstream==1 && counts.response==1 && !counts.rejected);
    }
};
void TestGroup(SOCKET proxy,bool measure,bool small=false) {
    TcpPair flows[16];
    const std::string data(small?256:16384,'q');
    for(size_t i=0;i<std::size(flows);++i) {
        flows[i].open(proxy,i%2!=0);
        flows[i].exchange(data);
    }
    if(measure) {
        // Exclude the loopback peers, the test clock and process sampling.
        auto relayCycles=[&] {
            ULONG64 total=0;
            for(auto& f:flows) {
                ULONG64 n{};
                CHECK(QueryThreadCycleTime(f.thread.native_handle(),&n));
                total+=n;
            }
            return total;
        };
        if(small) {
            Snapshot().print("short_messages");
            // Sample across the one-second buffer cleanup boundary. Count
            // workers that ran, not scheduler wakeups or the test thread.
            Sleep(120);
            ULONG64 before[std::size(flows)]{};
            for(size_t i=0;i<std::size(flows);++i)
                CHECK(QueryThreadCycleTime(flows[i].thread.native_handle(),&before[i]));
            Sleep(1150);
            ULONG64 cycles=0;
            unsigned activeThreads=0;
            for(size_t i=0;i<std::size(flows);++i) {
                ULONG64 now{};
                CHECK(QueryThreadCycleTime(flows[i].thread.native_handle(),&now));
                cycles+=now-before[i];
                if(now>before[i])++activeThreads;
            }
            printf("short_idle_threads=%u short_idle_cycles=%llu\n",activeThreads,cycles);
        } else {
            Sleep(1500);
            const auto workers=relayCycles();
            Snapshot idle;
            idle.print("idle");
            Sleep(5000);
            const auto quiet=Snapshot().cycles-idle.cycles;
            printf("idle5s_cycles=%llu relay_idle_cycles=%llu ",quiet,relayCycles()-workers);
        }
        const auto relays=relayCycles();
        const auto start=Clock::now();
        const auto active=Snapshot().cycles;
        for(int n=0;n<64;++n) for(auto& f:flows)f.exchange(data);
        const auto cycles=Snapshot().cycles-active;
        const auto ms=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
        printf("%s_cycles=%llu elapsed_ms=%.2f relay_cycles=%llu\n",
            small?"short":"duplex32MiB",cycles,ms,relayCycles()-relays);
        if(small) {
            // A download may be followed by a long stream of small messages.
            // Keep the connection alive across the switch, then measure the
            // worker threads alone across the buffer cleanup timeout.
            const std::string bulk(65536,'b');
            for(auto& f:flows)f.exchange(bulk);
            const Snapshot peak;
            for(int i=0;i<16;++i)for(auto& f:flows)f.exchange(data);
            Sleep(120);
            const Snapshot tail;
            const auto quiet=relayCycles();
            Sleep(1150);
            printf("burst_privateKiB=%zu tail_privateKiB=%zu tail_idle_cycles=%llu\n",
                peak.mem.PrivateUsage/1024,tail.mem.PrivateUsage/1024,relayCycles()-quiet);
            // A medium-sized stream should not keep a full bulk buffer per
            // worker. Then let a second burst expire before a lone keepalive.
            const std::string medium(4096,'m');
            for(auto& f:flows)f.exchange(bulk);
            for(int i=0;i<16;++i)for(auto& f:flows)f.exchange(medium);
            Sleep(120);
            const Snapshot mediumTail;
            for(auto& f:flows)f.exchange(bulk);
            Sleep(1250);
            const Snapshot released;
            for(auto& f:flows)f.exchange(data);
            Sleep(120);
            const Snapshot keepalive;
            const auto resumed=relayCycles();
            Sleep(1150);
            printf("medium_privateKiB=%zu released_privateKiB=%zu keepalive_privateKiB=%zu keepalive_idle_cycles=%llu\n",
                mediumTail.mem.PrivateUsage/1024,released.mem.PrivateUsage/1024,
                keepalive.mem.PrivateUsage/1024,relayCycles()-resumed);
        }
    }
    for(auto& f:flows)f.close();
}
// Start timing only after the proxy received the SOCKS greeting. It never
// answers, so the worker is waiting for input when cancellation arrives.
void MeasureCancel(SOCKET proxy) {
    std::array<double,21> times{};
    for (auto& time:times) {
        TcpPair f;
        f.open(proxy,false,true);
        Sleep(20);
        const auto start=Clock::now();
        CHECK(SetEvent(f.cancel.value));
        f.join();
        time=std::chrono::duration<double,std::micro>(Clock::now()-start).count();
        CHECK(!f.counts.upstream);
    }
    std::sort(times.begin(),times.end());
    printf("cancel_us=%.1f p95_us=%.1f max_us=%.1f samples=21\n",times[10],times[19],times[20]);
}
void MeasureStream(SOCKET proxy) {
    TcpPair f;
    f.open(proxy,false);
    std::string block(65536,'s');
    f.exchange(block);
    ULONG64 before{},after{};
    CHECK(QueryThreadCycleTime(f.thread.native_handle(),&before));
    const auto start=Clock::now();
    const auto cycles=Snapshot().cycles;
    std::thread writer([&]{
        for(int i=0;i<1024;++i) CHECK(transfer(f.app,block.data(),65536,true));
        CHECK(!shutdown(f.app,SD_SEND));
    });
    std::string copy(block.size(),' ');
    for(int i=0;i<1024;++i) {
        CHECK(transfer(f.server,copy.data(),65536,false));
        CHECK(copy==block);
    }
    writer.join();
    char end;
    CHECK(!recv(f.server,&end,1,0));
    CHECK(QueryThreadCycleTime(f.thread.native_handle(),&after));
    printf("stream64MiB_cycles=%llu elapsed_ms=%.2f relay_cycles=%llu\n",Snapshot().cycles-cycles,
        std::chrono::duration<double,std::milli>(Clock::now()-start).count(),after-before);
    CHECK(!shutdown(f.server,SD_SEND));
    f.join();
}
void FailureCases(SOCKET proxy) {
    // A stalled UDP association must wake on shutdown. A SOCKS server
    // cannot redirect the relay off loopback, even with fragmented replies.
    for(bool cancel : {true,false}) {
        automation::Handle stop(CreateEventW(nullptr,TRUE,FALSE,nullptr));
        CHECK(stop);
        bool connected=false;
        std::thread client([&]{ connected=route::rtc::Association().open(ntohs(proxyPort),stop.value); });
        WSAPOLLFD pending{proxy,POLLRDNORM,0};
        CHECK(WSAPoll(&pending,1,1500)==1);
        Net server(accept(proxy,nullptr,nullptr));
        CHECK(timeout(server));
        ExpectBytes(server,"\5\1\0"s);
        if(cancel){
            CHECK(SetEvent(stop.value));
            CHECK(WaitForSingleObject(client.native_handle(),700)==WAIT_OBJECT_0);
        }else{
            SendBytes(server,"\5"s);
            SendBytes(server,"\0"s);
            ExpectBytes(server,"\5\3\0\1\x7f\0\0\1"s);
            char port[2];
            CHECK(transfer(server,port,2,false) && (port[0] || port[1]));
            SendBytes(server,"\5\0\0\1\xc0\0\2\1\1\1"s);
        }
        client.join();
        CHECK(!connected);
    }
    // Fill the shared buffer from the request side. The very first response
    // is now bulk-sized. A subsequent empty read must not hide that reply.
    // Exercise both directions past the burst limit with distinct tails.
    {
        TcpPair f;
        f.open(proxy,false);
        const std::string warm(4*Buffer::bulk,'w');
        SendBytes(f.app,warm);
        ExpectBytes(f.server,warm);
        const std::string first(Buffer::bulk,'r');
        SendBytes(f.server,first);
        ExpectBytes(f.app,first);
        for(int i=0;i<100 && !route::ReadShared(f.counts.response);++i)Sleep(5);
        CHECK(route::ReadShared(f.counts.response)==1);
        int small=32768;
        for(SOCKET socket : {f.app.s,f.server.s})
            CHECK(!setsockopt(socket,SOL_SOCKET,SO_RCVBUF,reinterpret_cast<char*>(&small),sizeof(small)));
        const auto payload=[](int blocks,char marker) {
            std::string bytes(blocks*Buffer::bulk,' ');
            for(size_t i=0;i<bytes.size();++i)bytes[i]=static_cast<char>((i/Buffer::bulk+i+marker)%251);
            return bytes;
        };
        const std::string up=payload(63,'u')+"upload end";
        const std::string down=payload(65,'d')+"download end";
        std::thread upload([&]{ SendBytes(f.app,up);CHECK(!shutdown(f.app,SD_SEND)); });
        std::thread download([&]{ SendBytes(f.server,down);CHECK(!shutdown(f.server,SD_SEND)); });
        Sleep(100); // Both peers temporarily stop draining the relay.
        std::thread readUp([&]{ ExpectBytes(f.server,up); });
        ExpectBytes(f.app,down);
        upload.join();
        download.join();
        readUp.join();
        char end;
        CHECK(!recv(f.app,&end,1,0) && !recv(f.server,&end,1,0));
        f.join();
        CHECK(f.counts.response==1);
    }
    // The server stops reading a large upload. Its reply must still reach
    // the app, then the pending upload and the FIN must drain in order.
    {
        TcpPair f;
        f.open(proxy,true);
        int small=32768;
        CHECK(!setsockopt(f.server,SOL_SOCKET,SO_RCVBUF,reinterpret_cast<char*>(&small),sizeof(small)));
        std::string data(4*1024*1024,' ');
        for(size_t i=0;i<data.size();++i)data[i]=static_cast<char>((i/65536+i)%251);
        std::thread writer([&]{
            CHECK(transfer(f.app,data.data(),static_cast<int>(data.size()),true));
            CHECK(!shutdown(f.app,SD_SEND));
        });
        Sleep(100);
        SendBytes(f.server,"continue"s);
        WSAPOLLFD fd{f.app,POLLRDNORM,0};
        CHECK(WSAPoll(&fd,1,1800)==1 && (fd.revents&POLLRDNORM));
        ExpectBytes(f.app,"continue"s);
        ExpectBytes(f.server,data);
        writer.join();
        char byte;
        CHECK(!recv(f.server,&byte,1,0) && !shutdown(f.server,SD_SEND));
        f.join();
    }
    {
        TcpPair f;
        f.open(proxy,false,true);
        // Partial SOCKS replies must not buy the peer another full timeout.
        SendBytes(f.server,"\5\0"s);
        ExpectBytes(f.server,"\5\1\0\3"s+Field("chatgpt.com",1)+"\1\xbb"s);
        SendBytes(f.server,"\5\0\0\3\x20"s);
        Sleep(1600);
        SendBytes(f.server,"a"s);
        f.join(3000);
        CHECK(!f.counts.upstream);
    }
    {
        TcpPair f;
        f.open(proxy,true,true);
        CHECK(SetEvent(f.cancel.value));
        f.join();
        CHECK(!f.counts.upstream);
    }
    {
        TcpPair f;
        f.open(proxy,false);
        linger rst{1,0};
        CHECK(!setsockopt(f.server,SOL_SOCKET,SO_LINGER,reinterpret_cast<char*>(&rst),sizeof(rst)));
        CHECK(!closesocket(f.server.s));
        f.server.s=INVALID_SOCKET;
        f.join();
    }
    {
        TcpPair f;
        f.open(proxy,false);
        u_long enabled=1;
        CHECK(!ioctlsocket(f.app,FIONBIO,&enabled));
        std::string blob(65536,'p');
        for(int i=0;i<256;++i){
            const int n=send(f.app,blob.data(),static_cast<int>(blob.size()),0);
            if(n<0){CHECK(WSAGetLastError()==WSAEWOULDBLOCK);break;}
        }
        CHECK(SetEvent(f.cancel.value));
        f.join();
    }
    {
        TcpPair idle[16];
        for(auto& f:idle)f.open(proxy,false);
        Sleep(1200);
        for(auto& f:idle)CHECK(SetEvent(f.cancel.value));
        for(auto& f:idle)f.join();
    }
    puts("PASS SOCKS deadlines, UDP cancellation and relay rejection, reverse progress, proxy reset and idle stop");
}
int StressRelay(unsigned rounds,unsigned seconds=0,bool detail=false) {
    WSADATA data{};
    CHECK(!WSAStartup(MAKEWORD(2,2),&data));
    {
        Net proxy;
        sockaddr_in addr{};
        addr.sin_family=AF_INET;
        addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        CHECK(listenHere(proxy,addr));
        proxyPort=addr.sin_port;
        if(detail)TestGroup(proxy,true,true);
        TestGroup(proxy,false);
        const Snapshot warm;
        warm.print("warm");
        if(rounds)FailureCases(proxy);
        if(seconds) {
            const auto until=Clock::now()+std::chrono::seconds(seconds);
            // Keep sessions alive across repeated idle/active transitions. Recycle
            // the group each minute so resources are checked after every teardown.
            const std::string block(4096,'s');
            while(Clock::now()<until) {
                {
                    TcpPair group[16];
                    for(size_t i=0;i<std::size(group);++i)group[i].open(proxy,i%2!=0);
                    for(int i=0;i<30;++i){
                        for(auto& f:group)f.exchange(block);
                        if(Clock::now()>=until)break;
                        Sleep(2000);
                    }
                    for(auto& f:group)f.close();
                }
                const Snapshot sample;
                sample.print("soak");fflush(stdout);
                CHECK(sample.handles<=warm.handles+2 && sample.mem.PrivateUsage<=warm.mem.PrivateUsage+4*1024*1024);
            }
        } else if(detail) {
            MeasureCancel(proxy);
            MeasureStream(proxy);
        } else if(!rounds) TestGroup(proxy,true);
        for(unsigned i=0;i<rounds;++i) {
            TestGroup(proxy,false);
            if(i%16==15)Snapshot().print("batch");
        }
        const Snapshot end;
        end.print("end");
        CHECK(end.handles<=warm.handles+2);
        CHECK(end.mem.PrivateUsage<=warm.mem.PrivateUsage+4*1024*1024);
    }
    WSACleanup();
    if(seconds)printf("PASS ChatRoute %u seconds of loopback soak\n",seconds);
    else printf("PASS ChatRoute %u groups of 16 IPv4/IPv6 relays\n",rounds?rounds:1);
    return 0;
}
}
