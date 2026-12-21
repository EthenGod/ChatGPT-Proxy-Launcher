// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "Endpoints.h"
#include "TargetPins.h"
#include <bcrypt.h>
#include <appmodel.h>

namespace route::relay {
struct Kernel {
    HANDLE h{};
    explicit Kernel(HANDLE v=nullptr):h(v){}
    Kernel(const Kernel&)=delete;
    Kernel& operator=(const Kernel&)=delete;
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
// Only the packet dispatcher owns this cache. A live process handle pins the
// identity checked on the first packet. A PID alone is never sufficient.
struct VerifiedTarget {
    Kernel process;
    DWORD id{};
    bool live(DWORD pid) const {
        return id==pid && process.h && WaitForSingleObject(process.h,0)==WAIT_TIMEOUT;
    }
};
int authorized(DWORD pid){
    if(!pid || pid==GetCurrentProcessId())return 0;
    static VerifiedTarget cache[2];
    if(cache[Sky-1].live(pid))return Sky;
    if(cache[Meet-1].live(pid))return Meet;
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
    Kernel file(CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr));
    if(!InSession(pid) || !SameUser(process.h) ||
       !matches(file.h,app==Sky?SkyHash:MeetHash) || WaitForSingleObject(process.h,0)!=WAIT_TIMEOUT){
        return 0;
    }
    auto& last=cache[app-1];
    std::swap(process.h,last.process.h);last.id=pid;
    return app;
}
} // namespace route::relay
