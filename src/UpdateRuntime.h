// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "UpdateCheck.h"
#include "AppVersion.h"
#include "UpdateSchedule.h"
#include <tlhelp32.h>

namespace updates {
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
// A larger preview version alone never proves that a stable fix was included.
inline std::wstring PreviewFix(const std::wstring& installed,std::string_view policy) try {
    const auto doc=automation::ParseJson(policy,2048);
    doc.Fields({L"tag",L"level",L"latestImportant"});
    if (doc.At(L"tag").String(128)!=L"v"+installed || doc.At(L"level").String()!=L"preview") return {};
    const auto& fix=doc.At(L"latestImportant").String(128);
    if (fix.empty()) return {};
    const Version current(installed);
    const auto previous=FromTag(fix);
    return !current.Stable() && previous.Stable() && previous.Compare(current)<0 ? fix : L"";
} catch (const automation::Invalid&) { return {}; }
inline std::wstring IncludedFix(const std::wstring& installed) {
    if (installed.find(L'-')==installed.npos) return {};
    return PreviewFix(installed,ResourceBytes(nullptr,116,2048));
}
inline bool Reuse(const Json& cache,ULONGLONG now,const std::wstring& scope) {
    const auto last=Time(cache,L"checked");
    return last && now>=last && now-last<600 && cache.Has(L"scope") && cache.At(L"scope").type==Json::Type::String && cache.At(L"scope").text==scope &&
        cache.Has(L"tag") && cache.At(L"tag").type==Json::Type::String &&
        cache.Has(L"important") && cache.At(L"important").type==Json::Type::Boolean;
}
// A malformed previous reply is a miss, not a reason to delay the next check.
inline bool CachedChoice(const Json& cache,ULONGLONG now,const std::wstring& scope,
                         const std::wstring& installed,bool preview,Recommendation& choice) try {
    if (!Reuse(cache,now,scope)) return false;
    const auto& tag=cache.At(L"tag").String(128);
    const bool important=cache.At(L"important").Bool();
    if (tag.empty()) { choice={}; return !important; }
    const auto version=FromTag(tag);
    if ((!version.Stable() && (!preview || important)) || version.Compare(Version(installed))<=0) return false;
    choice={tag,important};
    return true;
} catch (const automation::Invalid&) { return false; }
inline Json Query(const Json& request,const std::atomic<bool>* stop=nullptr) {
    request.Fields({L"preview",L"manual"});
    auto result=Json::Object();
    const bool manual=request.At(L"manual").Bool();
    const auto prefs=request.Has(L"preview") ? Json::Object() : Read(L"Preference");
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
    const std::wstring installed=L"" APP_RELEASE_VERSION;
    const auto fix=IncludedFix(installed);
    const auto scope=setup::programs::Sha256(automation::Utf8(installed+L":"+fix+(preview?L":1:":L":0:")+branch));
    Require(scope.size()==64);
    try {
        Recommendation candidate;
        if (manual || !CachedChoice(Read(L"Setup"),now,scope,installed,preview,candidate)) {
            const auto until=Time(Read(L"Rate"),L"until");
            if (until>now && until-now<=86400) {
                result[L"status"]=Json(L"limit");
                return result;
            }
            api::Transport get(10000,stop);
            static PolicyCache policies;
            candidate=Check(get,installed,preview,false,branch,fix,&policies);
            Require(!stop || !stop->load());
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
