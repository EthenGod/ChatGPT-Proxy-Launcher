// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "Relay.h"
#include "TargetPins.h"
#include <iphlpapi.h>
#include <bcrypt.h>
#include <appmodel.h>
#include <vector>

namespace route::relay {
struct Kernel {
    HANDLE h{};
    explicit Kernel(HANDLE v=nullptr):h(v){}
    Kernel(const Kernel&)=delete;
    ~Kernel(){if (h && h!=INVALID_HANDLE_VALUE) CloseHandle(h);}
};
enum Target { Sky=1, Meet=2 };

bool matches(HANDLE file,const char* hex){
    BCRYPT_HASH_HANDLE ctx{};
    if(file==INVALID_HANDLE_VALUE || BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE,&ctx,nullptr,0,nullptr,0,0)<0) return false;
    UCHAR data[8192], digest[32];DWORD n;
    bool good=true;
    for(;;){
        if(!ReadFile(file,data,sizeof(data),&n,nullptr)){good=false;break;}
        if(!n)break;
        if(BCryptHashData(ctx,data,n,0)<0){good=false;break;}
    }
    good=good && BCryptFinishHash(ctx,digest,32,0)>=0;
    BCryptDestroyHash(ctx);
    if(!good)return false;
    const char* digits="0123456789ABCDEF";
    for(int i=0;i<32;i++)
        if(hex[i*2]!=digits[digest[i]>>4] || hex[i*2+1]!=digits[digest[i]&15])return false;
    return true;
}
std::vector<BYTE> userSid(HANDLE process){
    Kernel token;
    if(!OpenProcessToken(process,TOKEN_QUERY,&token.h))return {};
    DWORD n=0;
    GetTokenInformation(token.h,TokenUser,nullptr,0,&n);
    std::vector<BYTE> info(n);
    if(!GetTokenInformation(token.h,TokenUser,info.data(),n,&n))return {};
    PSID sid=reinterpret_cast<TOKEN_USER*>(info.data())->User.Sid;
    std::vector<BYTE> out(GetLengthSid(sid));
    if(!CopySid(static_cast<DWORD>(out.size()),out.data(),sid))return {};
    return out;
}
DWORD tcpOwner(DWORD a,USHORT p,DWORD b,USHORT q){
    thread_local std::vector<BYTE> rows(16384);
    for(int i=0;i<4;i++){
        DWORD n=static_cast<DWORD>(rows.size());
        auto rc=GetExtendedTcpTable(rows.data(),&n,FALSE,AF_INET,TCP_TABLE_OWNER_PID_CONNECTIONS,0);
        if(rc==ERROR_INSUFFICIENT_BUFFER && n<=16*1024*1024){rows.resize(n+4096);continue;}
        if(rc!=NO_ERROR)break;
        auto table=reinterpret_cast<MIB_TCPTABLE_OWNER_PID*>(rows.data());
        for(DWORD k=0;k<table->dwNumEntries;k++){
            const auto& t=table->table[k];
            if(t.dwLocalAddr==a && t.dwRemoteAddr==b && t.dwLocalPort==p && t.dwRemotePort==q &&
               (t.dwState==MIB_TCP_STATE_SYN_SENT || t.dwState==MIB_TCP_STATE_ESTAB))return t.dwOwningPid;
        }
        break;
    }
    return 0;
}
int authorized(DWORD pid){
    if(!pid || pid==GetCurrentProcessId())return 0;
    Kernel process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,FALSE,pid));
    WCHAR path[2048];DWORD n=ARRAYSIZE(path);
    if(!process.h || !QueryFullProcessImageNameW(process.h,0,path,&n))return 0;
    const auto slash=wcsrchr(path,L'\\');
    if(!slash)return 0;
    int app=!_wcsicmp(slash+1,L"Skydive.exe")?Sky:
             !_wcsicmp(slash+1,L"ChatGPT Meetings.exe")?Meet:0;
    if(!app)return 0;
    if(app==Sky){
        wchar_t family[PACKAGE_FAMILY_NAME_MAX_LENGTH]{};
        UINT32 length=ARRAYSIZE(family);
        if(GetPackageFamilyName(process.h,&length,family)!=ERROR_SUCCESS ||
           _wcsicmp(family,L"OpenAI.Codex_2p2nqsd0c76g0")) return 0;
    }
    // One cache entry per verified, live process. A recycled PID never hits it.
    struct Cache { Kernel process;DWORD id{}; };
    static Cache cache[2];
    auto& last=cache[app-1];
    if(last.id==pid && last.process.h && WaitForSingleObject(last.process.h,0)==WAIT_TIMEOUT)return app;
    DWORD session,own;
    Kernel file(CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr));
    auto sid=userSid(process.h);
    if(!ProcessIdToSessionId(pid,&session) || !ProcessIdToSessionId(GetCurrentProcessId(),&own) ||
       session!=own || sid.empty() || sid!=userSid(GetCurrentProcess()) ||
       !matches(file.h,app==Sky?SkyHash:MeetHash) || WaitForSingleObject(process.h,0)!=WAIT_TIMEOUT){
        return 0;
    }
    std::swap(process.h,last.process.h);last.id=pid;
    return app;
}
} // namespace route::relay
