// SPDX-License-Identifier: GPL-3.0-only
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "UpdateRuntime.h"
#include "DeploymentDiscovery.h"
#include "Localization.h"
#include <atomic>
#include <optional>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Data.Xml.Dom.h>
#include <winrt/Windows.UI.Notifications.h>

#ifdef LAUNCHER_TOML_REPAIR
#include "UpdateRepair.h"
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
    if (automation::CheckPlainPath(receipt)==INVALID_FILE_ATTRIBUTES) return true;
    automation::UserLock lock;
    if (lock.Acquire(path,50)) return false;
    automation::Handle pin;
    const auto header=automation::ReadLockedBytes(receipt,pin,256);
    if (header=="launcher-disabled") return true;
    const auto input=automation::ReadBytes(path,repair::Limit);
    std::vector<BYTE> output;
    if (!repair::Plan(home,input,header,output)) return false;
    if (output.empty()) return true;
    const std::string_view bytes(reinterpret_cast<const char*>(output.data()),output.size());
    return static_cast<bool>(setup::ReplaceCodexConfig(path,input,bytes,L"",std::nullopt));
#else
    (void)paths;
    return true;
#endif
}
int Repair(ULONGLONG stamp) {
    const auto start=GetTickCount64();
    setup::Paths paths;
    automation::UserLock lock;
    if (!setup::GetRepairPaths(paths) || lock.Acquire(paths.settingsLink,50)) return 1;
    // A second launcher can have dispatched us before the first repair
    // recorded success or a retry delay. Recheck both while holding the lock.
    if (!RepairDue(stamp, ReadTime)) return 0;
    bool ok=true;
    try {
        if (ReadTime(L"Environment")) {
            const auto env=Read(L"Managed");
            const auto& digest=env.At(L"hash").String(64);
            Require(digest.size()==64);
            const auto link=automation::ReadBytes(paths.settingsLink);
            ok=digest==setup::programs::Sha256(link) && setup::RestoreSavedEnv(paths,link);
        }
    } catch (...) {ok=false;}
    try {ok=GetTickCount64()-start<1100 && RepairTools(paths) && ok;} catch (...) {ok=false;}
    if (ok) ok=SetTime(L"Desktop",stamp);
    SetTime(L"RepairRetry",ok?0:Now()+300);
    SetTime(L"RepairFailed",ok?0:1);
    return ok?0:1;
}
bool Toast(const Recommendation& choice) {
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
    namespace w=winrt::Windows::UI::Notifications;
    constexpr wchar_t app[]=L"Community.ChatGPTLauncher.Updates";
    const auto key=std::wstring(L"Software\\Classes\\AppUserModelId\\")+app;
    constexpr wchar_t display[]=L"ChatGPT Launcher";
    if (RegSetKeyValueW(HKEY_CURRENT_USER,key.c_str(),L"DisplayName",REG_SZ,display,sizeof(display))) return false;
    const auto notifier=w::ToastNotificationManager::CreateToastNotifier(app);
    if (notifier.Setting()!=w::NotificationSetting::Enabled) return false;
    l10n::Initialize();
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
void NotifyAvailable(const Recommendation& choice,ULONGLONG now) {
    if (choice.tag.empty()) return;
    const auto delivered=L"Delivered."+choice.tag;
    const bool deliveredBefore=!choice.important && ReadTime(delivered.c_str())!=0;
    if (!Notify(choice.important,choice.tag,deliveredBefore?choice.tag:L"")) return;
    try {
        if (Toast(choice) && !choice.important) SetTime(delivered.c_str(),now);
    } catch (...) { /* A disabled or unavailable notifier is not a network failure. */ }
}
void CheckFailed(ULONGLONG now,bool expired,const RateWriter& rate) noexcept {
    CheckAttempt::Failure(now,ReadTime(L"Failures"),api::Transport::RetryMs(),expired,SetTime,
        [&](ULONGLONG until) noexcept { rate.Set(until); });
}
int CheckInstalled() {
    const CheckAttempt attempt{GetTickCount64()};
    Require(Env(L"CGL_ENTRY_ID")==CheckerId && Env(L"CGL_CHAIN_PROTOCOL")==L"1");
    automation::UserLock instance;
    const auto lock=instance.Acquire(L"ChatGPTLauncher.CheckUpdates",0);
    if (lock) return lock==ERROR_BUSY ? 0 : 2;
    // Even opening a local context can stall. Arm before any file I/O
    // while the instance lock is held. An unvalidated attempt may exit
    // but must not change retry state for an unrelated or future check.
    RateWriter rate;
    std::atomic<const RateWriter*> active{nullptr};
    const auto budget=attempt.Remaining(GetTickCount64());
    if (!budget) return 0;
    CheckDeadline timer([](PTP_CALLBACK_INSTANCE, void* context, PTP_TIMER) noexcept {
        const auto writer=static_cast<std::atomic<const RateWriter*>*>(context)->load(std::memory_order_acquire);
        if (writer) CheckFailed(Now(),true,*writer);
        ExitProcess(0);
    },&active,budget);
    if (!timer) return 2;
    // Keep just the validated schedule and version while waiting for the network.
    Schedule schedule{};
    ULONGLONG now=0;
    std::wstring version;
    const auto timedOut=[&](ULONGLONG time) noexcept { CheckFailed(time,true,rate); };
    {
        const auto file=PathVariable(L"CGL_CONTEXT_FILE");
        Require(!file.empty() && companions::LocalPath(file.c_str()));
        automation::Handle context;
        const auto payload=automation::ParseJson(automation::ReadLockedBytes(file,context));
        context.Reset(); // The launcher may already be reclaiming a timed-out context.
        Require(payload.At(L"entry").At(L"id").String()==CheckerId &&
            payload.At(L"runId").String()==Env(L"CGL_RUN_ID") && payload.At(L"chatgpt").At(L"processCreated").Bool());
        schedule=ParseSchedule(payload.At(L"input").At(L"config"));
        now=Now();
        if (!Scheduled(schedule,now,ReadTime)) return 0;
        const auto until=RateUntil();
        if (Backoff(now,until)) { SetTime(L"Retry",until); return 0; }
        const auto& image=payload.At(L"launcher").At(L"path").String();
        Require(!image.empty());
        if (rate.Open()) {
            active.store(&rate,std::memory_order_release);
            if (!attempt.Remaining(GetTickCount64())) { timer.Stop(); timedOut(Now()); return 0; }
            try { version=automation::ReadAppVersion(image,true); }
            catch (...) { /* Treat failed version I/O like an unreadable image. */ }
        }
    }
    try {
        Require(!version.empty());
        if (const auto remaining=attempt.Remaining(GetTickCount64())) {
            api::Transport get((std::min)(remaining,4500UL));
            NotifyAvailable(Check(get,version,schedule.preview,schedule.important,{},IncludedFix(version)),now);
        }
        // Drain the callback before either result is recorded and while the
        // instance lock is still held. Never mark a stalled notification done.
        timer.Stop();
        attempt.Finish(schedule,GetTickCount64(),Now(),SetTime,timedOut);
    } catch (...) {
        timer.Stop();
        CheckFailed(Now(),!attempt.Remaining(GetTickCount64()),rate);
        if (version.empty()) return 2;
    }
    return 0;
}
}
}
int wmain(int argc,wchar_t** argv) try {
    if (!SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32)) return 2;
    TOKEN_ELEVATION e{}; DWORD n=0;
    if (!GetTokenInformation(GetCurrentProcessToken(),TokenElevation,&e,sizeof(e),&n) || n!=sizeof(e) || e.TokenIsElevated) return 2;
    if (argc==3 && !wcscmp(argv[1],L"--repair")) {
        const auto stamp=std::stoull(argv[2]);
        if (stamp<2 || std::to_wstring(stamp)!=argv[2]) return 2;
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        return updates::Repair(stamp);
    }
    if (argc!=2 || wcscmp(argv[1],L"--check")) return 2;
    return updates::CheckInstalled();
} catch (...) {return 2;}
