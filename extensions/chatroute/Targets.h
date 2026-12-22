// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "Endpoints.h"
#include "TargetPins.h"
#include "TargetFiles.h"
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
    const StoreImage* update=nullptr;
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
    bool signedUpdate=false;
    if(app==Sky){
        wchar_t family[PACKAGE_FAMILY_NAME_MAX_LENGTH]{};
        UINT32 length=ARRAYSIZE(family);
        if(GetPackageFamilyName(process.h,&length,family)!=ERROR_SUCCESS ||
           _wcsicmp(family,skyFamily)) return 0;
        if(update && update->size>0 && update->path==path){
            wchar_t full[PACKAGE_FULL_NAME_MAX_LENGTH+1]{};
            length=ARRAYSIZE(full);
            if(GetPackageFullName(process.h,&length,full)!=ERROR_SUCCESS ||
               !update->matches(full,path))return 0;
            signedUpdate=true;
        }
    }
    if(!InSession(pid) || !SameUser(process.h))return 0;
    Kernel file(CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr));
    const auto match=signedUpdate ? matchFile(file.h,update->size,update->hash) :
        app==Sky ? matchFile(file.h,SkySize,SkyHash) : matchFile(file.h,MeetSize,MeetHash);
    // Never retain a transient open/read failure. Only a complete negative
    // decision can skip the next image check. It cannot authorize a flow.
    if(match==Match::Different)mismatch[app-1].take(pid,process);
    if(match!=Match::Exact || WaitForSingleObject(process.h,0)!=WAIT_TIMEOUT)return 0;
    approved[app-1].take(pid,process);
    return app;
}
} // namespace route::relay
