// SPDX-License-Identifier: GPL-3.0-only
#include "CompanionRunner.h"
#include "CompanionProtocol.h"
#include "JsonFields.h"
#include "UpdateSchedule.h"
#include "AppVersion.h"
#include "NativeMemory.h"
#include "ProcessEnvironment.h"
#include <shlobj.h>
#include <bcrypt.h>
#include <sddl.h>
#include <algorithm>
#include <array>
#include <optional>
#include <utility>

namespace chain {
using automation::Invalid;
using automation::Handle;
namespace rules = automation::contract;
namespace {
using rules::Guard;
std::wstring_view RandomId(wchar_t (&out)[64]) {
    BYTE bytes[32]{};
    if (BCryptGenRandom(nullptr, bytes, sizeof(bytes), BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0) throw Invalid("random-unavailable");
    constexpr wchar_t hex[] = L"0123456789abcdef";
    static_assert(_countof(out) == sizeof(bytes) * 2);
    auto* next = out;
    for (const auto b : bytes) { *next++ = hex[b >> 4]; *next++ = hex[b & 15]; }
    return {out, _countof(out)};
}
std::wstring Random() {
    wchar_t id[64];
    return std::wstring(RandomId(id));
}
std::wstring Sid(HANDLE process) {
    Handle token;
    if (!OpenProcessToken(process, TOKEN_QUERY, &token.value)) throw automation::IoError(GetLastError());
    std::wstring user;
    if (const DWORD error = automation::TokenUserSid(token.value, user)) throw automation::IoError(error);
    return user;
}
// All per-attempt directories have the same restricted ACL. Its storage
// belongs to this dispatch only. Every directory and token is still fresh.
struct AttemptSecurity {
    std::wstring user;
    native::LocalPtr<void> descriptor;
    PSECURITY_DESCRIPTOR Get() {
        if (!descriptor) {
            if (const DWORD error = automation::CurrentUserSid(user)) throw automation::IoError(error);
            constexpr wchar_t prefix[] = L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;";
            std::wstring dacl;
            dacl.reserve(_countof(prefix) + user.size());
            dacl.append(prefix).append(user).push_back(L')');
            PSECURITY_DESCRIPTOR sd = nullptr;
            if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(dacl.c_str(), SDDL_REVISION_1, &sd, nullptr))
                throw automation::IoError(GetLastError());
            descriptor.reset(sd);
        }
        return descriptor.get();
    }
};
struct AttemptFiles {
    std::wstring folder, context, reply;
    bool owned = false;
    void Create(std::wstring_view token, AttemptSecurity& security, bool signal) {
        wchar_t temp[MAX_PATH]{}; const DWORD n = GetTempPathW(MAX_PATH, temp);
        if (!n || n >= MAX_PATH) throw Invalid("temporary-path-unavailable");
        constexpr wchar_t prefix[] = L"ChatGPTLauncher-chain-";
        folder.reserve(n + _countof(prefix) + token.size());
        folder.assign(temp, n);
        if (folder.back() != L'\\') folder.push_back(L'\\');
        folder.append(prefix).append(token);
        automation::CheckPlainPath(folder);
        // Reuse the context buffer for both known cleanup paths after exit.
        context.reserve(folder.size() + _countof(L"\\reply.json.tmp"));
        context.append(folder).append(L"\\context.json");
        if (signal) reply = Join(folder, L"reply.json");
        SECURITY_ATTRIBUTES sa{sizeof(sa), security.Get(), FALSE};
        if (!CreateDirectoryW(folder.c_str(), &sa)) throw automation::IoError(GetLastError());
        owned = true;
    }
    ~AttemptFiles() {
        if (!owned) return;
        try {
            automation::CheckPlainPath(folder);
            DeleteFileW(context.c_str());
            // Exit-code tasks have no reply. Avoid probing two missing files
            // on every run, but still handle a stray reply from a faulty child.
            if (reply.empty() && RemoveDirectoryW(folder.c_str())) return;
            context.resize(folder.size() + 1);
            context.append(L"reply.json");
            DeleteFileW(context.c_str());
            context.append(L".tmp");
            DeleteFileW(context.c_str());
            RemoveDirectoryW(folder.c_str());
        } catch (...) {}
    }
};
struct Watch {
    HANDLE value = INVALID_HANDLE_VALUE;
    void Close() noexcept {
        if (value != INVALID_HANDLE_VALUE) FindCloseChangeNotification(std::exchange(value, INVALID_HANDLE_VALUE));
    }
    ~Watch() { Close(); }
};
struct AttributeList {
    std::vector<BYTE> bytes;
    PPROC_THREAD_ATTRIBUTE_LIST value = nullptr;
    HANDLE jobValue = nullptr;
    void Job(HANDLE job) {
        SIZE_T size = 0; InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        if (!size) throw Invalid("tracking-unavailable"); bytes.resize(size);
        value = reinterpret_cast<PPROC_THREAD_ATTRIBUTE_LIST>(bytes.data());
        if (!InitializeProcThreadAttributeList(value, 1, 0, &size)) { value = nullptr; throw Invalid("tracking-unavailable"); }
        jobValue = job;
        if (!UpdateProcThreadAttribute(value, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, &jobValue, sizeof(jobValue), nullptr, nullptr)) throw Invalid("tracking-unavailable");
    }
    ~AttributeList() { if (value) DeleteProcThreadAttributeList(value); }
};
using native::Environment;
std::wstring_view DeadlineUtc(DWORD remaining, wchar_t (&out)[40]) {
    FILETIME now{}; GetSystemTimeAsFileTime(&now);
    ULARGE_INTEGER ticks{}; ticks.LowPart = now.dwLowDateTime; ticks.HighPart = now.dwHighDateTime; ticks.QuadPart += static_cast<ULONGLONG>(remaining) * 10000;
    FILETIME future{ticks.LowPart, ticks.HighPart}; SYSTEMTIME utc{}; FileTimeToSystemTime(&future, &utc);
    const auto n = swprintf_s(out, L"%04u-%02u-%02uT%02u:%02u:%02u.%03uZ", utc.wYear, utc.wMonth, utc.wDay, utc.wHour, utc.wMinute, utc.wSecond, utc.wMilliseconds);
    if (n <= 0) throw Invalid("invalid-deadline");
    return {out, static_cast<size_t>(n)};
}
bool EmptyJob(HANDLE job) {
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION info{};
    if (!QueryInformationJobObject(job, JobObjectBasicAccountingInformation, &info, sizeof(info), nullptr)) throw Invalid("tracking-unknown");
    return info.ActiveProcesses == 0;
}
// The root can exit while a short-lived child still belongs to its Job.
// A verified member can wake the accounting check early. A PID or a wait
// result alone is never evidence that this Job has drained.
// False means that the member wait used up the deadline.
bool WaitForJobChange(HANDLE job, ULONGLONG deadline, bool& triedMembers) {
    if (!triedMembers) {
        triedMembers = true;
        // A single console child can also have console hosts in this Job.
        // Use a small, bounded snapshot. Never allocate from a reported count.
        constexpr DWORD limit = 8;
        struct Members { DWORD assigned, count; ULONG_PTR ids[limit]; } list{};
        static_assert(offsetof(Members, ids) == offsetof(JOBOBJECT_BASIC_PROCESS_ID_LIST, ProcessIdList));
        if (QueryInformationJobObject(job, JobObjectBasicProcessIdList, &list, sizeof(list), nullptr) &&
            list.assigned == list.count && list.count <= limit) {
            if (!list.count) return true; // The family may have drained since the accounting query.
            Handle owners[limit];
            HANDLE waits[limit]{};
            DWORD count = 0;
            for (DWORD i = 0; i < list.count; ++i) {
                if (!list.ids[i] || list.ids[i] > MAXDWORD) continue;
                owners[i].Reset(OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE,
                                            static_cast<DWORD>(list.ids[i])));
                BOOL member = FALSE;
                if (owners[i] && IsProcessInJob(owners[i].value, job, &member) && member)
                    waits[count++] = owners[i].value;
            }
            // Even a nonempty snapshot can go stale before OpenProcess or
            // IsProcessInJob. Recheck accounting once before falling back
            // to polling. triedMembers prevents a spin on inaccessible PIDs.
            if (!count) return true;
            const auto now = GetTickCount64();
            if (now >= deadline) return false;
            const auto wait = WaitForMultipleObjects(count, waits, TRUE, static_cast<DWORD>(deadline - now));
            if (wait == WAIT_OBJECT_0) return true;
            if (wait == WAIT_TIMEOUT) return false;
        }
    }
    // Large family, new descendants, race, or unavailable query rights.
    // Keep the bounded fallback without repeatedly reopening processes.
    const auto now = GetTickCount64();
    if (now >= deadline) return false;
    Sleep(static_cast<DWORD>(std::min<ULONGLONG>(rules::JobPollMs, deadline - now)));
    return true;
}
Json Item(std::wstring id, std::wstring_view status, const std::wstring& code = L"", unsigned attempts = 0, ULONGLONG elapsed = 0) {
    auto j = Json::Object(); j[L"id"] = Json(std::move(id)); j[L"status"] = Json(std::wstring(status)); j[L"code"] = Json(code);
    j[L"attempts"] = Json::Number(attempts); j[L"elapsedMs"] = Json::Number(static_cast<long long>(elapsed)); return j;
}
// The update worker has a five-second watchdog. Leave room for process startup.
constexpr ULONGLONG CheckerReserveMs = 5500;
enum class CheckerPlan { Invalid, Defer, Run };
CheckerPlan PlanChecker(const Entry& e, const std::wstring& expected, ULONGLONG end) noexcept try {
    if (e.target != expected || e.priority != Priority::Low || e.signal || e.timeout != 6500 ||
        e.arguments.size() != 1 || e.arguments.front() != L"--check" || e.attempts != 1 || !e.hidden || e.safe ||
        e.exitCodes.size() != 1 || e.exitCodes.front() != 0) return CheckerPlan::Invalid;
    const auto schedule = updates::ParseSchedule(e.config);
    return GetTickCount64() + CheckerReserveMs >= end || !updates::CheckDue(schedule, updates::Now())
        ? CheckerPlan::Defer : CheckerPlan::Run;
} catch (...) { return CheckerPlan::Invalid; }

struct AttemptResult {
    // Only literal protocol states. Keep dynamic error codes owned. A completed
    // task must not turn into a launch error just to copy its success state.
    std::wstring_view status = L"failed";
    std::wstring code;
    bool retryable = false, empty = false, deferred = false;
};
bool Transient(DWORD code) { return code == ERROR_NOT_ENOUGH_MEMORY || code == ERROR_OUTOFMEMORY || code == ERROR_NO_SYSTEM_RESOURCES || code == ERROR_RETRY; }
bool DirectoryExists(PCWSTR path) {
    const DWORD attributes = GetFileAttributesW(path);
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        const DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return false;
        throw automation::IoError(error);
    }
    if (!(attributes & FILE_ATTRIBUTE_DIRECTORY) || (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) throw Invalid("invalid-startup-directory");
    return true;
}
// A normal launch may have no companion directories. Avoid constructing
// persistent paths until there is work to do. Retain long-path handling.
bool HasDispatchDirectories(const std::wstring& root) {
    if (root.empty()) throw Invalid("empty-directory");
    wchar_t path[512];
    constexpr auto capacity = (std::max)(_countof(rules::RegistryFolder), _countof(companions::Folder));
    if (root.size() > _countof(path) - capacity - 1)
        return DirectoryExists(Join(root, rules::RegistryFolder).c_str()) ||
               DirectoryExists(Join(root, companions::Folder).c_str());
    auto* leaf = std::copy(root.begin(), root.end(), path);
    if (root.back() != L'\\') *leaf++ = L'\\';
    std::copy_n(rules::RegistryFolder, _countof(rules::RegistryFolder), leaf);
    if (DirectoryExists(path)) return true;
    std::copy_n(companions::Folder, _countof(companions::Folder), leaf);
    return DirectoryExists(path);
}
// A leaf checker has no readiness consumers. Keep only its handles and context
// alive while we dispatch the rest, then collect it against the original deadline.
struct PendingChecker {
    AttemptFiles files;
    Handle process;
    ULONGLONG began=0, deadline=0;
    size_t index=0;
    std::optional<Json> Collect(bool full) const try {
        const auto now=GetTickCount64();
        const auto status=WaitForSingleObject(process.value,deadline>now?static_cast<DWORD>(deadline-now):0);
        DWORD code=0;
        const auto elapsed=GetTickCount64()-began;
        if (status==WAIT_TIMEOUT) return Item(updates::CheckerId,L"timeout-running",L"ready-timeout",1,elapsed);
        if (status!=WAIT_OBJECT_0 || !GetExitCodeProcess(process.value,&code))
            return Item(updates::CheckerId,L"tracking-unknown",L"exit-query-failed",1,elapsed);
        if (!code && !full) return std::nullopt;
        return Item(updates::CheckerId,code?L"failed":L"completed",code?L"exit-code-"+std::to_wstring(code):L"",1,elapsed);
    } catch (const std::bad_alloc&) {
        // A transient failure must not leave an interim entry in the report.
        return Item(updates::CheckerId,L"tracking-unknown",L"exit-query-failed",1,GetTickCount64()-began);
    }
};
// Share only data that belongs to this synchronous dispatch. A fresh attempt
// still gets its own context file, attempt ID, token, deadline and environment.
struct Execution {
    std::wstring launcher, runId;
    PCWSTR deployment = L"standalone";
    companions::HostCache hosts;
    AttemptSecurity security;
    void Prepare(const RunOptions& options) {
        if (!runId.empty()) return;
        if (!options.launcher.empty()) launcher = options.launcher;
        else {
            wchar_t path[512];
            const DWORD length = GetModuleFileNameW(nullptr, path, _countof(path));
            if (!length) throw Invalid("launcher-path-unavailable");
            if (length < _countof(path)) launcher.assign(path, length);
            else {
                launcher.resize(32768);
                const DWORD n = GetModuleFileNameW(nullptr, launcher.data(), static_cast<DWORD>(launcher.size()));
                if (!n || n >= launcher.size()) throw Invalid("launcher-path-unavailable");
                launcher.resize(n);
            }
        }
        const auto info = DeploymentInfo(options.root);
        const auto& state = info.At(L"state").String();
        if (state == L"managed" && automation::SamePath(info.At(L"launcherPath").String(), launcher))
            deployment = L"managed";
        else if (state == L"unknown" || state == L"invalid") deployment = L"unknown";
        runId = Random();
    }
};

constexpr wchar_t LauncherVersion[] = L"" APP_VERSION_TEXT;
std::string EncodeContext(const Entry& e, const Execution& run, const ReplyIdentity& id, unsigned attempt,
                          std::wstring_view deadline, std::wstring_view reply) {
    using automation::JsonField;
    const Json created(true), number = Json::Number(attempt), protocol = Json::Number(rules::ChainProtocol),
        schema = Json::Number(rules::ContextSchema);
    const JsonField chat[] = {{L"processCreated", std::cref(created)}, {L"readiness", L"unknown"}};
    const JsonField entry[] = {{L"attempt", std::cref(number)}, {L"id", e.id}, {L"version", e.version}};
    const JsonField input[] = {{L"arguments", std::cref(e.arguments)}, {L"config", std::cref(e.config)}};
    const JsonField launcher[] = {{L"deploymentState", run.deployment}, {L"path", run.launcher}, {L"version", LauncherVersion}};
    const JsonField context[] = {
        {L"attemptId", id.attemptId}, {L"chatgpt", chat}, {L"deadlineUtc", deadline}, {L"entry", entry},
        {L"input", input}, {L"launcher", launcher}, {L"protocolVersion", std::cref(protocol)},
        {L"replyPath", reply, e.signal}, {L"runId", id.runId}, {L"schemaVersion", std::cref(schema)}, {L"token", id.token}
    };
    return automation::WriteBoundedObject(context, rules::JsonBytes, "context-too-large");
}
// Walk the same topological order as dispatch, assuming each possible
// predecessor succeeds. A missing or disabled dependency can block a whole
// branch. Release its inputs before the first readiness wait. Actual outcomes
// still decide every reported status, and legacy conflict paths stay intact.
void ReleaseUnusedInputs(std::vector<Record>& records, const std::vector<size_t>& order, const DependencyPlan& plan) {
    DependencyPlan::Mask possible;
    for (const auto i : order) {
        auto& e = records[i].entry;
        if (plan.enabled[i] && plan.Satisfied(i, possible)) possible.set(i);
        else ReleaseInput(e);
        if (!e.dependencies.empty()) {
            e.dependencies.clear();
            e.dependencies.shrink_to_fit();
        }
    }
}
std::wstring CommandLine(const Entry& entry, const std::wstring& program) {
    using companions::Kind;
    const bool batch = entry.kind == Kind::Batch;
    size_t estimate = program.size() + 2;
    if (batch) estimate += _countof(companions::BatchCommand);
    else {
        if (entry.kind != Kind::Exe) estimate += entry.target.size() + 30;
        for (const auto& arg : entry.arguments) estimate += arg.size() + 3;
    }
    std::wstring command;
    command.reserve((std::min)(estimate, size_t{32766}));
    automation::AppendQuoted(command, program);
    if (batch) {
        command.push_back(L' ');
        command.append(companions::BatchCommand);
    } else {
        if (entry.kind != Kind::Exe) {
            command.append(entry.kind == Kind::PowerShell ? L" -NoLogo -NoProfile -File " :
                entry.kind == Kind::Wsh ? L" //Nologo " : entry.kind == Kind::Jar ? L" -jar " : L" ");
            automation::AppendQuoted(command, entry.target);
        }
        for (const auto& arg : entry.arguments) {
            command.push_back(L' ');
            automation::AppendQuoted(command, arg);
        }
    }
    if (command.size() >= 32767) throw Invalid("command-too-long");
    return command;
}
// The directory watch is armed before creation. Only look after a change or
// at root exit. Before retrying an apparently silent exit, check again
// after the Job drains. An unreadable handoff is not a missing reply.
std::optional<ReadyReply> ReadReply(const std::wstring& path, const ReplyIdentity& identity, bool exited) {
    bool readable = false;
    try {
        if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
            const auto error = GetLastError();
            if (error != ERROR_FILE_NOT_FOUND) throw automation::IoError(error);
            return {};
        }
        const auto bytes = automation::ReadBytes(path, rules::ReplyBytes);
        readable = true;
        return ParseReadyReply(bytes, identity);
    } catch (const InvalidHandoff&) {
        throw Invalid("tracking-unknown");
    } catch (const automation::IoError&) {
        if (exited) throw Invalid("tracking-unknown");
    } catch (const Invalid&) {
        // File validation can reject a redirected or oversized reply before
        // parsing. After exit that is an unreadable handoff, not silence.
        if (!readable && exited) throw Invalid("tracking-unknown");
        // Malformed or incomplete replies cannot confirm readiness.
    }
    return {};
}

