// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "../../src/AutomationIO.h"
#include "UdpPolicy.h"
#include <objbase.h>

namespace route {
enum class RestartStatus { Ready, Inactive, Failed };
// Caller pins the trusted controller and DLL until acknowledgement. The unprivileged
// controller keeps running after it signals readiness. Never inherit setup handles.
inline RestartStatus RestartController(const std::wstring& image, USHORT port, bool rtc, bool quic,
    const std::wstring& policy = {}) {
    if (!ValidUdpPolicy(policy)) return RestartStatus::Failed;
    TOKEN_ELEVATION elevation{};
    DWORD size=0;
    if (!GetTokenInformation(GetCurrentProcessToken(),TokenElevation,&elevation,sizeof(elevation),&size) ||
        size!=sizeof(elevation) || elevation.TokenIsElevated) return RestartStatus::Failed;
    GUID id{};
    wchar_t token[40]{};
    if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id,token,40)) return RestartStatus::Failed;
    const auto eventName=std::wstring(L"Local\\ChatRoute.restart.")+token;
    automation::Handle ready(CreateEventW(nullptr,TRUE,FALSE,eventName.c_str()));
    if (!ready || GetLastError()==ERROR_ALREADY_EXISTS) return RestartStatus::Failed;
    auto cmd=automation::Quote(image)+L" --restart "+std::to_wstring(port)+(rtc?L" 1":L" 0")+(quic?L" 1 ":L" 0 ")+token;
    if (!policy.empty()) cmd+=L" "+policy;
    const auto dir=automation::ParentPath(image);
    STARTUPINFOW si{}; si.cb=sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(image.c_str(),cmd.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,dir.c_str(),&si,&pi))
        return RestartStatus::Failed;
    automation::Handle thread(pi.hThread), process(pi.hProcess);
    const HANDLE handles[]={process.value,ready.value};
    const auto wake=WaitForMultipleObjects(2,handles,FALSE,policy.empty()?40000:51000);
    if (wake==WAIT_OBJECT_0+1 && WaitForSingleObject(process.value,0)==WAIT_TIMEOUT) return RestartStatus::Ready;
    DWORD code=0;
    return wake==WAIT_OBJECT_0 && GetExitCodeProcess(process.value,&code) && code==3 ?
        RestartStatus::Inactive : RestartStatus::Failed;
}
}
