// SPDX-License-Identifier: GPL-3.0-only
#include "CompanionRunner.h"
#include "CompanionProtocol.h"
#include "UpdateSchedule.h"
#include "AppVersion.h"
#include "NativeMemory.h"
#include "ProcessEnvironment.h"
#include <shlobj.h>
#include <bcrypt.h>
#include <sddl.h>
#include <algorithm>
#include <array>
#include <utility>

namespace chain {
using automation::Invalid;
using automation::Handle;
namespace rules = automation::contract;
namespace {
using rules::Guard;
std::wstring Random() {
    BYTE bytes[32]{};
    if (BCryptGenRandom(nullptr, bytes, sizeof(bytes), BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0) throw Invalid("random-unavailable");
    constexpr wchar_t hex[] = L"0123456789abcdef"; std::wstring out; out.reserve(sizeof(bytes) * 2);
    for (const auto b : bytes) { out += hex[b >> 4]; out += hex[b & 15]; } return out;
}
std::wstring Sid(HANDLE process) {
    Handle token; if (!OpenProcessToken(process, TOKEN_QUERY, &token.value)) throw automation::IoError(GetLastError());
    DWORD n = 0; GetTokenInformation(token.value, TokenUser, nullptr, 0, &n); std::vector<BYTE> bytes(n);
    if (!n || !GetTokenInformation(token.value, TokenUser, bytes.data(), n, &n)) throw automation::IoError(GetLastError());
    LPWSTR text = nullptr;
    if (!ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(bytes.data())->User.Sid, &text)) throw automation::IoError(GetLastError());
    native::LocalPtr<wchar_t> ownedText(text);
    return text;
}
struct AttemptFiles {
    std::wstring folder, context, reply, replyTemp;
    bool owned = false;
    void Create(const std::wstring& token) {
        wchar_t temp[MAX_PATH]{}; const DWORD n = GetTempPathW(MAX_PATH, temp);
        if (!n || n >= MAX_PATH) throw Invalid("temporary-path-unavailable");
        folder = Join(temp, L"ChatGPTLauncher-chain-" + token); automation::CheckPlainPath(folder);
        context = Join(folder, L"context.json"); reply = Join(folder, L"reply.json"); replyTemp = reply + L".tmp";
        const auto dacl = L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;" + Sid(GetCurrentProcess()) + L")";
        PSECURITY_DESCRIPTOR sd = nullptr;
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(dacl.c_str(), SDDL_REVISION_1, &sd, nullptr)) throw automation::IoError(GetLastError());
        SECURITY_ATTRIBUTES sa{sizeof(sa), sd, FALSE}; const BOOL created = CreateDirectoryW(folder.c_str(), &sa); const DWORD error = GetLastError(); LocalFree(sd);
        if (!created) throw automation::IoError(error);
        owned = true;
    }
    ~AttemptFiles() {
        if (!owned) return;
        try { automation::CheckPlainPath(folder); } catch (...) { return; }
        DeleteFileW(context.c_str()); DeleteFileW(reply.c_str()); DeleteFileW(replyTemp.c_str()); RemoveDirectoryW(folder.c_str());
    }
};
struct Watch {
    HANDLE value = INVALID_HANDLE_VALUE;
    ~Watch() { if (value != INVALID_HANDLE_VALUE) FindCloseChangeNotification(value); }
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
std::wstring DeadlineUtc(DWORD remaining) {
    FILETIME now{}; GetSystemTimeAsFileTime(&now);
    ULARGE_INTEGER ticks{}; ticks.LowPart = now.dwLowDateTime; ticks.HighPart = now.dwHighDateTime; ticks.QuadPart += static_cast<ULONGLONG>(remaining) * 10000;
    FILETIME future{ticks.LowPart, ticks.HighPart}; SYSTEMTIME utc{}; FileTimeToSystemTime(&future, &utc);
    wchar_t out[40]{}; swprintf_s(out, L"%04u-%02u-%02uT%02u:%02u:%02u.%03uZ", utc.wYear, utc.wMonth, utc.wDay, utc.wHour, utc.wMinute, utc.wSecond, utc.wMilliseconds); return out;
}
bool EmptyJob(HANDLE job) {
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION info{};
    if (!QueryInformationJobObject(job, JobObjectBasicAccountingInformation, &info, sizeof(info), nullptr)) throw Invalid("tracking-unknown");
    return info.ActiveProcesses == 0;
}
Json Item(std::wstring id, const wchar_t* status, const std::wstring& code = L"", unsigned attempts = 0, ULONGLONG elapsed = 0) {
    auto j = Json::Object(); j[L"id"] = Json(std::move(id)); j[L"status"] = Json(status); j[L"code"] = Json(code);
    j[L"attempts"] = Json::Number(attempts); j[L"elapsedMs"] = Json::Number(static_cast<long long>(elapsed)); return j;
}
// The update worker has a five-second watchdog. Leave room for process startup.
constexpr ULONGLONG CheckerReserveMs = 5500;
struct AttemptResult {
    std::wstring status = L"failed", code;
    bool retryable = false, empty = false, deferred = false;
};
bool Transient(DWORD code) { return code == ERROR_NOT_ENOUGH_MEMORY || code == ERROR_OUTOFMEMORY || code == ERROR_NO_SYSTEM_RESOURCES || code == ERROR_RETRY; }
bool DirectoryExists(const std::wstring& path) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        const DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return false;
        throw automation::IoError(error);
    }
    if (!(attributes & FILE_ATTRIBUTE_DIRECTORY) || (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) throw Invalid("invalid-startup-directory");
    return true;
}
// A leaf checker has no readiness consumers. Keep only its handles and context
// alive while we dispatch the rest, then collect it against the original deadline.
struct PendingChecker {
    AttemptFiles files;
    Handle process;
    ULONGLONG began=0, deadline=0;
    size_t index=0;
    Json Collect() const {
        const auto now=GetTickCount64();
        const auto status=WaitForSingleObject(process.value,deadline>now?static_cast<DWORD>(deadline-now):0);
        DWORD code=0;
        const auto elapsed=GetTickCount64()-began;
        if (status==WAIT_TIMEOUT) return Item(updates::CheckerId,L"timeout-running",L"ready-timeout",1,elapsed);
        if (status!=WAIT_OBJECT_0 || !GetExitCodeProcess(process.value,&code))
            return Item(updates::CheckerId,L"tracking-unknown",L"exit-query-failed",1,elapsed);
        return Item(updates::CheckerId,code?L"failed":L"completed",code?L"exit-code-"+std::to_wstring(code):L"",1,elapsed);
    }
};
// Borrow the effective configuration while encoding. Return it even on an
// allocation failure, so a subsequent attempt always sees the same input.
std::string EncodeContext(Json& context, Json& config) {
    auto& slot = context[L"input"][L"config"];
    struct Restore {
        Json& source;
        Json& destination;
        ~Restore() { destination.Swap(source); }
    } restore{slot, config};
    slot.Swap(config);
    return automation::WriteBoundedJson(context, rules::JsonBytes, "context-too-large");
}
AttemptResult Attempt(Entry& e, const RunOptions& options, const Json& info, const std::wstring& runId, unsigned attempt, ULONGLONG globalDeadline, std::map<companions::Kind, std::wstring>& hosts, bool checker, PendingChecker* pending) {
    const auto began = GetTickCount64();
    const auto deadline = std::min(globalDeadline, began + e.timeout);
    const auto token = Random(), attemptId = Random();
    AttemptFiles local;
    auto& files=pending?pending->files:local;
    files.Create(token);
    // Context and serialization buffers are no longer needed while waiting for the child.
    {
        auto context = Json::Object();
        context[L"schemaVersion"] = Json::Number(rules::ContextSchema);
        context[L"protocolVersion"] = Json::Number(rules::ChainProtocol);
        context[L"runId"] = Json(runId);
        context[L"attemptId"] = Json(attemptId);
        context[L"token"] = Json(token);
        context[L"deadlineUtc"] = Json(DeadlineUtc(static_cast<DWORD>(deadline > began ? deadline - began : 0)));
        auto launcher = Json::Object();
        launcher[L"path"] = Json(options.launcher);
        launcher[L"version"] = Json(automation::FromUtf8(APP_VERSION_TEXT));
        launcher[L"deploymentState"] = Json(L"standalone");
        const auto& state = info.At(L"state").String();
        if (state == L"managed" && automation::SamePath(info.At(L"launcherPath").String(), options.launcher))
            launcher[L"deploymentState"] = Json(L"managed");
        else if (state == L"unknown" || state == L"invalid") launcher[L"deploymentState"] = Json(L"unknown");
        context[L"launcher"] = std::move(launcher);
        auto entry = Json::Object();
        entry[L"id"] = Json(e.id);
        entry[L"version"] = Json(e.version);
        entry[L"attempt"] = Json::Number(attempt);
        context[L"entry"] = std::move(entry);
        auto input = Json::Object();
        input[L"arguments"] = Json::Array();
        auto& arguments = input[L"arguments"].array;
        arguments.reserve(e.arguments.size());
        for (const auto& a : e.arguments) arguments.emplace_back(a);
        context[L"input"] = std::move(input);
        if (e.signal) context[L"replyPath"] = Json(files.reply);
        auto chat = Json::Object();
        chat[L"processCreated"] = Json(true);
        chat[L"readiness"] = Json(L"unknown");
        context[L"chatgpt"] = std::move(chat);
        const auto bytes = EncodeContext(context, e.config);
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
        std::wstring program = e.target, tail;
        if (e.kind != companions::Kind::Exe) {
            if (!e.host.empty()) program = e.host;
            else {
                auto found = hosts.find(e.kind);
                if (found == hosts.end()) found = hosts.emplace(e.kind, companions::FindHost(e.kind)).first;
                program = found->second;
            }
            if (program.empty()) return {L"failed", L"runtime-missing", false, true};
            if (e.kind == companions::Kind::Batch) tail = companions::BatchCommand;
            else {
                const auto prefix = e.kind == companions::Kind::PowerShell ? L"-NoLogo -NoProfile -File " :
                    e.kind == companions::Kind::Wsh ? L"//Nologo " : e.kind == companions::Kind::Jar ? L"-jar " : L"";
                tail = prefix + automation::Quote(e.target);
            }
        }
        if (e.kind != companions::Kind::Batch) for (const auto& arg : e.arguments) {
            if (!tail.empty()) tail += L' ';
            tail += automation::Quote(arg);
        }
        std::wstring command = automation::Quote(program) + (tail.empty() ? L"" : L" " + tail);
        if (command.size() + 1 > 32767) throw Invalid("command-too-long");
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
            {L"CGL_LAUNCHER_PATH", options.launcher},
            {L"CGL_LAUNCHER_VERSION", automation::FromUtf8(APP_VERSION_TEXT)},
            {L"CGL_RUN_ID", runId},
            {L"CGL_ENTRY_ID", e.id},
            {L"CGL_ATTEMPT", std::to_wstring(attempt)},
            {companions::BatchPath, e.target, e.kind == companions::Kind::Batch}
        });
        PROCESS_INFORMATION pi{};
        const auto now = GetTickCount64();
        // Pin verification, deployment discovery or slow temporary storage may
        // consume the remaining time after the initial schedule check.
        if (checker && now + CheckerReserveMs >= deadline) return {L"completed", L"", false, true, true};
        if (now >= deadline) return {L"skipped-budget", L"budget-exhausted", false, true};
        if (!CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, FALSE, flags, env.data(), e.directory.c_str(), &sx.StartupInfo, &pi)) {
            const DWORD error = GetLastError(); return {L"failed", L"create-process-" + std::to_wstring(error), Transient(error), true};
        }
        Handle thread(pi.hThread);
        if (pending) {
            pending->process.Reset(pi.hProcess);
            pending->began=began;
            pending->deadline=deadline;
            return {L"pending",L"",false,false};
        }
        process.Reset(pi.hProcess);
    }
    bool acknowledged = false, failed = false, retryable = false;
    std::wstring code, success = L"ready"; ULONGLONG observedAt = 0;
    for (;;) {
        auto now = GetTickCount64();
        const DWORD processWait = WaitForSingleObject(process.value, 0);
        if (processWait == WAIT_FAILED) return {L"tracking-unknown", L"process-query-failed", false, false};
        const bool exited = processWait == WAIT_OBJECT_0;
        if (e.signal && !acknowledged && !failed && GetFileAttributesW(files.reply.c_str()) != INVALID_FILE_ATTRIBUTES) {
            try {
                const auto reply = ParseReadyReply(automation::ReadBytes(files.reply, rules::ReplyBytes), {runId, attemptId, token});
                if (GetTickCount64() >= deadline) throw Invalid("late-reply");
                if (reply.kind == ReplyKind::Failed) {
                    code = reply.errorCode; retryable = reply.retryable; failed = true;
                } else {
                    if (reply.kind == ReplyKind::AlreadyRunning) {
                        const DWORD pid = reply.processId;
                        Handle candidate(OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
                        if (!candidate) throw Invalid("ready-process-unavailable");
                        FILETIME birth{}, exit{}, kernel{}, user{}; DWORD session = 0, ours = 0;
                        if (!GetProcessTimes(candidate.value, &birth, &exit, &kernel, &user) || !ProcessIdToSessionId(pid, &session) || !ProcessIdToSessionId(GetCurrentProcessId(), &ours)
                            || session != ours || Sid(candidate.value) != Sid(GetCurrentProcess())) throw Invalid("ready-process-mismatch");
                        const ULONGLONG stamp = (static_cast<ULONGLONG>(birth.dwHighDateTime) << 32) | birth.dwLowDateTime;
                        if (stamp != reply.processCreated) throw Invalid("ready-process-reused");
                        existing.Reset(candidate.value); candidate.value = INVALID_HANDLE_VALUE;
                        success = L"already-running";
                    }
                    acknowledged = true; observedAt = GetTickCount64();
                }
            } catch (...) { /* Invalid or unfinished replies cannot confirm readiness. */ }
        }
        now = GetTickCount64();
        if (acknowledged) {
            HANDLE ready = existing ? existing.value : process.value;
            const DWORD readyWait = WaitForSingleObject(ready, 0);
            if (readyWait != WAIT_TIMEOUT) { failed = true; acknowledged = false; retryable = true; code = L"exited-after-ready"; }
            else if (now - observedAt >= rules::StabilityMs && now <= deadline) return {success, L"", false, false};
        }
        bool taskChildren = false;
        if (!e.signal && exited) {
            DWORD exitCode = 0; if (!GetExitCodeProcess(process.value, &exitCode)) return {L"tracking-unknown", L"exit-query-failed", false, false};
            const bool successCode = std::find(e.exitCodes.begin(), e.exitCodes.end(), exitCode) != e.exitCodes.end();
            const bool empty = !job || EmptyJob(job.value);
            if (successCode && empty) return {L"completed", L"", false, true};
            // A signalled process handle can precede the Job accounting update.
            // Allow the process family to drain within this attempt's deadline.
            if (successCode) taskChildren = true;
            else { failed = true; retryable = true; code = L"exit-code-" + std::to_wstring(exitCode); }
        }
        if (e.signal && exited && !acknowledged && !failed) { failed = true; retryable = true; code = L"exited-before-ready"; }
        const bool empty = exited && (!job || EmptyJob(job.value));
        if (failed && (!retryable || empty)) return {L"failed", code, retryable, empty};
        if (now >= deadline) return {empty ? L"failed" : L"timeout-running", taskChildren ? L"task-left-children" : code.empty() ? L"ready-timeout" : code, empty && retryable, empty};
        HANDLE waits[3]{}; DWORD count = 0;
        if (!exited) waits[count++] = process.value;
        if (watch.value != INVALID_HANDLE_VALUE) waits[count++] = watch.value;
        if (existing && WaitForSingleObject(existing.value, 0) == WAIT_TIMEOUT) waits[count++] = existing.value;
        DWORD delay = static_cast<DWORD>(std::min<ULONGLONG>(deadline - now, acknowledged ? rules::StabilityMs - std::min<ULONGLONG>(rules::StabilityMs, now - observedAt) : exited ? rules::JobPollMs : MAXDWORD));
        if (!count) Sleep(delay);
        else {
            const DWORD wait = WaitForMultipleObjects(count, waits, FALSE, delay);
            if (wait == WAIT_FAILED) return {L"tracking-unknown", L"wait-failed", false, false};
            if (watch.value != INVALID_HANDLE_VALUE && WaitForSingleObject(watch.value, 0) == WAIT_OBJECT_0 && !FindNextChangeNotification(watch.value)) return {L"failed", L"reply-watch-failed", false, false};
        }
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
    auto initialize=[&](PCWSTR status = L"completed", int exitCode = 0) {
        report[L"entries"]=Json::Array();
        report[L"chainStatus"]=Json(status);
        report[L"exitCode"]=Json::Number(exitCode);
    };
    auto interrupted=[&](PCWSTR code) {
        report[L"chainStatus"]=Json(L"partial");
        report[L"exitCode"]=Json::Number(10);
        auto& list=report[L"entries"];
        if (list.type!=Json::Type::Array) list=Json::Array();
        list.array.push_back(Item(L"registry",L"failed",code));
    };
    try {
        wchar_t guard[2]{};
        if (GetEnvironmentVariableW(Guard, guard, 2)) {
            if (options.needResult) initialize(L"not-started", 10);
            return report;
        }
        const auto folder = Join(options.root, rules::RegistryFolder), legacy = Join(options.root, companions::Folder);
        if (!DirectoryExists(folder) && !DirectoryExists(legacy)) {
            if (options.needResult) initialize();
            return report;
        }
        // Both dispatch paths use CreateProcessW with the launcher's primary token.
        // Never let a user-writable shortcut or manifest inherit an elevated token.
        TOKEN_ELEVATION elevation{};
        DWORD bytes = 0;
        if (!GetTokenInformation(GetCurrentProcessToken(), TokenElevation, &elevation, sizeof(elevation), &bytes) ||
            bytes != sizeof(elevation) || elevation.TokenIsElevated) {
            interrupted(L"chain-requires-standard-user");
            return report;
        }
        initialize();
        automation::UserLock lock;
        const DWORD locked = lock.Acquire(Join(options.root, L"chain-start"), 0);
        if (locked && locked!=ERROR_BUSY) throw Invalid("chain-lock-failed");
        if (locked==ERROR_BUSY) {
            report[L"chainStatus"] = Json(L"skipped-busy"); report[L"exitCode"] = Json::Number(10);
            return report;
        }
        Policy policy;
        std::wstring policyError;
        try { policy = ReadPolicy(options.root); }
        catch (...) { policyError = L"invalid-policy"; }
        if (options.feedback<0) options.feedback=policy.notify ? 1 : 0;
        const auto endOfChain = GetTickCount64() + policy.budget;
        auto& items = report[L"entries"];
        std::vector<Record> records; std::vector<size_t> order;
        if (policyError.empty()) {
            try { if (!ReadRegistryOrder(options.root, records, order, RegistrationJson::Discard)) policyError = L"invalid-graph"; }
            catch (const Invalid& ex) { policyError = automation::FromUtf8(ex.what()); }
            catch (...) { policyError = L"registry-read-failed"; }
        }
        const auto reserve = !records.empty() && companions::HasEntries(legacy) ? std::min<DWORD>(1000, policy.budget / 10) : 0;
        PendingChecker pending;
        const auto deadline = endOfChain - reserve;
        if (!policyError.empty()) items.array.push_back(Item(L"registry", L"failed", policyError));
        else if (!records.empty()) try {
            RunOptions execution;
            Json deployment;
            std::wstring runId;
            std::map<companions::Kind, std::wstring> hosts;
            std::array<bool, rules::Entries> success{};
            // Disabled and not-due entries need neither COM discovery nor a run token.
            const auto prepare = [&] {
                if (!runId.empty()) return;
                execution = options;
                if (execution.launcher.empty()) {
                    wchar_t path[512];
                    const DWORD length=GetModuleFileNameW(nullptr,path,_countof(path));
                    if (!length) throw Invalid("launcher-path-unavailable");
                    if (length<_countof(path)) execution.launcher.assign(path,length);
                    else {
                        execution.launcher.resize(32768);
                        const DWORD n=GetModuleFileNameW(nullptr,execution.launcher.data(),static_cast<DWORD>(execution.launcher.size()));
                        if (!n || n>=execution.launcher.size()) throw Invalid("launcher-path-unavailable");
                        execution.launcher.resize(n);
                    }
                }
                deployment = DeploymentInfo(options.root);
                runId = Random();
            };
            if (options.needResult) items.array.reserve(records.size());
            for (const auto i : order) {
                auto& r = records[i]; auto& e = r.entry;
                // Notifications only use failures. Prerequisites still consume every
                // status. A pending checker keeps its slot until Collect resolves it.
                const auto record = [&](PCWSTR status, const std::wstring& code = {}, unsigned tries = 0, ULONGLONG elapsed = 0) {
                    success[i] = rules::DependencyReady(status);
                    if (options.needResult || !rules::ItemSucceeded(status))
                        items.array.push_back(Item(r.id, status, code, tries, elapsed));
                };
                if (!r.error.empty()) record(L"failed", r.error);
                else if (!e.enabled) record(L"disabled");
                else {
                    bool dependencies = true;
                    for (const auto& d : e.dependencies) {
                        const auto dep = std::find_if(records.begin(), records.end(), [&](const Record& candidate) { return candidate.id == d.id; });
                        if (dep == records.end() || !success[static_cast<size_t>(dep-records.begin())] || (!d.minimumVersion.empty() && CompareVersion(dep->entry.version, d.minimumVersion) < 0)) {
                            dependencies = false;
                            break;
                        }
                    }
                    const bool builtIn=e.id==updates::CheckerId &&
                        automation::SamePath(e.target,updates::Image(options.root));
                    bool defer=false, trusted=false;
                    Handle pin;
                    if (dependencies && builtIn) try {
                        const auto schedule=updates::ParseSchedule(e.config);
                        if (e.target==updates::Image(options.root) && e.priority==Priority::Low && !e.signal && e.timeout==6500 &&
                            e.arguments.size()==1 && e.arguments.front()==L"--check" && e.attempts==1 && e.hidden && !e.safe &&
                            e.exitCodes.size()==1 && e.exitCodes.front()==0) {
                            defer=GetTickCount64()+CheckerReserveMs>=deadline || !updates::Due(updates::Now(),
                                updates::ReadTime(schedule.last),updates::ReadTime(L"Retry"),schedule.hours);
                            if (!defer) trusted=updates::Pinned(options.root,pin);
                        }
                    } catch (...) { trusted=false; }
                    if (!dependencies) record(L"skipped-dependency", L"dependency-unavailable");
                    else if (defer || (trusted && GetTickCount64()+CheckerReserveMs>=deadline)) record(L"completed");
                    else if (builtIn && !trusted) record(L"failed",L"invalid-manifest");
                    else if (GetTickCount64() + (e.signal ? rules::StabilityMs : 0) >= deadline) record(L"skipped-budget", L"budget-exhausted");
                    else {
                        prepare();
                        const bool overlap=trusted && std::none_of(records.begin(),records.end(),[&](const Record& other) {
                            return std::any_of(other.entry.dependencies.begin(),other.entry.dependencies.end(),
                                [&](const Dependency& dep){ return dep.id==e.id; });
                        });
                        if (overlap) pending.index=items.array.size();
                        const auto began = GetTickCount64(); AttemptResult outcome; unsigned tries = 0;
                        for (unsigned attempt = 1; attempt <= e.attempts; ++attempt) {
                            ++tries;
                            try { outcome = Attempt(e, execution, deployment, runId, attempt, deadline, hosts, trusted, overlap ? &pending : nullptr); }
                            catch (const Invalid& ex) { outcome = {std::string_view(ex.what()) == "tracking-unknown" ? L"tracking-unknown" : L"failed", automation::FromUtf8(ex.what()), false, false}; }
                            catch (...) { outcome = {L"failed", L"launch-error", false, false}; }
                            if (!e.safe || !outcome.retryable || !outcome.empty || attempt == e.attempts || GetTickCount64() + e.delay + (e.signal ? rules::StabilityMs : 0) >= deadline) break;
                            Sleep(e.delay);
                        }
                        record(outcome.status.c_str(), outcome.code, outcome.deferred ? 0 : tries, GetTickCount64() - began);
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
        if (pending.process && pending.index<items.array.size() && items.array[pending.index].At(L"status").text==L"pending")
            items.array[pending.index]=pending.Collect();
        if (std::any_of(items.array.begin(), items.array.end(), [](const Json& item) { return !Succeeded(item); })) {
            report[L"exitCode"] = Json::Number(10); report[L"chainStatus"] = Json(L"partial");
        }
    } catch (const Invalid& error) {
        interrupted(automation::FromUtf8(error.what()).c_str());
    } catch (...) { interrupted(L"chain-read-failed"); }
    return report;
}
}