bool MatchInstance(const ReadyReply& reply, const std::wstring& userSid, Handle& existing) try {
    const DWORD pid = reply.processId;
    existing.Reset(OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    FILETIME birth{}, exit{}, kernel{}, user{};
    DWORD session = 0, ours = 0;
    if (!existing || !GetProcessTimes(existing.value, &birth, &exit, &kernel, &user) ||
        !ProcessIdToSessionId(pid, &session) || !ProcessIdToSessionId(GetCurrentProcessId(), &ours) ||
        session != ours) return false;
    const ULONGLONG stamp = (static_cast<ULONGLONG>(birth.dwHighDateTime) << 32) | birth.dwLowDateTime;
    return stamp == reply.processCreated && Sid(existing.value) == userSid;
} catch (const automation::IoError&) { return false; }

// The delay and the next stability check both have to fit in the chain.
// This cutoff is independent of the current attempt's own timeout.
ULONGLONG RetryCutoff(const Entry& e, ULONGLONG end) noexcept {
    const ULONGLONG reserve = e.delay + (e.signal ? rules::StabilityMs : 0);
    return end > reserve ? end - reserve : 0;
}
AttemptResult Attempt(Entry& e, const std::wstring& program, Execution& run, unsigned attempt, ULONGLONG globalDeadline,
                      bool checker, PendingChecker* pending, ULONGLONG began = GetTickCount64()) {
    auto deadline = std::min(globalDeadline, began + e.timeout);
    const auto budgetSpent = [&](ULONGLONG now) {
        if (checker) return now + CheckerReserveMs >= deadline;
        return now >= deadline || (e.signal && now + rules::StabilityMs >= globalDeadline);
    };
    const auto skip = [&]() -> AttemptResult {
        if (checker) return {L"completed", L"", false, true, true};
        return {L"skipped-budget", L"budget-exhausted", false, true};
    };
    // Discovery can use up the last slot before we even create a context.
    if (budgetSpent(GetTickCount64())) return skip();
    wchar_t tokenText[64], attemptText[64];
    const auto token = RandomId(tokenText), attemptId = RandomId(attemptText);
    AttemptFiles local;
    auto& files=pending?pending->files:local;
    files.Create(token, run.security, e.signal);
    const ReplyIdentity identity{run.runId, attemptId, token};
    // Context and serialization buffers are no longer needed while waiting for the child.
    {
        wchar_t utc[40];
        const auto now = GetTickCount64();
        if (budgetSpent(now)) return skip();
        const auto expires = DeadlineUtc(static_cast<DWORD>(deadline - now), utc);
        const auto bytes = EncodeContext(e, run, identity, attempt, expires, files.reply);
        // The child only needs a complete, closed file for this attempt. Its
        // context is discarded afterwards and does not need to survive power loss.
        Handle file(CreateFileW(files.context.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY, nullptr));
        if (!file) throw automation::IoError(GetLastError());
        automation::WriteTemporaryBytes(file.value, bytes);
    }
    Watch watch;
    if (e.signal) { watch.value = FindFirstChangeNotificationW(files.folder.c_str(), FALSE, FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE); if (watch.value == INVALID_HANDLE_VALUE) throw Invalid("reply-watch-unavailable"); }
    Handle job, process, existing;
    // Only process tracking survives creation. Release command/environment storage and the
    // initial thread handle before a potentially long readiness wait.
    {
        auto command = CommandLine(e, program);
        // No retry can use these inputs again on the last permitted attempt.
        if (!e.safe || attempt == e.attempts) ReleaseInput(e);
        automation::CheckEntryPaths(e.target, e.directory);
        if (!e.host.empty()) automation::CheckPlainPath(e.host);
        AttributeList attributes; STARTUPINFOEXW sx{}; sx.StartupInfo.cb = sizeof(STARTUPINFOW);
        DWORD flags = CREATE_UNICODE_ENVIRONMENT;
        if (e.safe) {
            job.value = CreateJobObjectW(nullptr, nullptr); if (!job) throw Invalid("tracking-unavailable");
            attributes.Job(job.value); sx.lpAttributeList = attributes.value; sx.StartupInfo.cb = sizeof(sx); flags |= EXTENDED_STARTUPINFO_PRESENT;
        }
        if (e.hidden) { flags |= CREATE_NO_WINDOW; sx.StartupInfo.dwFlags = STARTF_USESHOWWINDOW; sx.StartupInfo.wShowWindow = SW_HIDE; }
        // All views, including the numeric temporaries, live through this call.
        auto env = Environment({
            {Guard, L"1"},
            {L"CGL_CHAIN_PROTOCOL", std::to_wstring(rules::ChainProtocol)},
            {L"CGL_CONTEXT_FILE", files.context},
            {L"CGL_LAUNCHER_PATH", run.launcher},
            {L"CGL_LAUNCHER_VERSION", LauncherVersion},
            {L"CGL_RUN_ID", run.runId},
            {L"CGL_ENTRY_ID", e.id},
            {L"CGL_ATTEMPT", std::to_wstring(attempt)},
            {companions::BatchPath, e.target, e.kind == companions::Kind::Batch}
        });
        PROCESS_INFORMATION pi{};
        // Path checks and environment preparation can also consume the budget.
        if (budgetSpent(GetTickCount64())) return skip();
        if (!CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, FALSE, flags, env.data(), e.directory.c_str(), &sx.StartupInfo, &pi)) {
            const DWORD error = GetLastError(); return {L"failed", L"create-process-" + std::to_wstring(error), Transient(error), true};
        }
        Handle thread(pi.hThread);
        if (pending) {
            pending->process.Reset(pi.hProcess);
            pending->began=began;
            pending->deadline=deadline;
            return {}; // The process handle owns completion until Collect.
        }
        process.Reset(pi.hProcess);
    }
    bool acknowledged = false, failed = false, missingReply = false;
    bool exited = false, taskSucceeded = false, triedMembers = false;
    std::wstring code;
    bool changed = false;
    bool cappedForRetry = false;
    const auto timeout = [&]() -> AttemptResult {
        if (cappedForRetry) return {L"failed", std::move(code)};
        if (taskSucceeded && triedMembers) return {L"timeout-running", L"task-left-children"};
        return {L"timeout-running", code.empty() ? L"ready-timeout" : code};
    };
    ULONGLONG observedAt = 0;
    if (!e.signal) {
        // No reply or stability watch for an exit-code task. Wait on the
        // process just once, then use the Job count for any remaining children.
        const auto now = GetTickCount64();
        if (now >= deadline) return timeout();
        const auto wait = WaitForSingleObject(process.value, static_cast<DWORD>(deadline - now));
        if (wait == WAIT_TIMEOUT) return timeout();
        if (wait != WAIT_OBJECT_0) return {L"tracking-unknown", L"process-query-failed"};
        exited = true;
        DWORD exitCode = 0;
        if (!GetExitCodeProcess(process.value, &exitCode)) return {L"tracking-unknown", L"exit-query-failed"};
        taskSucceeded = std::find(e.exitCodes.begin(), e.exitCodes.end(), exitCode) != e.exitCodes.end();
        if (!taskSucceeded) { failed = true; code = L"exit-code-" + std::to_wstring(exitCode); }
    }
    for (;;) {
        // Process termination is permanent. The Job may still contain children.
        if (!exited) {
            const DWORD processWait = WaitForSingleObject(process.value, 0);
            if (processWait != WAIT_TIMEOUT && processWait != WAIT_OBJECT_0)
                return {L"tracking-unknown", L"process-query-failed", false, false};
            exited = processWait == WAIT_OBJECT_0;
        }
        if (e.signal && !acknowledged && !failed && (exited || changed)) {
            if (auto reply = ReadReply(files.reply, identity, exited)) {
                // A late, authenticated handoff cannot establish readiness or
                // allow another launch, even when the wrapper has already exited.
                const auto received = GetTickCount64();
                if (received >= deadline) return timeout();
                if (reply->kind == ReplyKind::Failed) {
                    code = std::move(reply->errorCode);
                    // A final, authenticated failure is decisive. Wait for the family
                    // only if another attempt could still be authorized.
                    const auto cutoff = RetryCutoff(e, globalDeadline);
                    if (!reply->retryable || !e.safe || attempt >= e.attempts || received >= cutoff)
                        return {L"failed", std::move(code)};
                    // Stop waiting for cleanup when even an immediate exit could
                    // no longer lead to a retry. Do not claim that the Job is empty.
                    cappedForRetry = cutoff < deadline;
                    deadline = std::min(deadline, cutoff);
                    failed = true;
                } else {
                    if (reply->kind == ReplyKind::AlreadyRunning && !MatchInstance(*reply, run.security.user, existing))
                        return {L"tracking-unknown", L"process-query-failed"};
                    acknowledged = true;
                    observedAt = GetTickCount64();
                }
            }
        }
        // Valid replies are final. Do not let unrelated writes wake the
        // one-second stability wait. Unfinished replies must remain watched.
        if (acknowledged || failed || exited) watch.Close();
        if (acknowledged) {
            HANDLE ready = existing ? existing.value : process.value;
            const DWORD readyWait = WaitForSingleObject(ready, 0);
            // A failed query of an already-running instance does not establish
            // that it exited, even when the short-lived wrapper's Job is empty.
            if (readyWait != WAIT_TIMEOUT && readyWait != WAIT_OBJECT_0)
                return {L"tracking-unknown", L"process-query-failed", false, false};
            if (readyWait == WAIT_OBJECT_0) { failed = true; acknowledged = false; code = L"exited-after-ready"; }
        }
        if (e.signal && exited && !acknowledged && !failed) {
            failed = missingReply = true;
            code = L"exited-before-ready";
        }
        // A confirmed external instance can outlive its wrapper's empty Job.
        const bool empty = exited && !acknowledged && (!job || EmptyJob(job.value));
        // Even the first exit-code or accounting query may return late.
        const auto now = GetTickCount64();
        if (acknowledged && now - observedAt >= rules::StabilityMs && now <= deadline)
            return {existing ? L"already-running" : L"ready", L""};
        if (now >= deadline) return timeout();
        if (taskSucceeded && empty) return {L"completed", L"", false, true};
        if (failed && empty) {
            if (missingReply && job && attempt < e.attempts && now < RetryCutoff(e, globalDeadline)) {
                // A descendant may have published a handoff between the root's
                // exit and the final Job count. Never infer readiness or repeat
                // a launch from that ambiguous sequence.
                const auto late = ReadReply(files.reply, identity, true);
                if (GetTickCount64() >= deadline) return timeout();
                if (late) {
                    if (late->kind == ReplyKind::Failed) return {L"failed", late->errorCode};
                    return {L"tracking-unknown", L"process-query-failed"};
                }
            }
            return {L"failed", std::move(code), true, true};
        }
        HANDLE waits[2]{}; DWORD count = 0;
        if (!exited) waits[count++] = process.value;
        if (watch.value != INVALID_HANDLE_VALUE) waits[count++] = watch.value;
        else if (acknowledged && existing) waits[count++] = existing.value;
        if (!count) {
            // No more reads of the exited root. Release it before waiting on descendants.
            process.Reset();
            if (!WaitForJobChange(job.value, deadline, triedMembers)) return timeout();
            continue;
        }
        const auto remaining = static_cast<DWORD>(deadline - now);
        const auto delay = acknowledged
            ? std::min(remaining, static_cast<DWORD>(rules::StabilityMs - (now - observedAt)))
            : remaining;
        const DWORD wait = WaitForMultipleObjects(count, waits, FALSE, delay);
        if (wait == WAIT_TIMEOUT) {
            if (delay == remaining && (!acknowledged || now + delay - observedAt < rules::StabilityMs))
                return timeout();
        } else if (wait >= WAIT_OBJECT_0 + count) return {L"tracking-unknown", L"wait-failed"};
        // If the root won the wait, the next iteration will read the final reply.
        changed = wait != WAIT_TIMEOUT && waits[wait - WAIT_OBJECT_0] == watch.value;
        if (changed && !FindNextChangeNotification(watch.value))
            return {L"failed", L"reply-watch-failed"};
    }
}
Json LegacyItem(PCWSTR file, DWORD error) {
    PCWSTR leaf = wcsrchr(file, L'\\'); leaf = leaf ? leaf + 1 : file;
    const auto status=error ? L"failed" : L"started-unverified";
    PCWSTR code=L"";
    switch (error) {
    case ERROR_SUCCESS: break;
    case ERROR_ALREADY_EXISTS: code=L"legacy-entry-conflict"; break;
    case ERROR_BAD_FORMAT: code=L"shortcut-invalid"; break;
    case ERROR_FILE_NOT_FOUND: case ERROR_PATH_NOT_FOUND: code=L"entry-missing"; break;
    case ERROR_MOD_NOT_FOUND: code=L"runtime-missing"; break;
    case ERROR_ACCESS_DENIED: code=L"permission-denied"; break;
    case ERROR_DIRECTORY: code=L"working-directory-missing"; break;
    case ERROR_READ_FAULT: code=L"legacy-read-failed"; break;
    default: code=L"start-failed";
    }
    std::wstring id = L"legacy:";
    id += leaf;
    return Item(std::move(id),status,code,
        error==ERROR_ALREADY_EXISTS || error==ERROR_BAD_FORMAT || error==ERROR_READ_FAULT ? 0 : 1);
}

