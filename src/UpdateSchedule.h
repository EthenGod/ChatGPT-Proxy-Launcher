// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "AutomationIO.h"
#include "FileSha256.h"
#include <charconv>
#include <iterator>

namespace updates {
inline constexpr wchar_t CheckerId[]=L"io.github.ethengod.launcher-update";
inline constexpr wchar_t CheckerFile[]=L"ChatGPTLauncherUpdate.exe";
inline constexpr wchar_t SettingsKey[]=L"Software\\ChatGPTLauncher\\Updates";
using automation::Json;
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
inline ULONGLONG Now() {
    FILETIME t{}; GetSystemTimeAsFileTime(&t);
    return ((static_cast<ULONGLONG>(t.dwHighDateTime)<<32)|t.dwLowDateTime)/10000000;
}
inline ULONGLONG ReadTime(PCWSTR name) {
    ULONGLONG value{}; DWORD size=sizeof(value);
    return RegGetValueW(HKEY_CURRENT_USER,SettingsKey,name,RRF_RT_REG_QWORD,nullptr,&value,&size)==ERROR_SUCCESS
        && size==sizeof(value) ? value : 0;
}
inline bool SetTime(PCWSTR name,ULONGLONG value) {
    return RegSetKeyValueW(HKEY_CURRENT_USER,SettingsKey,name,REG_QWORD,&value,sizeof(value))==ERROR_SUCCESS;
}
inline ULONGLONG Time(const Json& data,PCWSTR key) noexcept {
    // No previous check or rate limit is the common case.
    if (data.object.empty()) return 0;
    try { return static_cast<ULONGLONG>(data.At(key).Integer(0,LLONG_MAX)); }
    catch (...) { return 0; }
}
// Same wire format as Write("Rate", ...). The deadline callback must not
// construct a JSON tree or depend on the heap of the stalled operation.
inline constexpr std::string_view RatePrefix="{\"until\":";
inline std::string_view RateBytes(ULONGLONG until, char (&bytes)[40]) noexcept {
    constexpr auto start=RatePrefix.size();
    static_assert(start+20+2<=sizeof(bytes));
    CopyMemory(bytes,RatePrefix.data(),start);
    auto end=std::to_chars(bytes+start,bytes+sizeof(bytes)-2,until).ptr;
    *end++='}';
    *end++='\n';
    return {bytes,static_cast<size_t>(end-bytes)};
}
inline ULONGLONG DecodeRate(std::string_view bytes) noexcept {
    if (bytes.size()<=RatePrefix.size()+2 || bytes.substr(0,RatePrefix.size())!=RatePrefix ||
        bytes.substr(bytes.size()-2)!="}\n") return 0;
    const auto first=bytes.data()+RatePrefix.size(), last=bytes.data()+bytes.size()-2;
    if (*first=='0') return 0;
    ULONGLONG until{};
    const auto result=std::from_chars(first,last,until);
    return result.ec==std::errc{} && result.ptr==last && until<=LLONG_MAX ? until : 0;
}
inline ULONGLONG RateUntil() noexcept {
    char bytes[40]; DWORD size=sizeof(bytes);
    return RegGetValueW(HKEY_CURRENT_USER,SettingsKey,L"Rate",RRF_RT_REG_BINARY,nullptr,bytes,&size)==ERROR_SUCCESS
        && size<=sizeof(bytes) ? DecodeRate({bytes,size}) : 0;
}
inline bool Backoff(ULONGLONG now,ULONGLONG until,ULONGLONG maximum=86400) {
    return until>now && until-now<=maximum;
}
// Both setup and the one-shot checker can receive a limit at the same time.
// Open before arming the watchdog. Only serialize the read/extend/write step.
struct RateWriter {
    automation::Handle gate;
    bool Open() noexcept try {
        if (!gate) automation::OpenUserMutex(L"UpdateRate",gate.value);
        return static_cast<bool>(gate);
    } catch (...) { return false; }
    template<class Load,class Save>
    bool Extend(ULONGLONG now,ULONGLONG until,Load load,Save save) const noexcept {
        if (!gate || !Backoff(now,until)) return false;
        const auto wait=WaitForSingleObject(gate.value,50);
        if (wait!=WAIT_OBJECT_0 && wait!=WAIT_ABANDONED) return false;
        const auto previous=load();
        const bool saved=(previous>=until && Backoff(now,previous)) || save(until);
        ReleaseMutex(gate.value);
        return saved;
    }
    bool Set(ULONGLONG until) const noexcept {
        return Extend(Now(),until,RateUntil,[](ULONGLONG deadline) noexcept {
            char buffer[40];
            const auto bytes=RateBytes(deadline,buffer);
            return RegSetKeyValueW(HKEY_CURRENT_USER,SettingsKey,L"Rate",REG_BINARY,
                bytes.data(),static_cast<DWORD>(bytes.size()))==ERROR_SUCCESS;
        });
    }
};
// The checker and the dispatcher must agree on the range and on the clock.
// Changing channel must not inherit the previous channel's successful check.
struct Schedule {
    PCWSTR last;
    unsigned hours;
    bool preview, important;
};
inline Schedule ParseSchedule(const Json& config) {
    const auto& channel=config.At(L"channel").String(12);
    const auto& interval=config.At(L"hours").String(3);
    const bool preview=channel==L"preview", important=channel==L"important";
    if (!preview && !important && channel!=L"stable") throw automation::Invalid("invalid-update-channel");
    if (interval!=L"0" && interval!=L"6" && interval!=L"12" && interval!=L"24" && interval!=L"72" && interval!=L"168")
        throw automation::Invalid("invalid-update-hours");
    return {preview ? L"Last.Preview" : important ? L"Last.Important" : L"Last.Stable",
        static_cast<unsigned>(std::stoul(interval)),preview,important};
}
inline bool Due(ULONGLONG now,ULONGLONG last,ULONGLONG retry,unsigned hours) {
    if (Backoff(now,retry)) return false;
    return !hours || !last || now<last || now-last>=3600ULL*hours;
}
template<class ReadClock>
bool Scheduled(const Schedule& schedule,ULONGLONG now,ReadClock readClock) {
    if (schedule.hours && !Due(now,readClock(schedule.last),0,schedule.hours)) return false;
    return !Backoff(now,readClock(L"Retry"));
}
// Avoid pinning or starting the helper when the configurator has already
// received a rate limit. The helper checks again immediately before networking.
template<class ReadClock,class ReadRate>
bool CheckDue(const Schedule& schedule,ULONGLONG now,ReadClock readClock,ReadRate readRate) {
    return Scheduled(schedule,now,readClock) && !Backoff(now,readRate());
}
inline bool CheckDue(const Schedule& schedule,ULONGLONG now) {
    return CheckDue(schedule,now,ReadTime,RateUntil);
}
// Charge context validation and lock acquisition to the same budget. An
// overdue timer may still be queued when it is cancelled, so check elapsed
// time again before advancing the successful check timestamp.
struct CheckAttempt {
    static constexpr DWORD Budget = 5000;
    ULONGLONG started;
    DWORD Remaining(ULONGLONG tick) const noexcept {
        const auto elapsed = tick - started;
        return elapsed < Budget ? Budget - static_cast<DWORD>(elapsed) : 0;
    }
    // A parallel request can already have received a rate limit before
    // another request times out. Never shorten that limit to five minutes.
    template<class Save, class SaveRate>
    static void Failure(ULONGLONG now, ULONGLONG previous, ULONGLONG retryMs, bool expired, Save save, SaveRate saveRate) {
        const auto failures=(std::min)(previous,6ULL);
        const auto limit=((std::min)(retryMs,86400000ULL)+999)/1000;
        auto delay=(std::max)(60ULL<<failures,limit);
        if (expired) delay=(std::max)(delay,300ULL);
        save(L"Retry",now+delay);
        save(L"Failures",failures+1);
        if (limit) saveRate(now+limit);
    }
    template<class Save, class Timeout>
    void Finish(const Schedule& schedule, ULONGLONG tick, ULONGLONG now, Save save, Timeout timeout) const {
        if (!Remaining(tick)) return timeout(now);
        save(schedule.last, now);
        save(L"Last", now);
        save(L"Retry", 0);
        save(L"Failures", 0);
    }
};
// Only the one-shot update process needs this watchdog. Do not create a
// dedicated thread just to wait. The callback and its context must be gone
// before normal process teardown, including on exceptions.
class CheckDeadline {
    PTP_TIMER timer;
public:
    explicit CheckDeadline(PTP_TIMER_CALLBACK expired, void* context = nullptr, DWORD ms = CheckAttempt::Budget) noexcept
        : timer(CreateThreadpoolTimer(expired, context, nullptr)) {
        if (!timer) return;
        LARGE_INTEGER relative;
        relative.QuadPart = -10000LL * ms;
        FILETIME due{relative.LowPart, static_cast<DWORD>(relative.HighPart)};
        SetThreadpoolTimer(timer, &due, 0, 0);
    }
    CheckDeadline(const CheckDeadline&) = delete;
    CheckDeadline& operator=(const CheckDeadline&) = delete;
    explicit operator bool() const noexcept { return timer != nullptr; }
    void Stop() noexcept {
        if (!timer) return;
        SetThreadpoolTimer(timer, nullptr, 0, 0);
        WaitForThreadpoolTimerCallbacks(timer, TRUE);
        CloseThreadpoolTimer(timer);
        timer = nullptr;
    }
    ~CheckDeadline() { Stop(); }
};
inline bool Notify(bool important,const std::wstring& recommended,const std::wstring& delivered) {
    return !recommended.empty() && (important || recommended!=delivered);
}
inline constexpr wchar_t CheckerDirectory[]=L"\\LauncherUpdate";
inline std::wstring Directory(const std::wstring& root) { return root+CheckerDirectory; }
inline std::wstring Image(const std::wstring& root) {
    std::wstring image;
    image.reserve(root.size()+std::size(CheckerDirectory)+std::size(CheckerFile)-1);
    image.append(root).append(CheckerDirectory).append(L"\\").append(CheckerFile);
    return image;
}
// Returned bytes are valid only while the containing PE image remains mapped.
inline std::string_view ResourceBytes(HMODULE module,WORD id,DWORD limit) noexcept {
    const auto res=FindResourceW(module,MAKEINTRESOURCEW(id),RT_RCDATA);
    const auto size=res?SizeofResource(module,res):0;
    if (!size || size>limit) return {};
    const auto data=LoadResource(module,res);
    const auto bytes=data?static_cast<const char*>(LockResource(data)):nullptr;
    return bytes?std::string_view(bytes,size):std::string_view{};
}
inline bool Pinned(const std::wstring& root,automation::Handle& lock) {
    const auto hash=ResourceBytes(nullptr,105,32);
    if (hash.size()!=32) return false;
    const auto image=Image(root);
    if (!automation::PlainFileAvailable(automation::CheckPathUnderRoot(image,root))) return false;
    lock.Reset(CreateFileW(image.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_OPEN_NO_RECALL,nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    return lock && GetFileInformationByHandle(lock.value,&info) && !info.nFileSizeHigh && info.nNumberOfLinks==1 &&
        automation::PlainFileAvailable(info.dwFileAttributes) &&
        info.nFileSizeLow<=8*1024*1024 && integrity::MatchesSha256(lock.value,info.nFileSizeLow,hash.data());
}
inline bool RepairAllowed() {
    TOKEN_ELEVATION elevation{}; DWORD n=0;
    return GetTokenInformation(GetCurrentProcessToken(),TokenElevation,&elevation,sizeof(elevation),&n) &&
        n==sizeof(elevation) && !elevation.TokenIsElevated;
}
// The child repairs only owned user settings. The launcher can do its
// independent taskbar check while the child starts, without a second thread.
struct PendingRepair {
    automation::Handle pin, process;
    ULONGLONG started = 0;
    static constexpr DWORD Budget = 1500;
    void Start(const std::wstring& root, ULONGLONG stamp) {
        if (!Pinned(root, pin)) return;
        const auto image = Image(root);
        std::wstring command;
        command.reserve(image.size() + 32);
        automation::AppendQuoted(command, image);
        command.append(L" --repair ").append(std::to_wstring(stamp));
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(image.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                            nullptr, Directory(root).c_str(), &si, &pi)) return;
        automation::Handle thread(pi.hThread);
        process.Reset(pi.hProcess);
        started = GetTickCount64();
    }
    template<class CheckShortcut, class Clock, class Wait>
    void Finish(CheckShortcut check, Clock now, Wait wait) const noexcept {
        check();
        if (!process) return;
        const auto elapsed = now() - started;
        if (elapsed < Budget) wait(process.value, static_cast<DWORD>(Budget - elapsed));
    }
};
// The launcher never opens TOML or .env. A changed desktop image is the only
// automatic trigger, and offline repairs have a separate five-minute backoff.
template<class ReadClock>
bool RepairDue(ULONGLONG stamp, ReadClock&& readClock) {
    if (!stamp) return false;
    const auto previous=readClock(L"Desktop");
    if (!previous || stamp==previous) return false;
    const auto retry=readClock(L"RepairRetry");
    return !retry || !Backoff(Now(),retry,300);
}
template<class GetRoot,class ReadClock,class Allowed,class Start>
void BeforeLaunch(GetRoot getRoot,ULONGLONG stamp,ReadClock readClock,Allowed allowed,Start start) noexcept try {
    if (!RepairDue(stamp,readClock) || !allowed()) return;
    const auto& root=getRoot();
    if (!root.empty()) start(root,stamp);
} catch (...) { /* Repair failure never blocks a normal launch. */ }
template<class GetRoot, class CheckShortcut>
inline void BeforeLaunch(GetRoot getRoot, ULONGLONG stamp, CheckShortcut check) noexcept {
    PendingRepair repair;
    BeforeLaunch(getRoot, stamp, ReadTime, RepairAllowed,
        [&](const std::wstring& root, ULONGLONG value) { repair.Start(root, value); });
    repair.Finish(check, GetTickCount64, WaitForSingleObject);
}
}
