// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "UpdateCheck.h"
#include "AppVersion.h"
#include <tlhelp32.h>

namespace updates {
inline constexpr wchar_t SettingsKey[]=L"Software\\ChatGPTLauncher\\Updates";
inline ULONGLONG Now() {
    FILETIME t{}; GetSystemTimeAsFileTime(&t);
    return ((static_cast<ULONGLONG>(t.dwHighDateTime)<<32)|t.dwLowDateTime)/10000000;
}
inline Json Read(const wchar_t* name) {
    char bytes[4096]; DWORD n=sizeof(bytes);
    if (RegGetValueW(HKEY_CURRENT_USER,SettingsKey,name,RRF_RT_REG_BINARY,nullptr,bytes,&n)!=ERROR_SUCCESS)
        return Json::Object();
    try {
        auto json=automation::ParseJson({bytes,n});
        if (json.type==Json::Type::Object) return json;
    } catch (const automation::Invalid&) {}
    return Json::Object();
}
inline bool Write(const wchar_t* name,const Json& value) {
    const auto bytes=automation::WriteJson(value);
    return bytes.size()<=4096 && RegSetKeyValueW(HKEY_CURRENT_USER,SettingsKey,name,REG_BINARY,
        bytes.data(),static_cast<DWORD>(bytes.size()))==ERROR_SUCCESS;
}
inline ULONGLONG Time(const Json& data,PCWSTR key) noexcept {
    try { return static_cast<ULONGLONG>(data.At(key).Integer(0,LLONG_MAX)); }
    catch (...) { return 0; }
}
inline std::wstring Env(PCWSTR key) {
    wchar_t value[257]{};
    const auto n=GetEnvironmentVariableW(key,value,ARRAYSIZE(value));
    return n>=ARRAYSIZE(value)?L" ":value;
}
inline bool PowerShell() {
    if (Env(L"CGL_SETUP_ORIGIN")==L"PowerShell") return true;
    automation::Handle list(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0));
    PROCESSENTRY32W e{}; e.dwSize=sizeof(e);
    DWORD parent=0;
    if (!list || !Process32FirstW(list.value,&e)) return false;
    do { if(e.th32ProcessID==GetCurrentProcessId()) { parent=e.th32ParentProcessID; break; } }
    while(Process32NextW(list.value,&e));
    if (!parent || !Process32FirstW(list.value,&e)) return false;
    do { if(e.th32ProcessID==parent) return !_wcsicmp(e.szExeFile,L"pwsh.exe") || !_wcsicmp(e.szExeFile,L"powershell.exe"); }
    while(Process32NextW(list.value,&e));
    return false;
}
inline bool Reuse(const Json& cache,ULONGLONG now,const std::wstring& scope) {
    const auto last=Time(cache,L"checked");
    return last && now>=last && now-last<600 && cache.Has(L"scope") && cache.At(L"scope").text==scope &&
        cache.Has(L"tag") && cache.At(L"tag").type==Json::Type::String &&
        cache.Has(L"important") && cache.At(L"important").type==Json::Type::Boolean;
}
inline Json Query(const Json& request) {
    request.Fields({L"preview",L"manual"});
    auto result=Json::Object();
    const bool manual=request.At(L"manual").Bool();
    const auto prefs=Read(L"Preference");
    const auto script=Env(L"CGL_SETUP_ORIGIN")==L"PowerShell";
    const auto branch=script ? Env(L"CGL_SETUP_BRANCH") : L"";
    const bool preview=request.Has(L"preview") ? request.At(L"preview").Bool() :
        prefs.Has(L"preview") ? prefs.At(L"preview").boolean : script && Env(L"CGL_SETUP_CHANNEL")==L"Preview";
    result[L"preview"]=Json(preview);
    if (request.Has(L"preview")) {
        auto change=Json::Object(); change[L"preview"]=Json(preview);
        Write(L"Preference",change);
    }
    const auto now=Now();
    const auto cache=Read(L"Setup");
    const auto scope=setup::programs::Sha256(automation::Utf8(std::wstring(L"" APP_RELEASE_VERSION)+(preview?L":1:":L":0:")+branch));
    Require(scope.size()==64);
    try {
        const auto until=Time(Read(L"Rate"),L"until");
        Recommendation candidate;
        if (!manual && Reuse(cache,now,scope)) {
            candidate={cache.At(L"tag").String(128),cache.At(L"important").Bool()};
        } else {
            if (until>now && until-now<=86400) {
                result[L"status"]=Json(L"limit");
                return result;
            }
            api::Transport get(10000);
            candidate=Check(get,L"" APP_RELEASE_VERSION,preview,false,branch);
            auto data=Json::Object();
            data[L"scope"]=Json(scope); data[L"tag"]=Json(candidate.tag);
            data[L"important"]=Json(candidate.important); data[L"checked"]=Json::Number(now);
            Write(L"Setup",data);
        }
        if (!candidate.tag.empty()) {
            Require(FromTag(candidate.tag).Compare(Version(L"" APP_RELEASE_VERSION))>0);
            result[L"tag"]=Json(candidate.tag);
            if (PowerShell()) result[L"command"]=Json(Script(candidate.tag,branch));
        }
        result[L"status"]=Json(candidate.tag.empty()?L"ok":candidate.important?L"important":L"available");
    } catch (...) {
        const auto delay=api::Transport::RetryMs();
        if (delay) {
            auto data=Json::Object();
            data[L"until"]=Json::Number(Now()+(delay+999)/1000);
            Write(L"Rate",data);
        }
        result[L"status"]=Json(delay?L"limit":L"failed");
    }
    return result;
}
}
