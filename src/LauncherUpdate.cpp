// SPDX-License-Identifier: GPL-3.0-only
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "UpdateRuntime.h"
#include "DeploymentDiscovery.h"
#include "Localization.h"
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Data.Xml.Dom.h>
#include <winrt/Windows.UI.Notifications.h>
#include <thread>

#ifdef LAUNCHER_TOML_REPAIR
extern "C" size_t repair_mcp(const wchar_t*,size_t,const char*,size_t,const char*,size_t,BYTE*,size_t);
#endif

namespace updates {
namespace {
std::wstring PathVariable(PCWSTR key) {
    const auto size=GetEnvironmentVariableW(key,nullptr,0);
    if (!size && GetLastError()==ERROR_ENVVAR_NOT_FOUND) return {};
    Require(size && size<=32768);
    std::wstring value(size,L'\0');
    const auto written=GetEnvironmentVariableW(key,value.data(),size);
    Require(written+1==size);
    value.resize(written);
    return value;
}
bool RepairTools(const setup::Paths& paths) {
#ifdef LAUNCHER_TOML_REPAIR
    const auto dir=PathVariable(L"CODEX_HOME");
    if (!dir.empty() && !companions::LocalPath(dir.c_str())) return false;
    const auto home=dir.empty()?automation::ParentPath(paths.codexEnvFile):automation::FullPath(dir);
    if (home.empty() || !companions::LocalPath(home.c_str())) return false;
    const auto path=setup::Join(home,L"config.toml");
    const auto receipt=path+L".launcher-owner";
    automation::CheckPlainPath(receipt);
    if (GetFileAttributesW(receipt.c_str())==INVALID_FILE_ATTRIBUTES)
        return GetLastError()==ERROR_FILE_NOT_FOUND || GetLastError()==ERROR_PATH_NOT_FOUND;
    automation::UserLock lock;
    if (lock.Acquire(path,50)) return false;
    automation::Handle pin(CreateFileW(receipt.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if (!pin) return false;
    const auto header=automation::ReadBytes(receipt,256);
    if (header=="launcher-disabled") return true;
    automation::CheckPlainPath(path);
    const auto input=automation::ReadBytes(path,1024*1024);
    std::vector<BYTE> output(1024*1024);
    const auto n=repair_mcp(home.data(),home.size(),input.data(),input.size(),header.data(),header.size(),
        output.data(),output.size());
    if (!n || n>output.size()) return false;
    output.resize(n);
    if (input.size()==n && !memcmp(input.data(),output.data(),n)) return true;
    return static_cast<bool>(setup::ReplaceCodexConfig(path,{input.begin(),input.end()},output,L"",nullptr));
#else
    (void)paths;
    return true;
#endif
}
int Repair(ULONGLONG stamp) {
    const auto start=GetTickCount64();
    setup::Paths paths;
    automation::UserLock lock;
    if (!setup::GetPaths(paths) || lock.Acquire(paths.settingsLink,50)) return 1;
    const auto previous=ReadTime(L"Desktop");
    if (!previous || previous==stamp) return 0;
    bool ok=false;
    try {
        setup::Loaded old;
        ok=setup::Load(paths,old) && old.hasSettings && old.validArguments && old.deployed;
        if (ok && ReadTime(L"Environment")) {
            const auto env=Read(L"Managed");
            ok=env.At(L"hash").String()==setup::programs::Sha256(automation::ReadBytes(paths.settingsLink)) &&
                setup::RestoreManagedEnv(paths,old.options);
        }
    } catch (...) {ok=false;}
    try {ok=GetTickCount64()-start<1100 && RepairTools(paths) && ok;} catch (...) {ok=false;}
    if (ok) SetTime(L"Desktop",stamp);
    SetTime(L"RepairRetry",ok?0:Now()+300);
    SetTime(L"RepairFailed",ok?0:1);
    return ok?0:1;
}
bool Toast(const Recommendation& choice) {
    namespace w=winrt::Windows::UI::Notifications;
    constexpr wchar_t app[]=L"Community.ChatGPTLauncher.Updates";
    const auto key=std::wstring(L"Software\\Classes\\AppUserModelId\\")+app;
    constexpr wchar_t display[]=L"ChatGPT Launcher";
    if (RegSetKeyValueW(HKEY_CURRENT_USER,key.c_str(),L"DisplayName",REG_SZ,display,sizeof(display))) return false;
    const auto notifier=w::ToastNotificationManager::CreateToastNotifier(app);
    if (notifier.Setting()!=w::NotificationSetting::Enabled) return false;
    winrt::Windows::Data::Xml::Dom::XmlDocument xml;
    xml.LoadXml(L"<toast activationType=\"protocol\" launch=\""+Link(choice.tag)+
        L"\"><visual><binding template=\"ToastGeneric\"><text>ChatGPT Launcher</text><text/></binding></visual></toast>");
    xml.GetElementsByTagName(L"text").Item(1).InnerText(l10n::Format(choice.important ?
        "ui.update.important" : "ui.update.available",{{"tag",choice.tag}}));
    w::ToastNotification toast(xml);
    toast.Tag(L"updates");
    notifier.Show(toast);
    return true;
}
int CheckInstalled() {
    Require(Env(L"CGL_ENTRY_ID")==CheckerId && Env(L"CGL_CHAIN_PROTOCOL")==L"1");
    automation::UserLock instance;
    if (instance.Acquire(L"ChatGPTLauncher.CheckUpdates",0)) return 0;
    const auto file=PathVariable(L"CGL_CONTEXT_FILE");
    Require(!file.empty() && companions::LocalPath(file.c_str()));
    automation::CheckPlainPath(file);
    const auto payload=automation::ParseJson(automation::ReadBytes(file));
    Require(payload.At(L"entry").At(L"id").String()==CheckerId &&
        payload.At(L"runId").String()==Env(L"CGL_RUN_ID") && payload.At(L"chatgpt").At(L"processCreated").Bool());
    const auto& config=payload.At(L"input").At(L"config");
    const auto& channel=config.At(L"channel").String(12);
    const auto& hours=config.At(L"hours").String(3);
    Require(channel==L"important" || channel==L"stable" || channel==L"preview");
    Require(hours==L"0" || hours==L"6" || hours==L"12" || hours==L"24" || hours==L"72" || hours==L"168");
    const auto now=Now();
    if (!Due(now,ReadTime(L"Last"),ReadTime(L"Retry"),static_cast<unsigned>(std::stoul(hours)))) return 0;
    const auto version=automation::ReadAppVersion(payload.At(L"launcher").At(L"path").String(),true);
    Require(!version.empty());
    try {
        const auto until=Time(Read(L"Rate"),L"until");
        if (until>now && until-now<=86400) { SetTime(L"Retry",until); return 0; }
        api::Transport get(4500);
        const auto choice=Check(get,version,channel==L"preview",channel==L"important");
        SetTime(L"Last",now); SetTime(L"Retry",0); SetTime(L"Failures",0);
        const auto delivered=L"Delivered."+choice.tag;
        if (Notify(choice.important,choice.tag,ReadTime(delivered.c_str())?choice.tag:L"")) {
            bool shown=false;
            try {shown=Toast(choice);} catch (...) {}
            if (shown && !choice.important) SetTime(delivered.c_str(),now);
        }
    } catch (...) {
        const auto failures=(std::min)(ReadTime(L"Failures"),6ULL);
        const auto limit=(api::Transport::RetryMs()+999)/1000;
        if (limit) {
            auto data=Json::Object(); data[L"until"]=Json::Number(Now()+limit);
            Write(L"Rate",data);
        }
        const auto delay=(std::max)(60ULL<<failures,limit);
        SetTime(L"Retry",Now()+delay); SetTime(L"Failures",failures+1);
    }
    return 0;
}
}
}
int wmain(int argc,wchar_t** argv) try {
    if (!SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32)) return 2;
    TOKEN_ELEVATION e{}; DWORD n=0;
    if (!GetTokenInformation(GetCurrentProcessToken(),TokenElevation,&e,sizeof(e),&n) || e.TokenIsElevated) return 2;
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
    if (argc==3 && !wcscmp(argv[1],L"--repair")) {
        const auto stamp=std::stoull(argv[2]);
        if (stamp<2 || std::to_wstring(stamp)!=argv[2]) return 2;
        return updates::Repair(stamp);
    }
    if (argc!=2 || wcscmp(argv[1],L"--check")) return 2;
    // WinHTTP synchronous resolver calls can exceed the per-request timeout.
    // This one-shot process owns no writes to user configuration in check mode.
    automation::Handle done(CreateEventW(nullptr,TRUE,FALSE,nullptr));
    if (!done) return 2;
    std::thread timer([event=done.value] {
        if (WaitForSingleObject(event,5000)==WAIT_TIMEOUT) {
            updates::SetTime(L"Retry",updates::Now()+300);
            updates::SetTime(L"Failures",1);
            ExitProcess(0);
        }
    });
    int code=2;
    try {code=updates::CheckInstalled();} catch (...) {}
    SetEvent(done.value); timer.join();
    return code;
} catch (...) {return 2;}
