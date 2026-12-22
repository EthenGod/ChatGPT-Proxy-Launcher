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

enum class Match { Unavailable, Different, Exact };
Match matchFile(HANDLE file,LONGLONG expected,const char* hex){
    LARGE_INTEGER length{};
    if(!file || file==INVALID_HANDLE_VALUE || !GetFileSizeEx(file,&length))return Match::Unavailable;
    if(length.QuadPart!=expected || expected<=0)return Match::Different;
    BCRYPT_HASH_HANDLE ctx{};
    if(BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE,&ctx,nullptr,0,nullptr,0,0)<0)return Match::Unavailable;
    UCHAR data[8192], digest[32];DWORD n;
    while(expected>0){
        const auto want=static_cast<DWORD>(std::min<LONGLONG>(expected,sizeof(data)));
        if(!ReadFile(file,data,want,&n,nullptr) || n!=want || BCryptHashData(ctx,data,n,0)<0)break;
        expected-=n;
    }
    const bool good=!expected && BCryptFinishHash(ctx,digest,32,0)>=0;
    BCryptDestroyHash(ctx);
    if(!good)return Match::Unavailable;
    const char* digits="0123456789ABCDEF";
    for(int i=0;i<32;i++)
        if(hex[i*2]!=digits[digest[i]>>4] || hex[i*2+1]!=digits[digest[i]&15])return Match::Different;
    return Match::Exact;
}
// Only the packet dispatcher owns this cache. A live process handle pins the
// identity checked on the first packet. A PID alone is never sufficient.
struct ProcessPin {
    Kernel process;
    DWORD id{};
    bool live(DWORD pid) const {
        return id==pid && process.h && process.h!=INVALID_HANDLE_VALUE &&
               WaitForSingleObject(process.h,0)==WAIT_TIMEOUT;
    }
    bool copyForWait(DWORD pid,Kernel& out) const {
        HANDLE handle{};
        if(out.h || !live(pid) || !DuplicateHandle(GetCurrentProcess(),process.h,
           GetCurrentProcess(),&handle,SYNCHRONIZE,FALSE,0))return false;
        out.h=handle;
        return true;
    }
    void take(DWORD pid,Kernel& handle) {
        std::swap(process.h,handle.h);
        id=pid;
    }
};
struct TargetCache {
    ProcessPin approved[2],mismatch[2],other[4];
    unsigned next{};
    int classify(DWORD pid);
    int authorized(DWORD pid) {
        return pid && pid!=GetCurrentProcessId() ? classify(pid) : 0;
    }
};
int TargetCache::classify(DWORD pid){
    if(approved[Sky-1].live(pid))return Sky;
    if(approved[Meet-1].live(pid))return Meet;
    for(const auto& pin:mismatch)if(pin.live(pid))return 0;
    for(const auto& pin:other)if(pin.live(pid))return 0;
    Kernel process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,FALSE,pid));
    WCHAR path[2048];DWORD n=ARRAYSIZE(path);
    if(!process.h || !QueryFullProcessImageNameW(process.h,0,path,&n))return 0;
    const auto slash=wcsrchr(path,L'\\');
    if(!slash)return 0;
    int app=!_wcsicmp(slash+1,L"Skydive.exe")?Sky:
             !_wcsicmp(slash+1,L"ChatGPT Meetings.exe")?Meet:0;
    if(!app){
        other[next++ % std::size(other)].take(pid,process);
        return 0;
    }
    if(app==Sky){
        wchar_t family[PACKAGE_FAMILY_NAME_MAX_LENGTH]{};
        UINT32 length=ARRAYSIZE(family);
        if(GetPackageFamilyName(process.h,&length,family)!=ERROR_SUCCESS ||
           _wcsicmp(family,L"OpenAI.Codex_2p2nqsd0c76g0")) return 0;
    }
    if(!InSession(pid) || !SameUser(process.h))return 0;
    Kernel file(CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr));
    const auto match=app==Sky ? matchFile(file.h,SkySize,SkyHash) : matchFile(file.h,MeetSize,MeetHash);
    // Never retain a transient open/read failure. Only a complete negative
    // decision can skip the next image check. It cannot authorize a flow.
    if(match==Match::Different)mismatch[app-1].take(pid,process);
    if(match!=Match::Exact || WaitForSingleObject(process.h,0)!=WAIT_TIMEOUT)return 0;
    approved[app-1].take(pid,process);
    return app;
}
} // namespace route::relay
