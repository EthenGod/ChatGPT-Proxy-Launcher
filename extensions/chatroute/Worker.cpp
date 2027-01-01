// SPDX-License-Identifier: GPL-3.0-only
#include "Targets.h"
#include "SocksUdp.h"
#include "Session.h"
#include "../../src/AutomationIO.h"
#include <windivert.h>
#include <emmintrin.h>

namespace route::relay {

template<class Fn> bool resolve(Fn& fn,HMODULE lib,const char* name){
    auto p=GetProcAddress(lib,name);
    static_assert(sizeof(fn)==sizeof(p));
    memcpy(&fn,&p,sizeof(fn));return p!=nullptr;
}
#define API(name) decltype(&WinDivert##name) name{}
struct Api {
    HMODULE module{};
    Api()=default;
    Api(const Api&)=delete;
    Api& operator=(const Api&)=delete;
    ~Api(){ if(module) FreeLibrary(module); }
    API(Open);API(Close);API(Recv);API(RecvEx);API(Send);API(HelperParsePacket);
    API(HelperCalcChecksums);API(Shutdown);API(HelperCompileFilter);
    bool loadChecked() noexcept;
private:
    bool init(){
        if(module)return false;
        WCHAR path[2048];auto n=GetModuleFileNameW(nullptr,path,ARRAYSIZE(path));
        if(!n||n>=ARRAYSIZE(path))return false;
        auto file=std::wstring(path,n);
        file.resize(file.rfind(L'\\')+1);
        file+=L"sdk\\WinDivert.dll";
        automation::CheckPlainPath(file);
        Kernel pin(CreateFileW(file.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr));
        if(matchFile(pin.h,LibSize,LibHash)!=Match::Exact)return false;
        module=LoadLibraryExW(file.c_str(),nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        if(!module)return false;
#define LOAD(name) resolve(name,module,"WinDivert" #name)
        return LOAD(Open)&&LOAD(Close)&&LOAD(Recv)&&LOAD(RecvEx)&&LOAD(Send)&&LOAD(HelperParsePacket)&&
               LOAD(HelperCalcChecksums)&&LOAD(Shutdown)&&LOAD(HelperCompileFilter);
#undef LOAD
    }
} api;
#undef API

inline USHORT finishChecksum(UINT sum) {
    sum=(sum&0xffffu)+(sum>>16);
    return static_cast<USHORT>(~(sum+(sum>>16)));
}
// Ordinary IPv4 only. Skip the old checksum at offsets 10..11 entirely.
// Each 32-bit load contributes two words after folding. Keep all carries.
inline USHORT ipv4Checksum(const WINDIVERT_IPHDR& ip) {
    static_assert(sizeof(ip)==20 && offsetof(WINDIVERT_IPHDR,Checksum)==10);
    const auto bytes=reinterpret_cast<const BYTE*>(&ip);
    UINT first,second;
    USHORT ttlProtocol;
    memcpy(&first,bytes,4);
    memcpy(&second,bytes+4,4);
    memcpy(&ttlProtocol,bytes+8,2);
    const UINT64 sum=UINT64{first}+second+ttlProtocol+ip.SrcAddr+ip.DstAddr;
    return finishChecksum(static_cast<UINT>((sum&0xffffu)+(sum>>16)));
}
// x64, at most WINDIVERT_MTU_MAX bytes. PMADDWD sums pairs of signed words.
// Flip the sign bit and compensate once for the 32768 bias per word.
inline USHORT checksum(const BYTE* bytes,UINT length,UINT sum=0) {
    if(length>=16) {
        const auto bias=_mm_set1_epi16(SHRT_MIN),ones=_mm_set1_epi16(1);
        auto lanes=_mm_setzero_si128();
        sum+=(length&~15u)*16384u;
        auto pairs=[&](const BYTE* p) {
            const auto block=_mm_loadu_si128(reinterpret_cast<const __m128i*>(p));
            return _mm_madd_epi16(_mm_xor_si128(block,bias),ones);
        };
        // Split off the tail once. Only advance the pointer in the hot loop.
        const auto end=bytes+(length&~63u);
        length&=63u;
        while(bytes!=end) {
            const auto a=_mm_add_epi32(pairs(bytes),pairs(bytes+16));
            const auto b=_mm_add_epi32(pairs(bytes+32),pairs(bytes+48));
            lanes=_mm_add_epi32(lanes,_mm_add_epi32(a,b));
            bytes+=64;
        }
        while(length>=16) {
            lanes=_mm_add_epi32(lanes,pairs(bytes));
            bytes+=16;
            length-=16;
        }
        lanes=_mm_add_epi32(lanes,_mm_srli_si128(lanes,8));
        sum+=_mm_cvtsi128_si32(_mm_add_epi32(lanes,_mm_srli_si128(lanes,4)));
    }
    while(length>=2) {
        USHORT word;
        memcpy(&word,bytes,2);
        sum+=word;
        bytes+=2;
        length-=2;
    }
    if(length)sum+=*bytes;
    return finishChecksum(sum);
}
template<UINT capacity> struct PacketBuffer {
    unsigned char raw[capacity]; UINT n{};
    WINDIVERT_ADDRESS addr{};
    PWINDIVERT_IPHDR ip{}; PWINDIVERT_IPV6HDR ip6{}; PWINDIVERT_TCPHDR tcp{};
    PWINDIVERT_UDPHDR udp{};
    bool plain=false;
    bool plainTransport() {
        if(n<28 || n>capacity)return false; // shortest IPv4 + UDP
        UINT header;
        BYTE protocol;
        if(raw[0]==0x45) {
            const auto v4=reinterpret_cast<PWINDIVERT_IPHDR>(raw);
            if(ntohs(v4->Length)!=n || (ntohs(v4->FragOff0)&0x3fff))return false;
            header=20;
            protocol=v4->Protocol;
        }else if((raw[0]>>4)==6 && n>=48) {
            const auto v6=reinterpret_cast<PWINDIVERT_IPV6HDR>(raw);
            if(ntohs(v6->Length)+40u!=n)return false;
            header=40;
            protocol=v6->NextHdr;
        }else return false;
        if(protocol==IPPROTO_TCP) {
            if(n<header+20)return false;
            const auto segment=reinterpret_cast<PWINDIVERT_TCPHDR>(raw+header);
            if(segment->HdrLength<5 || header+segment->HdrLength*4u>n)return false;
            tcp=segment;
        }else if(protocol==IPPROTO_UDP) {
            const auto segment=reinterpret_cast<PWINDIVERT_UDPHDR>(raw+header);
            if(ntohs(segment->Length)!=n-header)return false;
            udp=segment;
        }else return false;
        if(header==20)ip=reinterpret_cast<PWINDIVERT_IPHDR>(raw);
        else ip6=reinterpret_cast<PWINDIVERT_IPV6HDR>(raw);
        return true;
    }
    void parse() {
        ip=nullptr;ip6=nullptr;tcp=nullptr;udp=nullptr;
        plain=plainTransport();
        if(!plain && n<=capacity)
            api.HelperParsePacket(raw,n,&ip,&ip6,nullptr,nullptr,nullptr,&tcp,&udp,nullptr,nullptr,nullptr,nullptr);
    }
    bool reflect(USHORT proxy){
        if(!tcp || (!ip && !ip6))return false;
        // The exact flow filter admits only the client and the exclusive
        // listener. A client can itself be bound to port 443.
        const bool request=tcp->SrcPort!=proxy;
        auto& port=request ? tcp->DstPort : tcp->SrcPort;
        const auto after=request ? proxy : htons(443);
        if(plain) {
            // Swapping addresses preserves both sums. Outbound IPv4 can
            // carry a placeholder even with IPChecksum set. Always rebuild it.
            if(ip) {
                ip->Checksum=ipv4Checksum(*ip);
                addr.IPChecksum=TRUE;
            }
            // RFC 1624 eq. 3 for a valid TCP checksum. Otherwise sum the
            // original segment with the same adjustment: the complements
            // cancel the old port and any offload placeholder in the data.
            const UINT delta=(tcp->Checksum ^ 0xffffu)+(port ^ 0xffffu)+after;
            if(addr.TCPChecksum)tcp->Checksum=finishChecksum(delta);
            else {
                // Both addresses immediately precede the segment.
                const UINT start=ip6 ? 8 : 12;
                const auto size=static_cast<USHORT>(n-(ip6 ? 40 : 20));
                tcp->Checksum=checksum(raw+start,n-start,delta+htons(IPPROTO_TCP)+htons(size));
                addr.TCPChecksum=TRUE;
            }
        }
        port=after;
        if(ip6) std::swap(ip6->SrcAddr,ip6->DstAddr);
        else std::swap(ip->SrcAddr,ip->DstAddr);
        addr.Outbound=FALSE;
        return plain || api.HelperCalcChecksums(raw,n,&addr,0)!=FALSE;
    }
    bool sendTo(HANDLE h){return api.Send(h,raw,n,nullptr,&addr)!=FALSE;}
};
struct Packet : PacketBuffer<WINDIVERT_MTU_MAX> {
    std::atomic_bool abortRead{false};
    bool read(HANDLE h){
        if(abortRead || !api.Recv(h,raw,sizeof(raw),&n,&addr) || !n || n>sizeof(raw))return false;
        parse();
        return true;
    }
    void joinReader(HANDLE channel,std::thread& reader){
        // Normal shutdown drains queued packets. On failure refuse new reads
        // and cover cancellation racing with submission. This handle belongs
        // to this reader alone. Keep it and the packet alive until the join.
        if(!api.Shutdown(channel,WINDIVERT_SHUTDOWN_RECV)){
            abortRead=true;
            do { CancelIoEx(channel,nullptr); }
            while(WaitForSingleObject(reader.native_handle(),250)==WAIT_TIMEOUT);
        }
        reader.join();
    }
};

// RecvEx only batches traffic already queued by the driver. Keep the existing
// receive storage. Check every boundary before forwarding any member. Moving
// one packet to the aligned front cannot overwrite a later packet.
struct Ingress {
    static constexpr UINT limit=16;
    WINDIVERT_ADDRESS addresses[limit];
    UINT sizes[limit];
    UINT count=0,index=0,offset=0;
    TcpOwners tcp;
    bool receive(HANDLE h,Packet& packet) {
        tcp.beforeReceive();
        count=index=offset=0;
        UINT bytes=0,metadata=sizeof(addresses);
        if(packet.abortRead || !api.RecvEx(h,packet.raw,sizeof(packet.raw),&bytes,0,
            addresses,&metadata,nullptr) || !bytes || bytes>sizeof(packet.raw) ||
            !metadata || metadata>sizeof(addresses) || metadata%sizeof(addresses[0]))return false;
        const UINT total=metadata/sizeof(addresses[0]);
        sizes[0]=bytes;
        const BYTE* cursor=packet.raw;
        for(UINT i=0;total>1 && i<total;++i) {
            void* next{};
            UINT left=0;
            if(!api.HelperParsePacket(cursor,bytes,nullptr,nullptr,nullptr,nullptr,nullptr,
                nullptr,nullptr,nullptr,nullptr,&next,&left) || left>=bytes ||
                (i+1==total ? left!=0 || next!=nullptr : !left || next!=cursor+(bytes-left)))return false;
            sizes[i]=bytes-left;
            cursor+=sizes[i];
            bytes=left;
        }
        count=total;
        return true;
    }
    bool next(HANDLE h,Packet& packet) {
        if(index==count && !receive(h,packet))return false;
        packet.addr=addresses[index];
        packet.n=sizes[index++];
        if(offset)memmove(packet.raw,packet.raw+offset,packet.n);
        offset+=packet.n;
        packet.parse();
        return true;
    }
};
} // namespace route::relay
#include "Rtc.h"
namespace route::relay {
struct Flow {
    std::atomic<bool> done{true};
    std::thread worker;
    HANDLE channel{INVALID_HANDLE_VALUE};
    Endpoint local{},peer{};
    Net listener;
    automation::Handle cancel;
    void stop(){if(cancel)SetEvent(cancel.value);}
    void finish(){
        if(worker.joinable())worker.join();
        cancel.Reset();
        if(channel!=INVALID_HANDLE_VALUE){api.Close(channel);channel=INVALID_HANDLE_VALUE;}
        listener.close();
    }
    void forward(Packet& packet){
        while(packet.read(channel)){
            if((packet.ip || packet.ip6) && packet.tcp && !packet.reflect(portOf(local)))break;
            if(!packet.sendTo(channel))break;
        }
        stop();
    }
    void waitClient(Counts& counts){
        const auto deadline=GetTickCount64()+5500;
        SocketIo io(listener,cancel.value,FD_ACCEPT|FD_CLOSE);
        while(io.wait(FD_ACCEPT,deadline)){
            Endpoint remote{};int len=sizeof(remote);
            Net client(accept(listener,reinterpret_cast<sockaddr*>(&remote),&len));
            if(client.s==INVALID_SOCKET){
                if(WSAGetLastError()==WSAEWOULDBLOCK)continue;
                return;
            }
            if(!samePeer(remote,peer))continue;
            io.detach();
            listener.close();
            forwardTls(client,counts,cancel.value);break;
        }
    }
    bool start(const Packet& pkt,Counts& counts){
        finish();
        std::unique_ptr<Packet> packet(new(std::nothrow) Packet);
        if(!packet)return false;
        cancel.Reset(CreateEventW(nullptr,TRUE,FALSE,nullptr));
        if(!cancel)return false;
        const char* family=pkt.ip6?"ipv6":"ip";
        local=pkt.ip6 ? endpoint(AF_INET6,pkt.ip6->SrcAddr,0) : endpoint(AF_INET,&pkt.ip->SrcAddr,0);
        peer=pkt.ip6 ? endpoint(AF_INET6,pkt.ip6->DstAddr,pkt.tcp->SrcPort)
                     : endpoint(AF_INET,&pkt.ip->DstAddr,pkt.tcp->SrcPort);
        if(!listenAt(listener,local)){finish();return false;}
        char a[INET6_ADDRSTRLEN],b[INET6_ADDRSTRLEN],filter[384];
        if(!inet_ntop(local.si_family,pkt.ip6 ? pkt.ip6->SrcAddr : &pkt.ip->SrcAddr,a,sizeof(a)) ||
           !inet_ntop(peer.si_family,pkt.ip6 ? pkt.ip6->DstAddr : &pkt.ip->DstAddr,b,sizeof(b))){
            finish();return false;
        }
        const unsigned p=ntohs(portOf(peer));
        sprintf_s(filter,"outbound and %s and tcp and %s.SrcAddr == %s and %s.DstAddr == %s and "
            "((tcp.SrcPort == %u and tcp.DstPort == 443) or (tcp.SrcPort == %u and tcp.DstPort == %u))",
            family,family,a,family,b,p,static_cast<unsigned>(ntohs(portOf(local))),p);
        channel=api.Open(filter,WINDIVERT_LAYER_NETWORK,105,WINDIVERT_FLAG_NO_INSTALL);
        if(channel==INVALID_HANDLE_VALUE){finish();return false;}
        done=false;
        try{
            worker=std::thread([this, &counts, packet=std::move(packet)]{
                try{
                    std::thread io(&Flow::forward,this,std::ref(*packet));
                    try { waitClient(counts); } catch(...) { stop(); }
                    // Allow the final FIN to pass unless shutdown was requested.
                    WaitForSingleObject(cancel.value,120);
                    packet->joinReader(channel,io);
                }catch(...){Count(counts.skipped);}
                api.Close(channel);channel=INVALID_HANDLE_VALUE;
                listener.close();
                done=true;
            });
        }catch(...){done=true;finish();return false;}
        return true;
    }
};
void watch(HANDLE h,Packet& packet,Session& session,USHORT rtcPort,USHORT quicPort,
           MonitorUdpOwners& udp,const StoreImage* update=nullptr){
    std::array<Flow,16> flows;
    std::array<RtcFlow,rtcLimit> streams;
    TargetCache targets;
    targets.update=update;
    Ingress input;
    unsigned sendFailures=0;
    while(input.next(h,packet)){
        bool consumed=false;
        try{
            if(!ending && (packet.ip || packet.ip6) && packet.tcp){
                auto p=packet.tcp->SrcPort,q=packet.tcp->DstPort;
                const auto a=packet.ip6 ? endpoint(AF_INET6,packet.ip6->SrcAddr,p) : endpoint(AF_INET,&packet.ip->SrcAddr,p);
                const auto b=packet.ip6 ? endpoint(AF_INET6,packet.ip6->DstAddr,q) : endpoint(AF_INET,&packet.ip->DstAddr,q);
                const auto owner=input.tcp.lookup(a,b);
                const int app=targets.authorized(owner);
                if(app && input.tcp.confirm(a,b,owner) && targets.approved[app-1].live(owner)){
                    auto& counts=session.targets[app-1];
                    Count(packet.ip6 ? counts.ipv6 : counts.ipv4);
                    auto slot=std::find_if(flows.begin(),flows.end(),[](const Flow& f){return f.done.load();});
                    // Never redirect a connection without a functioning exact-tuple handler.
                    if(slot==flows.end() || !slot->start(packet,counts)) Count(counts.skipped);
                    else if(!packet.reflect(portOf(slot->local))){
                        // The rewritten SYN must not be sent with a bad checksum.
                        consumed=true;
                        slot->stop();
                        Count(counts.skipped);
                    }
                }
            } else if(!ending && (rtcPort || quicPort) && packet.plain && packet.udp) {
                Endpoint from{},to{};
                const auto size=ntohs(packet.udp->Length)-8u;
                const auto bytes=reinterpret_cast<const BYTE*>(packet.udp+1);
                const auto port=ntohs(packet.udp->DstPort);
                const bool valid=datagram(packet,from,to);
                const bool quic=valid && quicPort && port==443 && quicInitial(bytes,size);
                if(quic || (valid && rtcPort && (port==3478 || port==443) && rtcRequest(bytes,size))){
                    const auto pid=udp.lookup(from);
                    // Copy only the verified process handle. Do not reopen a
                    // potentially recycled PID between lookup and handoff.
                    Kernel process;
                    const int app=targets.authorized(pid);
                    if(app && udp.lookup(from)==pid && targets.approved[app-1].copyForWait(pid,process)){
                        auto& counts=quic ? session.quic[app-1] : session.rtc[app-1];
                        Count(counts.selected);
                        consumed=true; // Do not retry a selected request directly on proxy failure.
                        const bool duplicate=std::any_of(streams.begin(),streams.end(),[&](const RtcFlow& f){
                            return !f.done && samePeer(f.peer.local,from) && samePeer(f.peer.remote,to);
                        });
                        auto slot=std::find_if(streams.begin(),streams.end(),[](const RtcFlow& f){return f.done.load();});
                        if(duplicate || slot==streams.end() || !slot->start(packet,from,to,process,pid,
                            quic ? quicPort : rtcPort,counts))
                            Count(counts.failed);
                    }
                }
            }
        }catch(...){ending=true;}
        if(!consumed){
            // A single route can disappear. If the shared channel itself
            // cannot return traffic, stop capturing other programs' packets.
            if(packet.sendTo(h))sendFailures=0;
            else if(GetLastError()==ERROR_INVALID_HANDLE || ++sendFailures>=3)break;
        }
        if(input.index==input.count){
            for(auto& f:flows)if(f.worker.joinable() && f.done)f.finish();
            if(rtcPort || quicPort)for(auto& f:streams)if(f.worker.joinable() && f.done)f.finish();
        }
    }
    ending=true;
    if(rtcPort || quicPort) stopUdp();
    for(auto& f:flows)f.stop();
    for(auto& f:streams)f.finish();
    for(auto& f:flows)f.finish();
}
// Only empty TCP SYNs by default. Narrow UDP candidates in the driver
// before checking the full public header, process and exact endpoints.
constexpr char destinations[]=
        "((ipv6 and ipv6.SrcAddr >= 2000:: and ipv6.SrcAddr < 4000:: and "
        "ipv6.DstAddr >= 2000:: and ipv6.DstAddr < 4000::) or (ip and ip.DstAddr >= 1.0.0.0 and "
        "ip.DstAddr < 224.0.0.0 and (ip.DstAddr < 127.0.0.0 or ip.DstAddr >= 128.0.0.0) and "
        "(ip.DstAddr < 10.0.0.0 or ip.DstAddr >= 11.0.0.0) and "
        "(ip.DstAddr < 172.16.0.0 or ip.DstAddr >= 172.32.0.0) and "
        "(ip.DstAddr < 192.168.0.0 or ip.DstAddr >= 192.169.0.0) and "
        "(ip.DstAddr < 169.254.0.0 or ip.DstAddr >= 169.255.0.0) and "
        "(ip.DstAddr < 100.64.0.0 or ip.DstAddr >= 100.128.0.0)))";
std::string initialFilter(bool rtcEnabled,bool quicEnabled=false) {
    std::string filter="outbound and !loopback and ((tcp and tcp.DstPort == 443 and "
        "tcp.Syn and !tcp.Ack and tcp.PayloadLength == 0)";
    if(rtcEnabled || quicEnabled){
        filter+=" or (udp and udp.PayloadLength <= 8192 and "
            "(ipv6 or ip.DstAddr < 198.18.0.0 or ip.DstAddr >= 198.20.0.0) and (";
        if(rtcEnabled)filter+="((udp.DstPort == 3478 or udp.DstPort == 443) and "
            "udp.PayloadLength >= 20 and udp.Payload32[1] == 0x2112A442 and "
            "(udp.Payload16[0] == 1 or udp.Payload16[0] == 3))";
        if(rtcEnabled && quicEnabled)filter+=" or ";
        if(quicEnabled)filter+="(udp.DstPort == 443 and udp.PayloadLength >= 1200 and "
            "((udp.Payload[0] >= 0xc0 and udp.Payload[0] < 0xd0 and udp.Payload32[1b] == 1) or "
            "(udp.Payload[0] >= 0xd0 and udp.Payload[0] < 0xe0 and udp.Payload32[1b] == 0x6b3343cf)))";
        filter+="))";
    }
    return filter+") and "+destinations;
}
bool Api::loadChecked() noexcept {
    try {
        return init() && HelperCompileFilter(initialFilter(false).c_str(),WINDIVERT_LAYER_NETWORK,nullptr,0,nullptr,nullptr) &&
            HelperCompileFilter(initialFilter(true,true).c_str(),WINDIVERT_LAYER_NETWORK,nullptr,0,nullptr,nullptr);
    } catch(...) { return false; }
}
} // namespace route::relay

namespace route {
// The controller only probes. Release its reference before waiting for the
// worker, including on both sides of a restart. Only the worker retains an API.
bool LibraryAvailable(){return relay::Api{}.loadChecked();}
int Serve(Session& session,HANDLE owner,USHORT port,Signals& signals){
    using namespace relay;
    if(!api.loadChecked()){Set(session,LibraryFailed);return 11;}
    if(Stopped(session)||WaitForSingleObject(owner,0)!=WAIT_TIMEOUT||GetTickCount64()>=session.deadline)return 12;
    proxyPort=htons(port);
    std::unique_ptr<Packet> packet(new(std::nothrow) Packet);
    if(!packet)return 14;
    const auto rtcPort=session.rtcPort,quicPort=session.quicPort;
    if(rtcPort>65535 || quicPort>65535)return 14;
    // Finish the optional Store check before intercepting other processes.
    // This immutable pin lives until the monitor and all its workers exit.
    const auto update=updatedSkydive(SkyVersion,SkySize,SkyHash);
    if(Stopped(session)||WaitForSingleObject(owner,0)!=WAIT_TIMEOUT||GetTickCount64()>=session.deadline)return 12;
    HANDLE h=api.Open(initialFilter(rtcPort!=0,quicPort!=0).c_str(),WINDIVERT_LAYER_NETWORK,100,WINDIVERT_FLAG_NO_INSTALL);
    if(h==INVALID_HANDLE_VALUE){Set(session,DriverFailed);return 13;}
    try {
        MonitorUdpOwners udp;
        std::thread monitor(watch,h,std::ref(*packet),std::ref(session),
            static_cast<USHORT>(rtcPort),static_cast<USHORT>(quicPort),std::ref(udp),&update);
        Pulse(session);
        Set(session,Online);
        if(!signals.SignalReady())ending=true;
        while(!ending && !Stopped(session) && signals.wait(owner,monitor.native_handle())){
            Pulse(session);
            if(rtcPort || quicPort)udp.pulse();
        }
        Set(session,Closing);
        ending=true;
        packet->joinReader(h,monitor);
    } catch(...) {
        Set(session,DriverFailed);
        api.Close(h);
        return 14;
    }
    api.Close(h);
    return 0;
}
} // namespace route