// One observer belongs to one synchronous dispatch. It borrows the validated
// targets until RunFolder returns. A registry read has at most rules::Entries rows.
class LegacyObserver final : public companions::Observer {
    Json& items;
    ActiveTargets active;
    const bool full;
public:
    LegacyObserver(Json& output, const std::vector<Record>& records, bool needResult) : items(output), full(needResult) {
        for (const auto& r : records) {
            if (!r.error.empty() || !r.entry.enabled) continue;
            active.Add(r.entry.target);
        }
    }
    bool Allow(std::wstring_view target) override { return !active.Contains(target); }
    void Report(PCWSTR file, DWORD error) override {
        if (full || error) items.array.push_back(LegacyItem(file, error));
    }
    void BudgetExhausted() override {
        items.array.push_back(Item(L"legacy:budget", L"skipped-budget", L"budget-exhausted"));
    }
};
bool Succeeded(const Json& item) { return rules::ItemSucceeded(item.At(L"status").String()); }
}
std::wstring RootDirectory() {
    PWSTR path = nullptr;
    const HRESULT hr = SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DONT_VERIFY, nullptr, &path);
    native::TaskPtr<wchar_t> ownedPath(path);
    if (FAILED(hr) || !ownedPath) throw Invalid("local-data-unavailable");
    return Join(ownedPath.get(), companions::Root);
}
Json Run(RunOptions& options, PCWSTR chat, companions::Start legacyStart) {
    auto report = Json::Object();
    // Ordinary launches never consume a success report. Keep the empty array
    // off the object tree until there is something to report. Explicit runs
    // still reserve all top-level fields before launching any children.
    auto items = Json::Array();
    auto initialize=[&](PCWSTR status = L"completed", int exitCode = 0) {
        report[L"entries"]=Json::Array();
        report[L"chainStatus"]=Json(status);
        report[L"exitCode"]=Json::Number(exitCode);
    };
    auto interrupted=[&](PCWSTR code) {
        report[L"chainStatus"]=Json(L"partial");
        report[L"exitCode"]=Json::Number(10);
        items.array.push_back(Item(L"registry",L"failed",code));
    };
    try {
        wchar_t guard[2]{};
        if (GetEnvironmentVariableW(Guard, guard, 2)) {
            if (options.needResult) initialize(L"not-started", 10);
            return report;
        }
        if (!HasDispatchDirectories(options.root)) {
            if (options.needResult) initialize();
            return report;
        }
        // Both dispatch paths use CreateProcessW with the launcher's primary token.
        // Never let a user-writable shortcut or manifest inherit an elevated token.
        TOKEN_ELEVATION elevation{};
        DWORD bytes = 0;
        if (!GetTokenInformation(GetCurrentProcessToken(), TokenElevation, &elevation, sizeof(elevation), &bytes) ||
            bytes != sizeof(elevation) || elevation.TokenIsElevated) {
            throw Invalid("chain-requires-standard-user");
        }
        if (options.needResult) initialize();
        automation::UserLock lock;
        const DWORD locked = lock.Acquire(Join(options.root, L"chain-start"), 0);
        if (locked && locked!=ERROR_BUSY) throw Invalid("chain-lock-failed");
        if (locked==ERROR_BUSY) {
            initialize(L"skipped-busy",10);
            return report;
        }
        Policy policy;
        std::wstring policyError;
        try { policy = ReadPolicy(options.root); }
        catch (...) { policyError = L"invalid-policy"; }
        if (options.feedback<0) options.feedback=policy.notify ? 1 : 0;
        const auto endOfChain = GetTickCount64() + policy.budget;
        std::vector<Record> records; std::vector<size_t> order;
        DependencyPlan dependencies;
        if (policyError.empty()) {
            try {
                if (!ReadRegistryOrder(options.root, records, order, RegistrationJson::Dispatch, nullptr, nullptr, &dependencies))
                    policyError = L"invalid-graph";
            }
            catch (const Invalid& ex) { policyError = automation::FromUtf8(ex.what()); }
            catch (...) { policyError = L"registry-read-failed"; }
        }
        const auto legacy = Join(options.root, companions::Folder);
        PendingChecker pending;
        if (!policyError.empty()) items.array.push_back(Item(L"registry", L"failed", policyError));
        else if (!records.empty()) try {
            auto deadline = endOfChain;
            bool reserved = false;
            Execution execution;
            DependencyPlan::Mask success;
            ReleaseUnusedInputs(records, order, dependencies);
            if (options.needResult) items.array.reserve(records.size());
            for (const auto i : order) {
                auto& r = records[i]; auto& e = r.entry;
                // Notifications only use failures. Prerequisites still consume every status.
                const auto record = [&](std::wstring_view status, const std::wstring& code = {}, unsigned tries = 0, ULONGLONG elapsed = 0) {
                    ReleaseInput(e);
                    success[i] = rules::DependencyReady(status);
                    if (options.needResult || !rules::ItemSucceeded(status))
                        items.array.push_back(Item(std::move(r.id), status, code, tries, elapsed));
                };
                if (!r.error.empty()) record(L"failed", r.error);
                else if (!e.enabled) record(L"disabled");
                else {
                    if (!dependencies.Ready(i, success)) { record(L"skipped-dependency", L"dependency-unavailable"); continue; }
                    const auto image = e.id == updates::CheckerId ? updates::Image(options.root) : std::wstring{};
                    const bool builtIn = !image.empty() && automation::SamePath(e.target, image);
                    if (builtIn) {
                        const auto plan = PlanChecker(e, image, deadline);
                        if (plan == CheckerPlan::Invalid) { record(L"failed", L"invalid-manifest"); continue; }
                        if (plan == CheckerPlan::Defer) { record(L"completed"); continue; }
                    }
                    // Only actual dispatch needs a reserve. RunFolder still scans the
                    // current directory, even when every registration was skipped.
                    if (!reserved) {
                        if (companions::HasEntries(legacy, deadline))
                            deadline -= std::min<DWORD>(1000, policy.budget / 10);
                        reserved = true;
                    }
                    bool trusted = false;
                    Handle pin;
                    if (builtIn) {
                        if (GetTickCount64() + CheckerReserveMs >= deadline) { record(L"completed"); continue; }
                        try { trusted = updates::Pinned(options.root, pin); } catch (...) { trusted = false; }
                    }
                    if (trusted && GetTickCount64()+CheckerReserveMs>=deadline) record(L"completed");
                    else if (builtIn && !trusted) record(L"failed",L"invalid-manifest");
                    else if (GetTickCount64() + (e.signal ? rules::StabilityMs : 0) >= deadline) record(L"skipped-budget", L"budget-exhausted");
                    else {
                        // HostCache owns the selected interpreter for this dispatch.
                        // An unavailable runtime needs neither discovery nor a private
                        // context. Explicit hosts are still checked before each launch.
                        const auto* program = &e.target;
                        ULONGLONG lookupMs = 0;
                        if (e.kind != companions::Kind::Exe) {
                            const auto lookup = GetTickCount64();
                            try { program = e.host.empty() ? &execution.hosts.Get(e.kind) : &e.host; }
                            catch (...) { record(L"failed", L"launch-error", 1, GetTickCount64() - lookup); continue; }
                            const auto now = GetTickCount64();
                            lookupMs = now - lookup;
                            if (program->empty()) { record(L"failed", L"runtime-missing", 1, lookupMs); continue; }
                            if (lookupMs >= e.timeout || now + (e.signal ? rules::StabilityMs : 0) >= deadline) {
                                record(L"skipped-budget", L"budget-exhausted", 1, lookupMs); continue;
                            }
                        }
                        execution.Prepare(options);
                        const bool overlap = trusted && !dependencies.referenced[i];
                        if (overlap) pending.index=items.array.size();
                        // Preserve the original attempt budget, including host lookup
                        // but excluding discovery shared by all programs.
                        const auto began = GetTickCount64() - lookupMs;
                        AttemptResult outcome; unsigned tries = 0;
                        for (unsigned attempt = 1; attempt <= e.attempts; ++attempt) {
                            ++tries;
                            try {
                                outcome = Attempt(e, *program, execution, attempt, deadline, trusted,
                                    overlap ? &pending : nullptr, attempt == 1 ? began : GetTickCount64());
                            }
                            catch (const Invalid& ex) { outcome = {std::string_view(ex.what()) == "tracking-unknown" ? L"tracking-unknown" : L"failed", automation::FromUtf8(ex.what()), false, false}; }
                            catch (...) { outcome = {L"failed", L"launch-error", false, false}; }
                            if (!e.safe || !outcome.retryable || !outcome.empty || attempt == e.attempts ||
                                GetTickCount64() >= RetryCutoff(e, deadline)) break;
                            Sleep(e.delay);
                            if (GetTickCount64() + (e.signal ? rules::StabilityMs : 0) >= deadline) break;
                        }
                        // An overlapping checker is a leaf. Preserve its position, never
                        // publish an interim state, and build its result at most once.
                        if (overlap && pending.process) continue;
                        record(outcome.status, outcome.code, outcome.deferred ? 0 : tries, GetTickCount64() - began);
                    }
                }
            }
        }
        catch (const Invalid& ex) { interrupted(automation::FromUtf8(ex.what()).c_str()); }
        catch (...) { interrupted(L"chain-read-failed"); }
        try {
            LegacyObserver observer(items, records, options.needResult);
            companions::RunFolder(legacy, chat, legacyStart, &observer, endOfChain);
        } catch (...) { items.array.push_back(Item(L"legacy", L"failed", L"legacy-read-failed")); }
        if (pending.process) {
            // The folder observer no longer borrows registered paths.
            records.clear();
            records.shrink_to_fit();
            if (auto item = pending.Collect(options.needResult))
                items.array.insert(items.array.begin() + pending.index, std::move(*item));
        }
        if (std::any_of(items.array.begin(), items.array.end(), [](const Json& item) { return !Succeeded(item); })) {
            report[L"exitCode"] = Json::Number(10); report[L"chainStatus"] = Json(L"partial");
        }
    } catch (const Invalid& error) {
        interrupted(automation::FromUtf8(error.what()).c_str());
    } catch (...) { interrupted(L"chain-read-failed"); }
    if (!items.array.empty()) report[L"entries"]=std::move(items);
    return report;
}
}
