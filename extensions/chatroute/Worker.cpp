// SPDX-License-Identifier: GPL-3.0-only
#include "Targets.h"
#include "Session.h"
#include "../../src/AutomationIO.h"
#include <windivert.h>

namespace route::relay {

template<class Fn> bool resolve(Fn& fn,HMODULE lib,const char* name){
    auto p=GetProcAddress(lib,name);
    static_assert(sizeof(fn)==sizeof(p));
    memcpy(&fn,&p,sizeof(fn));return p!=nullptr;
}
#define API(name) decltype(&WinDivert##name) name{}
struct Api {
    HMODULE module{};
    ~Api(){ if(module) FreeLibrary(module); }
    API(Open);API(Close);API(Recv);API(Send);API(HelperParsePacket);
    API(HelperCalcChecksums);API(Shutdown);API(HelperCompileFilter);
    bool init(){
        WCHAR path[2048];auto n=GetModuleFileNameW(nullptr,path,ARRAYSIZE(path));
        if(!n||n>=ARRAYSIZE(path))return false;
        auto file=std::wstring(path,n);
        file.resize(file.rfind(L'\\')+1);
        file+=L"sdk\\WinDivert.dll";
        automation::CheckPlainPath(file);
        Kernel pin(CreateFileW(file.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr));
        if(!matches(pin.h,LibHash))return false;
        module=LoadLibraryExW(file.c_str(),nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        if(!module)return false;
#define LOAD(name) resolve(name,module,"WinDivert" #name)
        return LOAD(Open)&&LOAD(Close)&&LOAD(Recv)&&LOAD(Send)&&LOAD(HelperParsePacket)&&
               LOAD(HelperCalcChecksums)&&LOAD(Shutdown)&&LOAD(HelperCompileFilter);
#undef LOAD
    }
} api;
#undef API
struct Packet {
    unsigned char raw[65536]; UINT n{};
    WINDIVERT_ADDRESS addr{};
    PWINDIVERT_IPHDR ip{};PWINDIVERT_TCPHDR tcp{};
    bool read(HANDLE h){
        if(!api.Recv(h,raw,sizeof(raw),&n,&addr))return false;
        ip=nullptr;tcp=nullptr;
        api.HelperParsePacket(raw,n,&ip,nullptr,nullptr,nullptr,nullptr,&tcp,nullptr,nullptr,nullptr,nullptr,nullptr);
        return true;
    }
    void reflect(USHORT proxy){
        if(tcp->DstPort==htons(443))tcp->DstPort=proxy;
        else tcp->SrcPort=htons(443);
        std::swap(ip->SrcAddr,ip->DstAddr);
        addr.Outbound=FALSE;
        api.HelperCalcChecksums(raw,n,&addr,0);
    }
    void sendTo(HANDLE h){
        if(!api.Send(h,raw,n,nullptr,&addr))ending=true;
    }
};
struct Flow {
    std::atomic<bool> done{true};
    std::thread worker;
    HANDLE channel{INVALID_HANDLE_VALUE};
    sockaddr_in local{},peer{};
    Net listener;
    void finish(){
        if(worker.joinable())worker.join();
        if(channel!=INVALID_HANDLE_VALUE){api.Close(channel);channel=INVALID_HANDLE_VALUE;}
        if(listener.s!=INVALID_SOCKET){closesocket(listener.s);listener.s=INVALID_SOCKET;}
    }
    void forward(Packet& packet){
        while(packet.read(channel)){
            if(packet.ip && packet.tcp)packet.reflect(local.sin_port);
            packet.sendTo(channel);
        }
    }
    void waitClient(){
        ULONGLONG deadline=GetTickCount64()+5500;
        while(!ending && GetTickCount64()<deadline){
            fd_set reads;FD_ZERO(&reads);FD_SET(listener.s,&reads);
            timeval tv{0,200000};
            int rc=select(0,&reads,nullptr,nullptr,&tv);
            if(rc<0)break;
            if(!rc)continue;
            sockaddr_in remote{};int len=sizeof(remote);
            Net client(accept(listener,reinterpret_cast<sockaddr*>(&remote),&len));
            if(client.s==INVALID_SOCKET || remote.sin_addr.s_addr!=peer.sin_addr.s_addr ||
               remote.sin_port!=peer.sin_port)continue;
            closesocket(listener.s);listener.s=INVALID_SOCKET;
            forwardTls(client);break;
        }
    }
    bool start(Packet& pkt){
        finish();
        std::unique_ptr<Packet> packet(new(std::nothrow) Packet);
        if(!packet)return false;
        local={};local.sin_family=AF_INET;local.sin_addr.s_addr=pkt.ip->SrcAddr;
        peer.sin_addr.s_addr=pkt.ip->DstAddr;peer.sin_port=pkt.tcp->SrcPort;
        if(!listenHere(listener,local)){finish();return false;}
        char a[INET_ADDRSTRLEN],b[INET_ADDRSTRLEN],filter[384];
        inet_ntop(AF_INET,&local.sin_addr,a,sizeof(a));inet_ntop(AF_INET,&peer.sin_addr,b,sizeof(b));
        auto p=ntohs(peer.sin_port);
        sprintf_s(filter,"outbound and ip and tcp and ip.SrcAddr == %s and ip.DstAddr == %s and "
            "((tcp.SrcPort == %u and tcp.DstPort == 443) or (tcp.SrcPort == %u and tcp.DstPort == %u))",
            a,b,p,ntohs(local.sin_port),p);
        channel=api.Open(filter,WINDIVERT_LAYER_NETWORK,105,WINDIVERT_FLAG_NO_INSTALL);
        if(channel==INVALID_HANDLE_VALUE){finish();return false;}
        done=false;
        try{
            worker=std::thread([this, packet=std::move(packet)]{
                try{
                    std::thread io(&Flow::forward,this,std::ref(*packet));
                    try { waitClient(); } catch(...) { ending=true; }
                    Sleep(120);
                    api.Shutdown(channel,WINDIVERT_SHUTDOWN_RECV);
                    io.join();
                }catch(...){ending=true;}
                api.Close(channel);channel=INVALID_HANDLE_VALUE;
                if(listener.s!=INVALID_SOCKET){closesocket(listener.s);listener.s=INVALID_SOCKET;}
                done=true;
            });
        }catch(...){done=true;finish();return false;}
        pkt.reflect(local.sin_port);
        return true;
    }
};
void watch(HANDLE h,Packet& packet){
    std::array<Flow,16> flows;
    while(packet.read(h)){
        try{
            if(!ending && packet.ip && packet.tcp){
                auto a=packet.ip->SrcAddr,b=packet.ip->DstAddr;
                auto p=packet.tcp->SrcPort,q=packet.tcp->DstPort;
                auto owner=tcpOwner(a,p,b,q);
                int app=authorized(owner);
                if(app && tcpOwner(a,p,b,q)==owner){
                    auto slot=std::find_if(flows.begin(),flows.end(),[](const Flow& f){return f.done.load();});
                    // Never redirect a connection without a functioning exact-tuple handler.
                    if(slot!=flows.end())slot->start(packet);
                }
            }
        }catch(...){ending=true;}
        packet.sendTo(h);
        for(auto& f:flows)if(f.done)f.finish();
    }
    ending=true;
    for(auto& f:flows)f.finish();
}
// Only empty, outbound initial SYNs. Payload packets are matched by
// separate four-tuples created after both PID and binary verification.
constexpr char filterSyn[]="outbound and ip and tcp and !loopback and tcp.DstPort == 443 and "
        "tcp.Syn and !tcp.Ack and tcp.PayloadLength == 0 and ip.DstAddr >= 1.0.0.0 and "
        "ip.DstAddr < 224.0.0.0 and (ip.DstAddr < 127.0.0.0 or ip.DstAddr >= 128.0.0.0) and "
        "(ip.DstAddr < 10.0.0.0 or ip.DstAddr >= 11.0.0.0) and "
        "(ip.DstAddr < 172.16.0.0 or ip.DstAddr >= 172.32.0.0) and "
        "(ip.DstAddr < 192.168.0.0 or ip.DstAddr >= 192.169.0.0) and "
        "(ip.DstAddr < 169.254.0.0 or ip.DstAddr >= 169.255.0.0) and "
        "(ip.DstAddr < 100.64.0.0 or ip.DstAddr >= 100.128.0.0)";
} // namespace route::relay

namespace route {
bool LibraryAvailable(){
    try {
        return relay::api.init() && relay::api.HelperCompileFilter(relay::filterSyn,WINDIVERT_LAYER_NETWORK,
            nullptr,0,nullptr,nullptr);
    } catch(...) { return false; }
}
int Serve(Session& session,HANDLE owner,USHORT port){
    using namespace relay;
    if(!LibraryAvailable()){Set(session,LibraryFailed);return 11;}
    if(Stopped(session)||WaitForSingleObject(owner,0)!=WAIT_TIMEOUT||GetTickCount64()>=session.deadline)return 12;
    proxyPort=htons(port);
    std::unique_ptr<Packet> packet(new(std::nothrow) Packet);
    if(!packet)return 14;
    HANDLE h=api.Open(filterSyn,WINDIVERT_LAYER_NETWORK,100,WINDIVERT_FLAG_NO_INSTALL);
    if(h==INVALID_HANDLE_VALUE){Set(session,DriverFailed);return 13;}
    try {
        std::thread monitor(watch,h,std::ref(*packet));
        Pulse(session);
        Set(session,Online);
        while(!ending && !Stopped(session) && WaitForSingleObject(owner,300)==WAIT_TIMEOUT)
            Pulse(session);
        Set(session,Closing);
        ending=true;
        api.Shutdown(h,WINDIVERT_SHUTDOWN_RECV);
        monitor.join();
    } catch(...) {
        Set(session,DriverFailed);
        api.Close(h);
        return 14;
    }
    api.Close(h);
    return 0;
}
} // namespace route
