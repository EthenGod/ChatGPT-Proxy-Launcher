// SPDX-License-Identifier: GPL-3.0-only
#include "../src/CompanionRunner.h"
#include "../src/CompanionProtocol.h"
#include <winsock2.h>
#include <atomic>
#include "../src/LauncherAutomation.h"
#include "../src/SetupCommandLine.h"
#include <commctrl.h>
#include <shlobj.h>
#include <stdio.h>
#include <algorithm>
#include <optional>
#include <psapi.h>
#include <thread>
#include "MemoryFault.h"
#include "../src/NoticeClient.h"
static unsigned notifications = 0, legacyCalls = 0;
static notice::Report lastNotice;
static bool rejectJob = false, rejectJobQuery = false;
static unsigned taskExitReads = 0, jobChecks = 0, stableWaits = 0, memberWaits = 0;
static unsigned singleWaits = 0, groupWaits = 0, contextWrites = 0;
static bool rejectMemberList = false;
enum class Family { Actual, Drained, Unrelated, StillActive, MemberTimeout, LateAccounting, LateFirst, LateExit };
static Family familySample = Family::Actual;
static unsigned accountingReads = 0, fallbackSleeps = 0;
static ULONGLONG contextDelay = 0;
enum class Handoff { Normal, Late, Short, Reused, Busy, OutOfMemory, AfterDrain };
static Handoff handoff = Handoff::Normal;
static bool measuringReady = false, rejectExistingWait = false;
static bool failCheckerCollection = false;
static std::optional<memory_fault::Scope>* denyAfterTask = nullptr;
static BOOL WINAPI TestExitCode(HANDLE process, LPDWORD result) {
    ++taskExitReads;
    if (std::exchange(failCheckerCollection, false)) throw std::bad_alloc();
    if (familySample == Family::LateExit) contextDelay = 3050;
    const auto read = GetExitCodeProcess(process, result);
    if (read && *result == 0 && denyAfterTask) denyAfterTask->emplace(0);
    return read;
}
static DWORD WINAPI TestWaitMany(DWORD n, const HANDLE* handles, BOOL all, DWORD ms) {
    ++groupWaits;
    if (all && ms) {
        ++memberWaits;
        if (familySample == Family::MemberTimeout) return WAIT_TIMEOUT;
    }
    if (measuringReady && n == 1 && ms && ms <= automation::contract::StabilityMs) ++stableWaits;
    return WaitForMultipleObjects(n, handles, all, ms);
}
static thread_local PCWSTR syntheticEnvironment = nullptr;
static std::wstring protocolTempRoot;
static bool measureDispatch = false;
static size_t dispatchAllocations = 0, dispatchBytes = 0;
static LARGE_INTEGER dispatchStarted{}, dispatchCreated{};
static const chain::Entry* monitoredInput = nullptr;
static bool inputsReleased = false;
static bool checkLaunchLifetime = false, launchScratchReleased = false, launchThreadClosed = false;
static HANDLE launchedProcess = nullptr, launchedThread = nullptr;
static HANDLE* keepTaskForCollection = nullptr;
static PWSTR failedFolderBuffer = nullptr;
static HRESULT WINAPI TestKnownFolder(REFKNOWNFOLDERID id, DWORD flags, HANDLE token, PWSTR* path) {
    if (!failedFolderBuffer) return SHGetKnownFolderPath(id, flags, token, path);
    *path = failedFolderBuffer;
    return E_FAIL;
}
static void WINAPI TestTaskFree(void* value) {
    if (value == failedFolderBuffer) failedFolderBuffer = nullptr;
    CoTaskMemFree(value);
}
static bool slowContext = false, lateWake = false;
static void WINAPI TestSleep(DWORD ms) {
    if (familySample == Family::Unrelated || familySample == Family::StillActive) { ++fallbackSleeps; return; }
    if (lateWake) contextDelay = automation::contract::BudgetDefaultMs - 500;
    else Sleep(ms);
}
namespace chain {
static ReadyReply TestReply(const std::string& bytes, const ReplyIdentity& identity) {
    // Simulate a reply becoming readable only when the last descendant exits.
    if (handoff == Handoff::AfterDrain && accountingReads < 2) throw automation::Invalid("incomplete-reply");
    auto reply = ParseReadyReply(bytes, identity);
    if (reply.kind == ReplyKind::AlreadyRunning) switch (handoff) {
        case Handoff::Late: contextDelay = 3050; break;
        case Handoff::Short: contextDelay = 2350; break;
        case Handoff::Reused: ++reply.processCreated; break;
        case Handoff::Busy: throw automation::IoError(ERROR_SHARING_VIOLATION);
        case Handoff::OutOfMemory: throw std::bad_alloc();
        default: break;
    }
    return reply;
}
}
static ULONGLONG WINAPI TestTickCount() { return GetTickCount64() + contextDelay; }
static DWORD WINAPI TestTempPath(DWORD capacity, LPWSTR buffer) {
    if (slowContext) contextDelay = 1500;
    if (protocolTempRoot.empty()) return GetTempPathW(capacity, buffer);
    if (capacity <= protocolTempRoot.size()) return static_cast<DWORD>(protocolTempRoot.size() + 1);
    CopyMemory(buffer, protocolTempRoot.c_str(), (protocolTempRoot.size() + 1) * sizeof(wchar_t));
    return static_cast<DWORD>(protocolTempRoot.size());
}
static BOOL WINAPI TestCreateProcess(LPCWSTR app, LPWSTR command, LPSECURITY_ATTRIBUTES processSecurity,
    LPSECURITY_ATTRIBUTES threadSecurity, BOOL inherit, DWORD flags, LPVOID environment,
    LPCWSTR directory, LPSTARTUPINFOW startup, LPPROCESS_INFORMATION process) {
    if (monitoredInput) {
        inputsReleased = !monitoredInput->arguments.capacity() && monitoredInput->config.object.empty() &&
            monitoredInput->config.array.empty() && monitoredInput->config.text.empty();
    }
    if (measureDispatch) {
        dispatchAllocations = memory_fault::calls; dispatchBytes = memory_fault::bytes;
        QueryPerformanceCounter(&dispatchCreated);
    }
    const BOOL created = CreateProcessW(app, command, processSecurity, threadSecurity, inherit, flags, environment, directory, startup, process);
    if (created && checkLaunchLifetime) {
        memory_fault::watchedAllocation = environment;
        memory_fault::watchedReleased = false;
        launchedProcess = process->hProcess; launchedThread = process->hThread;
        if (keepTaskForCollection)
            DuplicateHandle(GetCurrentProcess(), process->hProcess, GetCurrentProcess(), keepTaskForCollection, 0, FALSE, DUPLICATE_SAME_ACCESS);
    }
    return created;
}
static DWORD WINAPI TestWaitForProcess(HANDLE handle, DWORD timeout) {
    ++singleWaits;
    if (rejectExistingWait && !timeout && GetProcessId(handle) == GetCurrentProcessId()) {
        SetLastError(ERROR_ACCESS_DENIED);
        return WAIT_FAILED;
    }
    if (checkLaunchLifetime && handle == launchedProcess) {
        DWORD flags = 0;
        launchThreadClosed = !GetHandleInformation(launchedThread, &flags) && GetLastError() == ERROR_INVALID_HANDLE;
        launchScratchReleased = memory_fault::watchedReleased;
        checkLaunchLifetime = false;
    }
    return WaitForSingleObject(handle, timeout);
}
static LPWCH WINAPI TestEnvironmentStrings() {
    return syntheticEnvironment ? const_cast<LPWCH>(syntheticEnvironment) : GetEnvironmentStringsW();
}
static BOOL WINAPI TestFreeEnvironment(LPWCH block) {
    return block == syntheticEnvironment ? TRUE : FreeEnvironmentStringsW(block);
}
static HANDLE WINAPI TestCreateJob(LPSECURITY_ATTRIBUTES attributes, LPCWSTR name) {
    if (rejectJob) { SetLastError(ERROR_ACCESS_DENIED); return nullptr; }
    return CreateJobObjectW(attributes, name);
}
static BOOL WINAPI TestQueryJob(HANDLE job, JOBOBJECTINFOCLASS kind, LPVOID value, DWORD size, LPDWORD returned) {
    ++jobChecks;
    if (rejectJobQuery || (rejectMemberList && kind == JobObjectBasicProcessIdList)) { SetLastError(ERROR_ACCESS_DENIED); return FALSE; }
    if (familySample != Family::Actual) {
        if (kind == JobObjectBasicAccountingInformation && size >= sizeof(JOBOBJECT_BASIC_ACCOUNTING_INFORMATION)) {
            auto* info = static_cast<JOBOBJECT_BASIC_ACCOUNTING_INFORMATION*>(value);
            ++accountingReads;
            info->ActiveProcesses = familySample == Family::StillActive ? (accountingReads <= 2 ? 1 : 0) :
                accountingReads == 1 && familySample != Family::LateFirst && familySample != Family::LateExit ? 1 : 0;
            if (familySample == Family::LateFirst) contextDelay = 3050;
            if (familySample == Family::LateAccounting && accountingReads == 2) contextDelay = 3050;
            return TRUE;
        }
        if (kind == JobObjectBasicProcessIdList && size >= sizeof(JOBOBJECT_BASIC_PROCESS_ID_LIST)) {
            JOBOBJECT_BASIC_PROCESS_ID_LIST list{};
            if (familySample != Family::Drained) {
                list.NumberOfAssignedProcesses = list.NumberOfProcessIdsInList = 1;
                list.ProcessIdList[0] = GetCurrentProcessId();
            }
            CopyMemory(value, &list, sizeof(list));
            return TRUE;
        }
    }
    return QueryInformationJobObject(job, kind, value, size, returned);
}
static BOOL WINAPI TestIsMember(HANDLE process, HANDLE job, PBOOL member) {
    if (familySample != Family::Actual && GetProcessId(process) == GetCurrentProcessId()) {
        *member = familySample == Family::MemberTimeout;
        return TRUE;
    }
    return IsProcessInJob(process, job, member);
}
namespace notice {
static bool TestStartNotice(const std::wstring& payload) {
    ++notifications;
    return Decode(payload,lastNotice);
}
}
static BOOL WINAPI FakeUserObject(HANDLE, int, PVOID data, DWORD, LPDWORD) { static_cast<USEROBJECTFLAGS*>(data)->dwFlags = WSF_VISIBLE; return TRUE; }
// Keep the instrumented deleter distinct from production definitions in linked objects.
#define native chain_test_native
#define CoTaskMemFree TestTaskFree
#include "../src/NativeMemory.h"
#undef CoTaskMemFree
#define StartNotice TestStartNotice
#define GetUserObjectInformationW FakeUserObject
#include "../src/LauncherAutomation.cpp"
#undef StartNotice
#undef GetUserObjectInformationW
static bool denyChainLock=false;
enum class ElevationTest { Normal, Elevated, Unreadable, ShortRead, Actual };
static ElevationTest elevationTest = ElevationTest::Normal;
static unsigned elevationChecks = 0;
static BOOL WINAPI TestTokenInformation(HANDLE token, TOKEN_INFORMATION_CLASS kind, LPVOID data, DWORD size, PDWORD written) {
    if (kind != TokenElevation || token != GetCurrentProcessToken() || elevationTest == ElevationTest::Actual)
        return GetTokenInformation(token, kind, data, size, written);
    ++elevationChecks;
    if (elevationTest == ElevationTest::Unreadable || size != sizeof(TOKEN_ELEVATION)) return FALSE;
    static_cast<TOKEN_ELEVATION*>(data)->TokenIsElevated = elevationTest == ElevationTest::Elevated;
    *written = elevationTest == ElevationTest::ShortRead ? 0 : sizeof(TOKEN_ELEVATION);
    return TRUE;
}
namespace automation {
static void CountWrite(HANDLE handle, std::string_view bytes) {
    ++contextWrites;
    WriteTemporaryBytes(handle, bytes);
}
struct TestChainLock {
    UserLock lock;
    DWORD Acquire(const std::wstring& key,DWORD timeout) {
        return denyChainLock ? ERROR_ACCESS_DENIED : lock.Acquire(key,timeout);
    }
};
}
#include "../src/UpdateSchedule.h"
namespace updates {
static bool approved=false,notDue=false,rateLimited=false;
static ULONGLONG FakeTime(PCWSTR key) { return notDue && !wcscmp(key,L"Last.Important")?Now():0; }
static bool FakeCheckDue(const Schedule& schedule, ULONGLONG now) {
    return CheckDue(schedule, now, FakeTime, [now] { return rateLimited ? now + 60 : 0ULL; });
}
static bool TestPinned(const std::wstring&,automation::Handle&) { return approved; }
}
namespace chain {
static unsigned deploymentReads=0;
enum class Duplicate { None, Active, Disabled };
static Duplicate duplicateId = Duplicate::None;
static bool TestReadRegistryOrder(const std::wstring& root, std::vector<Record>& rows, std::vector<size_t>& order,
    RegistrationJson registration, ManifestPathFilter canRead, ManifestSnapshots* snapshots, DependencyPlan* plan) {
    if (duplicateId == Duplicate::None)
        return ReadRegistryOrder(root, rows, order, registration, canRead, snapshots, plan);
    rows = ReadRegistry(root, registration, canRead, snapshots);
    if (rows.size() == 1) {
        rows.push_back(rows.front());
        rows.back().entry.enabled = duplicateId == Duplicate::Active;
    }
    return SortEntries(rows, order, plan);
}
static unsigned cleanupDeletes = 0;
static BOOL WINAPI TestCleanupDelete(PCWSTR path) {
    ++cleanupDeletes;
    return DeleteFileW(path);
}
static automation::Json CountDeployment(const std::wstring& root) {
    ++deploymentReads;
    return DeploymentInfo(root);
}
}
namespace companions {
static unsigned reserveScans = 0;
static bool CountEntries(const std::wstring& folder, ULONGLONG deadline) {
    ++reserveScans;
    return HasEntries(folder, deadline);
}
}
#define HasEntries CountEntries
#define WriteTemporaryBytes CountWrite
#define ReadRegistryOrder TestReadRegistryOrder
#define DeleteFileW TestCleanupDelete
#define DeploymentInfo CountDeployment
#define CheckDue FakeCheckDue
#define Pinned TestPinned
#define UserLock TestChainLock
#define GetTokenInformation TestTokenInformation
#define CreateJobObjectW TestCreateJob
#define QueryInformationJobObject TestQueryJob
#define IsProcessInJob TestIsMember
#define ParseReadyReply TestReply
#define GetEnvironmentStringsW TestEnvironmentStrings
#define FreeEnvironmentStringsW TestFreeEnvironment
#define Sleep TestSleep
#define GetTickCount64 TestTickCount
#define GetTempPathW TestTempPath
#define CreateProcessW TestCreateProcess
#define WaitForSingleObject TestWaitForProcess
#define WaitForMultipleObjects TestWaitMany
#define GetExitCodeProcess TestExitCode
#define SHGetKnownFolderPath TestKnownFolder
#include "../src/CompanionRunner.cpp"
#undef GetTokenInformation
#undef UserLock
#undef DeploymentInfo
#undef HasEntries
#undef WriteTemporaryBytes
#undef ReadRegistryOrder
#undef DeleteFileW
#undef CheckDue
#undef Pinned
#undef SHGetKnownFolderPath
#undef native
#undef CreateJobObjectW
#undef QueryInformationJobObject
#undef IsProcessInJob
#undef ParseReadyReply
#undef GetEnvironmentStringsW
#undef FreeEnvironmentStringsW
#undef GetTickCount64
#undef Sleep
#undef GetTempPathW
#undef CreateProcessW
#undef WaitForSingleObject
#undef WaitForMultipleObjects
#undef GetExitCodeProcess
using automation::Json;
using automation::Handle;
using automation::Invalid;
using chain::Join;
#define REQUIRE(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); return 20; } } while (0)
static std::wstring Env(PCWSTR name) { wchar_t value[32768]{}; GetEnvironmentVariableW(name, value, 32768); return value; }
static void Write(const std::wstring& path, const Json& value, bool replace = false) {
    Handle file(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, replace ? CREATE_ALWAYS : CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file) throw automation::IoError(GetLastError()); automation::WriteBytes(file.value, automation::WriteJson(value));
}
static std::wstring Stamp(HANDLE process) {
    FILETIME birth{}, end{}, kernel{}, user{}; if (!GetProcessTimes(process, &birth, &end, &kernel, &user)) throw Invalid("times");
    wchar_t value[17]{}; swprintf_s(value, L"%08lx%08lx", birth.dwHighDateTime, birth.dwLowDateTime); return value;
}
static int Fixture(int argc, wchar_t** argv) {
    const auto c = automation::ParseJson(automation::ReadBytes(Env(L"CGL_CONTEXT_FILE")));
    const auto& config = c.At(L"input").At(L"config"); const auto mode = config.At(L"mode").String();
    const auto attempt = static_cast<unsigned>(c.At(L"entry").At(L"attempt").Integer(1, 3));
    auto captured = Json::Object(); captured[L"pid"] = Json::Number(GetCurrentProcessId()); captured[L"created"] = Json(Stamp(GetCurrentProcess()));
    captured[L"args"] = Json::Array(); for (int i = 1; i < argc; ++i) captured[L"args"].array.emplace_back(argv[i]);
    captured[L"input"] = c.At(L"input"); captured[L"guard"] = Json(Env(L"CHATGPT_PROXY_LAUNCHER_COMPANION"));
    captured[L"protocol"] = Json(Env(L"CGL_CHAIN_PROTOCOL")); captured[L"runId"] = c.At(L"runId"); captured[L"token"] = c.At(L"token");
    captured[L"attemptId"] = c.At(L"attemptId");
    wchar_t directory[32768]{}; GetCurrentDirectoryW(32768, directory); captured[L"directory"] = Json(directory);
    if (mode == L"child-alive" || mode == L"task-child") {
        std::wstring command = automation::Quote(argv[0]) + (config.Has(L"shortChild") ? L" --short-child" : L" --linger");
        STARTUPINFOW si{sizeof(si)}; PROCESS_INFORMATION pi{};
        if (!CreateProcessW(argv[0], command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return 90;
        Handle child(pi.hProcess), thread(pi.hThread); captured[L"childPid"] = Json::Number(pi.dwProcessId); captured[L"childCreated"] = Json(Stamp(child.value));
    }
    if (config.Has(L"after") && GetFileAttributesW(config.At(L"after").String().c_str()) == INVALID_FILE_ATTRIBUTES) return 93;
    Write(config.At(L"capture").String() + L"-" + std::to_wstring(attempt) + L".json", captured);
    if (mode==L"checker") {
        const auto deadline=GetTickCount64()+2000;
        while (GetFileAttributesW(config.At(L"until").String().c_str())==INVALID_FILE_ATTRIBUTES) {
            if (GetTickCount64()>=deadline) return 33;
            Sleep(20);
        }
        return GetFileAttributesW(Env(L"CGL_CONTEXT_FILE").c_str())==INVALID_FILE_ATTRIBUTES?34:0;
    }
    if (mode == L"task" || mode == L"task-child" || (mode == L"silent-once" && attempt == 1)) return 0;
    if (mode == L"idle30") { Sleep(31000); return 0; }
    if (mode == L"timeout") { Sleep(1800); return 0; }
    if (mode == L"late") Sleep(1500);
    auto reply = Json::Object(); reply[L"schemaVersion"] = Json::Number(1); reply[L"runId"] = c.At(L"runId");
    reply[L"attemptId"] = c.At(L"attemptId"); reply[L"token"] = c.At(L"token"); reply[L"status"] = Json(L"ready");
    if ((mode == L"retry" && attempt == 1) || mode == L"permanent" || mode == L"child-alive" || mode == L"declined") {
        reply[L"status"] = Json(L"failed"); reply[L"errorCode"] = Json(L"fixture-failure"); reply[L"retryable"] = Json(mode != L"permanent");
    }
    if (mode == L"wrong-token") reply[L"token"] = Json(L"incorrect");
    if (mode == L"oversize") reply[L"padding"] = Json(std::wstring(automation::contract::ReplyBytes, L'x'));
    if (mode == L"invalid-failure") {
        reply[L"status"] = Json(L"failed"); reply[L"errorCode"] = Json(L"must-not-leak");
        reply[L"retryable"] = Json(true); reply[L"message"] = Json::Number(1);
    }
    if (mode == L"already-running") {
        const DWORD pid = static_cast<DWORD>(config.At(L"existingPid").Integer(1, MAXDWORD)); Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
        if (!process) return 91; reply[L"status"] = Json(L"already-running"); reply[L"readyProcessId"] = Json::Number(pid); reply[L"readyProcessCreationTime"] = Json(Stamp(process.value));
        if (config.Has(L"badStamp")) reply[L"readyProcessCreationTime"].text.pop_back();
    }
    const auto path = c.At(L"replyPath").String(); Write(path + L".tmp", reply);
    if (!MoveFileExW((path + L".tmp").c_str(), path.c_str(), MOVEFILE_WRITE_THROUGH)) return 92;
    if (mode == L"declined") {
        Handle release(OpenEventW(SYNCHRONIZE, FALSE, config.At(L"release").String().c_str()));
        return release && WaitForSingleObject(release.value, 20000) == WAIT_OBJECT_0 ? 0 : 94;
    }
    if (mode == L"invalid-failure") { Sleep(1800); return 0; }
    if (reply.At(L"status").String() == L"failed" || mode == L"crash" || mode == L"already-running" || mode == L"oversize") return mode == L"crash" ? 4 : 0;
    Sleep(1300); return 0;
}
static std::wstring legacyAfter,releaseChecker;
static DWORD Legacy(PCWSTR, PCWSTR, PCWSTR, int, PWSTR) {
    ++legacyCalls;
    if (!releaseChecker.empty()) Write(releaseChecker,Json::Object(),true);
    return legacyAfter.empty() || GetFileAttributesW(legacyAfter.c_str()) != INVALID_FILE_ATTRIBUTES ? ERROR_SUCCESS : ERROR_NOT_READY;
}
static setup::StartupReport Disable() { throw Invalid("unexpected-system-action"); }
struct Case {
    std::wstring root, package, manifest;
    setup::Paths paths;
    unsigned results = 0;
    Json document;
    Case(const std::wstring& base, PCWSTR name, const std::wstring& self, const std::wstring& mode, bool safe = false, DWORD attempts = 1) {
        root = Join(base, name); if (!CreateDirectoryW(root.c_str(), nullptr)) throw automation::IoError(GetLastError());
        package = Join(root, L"package"); if (!CreateDirectoryW(package.c_str(), nullptr)) throw automation::IoError(GetLastError());
        if (!CopyFileW(self.c_str(), Join(package, L"Addon.exe").c_str(), TRUE)) throw automation::IoError(GetLastError());
        paths = {Join(root, L"state"), Join(root, L"startup.lnk"), Join(Join(root, L"state"), L"Launcher settings.lnk"), Join(root, L"desktop.lnk"), Join(root, L".env")};
        manifest = Join(package, L"companion.json");
        document = automation::ParseJson("{\"schemaVersion\":1,\"id\":\"org.example.addon\",\"name\":\"Fixture\",\"version\":\"1.0.0\",\"requires\":[\"ready-file-v1\"],\"entry\":{\"runtime\":\"exe\",\"path\":\"Addon.exe\",\"arguments\":[\"--fixture\"]},\"readiness\":{\"mode\":\"signal\",\"timeoutMs\":3000},\"retry\":{\"maxAttempts\":1,\"delayMs\":250,\"safe\":false},\"config\":{}}");
        document[L"config"][L"mode"] = Json(mode); document[L"config"][L"capture"] = Json(Join(root, L"capture"));
        document[L"entry"][L"window"] = Json(L"hidden");
        document[L"retry"][L"safe"] = Json(safe); document[L"retry"][L"maxAttempts"] = Json::Number(attempts);
        if (safe) document[L"requires"].array.emplace_back(L"tracked-retry-v1");
        if (mode == L"task" || mode == L"task-child") { document[L"readiness"][L"mode"] = Json(L"exit-code"); document[L"requires"] = Json::Array(); if (safe) document[L"requires"].array.emplace_back(L"tracked-retry-v1"); }
        Save();
    }
    void Save() { Write(manifest, document, true); }
    Json Call(const std::wstring& operation, Json request = Json::Object(), bool replace = false) {
        setup::AutomationCommand command; command.operation = operation; command.resultPath = Join(root, L"api-" + std::to_wstring(++results) + L".json");
        if (operation == L"companion-register") command.manifestPath = manifest;
        if (operation == L"companion-remove") command.entryId = document.At(L"id").String();
        command.replaceManifest = replace; command.request = request; return setup::RunAutomation(command, paths, {nullptr, 0}, Disable, true);
    }
    void Register() { auto r = Call(L"companion-register"); if (r.At(L"exitCode").Integer(0, 255)) throw Invalid(automation::Utf8(r.At(L"code").String()).c_str()); }
    Json Run(bool full = true) {
        chain::RunOptions o;
        o.root = paths.defaultDirectory;
        o.launcher = Join(root, L"ChatGPTProxyLauncher.exe");
        o.feedback = 0;
        o.needResult = full;
        return chain::Run(o, L"C:\\isolated\\ChatGPT.exe", Legacy);
    }
    Json Capture(unsigned attempt = 1) { return automation::ParseJson(automation::ReadBytes(Join(root, L"capture-" + std::to_wstring(attempt) + L".json"))); }
};
static const Json& Last(const Json& report) { return report.At(L"entries").array.back(); }
static ULONGLONG CpuTime() {
    FILETIME born{}, end{}, kernel{}, user{}; GetProcessTimes(GetCurrentProcess(), &born, &end, &kernel, &user);
    return (static_cast<ULONGLONG>(kernel.dwHighDateTime) << 32) + kernel.dwLowDateTime + (static_cast<ULONGLONG>(user.dwHighDateTime) << 32) + user.dwLowDateTime;
}
static int DependencyPlanTests() {
    // Keep the fast ASCII check aligned with the general path validator.
    for (const auto stem : {L"con", L"prn", L"aux", L"nul", L"com", L"lpt", L"org", L"platform", L"con-app"}) {
        for (const auto suffix : {L"", L"0", L"1", L"2", L"9", L"10", L"1-api"}) {
            const auto id = std::wstring(stem) + suffix + L".project.component";
            bool expected = true;
            try { (void)automation::FullPath(L"C:\\" + id + L".json"); }
            catch (const Invalid&) { expected = false; }
            memory_fault::Scope noHeap(0);
            REQUIRE(chain::ValidId(id) == expected);
        }
    }
    for (const auto invalid : {L"", L"single", L"bad..id", L"bad.-id", L"bad.id-", L"bad.Name", L"com¹.test", L"a/b.c", L"1.a"})
        REQUIRE(!chain::ValidId(invalid));
    REQUIRE(chain::ValidId(L"a." + std::wstring(126, L'b')) && !chain::ValidId(L"a." + std::wstring(127, L'b')));
    // Registration appends a new row to a sorted snapshot. Do not assume
    // sorted IDs. Exercise the last bit and require every prior success.
    constexpr size_t count = automation::contract::Entries;
    std::vector<chain::Record> rows(count);
    for (size_t i = 0; i < count; ++i) {
        rows[i].id = L"org.example." + std::to_wstring(count + 100 - i);
        rows[i].entry.version = L"1.2.3";
        if (i) rows.front().entry.dependencies.push_back({rows[i].id, L"1.2.3"});
    }
    std::vector<size_t> order;
    chain::DependencyPlan plan;
    REQUIRE(chain::SortEntries(rows, order, &plan));
    REQUIRE(order.size() == count && order.back() == 0 && order.front() == count - 1);
    REQUIRE(plan.referenced.count() == count - 1 && !plan.referenced[0]);
    chain::DependencyPlan::Mask successes;
    successes.set();
    REQUIRE(plan.Ready(0, successes));
    for (size_t i = 1; i < count; ++i) {
        successes.reset(i);
        REQUIRE(!plan.Ready(0, successes));
        successes.set(i);
    }
    rows.back().entry.version = L"1.2.2";
    REQUIRE(chain::SortEntries(rows, order, &plan) && !plan.Ready(0, successes));
    rows.back().entry.version.clear();
    rows.back().entry.enabled = false;
    REQUIRE(chain::SortEntries(rows, order, &plan) && !plan.Ready(0, successes));
    rows.back().entry.enabled = true;
    rows.back().error = L"manifest-drive-unavailable";
    REQUIRE(chain::SortEntries(rows, order, &plan) && !plan.Ready(0, successes));
    REQUIRE(plan.Satisfied(0, successes) && !plan.Satisfied(0, plan.enabled));
    rows.back().error = L"invalid-entry";
    REQUIRE(chain::SortEntries(rows, order, &plan) && !plan.Ready(0, successes));
    rows.pop_back();
    REQUIRE(chain::SortEntries(rows, order, &plan) && !plan.Ready(0, successes));
    rows.back().entry.dependencies.push_back({rows.front().id, L""});
    REQUIRE(!chain::SortEntries(rows, order, &plan) && order.empty());
    REQUIRE(chain::SortEntries({}, order, &plan) && plan.referenced.none() && plan.unresolved.none() && plan.enabled.none());
    // Only the last two rows can run. A version mismatch blocks the next
    // row and its whole branch, even before any process reports readiness.
    rows.resize(count);
    for (size_t i = count; i--;) {
        auto& r = rows[i];
        r.id = L"org.example." + std::to_wstring(i);
        r.entry.version = L"1.0.0";
        r.entry.target = L"C:\\Fixture\\Example.exe";
        r.entry.dependencies.clear();
        if (i + 1 < count) r.entry.dependencies.push_back({rows[i + 1].id, i == count - 3 ? L"2.0.0" : L"1.0.0"});
        r.entry.arguments.emplace_back(std::wstring(8000, L'a'));
        r.entry.config[L"padding"] = Json(std::wstring(24000, L'b'));
    }
    REQUIRE(chain::SortEntries(rows, order, &plan) && order.front() == count - 1);
    {
        memory_fault::Scope noHeap(0);
        chain::ReleaseUnusedInputs(rows, order, plan);
        REQUIRE(!memory_fault::calls);
    }
    size_t retained = 0;
    for (size_t i = 0; i < count; ++i) {
        const auto& e = rows[i].entry;
        REQUIRE(!e.dependencies.capacity() && e.target == L"C:\\Fixture\\Example.exe");
        if (i < count - 2) REQUIRE(!e.arguments.capacity() && e.config.object.empty());
        else retained += e.arguments.at(0).size() + e.config.At(L"padding").String().size();
    }
    REQUIRE(retained == 64000);
    printf("PASS startup queue: %zu entries, %zu UTF-16 payload bytes retained before first wait\n", count, retained * sizeof(wchar_t));
    return 0;
}
static int TargetIndexTests() {
    std::array<std::wstring, automation::contract::Entries> paths;
    chain::ActiveTargets index;
    for (size_t i = 0; i < paths.size(); ++i) {
        paths[i] = L"C:\\目录\\É😀\\" + std::to_wstring((i * 17) % paths.size())
            + std::wstring((i % 3) * 64, L'x') + L".exe";
        index.Add(paths[i]);
        for (size_t j = 0; j <= i; ++j) {
            auto target = paths[j];
            target[0] = L'c';
            target[6] = L'é';
            for (size_t attempt = 0; attempt < 3; ++attempt) {
                const bool expected = std::any_of(paths.begin(), paths.begin() + i + 1,
                    [&](const auto& path) { return automation::SamePath(path, target); });
                {
                    memory_fault::Scope fail(0);
                    REQUIRE(index.Contains(target) == expected);
                }
                if (!attempt) target.back() = L'q';
                else if (attempt == 1) target.append(64, L'x'); // Same length mask as the preceding query.
            }
        }
    }
    try { index.Add(paths[0]); REQUIRE(false); }
    catch (const Invalid& error) { REQUIRE(std::string_view(error.what()) == "entry-limit"); }
    REQUIRE(index.Contains(paths[0]));
    // Equal lengths deliberately defeat the length mask. Exercise both ends of
    // the sorted range, gaps between entries and insertion after a lookup.
    std::array<std::wstring, automation::contract::Entries> equal;
    chain::ActiveTargets ordered;
    REQUIRE(!ordered.Contains(L"C:\\例\\1000.exe"));
    for (size_t i = 0; i < equal.size(); ++i) {
        equal[i] = L"C:\\例\\" + std::to_wstring(1000 + 2 * ((17 * i) % equal.size())) + L".exe";
        ordered.Add(equal[i]);
        for (size_t value = 1000; value <= 1000 + 2 * equal.size(); ++value) {
            const auto probe = L"c:\\例\\" + std::to_wstring(value) + L".EXE";
            const bool matched = std::any_of(equal.begin(), equal.begin() + i + 1,
                [&](const auto& path) { return automation::SamePath(path, probe); });
            memory_fault::Scope fail(0);
            REQUIRE(ordered.Contains(probe) == matched);
        }
        REQUIRE(!ordered.Contains(L"C:\\例\\0000.exe"));
    }
    puts("PASS target index: ordinal case, mask collisions, shuffled hits, gaps, bounds and capacity");
    return 0;
}
enum class PathSample { Mixed, SameLength, AllHit, AllMiss };
static int ConflictBenchmark(size_t registered, size_t ordinary, PathSample sample = PathSample::Mixed) {
    const bool shuffled = sample == PathSample::AllHit || sample == PathSample::AllMiss;
    const auto stem = L"C:\\Sample\\附加程序\\Tools\\Tool-";
    std::vector<chain::Record> entries(registered);
    for (size_t i = 0; i < registered; ++i) {
        entries[i].entry.enabled = true;
        const auto suffix = shuffled ? 2 * ((i * 17) % registered) : i;
        entries[i].entry.target = stem + std::to_wstring(1000 + suffix) + L".exe";
    }
    std::vector<std::wstring> targets;
    for (size_t i = 0; i < ordinary; ++i) {
        if (shuffled) {
            const auto suffix = 2 * ((i * 13) % registered) + (sample == PathSample::AllMiss ? 1 : 0);
            targets.push_back(stem + std::to_wstring(1000 + suffix) + L".EXE");
        } else if ((i + 1) % 8 == 0) targets.push_back(L"c:\\sample\\附加程序\\TOOLS\\tool-" + std::to_wstring(1000 + i % registered) + L".EXE");
        else if (sample == PathSample::SameLength) targets.push_back(stem + std::to_wstring(2000 + i) + L".exe");
        else targets.push_back(L"C:\\Sample\\StartupApps\\Ordinary-" + std::to_wstring(i) + L".exe");
    }
    const auto expected = shuffled ? (sample == PathSample::AllHit ? ordinary : 0) : ordinary / 8;
    const char* label = sample == PathSample::SameLength ? " (same length)" : sample == PathSample::AllHit
        ? " (shuffled hits)" : sample == PathSample::AllMiss ? " (shuffled misses)" : "";
    std::array<double, 21> elapsed{};
    LARGE_INTEGER frequency{}; QueryPerformanceFrequency(&frequency);
    const size_t rounds = ordinary >= 64 ? 12 : 1000;
    Json output = Json::Array();
    size_t calls = 0, bytes = 0;
    for (auto& time : elapsed) {
        LARGE_INTEGER first{}, last{};
        size_t skipped = 0;
        QueryPerformanceCounter(&first);
        {
            memory_fault::Scope count;
            for (size_t i = 0; i < rounds; ++i) {
                chain::LegacyObserver observer(output, entries, true);
                for (const auto& target : targets) if (!observer.Allow(target)) ++skipped;
            }
            calls = memory_fault::calls / rounds;
            bytes = memory_fault::bytes / rounds;
        }
        QueryPerformanceCounter(&last);
        REQUIRE(skipped == expected * rounds);
        time = (last.QuadPart - first.QuadPart) * 1e6 / frequency.QuadPart / rounds;
    }
    std::sort(elapsed.begin(), elapsed.end());
    printf("CONFLICT %zu registered x %zu ordinary%s: median=%.3f us, %zu allocations, %zu bytes (includes index, excludes file I/O)\n",
        registered, ordinary, label, elapsed[elapsed.size()/2], calls, bytes);
    return 0;
}
// Real directory and lock, simulated ordinary CreateProcess successes. This also
// accounts for environment preparation, filtering and the launcher's result.
static int OrdinaryBenchmark(const std::wstring& base, bool batch) {
    chain::RunOptions options{Join(base, batch ? L"scripts" : L"ordinary"), L"", 0, false};
    REQUIRE(CreateDirectoryW(options.root.c_str(), nullptr));
    const auto folder = Join(options.root, companions::Folder);
    REQUIRE(CreateDirectoryW(folder.c_str(), nullptr));
    constexpr unsigned count = 256;
    for (unsigned i = 0; i < count; ++i) {
        const auto path = Join(folder, L"Sample-" + std::to_wstring(i) + (batch ? L".cmd" : L".exe"));
        Handle file(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
        REQUIRE(file);
    }
    LARGE_INTEGER frequency{}; QueryPerformanceFrequency(&frequency);
    for (bool full : {false, true}) {
        options.needResult = full;
        chain::Run(options, L"ChatGPT.exe", Legacy);
        std::array<double, 21> duration{};
        size_t calls = 0, bytes = 0;
        for (auto& elapsed : duration) {
            legacyCalls = 0;
            LARGE_INTEGER begin{}, end{};
            QueryPerformanceCounter(&begin);
            {
                memory_fault::Scope measure;
                const auto result = chain::Run(options, L"ChatGPT.exe", Legacy);
                calls = memory_fault::calls;
                bytes = memory_fault::bytes;
                REQUIRE(legacyCalls == count);
                if (full) {
                    REQUIRE(result.At(L"exitCode").Integer(0,255)==0 && result.At(L"entries").array.size()==count);
                } else REQUIRE(result.type==Json::Type::Object && result.object.empty());
            }
            QueryPerformanceCounter(&end);
            elapsed = (end.QuadPart - begin.QuadPart) * 1e6 / frequency.QuadPart;
        }
        std::sort(duration.begin(), duration.end());
        printf("ORDINARY %s %s 256 files: median=%.3f us, %zu allocations, %zu bytes (includes file I/O, excludes CreateProcess)\n",
            batch ? "batch" : "exe", full ? "explicit" : "automatic", duration[duration.size()/2], calls, bytes);
    }
    legacyCalls = 0;
    return 0;
}
// Every entry needs all earlier entries. Exercise the protocol limit with
// real files and path checks, without launching any child processes.
static int DependencyBenchmark(const std::wstring& base, const std::wstring& self) {
    Case fixture(base, L"dense-graph", self, L"task");
    fixture.Register();
    auto saved = chain::ReadRegistry(fixture.paths.defaultDirectory).front().json;
    auto& deps = fixture.document[L"dependsOn"] = Json::Array();
    const auto folder = Join(fixture.paths.defaultDirectory, automation::contract::RegistryFolder);
    constexpr size_t count = automation::contract::Entries;
    std::array<std::wstring, count> ids;
    ids.front() = saved.At(L"id").String();
    for (size_t i = 1; i < count; ++i) {
        ids[i] = ids.front() + std::to_wstring(i + 100);
        auto& dep = deps.array.emplace_back(Json::Object());
        dep[L"id"] = Json(ids[i - 1]);
        dep[L"minimumVersion"] = Json(L"1.0.0");
        const auto file = Join(fixture.package, ids[i] + L".json");
        fixture.document[L"id"] = Json(ids[i]);
        Write(file, fixture.document);
        saved[L"id"] = Json(ids[i]);
        saved[L"manifestPath"] = Json(file);
        Write(Join(folder, ids[i] + L".json"), saved);
    }
    LARGE_INTEGER frequency{};
    QueryPerformanceFrequency(&frequency);
    for (bool files : {false, true}) {
        std::array<double, 15> samples{};
        size_t calls = 0, bytes = 0;
        for (auto& elapsed : samples) {
            LARGE_INTEGER start{}, finish{};
            QueryPerformanceCounter(&start);
            {
                memory_fault::Scope scope;
                if (files) {
                    std::vector<chain::Record> records;
                    std::vector<size_t> order;
                    chain::DependencyPlan plan;
                    REQUIRE(chain::ReadRegistryOrder(fixture.paths.defaultDirectory, records, order,
                        chain::RegistrationJson::Dispatch, nullptr, nullptr, &plan));
                    REQUIRE(records.size() == count && order.size() == count);
                    for (size_t i = 0; i < count; ++i) {
                        const auto& r = records[order[i]];
                        REQUIRE(r.error.empty() && r.id == ids[i] && r.entry.dependencies.size() == i);
                        REQUIRE(plan.Ready(order[i], plan.enabled));
                    }
                } else {
                    for (size_t i = 1; i < count; ++i)
                        for (size_t j = 0; j < i; ++j) REQUIRE(chain::ValidId(ids[j]));
                }
                calls = memory_fault::calls;
                bytes = memory_fault::bytes;
            }
            QueryPerformanceCounter(&finish);
            elapsed = (finish.QuadPart - start.QuadPart) * 1e6 / frequency.QuadPart;
        }
        std::sort(samples.begin(), samples.end());
        printf("DEPENDENCIES %s %zu entries: p50=%.3f us, %zu allocations, %zu bytes\n",
            files ? "read + sort" : "ID checks only", count, samples[samples.size()/2], calls, bytes);
    }
    return 0;
}
static int MissingHost(const std::wstring& base, const std::wstring& self, bool benchmark) {
    Case item(base, L"missing-host", self, L"task");
    item.document[L"entry"][L"runtime"] = Json(L"python");
    item.document[L"entry"][L"path"] = Json(L"fixture.py");
    Write(Join(item.package, L"fixture.py"), Json::Object());
    item.Save(); item.Register();
    struct Restore {
        std::wstring path;
        ~Restore() { SetEnvironmentVariableW(L"PATH", path.empty() ? nullptr : path.c_str()); }
    } restore{Env(L"PATH")};
    REQUIRE(SetEnvironmentVariableW(L"PATH", L".;relative"));
    const auto reads = chain::deploymentReads, writes = contextWrites;
    LARGE_INTEGER frequency{};
    QueryPerformanceFrequency(&frequency);
    std::array<double, 15> samples{};
    size_t calls = 0, bytes = 0;
    for (auto& sample : samples) {
        LARGE_INTEGER start{}, end{};
        QueryPerformanceCounter(&start);
        {
            memory_fault::Scope count;
            const auto result = item.Run();
            const auto& failure = Last(result);
            calls = memory_fault::calls; bytes = memory_fault::bytes;
            REQUIRE(failure.At(L"status").String() == L"failed" && failure.At(L"code").String() == L"runtime-missing");
            REQUIRE(failure.At(L"attempts").Integer(0, 3) == 1);
        }
        QueryPerformanceCounter(&end);
        sample = (end.QuadPart - start.QuadPart) * 1e3 / frequency.QuadPart;
        if (!benchmark) break;
    }
    if (benchmark) {
        std::sort(samples.begin(), samples.end());
        printf("MISSING HOST %zu checks: discoveries=%u, writes=%u, p50=%.3f ms, %zu allocations, %zu bytes per run\n",
            samples.size(), chain::deploymentReads - reads, contextWrites - writes, samples[samples.size()/2], calls, bytes);
    }
    REQUIRE(reads == chain::deploymentReads && writes == contextWrites);
    return 0;
}
// Run from the repository root. Use the shipped manifest verbatim, but
// replace the executable, clock and registry with isolated test fixtures.
static int DeferredCheckerBenchmark(const std::wstring& base, const std::wstring& self) {
    const auto root = Join(base, L"deferred");
    const auto registry = Join(root, automation::contract::RegistryFolder);
    const auto manifest = Join(updates::Directory(root), L"companion.json");
    REQUIRE(CreateDirectoryW(root.c_str(), nullptr) && CreateDirectoryW(registry.c_str(), nullptr));
    REQUIRE(CreateDirectoryW(updates::Directory(root).c_str(), nullptr));
    REQUIRE(CopyFileW(self.c_str(), updates::Image(root).c_str(), TRUE));
    REQUIRE(CopyFileW(L"src\\UpdateProgram.json", manifest.c_str(), TRUE));
    auto row = Json::Object();
    row[L"schemaVersion"] = Json::Number(automation::contract::RegistrySchema);
    row[L"managedBy"] = Json(automation::contract::ManagedBy);
    row[L"id"] = Json(updates::CheckerId);
    row[L"manifestPath"] = Json(manifest);
    row[L"overrides"] = Json::Object();
    Write(Join(registry, std::wstring(updates::CheckerId) + L".json"), row);
    chain::RunOptions options;
    options.root = root;
    updates::notDue = true;
    const auto reads = chain::deploymentReads, writes = contextWrites, scans = companions::reserveScans;
    const auto run = [&] { return chain::Run(options, L"C:\\isolated\\ChatGPT.exe", Legacy); };
    options.needResult = true;
    const auto warm = run();
    REQUIRE(warm.At(L"entries").array.size() == 1);
    REQUIRE(Last(warm).At(L"status").String() == L"completed" && Last(warm).At(L"attempts").Integer(0, 3) == 0);
    options.needResult = false;
    LARGE_INTEGER frequency{};
    QueryPerformanceFrequency(&frequency);
    std::array<double, 200> times{};
    const auto cpu = CpuTime();
    for (auto& time : times) {
        LARGE_INTEGER begin{}, end{};
        QueryPerformanceCounter(&begin);
        REQUIRE(run().object.empty());
        QueryPerformanceCounter(&end);
        time = (end.QuadPart - begin.QuadPart) * 1000.0 / frequency.QuadPart;
    }
    const double spent = (CpuTime() - cpu) / 10000.0;
    updates::notDue = false;
    REQUIRE(reads == chain::deploymentReads && writes == contextWrites && scans == companions::reserveScans);
    std::sort(times.begin(), times.end());
    printf("DEFERRED checker %zu runs: p50=%.3f ms p95=%.3f ms total CPU=%.3f ms discoveries=0 writes=0 reserve scans=0\n",
        times.size(), times[times.size()/2], times[times.size()*95/100-1], spent);
    return 0;
}
static int RegistrationBenchmark(const std::wstring& base, const std::wstring& self) {
    REQUIRE(!DeferredCheckerBenchmark(base, self));
    REQUIRE(!MissingHost(base, self, true));
    REQUIRE(!DependencyBenchmark(base, self));
    REQUIRE(!ConflictBenchmark(1, 1) && !ConflictBenchmark(8, 8));
    REQUIRE(!ConflictBenchmark(32, 256) && !ConflictBenchmark(32, 256, PathSample::SameLength));
    REQUIRE(!ConflictBenchmark(32, 256, PathSample::AllHit) && !ConflictBenchmark(32, 256, PathSample::AllMiss));
    REQUIRE(!OrdinaryBenchmark(base, false) && !OrdinaryBenchmark(base, true));
    Case item(base, L"registration", self, L"task");
    item.Register();
    auto request = automation::ParseJson(R"({"schemaVersion":1,"id":"org.example.addon","overrides":{"config":{}}})");
    request[L"overrides"][L"config"][L"padding"] = Json(std::wstring(24000, L'x'));
    auto configure = [&] {
        bool committed = false;
        auto warnings = Json::Array();
        chain::RegistryCommand(L"companion-configure", item.paths, L"", L"", request, false, committed, warnings);
        return committed;
    };
    REQUIRE(configure());
    LARGE_INTEGER frequency{};
    QueryPerformanceFrequency(&frequency);
    std::array<double, 15> times{};
    size_t calls = 0, bytes = 0;
    for (auto& time : times) {
        LARGE_INTEGER begin{}, end{};
        QueryPerformanceCounter(&begin);
        {
            memory_fault::Scope scope;
            REQUIRE(!configure());
            calls = memory_fault::calls;
            bytes = memory_fault::bytes;
        }
        QueryPerformanceCounter(&end);
        time = (end.QuadPart - begin.QuadPart) * 1000.0 / frequency.QuadPart;
    }
    std::sort(times.begin(), times.end());
    printf("REGISTRY unchanged overrides: %zu allocations, %zu requested bytes; p50=%.3f ms (24 KB config, 15 checks)\n",
        calls, bytes, times[times.size() / 2]);
    const auto records = chain::ReadRegistry(item.paths.defaultDirectory);
    REQUIRE(records.size() == 1 && records.front().error.empty());
    REQUIRE(records.front().entry.config.At(L"padding").String().size() == 24000);
    // All scans must validate every override. Only callers requesting full
    // effective inputs retain disabled payloads. Exclude allocator overhead.
    const auto folder = Join(item.paths.defaultDirectory, automation::contract::RegistryFolder);
    auto saved = records.front().json;
    saved[L"overrides"][L"enabled"] = Json(false);
    saved[L"overrides"][L"arguments"] = Json::Array();
    saved[L"overrides"][L"arguments"].array.emplace_back(std::wstring(8000, L'a'));
    constexpr auto count = automation::contract::Entries;
    for (size_t i = 0; i < count; ++i) {
        const auto id = i ? records.front().id + std::to_wstring(i) : records.front().id;
        saved[L"id"] = Json(id);
        Write(Join(folder, id + L".json"), saved, !i);
    }
    for (const auto mode : {chain::RegistrationJson::Discard, chain::RegistrationJson::Dispatch, chain::RegistrationJson::Metadata}) {
        const auto disabled = chain::ReadRegistry(item.paths.defaultDirectory, mode);
        REQUIRE(disabled.size() == count);
        size_t retained = 0;
        for (const auto& row : disabled) {
            REQUIRE(row.error.empty() && !row.entry.enabled && row.entry.id == row.id);
            for (const auto& arg : row.entry.arguments) retained += arg.size();
            if (row.entry.config.Has(L"padding")) retained += row.entry.config.At(L"padding").String().size();
        }
        const bool effective = mode == chain::RegistrationJson::Discard;
        REQUIRE(retained == (effective ? count * 32000 : 0));
        printf("DISABLED %s %zu entries: retained UTF-16 payload bytes=%zu\n",
            effective ? "effective" : mode == chain::RegistrationJson::Dispatch ? "dispatch" : "metadata",
            count, retained * sizeof(wchar_t));
    }
    return 0;
}
static int CheckContextEncoding(bool benchmark) {
    using namespace automation::contract;
    chain::Entry entry;
    entry.id = L"org.example.test";
    entry.version = L"1.0.1";
    entry.config = automation::ParseJson(R"({"settings":[true,12,"字符串",null,{"unicode":"\ud83d\ude00"}]})");
    entry.arguments = {L"", L"\t\\\"", L"日文 和 中文", L"final\\", L"\x0001\x001f"};
    chain::Execution run;
    run.launcher = L"C:\\路径\\Test.exe";
    run.deployment = L"managed";
    const chain::ReplyIdentity identity{L"run", L"attempt", L"token"};
    const auto encode = [&] {
        return chain::EncodeContext(entry, run, identity, 2, L"deadline", L"reply");
    };
    auto expected = automation::ParseJson(R"({"chatgpt":{"readiness":"unknown","processCreated":true},
        "token":"token","runId":"run","attemptId":"attempt","deadlineUtc":"deadline",
        "launcher":{"deploymentState":"managed"},"entry":{"id":"org.example.test","version":"1.0.1","attempt":2},
        "input":{"arguments":[]}})");
    expected[L"protocolVersion"] = Json::Number(ChainProtocol);
    expected[L"schemaVersion"] = Json::Number(ContextSchema);
    expected[L"launcher"][L"path"] = Json(run.launcher);
    expected[L"launcher"][L"version"] = Json(automation::FromUtf8(APP_VERSION_TEXT));
    expected[L"input"][L"config"] = entry.config;
    for (const auto& arg : entry.arguments) expected[L"input"][L"arguments"].array.emplace_back(arg);
    for (const bool signal : {false, true}) {
        entry.signal = signal;
        if (signal) expected[L"replyPath"] = Json(L"reply");
        try { memory_fault::Scope fail(0); (void)encode(); REQUIRE(false); }
        catch (const std::bad_alloc&) {}
        REQUIRE(encode() == automation::WriteJson(expected));
        REQUIRE(automation::SameJson(entry.config, expected.At(L"input").At(L"config")));
    }
    const automation::JsonField duplicate[] = {{L"duplicate", L"one"}, {L"duplicate", L"two"}};
    try { (void)automation::WriteBoundedObject(duplicate, JsonBytes, "too-large"); REQUIRE(false); }
    catch (const Invalid& ex) { REQUIRE(std::string_view(ex.what()) == "unordered-json-fields"); }
    entry.arguments.assign(Arguments, std::wstring(200, L'x'));
    const auto encoded = encode();
    size_t calls = 0, bytes = 0;
    {
        memory_fault::Scope measure;
        REQUIRE(encode() == encoded);
        calls = memory_fault::calls; bytes = memory_fault::bytes;
    }
    REQUIRE(calls == 1);
    if (benchmark) {
        LARGE_INTEGER begin{}, end{}, frequency{};
        QueryPerformanceFrequency(&frequency);
        QueryPerformanceCounter(&begin);
        for (unsigned i = 0; i < 2000; ++i) REQUIRE(encode().size() == encoded.size());
        QueryPerformanceCounter(&end);
        printf("CONTEXT encoding 128 arguments: %zu allocations, %zu requested bytes, us=%.3f\n",
               calls, bytes, (end.QuadPart - begin.QuadPart) * 500.0 / frequency.QuadPart);
    }
    entry.config = Json::Object();
    entry.config[L"padding"] = Json(L"");
    entry.config[L"padding"].text.assign(JsonBytes - encode().size(), L'x');
    REQUIRE(encode().size() == JsonBytes);
    entry.config[L"padding"].text.push_back(L'x');
    try { (void)encode(); REQUIRE(false); }
    catch (const Invalid& ex) { REQUIRE(std::string_view(ex.what()) == "context-too-large"); }
    entry.config[L"padding"].text.assign(12000, L'\n');
    try { (void)encode(); REQUIRE(false); }
    catch (const Invalid& ex) { REQUIRE(std::string_view(ex.what()) == "context-too-large"); }
    REQUIRE(entry.config.At(L"padding").text == std::wstring(12000, L'\n'));
    {
        memory_fault::Scope noAllocation(0);
        chain::ReleaseInput(entry);
        chain::ReleaseInput(entry);
        REQUIRE(!memory_fault::calls && entry.config.object.empty() && !entry.arguments.capacity());
    }
    entry.config = Json::Object();
    auto* node = &entry.config;
    for (unsigned i = 2; i < OutputDepth; ++i) {
        *node = Json::Array(); node->array.emplace_back(); node = &node->array.back();
    }
    REQUIRE(!encode().empty());
    *node = Json::Array(); node->array.emplace_back();
    try { (void)encode(); REQUIRE(false); }
    catch (const Invalid& ex) { REQUIRE(std::string_view(ex.what()) == "json-too-deep"); }
    return 0;
}
static int ContextBenchmark(const std::wstring& base, const std::wstring& self) {
    LARGE_INTEGER frequency{}; QueryPerformanceFrequency(&frequency);
    std::vector<double> times;
    for (unsigned i = 0; i != 6; ++i) {
        Case item(base, (L"context-" + std::to_wstring(i)).c_str(), self, L"task");
        item.document[L"config"][L"padding"] = Json(std::wstring(24000, L'x'));
        item.document[L"entry"][L"arguments"].array.emplace_back(L"");
        item.document[L"entry"][L"arguments"].array.emplace_back(L"中文 空格");
        item.document[L"entry"][L"arguments"].array.emplace_back(L"quote\"tail");
        item.Save(); item.Register();
        syntheticEnvironment = L"PATH=C:\\Windows\\System32\0\0";
        singleWaits = groupWaits = 0;
        measureDispatch = true; dispatchAllocations = dispatchBytes = 0;
        Json report;
        QueryPerformanceCounter(&dispatchStarted);
        { memory_fault::Scope count; report = item.Run(); }
        measureDispatch = false; syntheticEnvironment = nullptr;
        REQUIRE(Last(report).At(L"status").String() == L"completed" && dispatchAllocations);
        REQUIRE(singleWaits == 1 && !groupWaits);
        const auto capture = item.Capture();
        REQUIRE(capture.At(L"input").At(L"config").At(L"padding").String().size() == 24000);
        REQUIRE(capture.At(L"input").At(L"arguments").array[1].String().empty());
        REQUIRE(capture.At(L"args").array[2].String() == L"中文 空格" && capture.At(L"args").array[3].String() == L"quote\"tail");
        if (i) times.push_back((dispatchCreated.QuadPart - dispatchStarted.QuadPart) * 1000.0 / frequency.QuadPart);
    }
    std::sort(times.begin(), times.end());
    printf("TASK WAIT single=%u multi=%u\n", singleWaits, groupWaits);
    printf("CONTEXT preparation: %zu allocations, %zu requested bytes; p50=%.3f ms min=%.3f max=%.3f (24 KB config; includes local IO, excludes process creation)\n",
        dispatchAllocations, dispatchBytes, times[2], times.front(), times.back());
    return 0;
}
enum class FailureCase { NoTracking, LastAttempt, DefaultTimeout, NoRetryBudget, ShortRetryWindow };
static int TerminalFailure(const std::wstring& base, const std::wstring& self, FailureCase test) {
    const bool tracked = test != FailureCase::NoTracking;
    const bool brief = test == FailureCase::ShortRetryWindow;
    const bool limited = test == FailureCase::NoRetryBudget || brief;
    const auto eventName = L"Local\\CGL.terminal." + std::to_wstring(GetCurrentProcessId()) + L"." +
        std::to_wstring(GetTickCount64());
    Handle released(CreateEventW(nullptr, TRUE, FALSE, eventName.c_str()));
    REQUIRE(released && GetLastError() != ERROR_ALREADY_EXISTS);
    Case item(base, limited ? (brief ? L"short-window" : L"no-budget") : (tracked ? L"last-attempt" : L"no-retry"),
              self, L"declined", tracked, limited ? 2 : 1);
    if (test == FailureCase::DefaultTimeout) item.document[L"readiness"].object.erase(L"timeoutMs");
    if (limited) item.document[L"retry"][L"delayMs"] = Json::Number(3000);
    item.document[L"config"][L"release"] = Json(eventName);
    item.Save(); item.Register();
    if (limited) {
        // Budget for the next cleanup, delay and observation is either gone or about to expire.
        auto policy = automation::ParseJson(R"({"schemaVersion":1,"budgetMs":3500,"feedback":"quiet"})");
        if (brief) policy[L"budgetMs"] = Json::Number(5000);
        Write(Join(item.paths.defaultDirectory, L"companion-policy.json"), policy);
    }
    LARGE_INTEGER frequency{}, start{}, end{};
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&start);
    const auto result = item.Run();
    QueryPerformanceCounter(&end);
    const auto& entry = Last(result);
    const auto pid = static_cast<DWORD>(item.Capture().At(L"pid").Integer(1, MAXDWORD));
    Handle child(OpenProcess(SYNCHRONIZE, FALSE, pid));
    const bool running = child && WaitForSingleObject(child.value, 0) == WAIT_TIMEOUT;
    REQUIRE(SetEvent(released.value) && running && WaitForSingleObject(child.value, 3000) == WAIT_OBJECT_0);
    printf("TERMINAL tracked=%d limited=%d ms=%.3f\n", int(tracked), int(limited), (end.QuadPart - start.QuadPart) * 1e3 / frequency.QuadPart);
    REQUIRE(entry.At(L"status").String() == L"failed" && entry.At(L"code").String() == L"fixture-failure");
    REQUIRE(entry.At(L"attempts").Integer(1, 3) == 1);
    return 0;
}
static int DrainBenchmark(const std::wstring& base, const std::wstring& self) {
    REQUIRE(!TerminalFailure(base, self, FailureCase::NoRetryBudget));
    REQUIRE(!TerminalFailure(base, self, FailureCase::DefaultTimeout));
    LARGE_INTEGER frequency{};
    QueryPerformanceFrequency(&frequency);
    for (bool fallback : {false, true}) {
        std::array<double, 7> times{};
        unsigned waits = 0;
        for (unsigned i = 0; i <= times.size(); ++i) {
            Case item(base, (std::wstring(fallback ? L"poll-" : L"member-") + std::to_wstring(i)).c_str(),
                      self, L"task-child", true, 2);
            item.document[L"config"][L"shortChild"] = Json(true);
            item.Save(); item.Register();
            LARGE_INTEGER start{}, end{};
            rejectMemberList = fallback;
            taskExitReads = memberWaits = 0;
            QueryPerformanceCounter(&start);
            const auto report = item.Run();
            QueryPerformanceCounter(&end);
            rejectMemberList = false;
            REQUIRE(Last(report).At(L"status").String() == L"completed" && taskExitReads == 1);
            REQUIRE(Last(report).At(L"attempts").Integer(1, 2) == 1);
            if (!i) continue;
            times[i-1] = (end.QuadPart - start.QuadPart) * 1e3 / frequency.QuadPart;
            waits += memberWaits;
        }
        if (fallback) REQUIRE(!waits);
        std::sort(times.begin(), times.end());
        printf("DRAIN fallback=%d p50=%.3f ms member_waits=%u samples=%zu\n",
               int(fallback), times[times.size()/2], waits, times.size());
    }
    return 0;
}
static int Benchmark(const std::wstring& base, const std::wstring& self) {
    chain::RunOptions options; options.root = Join(base, L"empty"); options.feedback = 0;
    LARGE_INTEGER frequency{}; QueryPerformanceFrequency(&frequency);
    auto sample = [&](bool modern) {
        std::vector<double> times;
        for (unsigned i = 0; i < 220; ++i) {
            LARGE_INTEGER first{}, last{}; QueryPerformanceCounter(&first);
            if (modern) chain::Run(options, L"C:\\isolated\\ChatGPT.exe", Legacy);
            else companions::RunFolder(Join(options.root, companions::Folder), L"C:\\isolated\\ChatGPT.exe", Legacy, nullptr, MAXULONGLONG);
            QueryPerformanceCounter(&last);
            if (i >= 20) times.push_back((last.QuadPart - first.QuadPart) * 1000.0 / frequency.QuadPart);
        }
        std::sort(times.begin(), times.end()); return times;
    };
    const auto old = sample(false);
    PROCESS_MEMORY_COUNTERS_EX before{}, after{}; before.cb = sizeof(before); after.cb = sizeof(after);
    REQUIRE(GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&before), sizeof(before)));
    DWORD handlesBefore = 0, handlesAfter = 0; REQUIRE(GetProcessHandleCount(GetCurrentProcess(), &handlesBefore));
    const auto current = sample(true);
    REQUIRE(GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&after), sizeof(after)));
    REQUIRE(GetProcessHandleCount(GetCurrentProcess(), &handlesAfter) && handlesBefore == handlesAfter);
    printf("EMPTY 200 samples ms: legacy p50=%.4f p95=%.4f; chain p50=%.4f p95=%.4f; private delta=%lld; peak commit delta=%lld; handles delta=0\n",
        old[100], old[189], current[100], current[189], static_cast<long long>(after.PrivateUsage) - before.PrivateUsage,
        static_cast<long long>(after.PeakPagefileUsage) - before.PeakPagefileUsage);
    Case idle(base, L"idle30", self, L"idle30", true); idle.document[L"readiness"][L"timeoutMs"] = Json::Number(30000); idle.Save(); idle.Register();
    const auto cpu = CpuTime(), started = GetTickCount64(); const auto report = idle.Run();
    const auto elapsed = GetTickCount64() - started; const double spent = (CpuTime() - cpu) / 10000.0;
    REQUIRE(Last(report).At(L"status").String() == L"timeout-running");
    printf("WAIT elapsed=%llu ms; parent CPU=%.3f ms; child not killed\n", elapsed, spent);
    Handle child(OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(idle.Capture().At(L"pid").Integer(1, MAXDWORD))));
    REQUIRE(child && WaitForSingleObject(child.value, 3000) == WAIT_OBJECT_0);
    return 0;
}
#include "../extensions/chatroute/Restart.h"
#include "chatroute-tests.h"
int wmain(int argc, wchar_t** argv) {
    if (argc > 1 && !wcscmp(argv[1], L"--short-child")) { Sleep(40); return 0; }
    if (argc > 1 && !wcscmp(argv[1], L"--linger")) { Sleep(2200); return 0; }
    try {
        if (!Env(L"CGL_CONTEXT_FILE").empty()) return Fixture(argc, argv);
        const bool benchmark = argc == 3 && !wcscmp(argv[2], L"--benchmark");
        const bool registration = argc == 3 && !wcscmp(argv[2], L"--benchmark-registration");
        const bool drain = argc == 3 && !wcscmp(argv[2], L"--benchmark-drain");
        const bool contextBenchmark = argc == 3 && !wcscmp(argv[2], L"--benchmark-context");
        const bool routeTest = argc == 3 && !wcscmp(argv[2], L"--chatroute");
        if (argc != 2 && !drain && !benchmark && !contextBenchmark && !registration && !routeTest) return 2;
        REQUIRE(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)));
        SetEnvironmentVariableW(L"CHATGPT_PROXY_LAUNCHER_COMPANION", nullptr);
        const auto base = Join(argv[1], L"chain-tests-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
        REQUIRE(CreateDirectoryW(base.c_str(), nullptr)); wchar_t self[32768]{}; GetModuleFileNameW(nullptr, self, 32768);
        protocolTempRoot = base + L"\\";
        if (routeTest) { const auto code = chatroute_tests::Run(base, self); CoUninitialize(); return code; }
        if (registration) { const auto code = RegistrationBenchmark(base, self); CoUninitialize(); return code; }
        if (benchmark || contextBenchmark || drain) elevationTest = ElevationTest::Actual;
        if (drain) { const auto code = DrainBenchmark(base, self); CoUninitialize(); return code; }
        if (benchmark) { const auto code = Benchmark(base, self); CoUninitialize(); return code; }
        REQUIRE(!CheckContextEncoding(contextBenchmark));
        if (contextBenchmark) { const auto code = ContextBenchmark(base, self); CoUninitialize(); return code; }
        REQUIRE(!DependencyPlanTests());
        REQUIRE(!MissingHost(base, self, false));
        for (const bool signal : {false, true}) for (const bool stray : {false, true}) {
            std::wstring path;
            chain::cleanupDeletes = 0;
            {
                chain::AttemptSecurity security;
                std::optional<chain::AttemptFiles> attempt(std::in_place);
                auto& files = *attempt;
                files.Create(chain::Random(), security, signal);
                path = files.folder;
                REQUIRE(files.reply.empty() == !signal);
                Write(files.context, Json::Object());
                if (stray) {
                    Write(Join(path, L"reply.json"), Json::Object());
                    Write(Join(path, L"reply.json.tmp"), Json::Object());
                }
                memory_fault::Scope deny(0);
                attempt.reset();
                REQUIRE(!memory_fault::calls);
            }
            REQUIRE(chain::cleanupDeletes == (signal || stray ? 3u : 1u));
            REQUIRE(GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_FILE_NOT_FOUND);
        }
        {
            const std::wstring maximum = L"2147483647.2147483647.2147483647";
            const std::wstring zero = L"0.0.0";
            {
                memory_fault::Scope fault(0);
                REQUIRE(chain::CompareVersion(maximum, zero) == 1);
                REQUIRE(chain::CompareVersion(zero, maximum) == -1);
                REQUIRE(chain::CompareVersion(maximum, maximum) == 0);
            }
            for (auto bad : {L"", L"1", L"1.2", L"0..0", L".2.0", L"1.2.", L"1.2.3.", L"1.2.3.4",
                L"1.2.+3", L"1.02.3", L"０.0.0", L"21474836470.0.0", L"0.1.999999999x"}) {
                try { chain::CompareVersion(bad, zero); REQUIRE(false); }
                catch (const Invalid& ex) { REQUIRE(std::string_view(ex.what()) == "invalid-version"); }
            }
            try { chain::CompareVersion(L"0.2147483648.0", zero); REQUIRE(false); }
            catch (const Invalid& ex) { REQUIRE(std::string_view(ex.what()) == "version-overflow"); }
        }
        {
            const auto resultPath = Join(base, L"failed-folder-result.json");
            const auto arguments = L"--launcher-chain --result " + automation::Quote(resultPath) + L" --";
            chain::Invocation invocation;
            const auto bytes = (base.size() + 1) * sizeof(wchar_t);
            failedFolderBuffer = static_cast<PWSTR>(CoTaskMemAlloc(bytes));
            REQUIRE(failedFolderBuffer);
            CopyMemory(failedFolderBuffer, base.c_str(), bytes);
            const int status = invocation.Parse(arguments.c_str());
            const bool released = failedFolderBuffer == nullptr;
            if (!released) TestTaskFree(failedFolderBuffer);
            REQUIRE(status == 20 && released && !invocation.output.Ready());
            REQUIRE(GetFileAttributesW(resultPath.c_str()) == INVALID_FILE_ATTRIBUTES);
            puts("PASS chain folder lookup failure: API buffer released, no result file created");
        }
        Case unreadablePolicy(base, L"unreadable-policy", self, L"task"); unreadablePolicy.Register();
        const auto policyPath = Join(unreadablePolicy.paths.defaultDirectory, automation::contract::PolicyFile);
        automation::Handle heldPolicy(CreateFileW(policyPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr));
        REQUIRE(heldPolicy);
        automation::WriteBytes(heldPolicy.value, R"({"schemaVersion":1,"budgetMs":30000,"feedback":"quiet"})");
        const auto policyFailure = unreadablePolicy.Run();
        heldPolicy.Reset();
        REQUIRE(policyFailure.At(L"exitCode").Integer(0, 255) == 10 && Last(policyFailure).At(L"code").String() == L"invalid-policy");
        REQUIRE(GetFileAttributesW(Join(unreadablePolicy.root, L"capture-1.json").c_str()) == INVALID_FILE_ATTRIBUTES);
        {
            syntheticEnvironment = L"Alpha=old\0=C:=C:\\example\0Keep=value\0";
            const wchar_t expected[] = L"=C:=C:\\example\0Alpha=新 值\0Beta=a=b\0Keep=value\0";
            const auto block = chain::Environment({{L"alpha", L"新 值"}, {L"Beta", L"a=b"}, {L"Unused", L"disabled", false}});
            REQUIRE(block == std::vector<wchar_t>(expected, expected + _countof(expected)));
            syntheticEnvironment = L"\0";
            REQUIRE(chain::Environment({}) == std::vector<wchar_t>({0, 0}));
            const auto reserved = chain::Environment({}, nullptr, 16);
            REQUIRE(reserved.size() == 2 && reserved.capacity() >= 18 && !reserved[0] && !reserved[1]);
            try { (void)chain::Environment({}, nullptr, SIZE_MAX); REQUIRE(false); }
            catch (const std::bad_alloc&) {}
            syntheticEnvironment = nullptr;
        }
        {
            chain::RunOptions noFolders{Join(base,L"no-folders"),self,0};
            const auto checksBefore = elevationChecks;
            for (const bool guarded : {false, true}) {
                if (guarded) REQUIRE(SetEnvironmentVariableW(automation::contract::Guard,L"1"));
                Json ordinary, explicitResult;
                size_t ordinaryCalls=0, explicitCalls=0;
                noFolders.needResult=false;
                {
                    memory_fault::Scope measure;
                    ordinary=chain::Run(noFolders,L"ChatGPT.exe",Legacy);
                    ordinaryCalls=memory_fault::calls;
                }
                noFolders.needResult=true;
                {
                    memory_fault::Scope measure;
                    explicitResult=chain::Run(noFolders,L"ChatGPT.exe",Legacy);
                    explicitCalls=memory_fault::calls;
                }
                if (guarded) REQUIRE(SetEnvironmentVariableW(automation::contract::Guard,nullptr));
                REQUIRE(ordinary.object.empty() && !ordinaryCalls && ordinaryCalls<explicitCalls);
                REQUIRE(explicitResult.At(L"entries").array.empty());
                REQUIRE(explicitResult.At(L"chainStatus").String()==(guarded ? L"not-started" : L"completed"));
                REQUIRE(explicitResult.At(L"exitCode").Integer(0,10)==(guarded ? 10 : 0));
                printf("PASS idle dispatch: guarded=%d allocations ordinary=%zu explicit=%zu\n",guarded,ordinaryCalls,explicitCalls);
            }
            REQUIRE(elevationChecks == checksBefore);
        }
        {
            Case guarded(base, L"privilege", self, L"task");
            guarded.document[L"config"][L"requestElevation"] = Json(true);
            guarded.Save();
            guarded.Register();
            REQUIRE(CopyFileW(self,Join(guarded.package,L"Other.exe").c_str(),TRUE));
            REQUIRE(setup::AddCompanionProgram(guarded.paths,Join(guarded.package,L"Other.exe")));
            const auto checksBefore = elevationChecks;
            for (const auto state : {ElevationTest::Elevated, ElevationTest::Unreadable, ElevationTest::ShortRead}) {
                elevationTest = state;
                const auto blocked = guarded.Run();
                REQUIRE(blocked.At(L"chainStatus").String()==L"partial" && blocked.At(L"exitCode").Integer(0,255)==10);
                REQUIRE(blocked.At(L"entries").array.size()==1 && Last(blocked).At(L"code").String()==L"chain-requires-standard-user");
                REQUIRE(Last(blocked).At(L"attempts").Integer(0,3)==0 && legacyCalls==0);
                REQUIRE(GetFileAttributesW(Join(guarded.root,L"capture-1.json").c_str())==INVALID_FILE_ATTRIBUTES);
            }
            elevationTest = ElevationTest::Normal;
            const auto allowed = guarded.Run();
            REQUIRE(allowed.At(L"entries").array.size()==2 && allowed.At(L"entries").array.front().At(L"status").String()==L"completed" && Last(allowed).At(L"status").String()==L"started-unverified");
            REQUIRE(legacyCalls==1 && elevationChecks == checksBefore + 4);
            legacyCalls=0;
            puts("PASS chain privilege boundary: legacy and registered entries skipped before dispatch, normal launch preserved");
        }
        chain::RunOptions emptyOptions{Join(base, L"allocation-faults"), self, 0};
        REQUIRE(CreateDirectoryW(emptyOptions.root.c_str(), nullptr));
        REQUIRE(CreateDirectoryW(Join(emptyOptions.root, companions::Folder).c_str(), nullptr));
        chain::Run(emptyOptions, L"ChatGPT.exe", Legacy); // Warm up Windows security/CRT state before counting handles.
        DWORD handlesBeforeFaults = 0, handlesAfterFaults = 0;
        REQUIRE(GetProcessHandleCount(GetCurrentProcess(), &handlesBeforeFaults));
        unsigned failedReports = 0, completedReports = 0;
        for (int fail = 0; fail < 128; ++fail) {
            Json report;
            try { memory_fault::Scope fault(fail); report = chain::Run(emptyOptions, L"ChatGPT.exe", Legacy); }
            catch (const std::bad_alloc&) { ++failedReports; }
            if (report.type != Json::Type::Null) {
                ++completedReports;
                REQUIRE(report.At(L"exitCode").Integer(0, 255) == 0);
            }
        }
        REQUIRE(failedReports > 0 && completedReports > 0);
        REQUIRE(chain::Run(emptyOptions, L"ChatGPT.exe", Legacy).At(L"exitCode").Integer(0, 255) == 0);
        for (bool full : {false, true}) {
            const std::vector<chain::Record> none;
            auto items = Json::Array();
            chain::LegacyObserver observer(items, none, full);
            observer.Report(L"C:\\Tools\\budget.exe", ERROR_TIMEOUT);
            observer.BudgetExhausted();
            REQUIRE(items.array.size() == 2);
            const auto& failed = items.array.front();
            REQUIRE(failed.At(L"id").String() == L"legacy:budget.exe" && failed.At(L"status").String() == L"failed");
            REQUIRE(failed.At(L"code").String() == L"start-failed" && failed.At(L"attempts").Integer(0, 1) == 1);
            const auto& skipped = items.array.back();
            REQUIRE(skipped.At(L"id").String() == L"legacy:budget" && skipped.At(L"status").String() == L"skipped-budget");
            REQUIRE(skipped.At(L"code").String() == L"budget-exhausted" && skipped.At(L"attempts").Integer(0, 1) == 0);
        }
        {
            REQUIRE(!TargetIndexTests());
            // Nested dispatches never share a report or a borrowed target. Failure
            // to append an item must not leave the next dispatch attached to it.
            std::vector<chain::Record> records(4);
            for (size_t i = 0; i < records.size(); ++i) {
                records[i].entry.target = L"C:\\工具\\App-" + std::to_wstring(i) + L".exe";
                records[i].entry.enabled = i != 2;
            }
            records[1].error = L"invalid";
            auto first = Json::Array(), second = Json::Array();
            chain::LegacyObserver outer(first, records, true);
            {
                const std::vector<chain::Record> none;
                chain::LegacyObserver inner(second, none, true);
                memory_fault::Scope fail(0);
                REQUIRE(inner.Allow(records[0].entry.target.c_str()));
                REQUIRE(!outer.Allow(L"c:\\工具\\APP-0.EXE") && !outer.Allow(records[3].entry.target.c_str()));
                REQUIRE(outer.Allow(records[1].entry.target.c_str()) && outer.Allow(records[2].entry.target.c_str()));
                try { inner.Report(L"inner.exe", ERROR_ACCESS_DENIED); REQUIRE(false); } catch (const std::bad_alloc&) {}
            }
            outer.Report(L"outer.exe", ERROR_ALREADY_EXISTS);
            REQUIRE(first.array.size() == 1 && first.array.front().At(L"id").String() == L"legacy:outer.exe");
            REQUIRE(second.array.empty());
        }
        REQUIRE(GetProcessHandleCount(GetCurrentProcess(), &handlesAfterFaults));
        if (handlesBeforeFaults != handlesAfterFaults) printf("Fault-loop handles: %lu -> %lu\n", handlesBeforeFaults, handlesAfterFaults);
        REQUIRE(handlesBeforeFaults == handlesAfterFaults);
        {
            // An empty JSON request no longer allocates. Fail the argument
            // buffer itself, before any result file or user path is opened.
            const std::wstring tail = L"--headless query";
            const setup::Paths isolated{};
            memory_fault::Scope fault(0);
            REQUIRE(setup::RunSetupCommandLine(nullptr, tail, &isolated) == 50 && memory_fault::calls == 1);
        }
        const auto failedOutput = Join(base, L"allocation-result.json");
        {
            chain::Invocation invocation;
            REQUIRE(invocation.Parse((L"--launcher-chain --result " + automation::Quote(failedOutput) + L" --feedback quiet --").c_str()) == 0);
            auto report = Json::Object();
            memory_fault::Scope fault(0);
            REQUIRE(invocation.Finish(0, &report) == 70);
            REQUIRE(invocation.writeError == ERROR_NOT_ENOUGH_MEMORY);
        }
        puts("PASS chain allocation failures: 128 positions, exceptions reach caller, no leaked handles or dangling callbacks; result failure returns 70");
        for (const bool signal : {false, true}) {
            Case lifetime(base, signal ? L"lifetime-ready" : L"lifetime-task", self, signal ? L"ready" : L"task", signal);
            lifetime.Register();
            std::wstring environment = L"TEST_BUFFER=" + std::wstring(16000, L'x');
            environment.append(2, L'\0'); syntheticEnvironment = environment.c_str();
            checkLaunchLifetime = true; launchScratchReleased = launchThreadClosed = false;
            chain::PendingChecker pending;
            if (!signal) keepTaskForCollection = &pending.process.value;
            singleWaits = groupWaits = taskExitReads = 0;
            const auto report = lifetime.Run(); syntheticEnvironment = nullptr;
            keepTaskForCollection = nullptr;
            REQUIRE(Last(report).At(L"status").String() == (signal ? L"ready" : L"completed"));
            if (!signal) {
                REQUIRE(singleWaits == 1 && !groupWaits && taskExitReads == 1);
                // Other entries can delay collection past the checker's cutoff.
                // A completed task is still observable, but a running one gets no extra wait.
                REQUIRE(pending.process);
                pending.began = GetTickCount64();
                pending.deadline = pending.began;
                REQUIRE(pending.Collect(true)->At(L"status").String() == L"completed");
                pending.process.Reset(OpenProcess(SYNCHRONIZE, FALSE, GetCurrentProcessId()));
                REQUIRE(pending.process && pending.Collect(true)->At(L"status").String() == L"timeout-running");
            }
            if (checkLaunchLifetime || !launchScratchReleased || !launchThreadClosed)
                printf("Lifetime probe: pending=%d buffer=%d thread=%d\n", checkLaunchLifetime, launchScratchReleased, launchThreadClosed);
            REQUIRE(!checkLaunchLifetime && launchScratchReleased && launchThreadClosed);
        }
        {
            Case finalInput(base, L"release-input", self, L"task");
            finalInput.document[L"config"][L"large"] = Json(std::wstring(24000, L'p'));
            finalInput.Save(); finalInput.Register();
            chain::RunOptions options;
            options.root = finalInput.paths.defaultDirectory;
            options.launcher = Join(finalInput.root, L"ChatGPTProxyLauncher.exe");
            auto records = chain::ReadRegistry(options.root);
            REQUIRE(records.size() == 1 && records[0].error.empty());
            auto& entry = records[0].entry;
            REQUIRE(!entry.arguments.empty() && !entry.config.object.empty());
            chain::Execution execution;
            execution.Prepare(options);
            const auto deletes = chain::cleanupDeletes;
            const auto expired = chain::Attempt(entry, entry.target, execution, 1, GetTickCount64(), false, nullptr);
            REQUIRE(expired.status == L"skipped-budget" && chain::cleanupDeletes == deletes);
            const auto now = GetTickCount64();
            const auto slowHost = chain::Attempt(entry, entry.target, execution, 1, now + 5000, false, nullptr, now - entry.timeout);
            REQUIRE(slowHost.status == L"skipped-budget" && chain::cleanupDeletes == deletes);
            REQUIRE(!entry.arguments.empty() && !entry.config.object.empty());
            monitoredInput = &entry;
            // The task has already completed successfully. Constructing its
            // status and removing its context must survive a depleted heap.
            std::optional<memory_fault::Scope> noHeap;
            denyAfterTask = &noHeap;
            const auto outcome = chain::Attempt(entry, entry.target, execution, 1, GetTickCount64() + 5000, false, nullptr);
            denyAfterTask = nullptr;
            const bool noExtraWork = noHeap && !memory_fault::calls;
            noHeap.reset();
            monitoredInput = nullptr;
            REQUIRE(noExtraWork && inputsReleased && outcome.status == L"completed" && chain::cleanupDeletes == deletes+1);
            REQUIRE(finalInput.Capture().At(L"input").At(L"config").At(L"large").String().size() == 24000);
        }
        puts("PASS launch lifetime: environment buffer and initial thread handle released before readiness/task waits; child context remains valid");
        const chain::ReplyIdentity identity{L"run", L"attempt", L"token"};
        auto reply = automation::ParseJson("{\"schemaVersion\":1,\"runId\":\"run\",\"attemptId\":\"attempt\",\"token\":\"token\",\"status\":\"failed\",\"errorCode\":\"invalid-config\",\"retryable\":true}");
        REQUIRE(!chain::ParseReadyReply(automation::WriteJson(reply), identity).retryable);
        auto rejectedReply = [&](const Json& j) { try { chain::ParseReadyReply(automation::WriteJson(j), identity); return false; } catch (const Invalid&) { return true; } };
        reply[L"message"] = Json::Number(1); REQUIRE(rejectedReply(reply)); reply.object.erase(L"message");
        reply[L"token"] = Json(L"other"); REQUIRE(rejectedReply(reply)); reply[L"token"] = Json(L"token");
        reply[L"status"] = Json(L"ready"); REQUIRE(rejectedReply(reply)); // Status-specific fields must not leak between variants.
        Case repair(base, L"disable-broken", self, L"task"); repair.Register();
        Write(repair.manifest, Json::Object(), true);
        auto disableBroken = automation::ParseJson("{\"schemaVersion\":1,\"id\":\"org.example.addon\",\"overrides\":{\"enabled\":false}}");
        REQUIRE(repair.Call(L"companion-configure", disableBroken).At(L"exitCode").Integer(0, 255) == 0);
        REQUIRE(Last(repair.Run()).At(L"status").String() == L"disabled");
        disableBroken[L"overrides"][L"enabled"] = Json(true);
        REQUIRE(repair.Call(L"companion-configure", disableBroken).At(L"exitCode").Integer(0, 255) == 20);
        REQUIRE(Last(repair.Run()).At(L"status").String() == L"disabled");
        Case full(base, L"remove-over-limit", self, L"task"); full.Register();
        for (unsigned i = 0; i < 32; ++i) Write(Join(Join(full.paths.defaultDirectory, L"CompanionRegistry"), L"org.example.extra" + std::to_wstring(i) + L".json"), Json::Object());
        const auto overLimit = full.Run();
        REQUIRE(overLimit.At(L"entries").array.size() == 1 && Last(overLimit).At(L"code").String() == L"entry-limit");
        REQUIRE(GetFileAttributesW(Join(full.root, L"capture-1.json").c_str()) == INVALID_FILE_ATTRIBUTES);
        disableBroken[L"overrides"][L"enabled"] = Json(false);
        auto disabledFull = full.Call(L"companion-configure", disableBroken);
        REQUIRE(disabledFull.At(L"exitCode").Integer(0, 255) == 10 && disabledFull.At(L"committed").Bool());
        auto removed = full.Call(L"companion-remove");
        REQUIRE(removed.At(L"exitCode").Integer(0, 255) == 10 && removed.At(L"committed").Bool());
        REQUIRE(GetFileAttributesW(Join(Join(full.paths.defaultDirectory, L"CompanionRegistry"), L"org.example.addon.json").c_str()) == INVALID_FILE_ATTRIBUTES);
        {
            chain::Entry e;
            e.kind = companions::Kind::Exe;
            e.target = L"C:\\Test path\\App.exe";
            e.arguments = {L"", L"中文", L"\t", L"a\\\\", L"two words\\\\", L"\"\"",
                L"\\\"a b", L"\\\\\"\\", L"%PATH% & ! ^", L"\\\"quoted\\\""};
            for (unsigned n = 0; n < 30; ++n) {
                e.arguments.push_back(std::wstring(n, L'\\') + L"\" X " + std::wstring(n, L'\\'));
            }
            const auto command = chain::CommandLine(e, e.target);
            int count = 0;
            chain_test_native::LocalPtr<LPWSTR> args(CommandLineToArgvW(command.c_str(), &count));
            REQUIRE(args && count == static_cast<int>(e.arguments.size()) + 1 && e.target == args.get()[0]);
            for (size_t i = 0; i < e.arguments.size(); ++i) REQUIRE(e.arguments[i] == args.get()[i + 1]);
            e.arguments.assign(1, std::wstring(32766 - e.target.size() - 3, L'a'));
            REQUIRE(chain::CommandLine(e, e.target).size() == 32766);
            e.arguments[0].push_back(L'a');
            try { (void)chain::CommandLine(e, e.target); REQUIRE(false); }
            catch (const Invalid& error) { REQUIRE(std::string_view(error.what()) == "command-too-long"); }
        }
        Case ready(base, L"ready 中文", self, L"ready");
        ready.document[L"entry"][L"arguments"].array.emplace_back(L""); ready.document[L"entry"][L"arguments"].array.emplace_back(L"空格 quote\" slash\\ & % !"); ready.Save(); ready.Register();
        measuringReady = true;
        auto r = ready.Run();
        measuringReady = false;
        REQUIRE(stableWaits > 0);
        REQUIRE(r.At(L"exitCode").Integer(0, 255) == 0 && Last(r).At(L"status").String() == L"ready");
        auto captured = ready.Capture(); REQUIRE(captured.At(L"args").array[1].String().empty() && captured.At(L"args").array[2].String() == L"空格 quote\" slash\\ & % !");
        REQUIRE(captured.At(L"guard").String() == L"1" && captured.At(L"protocol").String() == L"1" && captured.At(L"directory").String() == ready.package);
        Case retry(base, L"retry", self, L"retry", true, 2);
        retry.document[L"entry"][L"arguments"].array.emplace_back(std::wstring(1500, L'测'));
        retry.document[L"config"][L"nested"] = automation::ParseJson(R"({"values":[1,true,"二"]})");
        retry.Save(); retry.Register(); r = retry.Run();
        REQUIRE(Last(r).At(L"status").String() == L"ready" && Last(r).At(L"attempts").Integer(1, 3) == 2);
        const auto firstTry = retry.Capture(1), secondTry = retry.Capture(2);
        for (auto key : {L"token", L"attemptId", L"runId"}) {
            const auto& first = firstTry.At(key).String();
            const auto& second = secondTry.At(key).String();
            REQUIRE(first.size() == 64 && second.size() == 64);
            REQUIRE(first.find_first_not_of(L"0123456789abcdef") == first.npos);
            REQUIRE(second.find_first_not_of(L"0123456789abcdef") == second.npos);
            REQUIRE((first == second) == (std::wstring_view(key) == L"runId"));
        }
        REQUIRE(automation::SameJson(firstTry.At(L"input"), secondTry.At(L"input")));
        REQUIRE(automation::SameJson(firstTry.At(L"args"), secondTry.At(L"args")));
        Case slowWake(base, L"late-retry", self, L"retry", true, 2);
        slowWake.Register();
        lateWake = true;
        r = slowWake.Run();
        lateWake = false;
        REQUIRE(contextDelay == automation::contract::BudgetDefaultMs - 500);
        contextDelay = 0;
        REQUIRE(Last(r).At(L"code").String() == L"fixture-failure" && Last(r).At(L"attempts").Integer(1, 3) == 1);
        REQUIRE(GetFileAttributesW(Join(slowWake.root, L"capture-2.json").c_str()) == INVALID_FILE_ATTRIBUTES);
        Case permanent(base, L"permanent", self, L"permanent", true, 3); permanent.Register();
        jobChecks = 0;
        rejectJobQuery = true;
        r = permanent.Run();
        rejectJobQuery = false;
        REQUIRE(!jobChecks && Last(r).At(L"code").String() == L"fixture-failure");
        REQUIRE(Last(r).At(L"status").String() == L"failed" && Last(r).At(L"attempts").Integer(1, 3) == 1);
        for (const auto test : {FailureCase::NoTracking, FailureCase::LastAttempt, FailureCase::NoRetryBudget, FailureCase::ShortRetryWindow})
            REQUIRE(!TerminalFailure(base, self, test));
        Case residual(base, L"child-alive", self, L"child-alive", true, 3); residual.document[L"readiness"][L"timeoutMs"] = Json::Number(1000); residual.Save(); residual.Register(); r = residual.Run();
        REQUIRE(Last(r).At(L"status").String() == L"timeout-running" && Last(r).At(L"attempts").Integer(1, 3) == 1);
        Case taskChild(base, L"task-child", self, L"task-child", true, 2); taskChild.document[L"readiness"][L"timeoutMs"] = Json::Number(1000); taskChild.Save(); taskChild.Register();
        taskExitReads = jobChecks = 0;
        r = taskChild.Run();
        REQUIRE(taskExitReads == 1 && jobChecks > 0);
        REQUIRE(Last(r).At(L"status").String() == L"timeout-running" && Last(r).At(L"attempts").Integer(1, 3) == 1);
        for (auto test : {Family::Drained, Family::Unrelated, Family::StillActive, Family::MemberTimeout, Family::LateAccounting}) {
            Case changed(base, (L"job-race-" + std::to_wstring(static_cast<int>(test))).c_str(), self, L"task", true, 2);
            changed.Register();
            familySample = test;
            rejectMemberList = test == Family::LateAccounting;
            memberWaits = accountingReads = fallbackSleeps = jobChecks = 0;
            r = changed.Run();
            familySample = Family::Actual;
            rejectMemberList = false;
            contextDelay = 0;
            if (test == Family::MemberTimeout || test == Family::LateAccounting) {
                const bool waited = test == Family::MemberTimeout;
                REQUIRE(memberWaits == (waited ? 1u : 0u) && accountingReads == (waited ? 1u : 2u));
                REQUIRE(Last(r).At(L"status").String() == L"timeout-running");
                REQUIRE(Last(r).At(L"code").String() == L"task-left-children");
            } else {
                // A stale PID gets one immediate recheck. A second active
                // count must sleep, without opening the same PID again.
                const bool active = test == Family::StillActive;
                REQUIRE(!memberWaits && accountingReads == (active ? 3u : 2u));
                REQUIRE(jobChecks == accountingReads + 1 && fallbackSleeps == (active ? 1u : 0u));
                REQUIRE(Last(r).At(L"status").String() == L"completed");
            }
            REQUIRE(Last(r).At(L"attempts").Integer(1, 3) == 1);
        }
        for (auto test : {Family::LateFirst, Family::LateExit}) {
            const bool tracked = test == Family::LateFirst;
            Case changed(base, tracked ? L"late-first-accounting" : L"late-exit-code", self, L"task", tracked, tracked ? 2 : 1);
            changed.Register();
            familySample = test;
            accountingReads = 0;
            r = changed.Run();
            familySample = Family::Actual;
            contextDelay = 0;
            REQUIRE(accountingReads == (tracked ? 1u : 0u));
            REQUIRE(Last(r).At(L"status").String() == L"timeout-running");
            REQUIRE(Last(r).At(L"code").String() == L"ready-timeout");
            REQUIRE(Last(r).At(L"attempts").Integer(1, 3) == 1);
        }
        Case late(base, L"late", self, L"late", true, 2); late.document[L"readiness"][L"timeoutMs"] = Json::Number(1000); late.Save(); late.Register(); r = late.Run();
        REQUIRE(Last(r).At(L"status").String() == L"timeout-running" && Last(r).At(L"attempts").Integer(1, 3) == 1);
        Case timeout(base, L"timeout", self, L"timeout", true, 3); timeout.document[L"readiness"][L"timeoutMs"] = Json::Number(1000); timeout.Save(); timeout.Register(); r = timeout.Run();
        REQUIRE(Last(r).At(L"status").String() == L"timeout-running" && Last(r).At(L"attempts").Integer(1, 3) == 1);
        Case wrong(base, L"wrong-token", self, L"wrong-token"); wrong.Register(); r = wrong.Run(); REQUIRE(Last(r).At(L"status").String() == L"failed");
        Case oversized(base, L"oversized-reply", self, L"oversize", true, 2);
        oversized.Register(); r = oversized.Run();
        REQUIRE(Last(r).At(L"status").String() == L"tracking-unknown" && Last(r).At(L"attempts").Integer(1, 2) == 1);
        REQUIRE(GetFileAttributesW(Join(oversized.root, L"capture-2.json").c_str()) == INVALID_FILE_ATTRIBUTES);
        Case invalidFailure(base, L"invalid-failure", self, L"invalid-failure", true, 2);
        invalidFailure.document[L"readiness"][L"timeoutMs"] = Json::Number(1000); invalidFailure.Save(); invalidFailure.Register(); r = invalidFailure.Run();
        REQUIRE(Last(r).At(L"status").String() == L"timeout-running" && Last(r).At(L"code").String() == L"ready-timeout" && Last(r).At(L"attempts").Integer(1, 3) == 1);
        Case crash(base, L"crash", self, L"crash", true, 2); crash.Register(); r = crash.Run();
        REQUIRE(Last(r).At(L"status").String() == L"failed" && Last(r).At(L"attempts").Integer(1, 3) == 2);
        Case existing(base, L"existing", self, L"already-running"); existing.document[L"config"][L"existingPid"] = Json::Number(GetCurrentProcessId()); existing.Save(); existing.Register(); r = existing.Run();
        REQUIRE(Last(r).At(L"status").String() == L"already-running");
        Case malformed(base, L"malformed-instance", self, L"already-running", true, 2);
        malformed.document[L"config"][L"existingPid"] = Json::Number(GetCurrentProcessId());
        malformed.document[L"config"][L"badStamp"] = Json(true);
        malformed.Save(); malformed.Register();
        r = malformed.Run();
        REQUIRE(Last(r).At(L"status").String() == L"tracking-unknown");
        REQUIRE(GetFileAttributesW(Join(malformed.root, L"capture-2.json").c_str()) == INVALID_FILE_ATTRIBUTES);
        Case silent(base, L"silent-retry", self, L"silent-once", true, 2);
        silent.Register();
        r = silent.Run();
        REQUIRE(Last(r).At(L"status").String() == L"ready" && Last(r).At(L"attempts").Integer(1, 3) == 2);
        Case unknownInstance(base, L"unknown-existing", self, L"already-running", true, 2);
        unknownInstance.document[L"config"][L"existingPid"] = Json::Number(GetCurrentProcessId());
        unknownInstance.Save(); unknownInstance.Register();
        rejectExistingWait = true;
        r = unknownInstance.Run();
        rejectExistingWait = false;
        REQUIRE(Last(r).At(L"status").String() == L"tracking-unknown" &&
            Last(r).At(L"code").String() == L"process-query-failed" &&
            Last(r).At(L"attempts").Integer(1, 3) == 1);
        REQUIRE(GetFileAttributesW(Join(unknownInstance.root, L"capture-2.json").c_str()) == INVALID_FILE_ATTRIBUTES);
        for (auto test : {Handoff::Late, Handoff::Short, Handoff::Reused, Handoff::Busy, Handoff::OutOfMemory, Handoff::AfterDrain}) {
            Case instance(base, (L"handoff-" + std::to_wstring(static_cast<int>(test))).c_str(), self, L"already-running", true, 2);
            instance.document[L"config"][L"existingPid"] = Json::Number(GetCurrentProcessId());
            instance.Save(); instance.Register();
            handoff = test;
            accountingReads = 0;
            if (test == Handoff::AfterDrain) familySample = Family::Drained;
            r = instance.Run();
            if (test == Handoff::AfterDrain) REQUIRE(accountingReads == 2);
            familySample = Family::Actual;
            handoff = Handoff::Normal;
            contextDelay = 0;
            const auto& result = Last(r);
            REQUIRE(result.At(L"attempts").Integer(1, 3) == 1);
            REQUIRE(GetFileAttributesW(Join(instance.root, L"capture-2.json").c_str()) == INVALID_FILE_ATTRIBUTES);
            if (test == Handoff::OutOfMemory)
                REQUIRE(result.At(L"status").String() == L"failed" && result.At(L"code").String() == L"launch-error");
            else if (test == Handoff::Late || test == Handoff::Short)
                REQUIRE(result.At(L"status").String() == L"timeout-running" && result.At(L"code").String() == L"ready-timeout");
            else REQUIRE(result.At(L"status").String() == L"tracking-unknown");
        }
        puts("PASS Job drain, stale/late or malformed handoff, read failure and memory pressure do not authorize a retry");
        Case task(base, L"task", self, L"task", true); task.Register(); r = task.Run(); REQUIRE(Last(r).At(L"status").String() == L"completed");
        Case noTracking(base, L"tracking-unavailable", self, L"task", true, 3); noTracking.Register();
        rejectJob = true; r = noTracking.Run(); rejectJob = false;
        REQUIRE(Last(r).At(L"code").String() == L"tracking-unavailable" && Last(r).At(L"attempts").Integer(1, 3) == 1);
        REQUIRE(GetFileAttributesW(Join(noTracking.root, L"capture-1.json").c_str()) == INVALID_FILE_ATTRIBUTES);
        Case unknownTracking(base, L"tracking-unknown", self, L"task", true, 3); unknownTracking.Register();
        rejectJobQuery = true; r = unknownTracking.Run(); rejectJobQuery = false;
        REQUIRE(Last(r).At(L"status").String() == L"tracking-unknown" && Last(r).At(L"attempts").Integer(1, 3) == 1);
        auto config = automation::ParseJson("{\"schemaVersion\":1,\"id\":\"org.example.addon\",\"overrides\":{\"enabled\":false,\"arguments\":[\"kept\"]}}");
        config[L"overrides"][L"config"] = automation::ParseJson(R"({"sample":"kept"})");
        REQUIRE(task.Call(L"companion-configure", config).At(L"exitCode").Integer(0, 255) == 0);
        task.document[L"version"] = Json(L"1.1.0"); task.Save(); task.Register();
        auto entries = chain::ReadRegistry(task.paths.defaultDirectory); REQUIRE(entries.size() == 1 && !entries[0].entry.enabled && entries[0].entry.arguments[0] == L"kept");
        REQUIRE(entries[0].json.At(L"overrides").At(L"arguments").array[0].String() == L"kept");
        auto execution = chain::ReadRegistry(task.paths.defaultDirectory, chain::RegistrationJson::Discard);
        REQUIRE(execution.size() == 1 && execution[0].json.type == Json::Type::Null);
        REQUIRE(!execution[0].entry.enabled && execution[0].entry.arguments == entries[0].entry.arguments);
        REQUIRE(execution[0].entry.config.At(L"sample").String() == L"kept");
        const auto disabled = chain::ReadRegistry(task.paths.defaultDirectory, chain::RegistrationJson::Dispatch);
        REQUIRE(disabled.size() == 1 && !disabled[0].entry.enabled && disabled[0].error.empty());
        REQUIRE(disabled[0].entry.arguments.empty() && disabled[0].entry.config.object.empty());
        REQUIRE(disabled[0].path.empty() && disabled[0].entry.manifestPath.empty());
        REQUIRE(disabled[0].id == execution[0].id && disabled[0].entry.id == execution[0].entry.id);
        const auto listed = task.Call(L"companion-list");
        const auto& summary = listed.At(L"data").At(L"entries").array.at(0);
        REQUIRE(summary.At(L"valid").Bool() && !summary.At(L"enabled").Bool() &&
            summary.At(L"manifestPath").String() == task.manifest);
        companions::reserveScans = 0;
        REQUIRE(Last(task.Run()).At(L"status").String() == L"disabled");
        REQUIRE(companions::reserveScans == 0);
        const auto old = task.manifest; task.manifest = Join(task.package, L"moved.json"); task.Save();
        REQUIRE(task.Call(L"companion-register").At(L"exitCode").Integer(0, 255) == 30);
        REQUIRE(task.Call(L"companion-register", Json::Object(), true).At(L"exitCode").Integer(0, 255) == 0);
        REQUIRE(task.Call(L"companion-remove").At(L"exitCode").Integer(0, 255) == 0 && chain::ReadRegistry(task.paths.defaultDirectory).empty());
        REQUIRE(GetFileAttributesW(old.c_str()) != INVALID_FILE_ATTRIBUTES && GetFileAttributesW(Join(task.package, L"Addon.exe").c_str()) != INVALID_FILE_ATTRIBUTES);
        {
            Case edit(base, L"replace-one", self, L"task");
            edit.Register();
            std::string bytes;
            const auto pending = chain::ReadRegistryForEdit(edit.paths.defaultDirectory, L"org.example.addon", bytes);
            REQUIRE(pending.size() == 1 && !pending.front().error.empty() && !bytes.empty());
            const auto& file = pending.front().path;
            REQUIRE(bytes == automation::ReadBytes(file));
            REQUIRE(bytes == automation::WriteJson(pending.front().json));
            auto request = automation::ParseJson(R"({"schemaVersion":1,"id":"org.example.addon","overrides":{"config":{}}})");
            auto warnings = Json::Array();
            bool committed = false;
            auto save = [&](const std::string& expected) {
                chain::RegistryCommand(L"companion-configure", edit.paths, L"", L"", request, false, committed, warnings, &expected);
            };
            try { save(bytes + "\n"); REQUIRE(false); }
            catch (const automation::IoError& ex) { REQUIRE(ex.code == ERROR_RETRY); }
            REQUIRE(!committed && automation::ReadBytes(file) == bytes);
            request[L"overrides"][L"config"][L"large"] = Json(std::wstring(12000, L'\n'));
            try { save(bytes); REQUIRE(false); }
            catch (const Invalid& ex) { REQUIRE(std::string_view(ex.what()) == "registration-too-large"); }
            REQUIRE(!committed && automation::ReadBytes(file) == bytes);
            request[L"overrides"][L"config"] = Json::Object();
            edit.document[L"version"] = Json(L"bad"); edit.Save();
            try { save(bytes); REQUIRE(false); }
            catch (const Invalid& ex) { REQUIRE(std::string_view(ex.what()) == "invalid-version"); }
            REQUIRE(!committed && automation::ReadBytes(file) == bytes);
            edit.document[L"version"] = Json(L"1.2.3"); edit.Save();
            auto wrongConfig = edit.document;
            wrongConfig[L"config"] = Json::Array();
            Write(edit.manifest, wrongConfig, true);
            try { save(bytes); REQUIRE(false); }
            catch (const Invalid& ex) { REQUIRE(std::string_view(ex.what()) == "config-must-be-object"); }
            REQUIRE(!committed && automation::ReadBytes(file) == bytes);
            edit.Save();
            request[L"overrides"][L"config"][L"text"] = Json(L"引号 \"\\\n");
            const auto untouched = automation::WriteJson(request);
            save(bytes);
            const auto checked = chain::ReadRegistry(edit.paths.defaultDirectory);
            REQUIRE(committed && checked.size() == 1 && checked.front().error.empty() && checked.front().entry.version == L"1.2.3");
            REQUIRE(automation::WriteJson(request) == untouched);
            REQUIRE(automation::SameJson(checked.front().json.At(L"overrides"), request.At(L"overrides")));
            REQUIRE(automation::ReadBytes(file) == automation::WriteJson(checked.front().json));
        }
        Case unsafe(base, L"unsafe", self, L"task", false, 2); REQUIRE(unsafe.Call(L"companion-register").At(L"exitCode").Integer(0, 255) == 20);
        unsafe.document[L"retry"][L"maxAttempts"] = Json::Number(1); unsafe.document[L"entry"][L"path"] = Json(L"..\\outside.exe"); unsafe.Save();
        REQUIRE(unsafe.Call(L"companion-register").At(L"exitCode").Integer(0, 255) == 20);
        Case missingDep(base, L"missing-dependency", self, L"task");
        missingDep.document[L"dependsOn"] = automation::ParseJson("[{\"id\":\"org.example.missing\"}]"); missingDep.Save();
        REQUIRE(missingDep.Call(L"companion-register").At(L"exitCode").Integer(0, 255) == 20);
        Case batch(base, L"batch", self, L"task");
        const auto script = Join(batch.package, L"tool & %CGL_TEST_LITERAL%!.cmd");
        { Handle f(CreateFileW(script.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr)); REQUIRE(f); automation::WriteBytes(f.value, "@echo off\r\nexit /b 0\r\n"); }
        batch.document[L"entry"][L"runtime"] = Json(L"batch"); batch.document[L"entry"][L"path"] = Json(L"tool & %CGL_TEST_LITERAL%!.cmd");
        const auto injected = Join(batch.root, L"injected.txt");
        batch.document[L"entry"][L"arguments"] = Json::Array(); batch.document[L"entry"][L"arguments"].array.emplace_back(L"& echo forbidden > " + automation::Quote(injected));
        batch.Save(); batch.Register(); r = batch.Run();
        REQUIRE(Last(r).At(L"status").String() == L"completed" && GetFileAttributesW(injected.c_str()) == INVALID_FILE_ATTRIBUTES);
        {
            Case mixed(base, L"priority", self, L"task");
            const auto first = mixed.document;
            auto add = [&](PCWSTR id, PCWSTR priority, PCWSTR after, bool depends = false) {
                mixed.manifest = Join(mixed.package, std::wstring(id) + L".json");
                mixed.document = first;
                mixed.document[L"id"] = Json(id);
                mixed.document[L"config"][L"capture"] = Json(Join(mixed.root, id));
                if (after) mixed.document[L"config"][L"after"] = Json(Join(mixed.root, std::wstring(after) + L"-1.json"));
                if (depends) mixed.document[L"dependsOn"] = automation::ParseJson(R"([{"id":"org.example.b"}])");
                mixed.Save(); mixed.Register();
                // Upgrade the author's file in place, without re-registering the v1 record.
                if (priority) {
                    mixed.document[L"schemaVersion"] = Json::Number(2);
                    mixed.document[L"priority"] = Json(priority);
                    mixed.Save();
                }
            };
            add(L"org.example.b", L"low", L"org.example.c");
            add(L"org.example.c", nullptr, L"org.example.z");
            add(L"org.example.z", L"high", nullptr);
            add(L"org.example.a", L"high", L"org.example.b", true);
            std::string beforeEdit;
            const auto graph = chain::ReadRegistryForEdit(mixed.paths.defaultDirectory, L"org.example.a", beforeEdit);
            REQUIRE(graph.size() == 4 && graph[0].id == L"org.example.a" && !beforeEdit.empty());
            REQUIRE(!graph[0].error.empty() && graph[0].json.type == Json::Type::Object);
            for (size_t i = 1; i < graph.size(); ++i) {
                REQUIRE(graph[i].error.empty() && graph[i].json.type == Json::Type::Null);
                REQUIRE(!graph[i].entry.version.empty());
                REQUIRE(graph[i].entry.arguments.empty() && graph[i].entry.config.object.empty());
            }
            REQUIRE(mixed.Call(L"companion-register").At(L"code").String() == L"launcher-v2-required");
            REQUIRE(CopyFileW(self,Join(mixed.package,L"Other.exe").c_str(),TRUE));
            REQUIRE(setup::AddCompanionProgram(mixed.paths,Join(mixed.package,L"Other.exe")));
            legacyAfter = Join(mixed.root,L"org.example.a-1.json");
            const auto launched = mixed.Run();
            legacyAfter.clear();
            REQUIRE(launched.At(L"exitCode").Integer(0,255) == 0 && legacyCalls == 1);
            legacyCalls = 0;
            const auto& list = launched.At(L"entries").array;
            REQUIRE(list.size()==5 && list[0].At(L"id").String()==L"org.example.z" && list[1].At(L"id").String()==L"org.example.c"
                && list[2].At(L"id").String()==L"org.example.b" && list[3].At(L"id").String()==L"org.example.a");
            mixed.document.object.erase(L"priority"); mixed.Save();
            REQUIRE(mixed.Call(L"companion-register").At(L"code").String()==L"missing-priority");
            mixed.document[L"priority"]=Json(L"HIGH"); mixed.Save();
            REQUIRE(mixed.Call(L"companion-register").At(L"code").String()==L"invalid-priority");
            mixed.document[L"schemaVersion"]=Json::Number(1); mixed.Save();
            REQUIRE(mixed.Call(L"companion-register").At(L"code").String()==L"unexpected-priority");
            puts("PASS mixed manifests: actual child order high, normal, low, dependent high, shortcut");
        }
        {
            Case form(base,L"settings",self,L"task");
            auto& doc = form.document;
            doc[L"schemaVersion"]=Json::Number(2);
            doc[L"priority"]=Json(L"normal");
            doc[L"entry"][L"arguments"].array.emplace_back(L"safe");
            doc[L"settings"]=automation::ParseJson(R"([
                {"key":"on","type":"switch","label":"Enable","default":false,"apply":"immediate"},
                {"key":"port","type":"number","label":"Port","min":1,"max":65535,"default":80,"apply":"restart","when":{"key":"on","equals":true}},
                {"key":"profile","type":"select","choices":[{"value":"a","label":"A"}],"label":"Mode","default":"a","apply":"next"},
                {"key":"many","type":"multi","choices":[{"value":"b","label":"B"}],"label":"Many","default":[],"apply":"next"},
                {"key":"file","type":"file","label":"File","default":"","apply":"next"},
                {"key":"text","type":"text","label":"Text","default":"safe","argument":1,"apply":"next"}
            ])");
            auto overrides = automation::ParseJson(R"({"settings":{"on":true,"port":65535,"many":["b"],"text":"中文 \"space\"","file":"C:\\test.txt"}})");
            const auto read = [&] { return chain::ParseManifest(form.manifest,doc,overrides,nullptr); };
            auto values = read();
            REQUIRE(values.config.At(L"port").Integer(1,65535)==65535 && values.arguments.at(1)==L"中文 \"space\"");
            overrides[L"settings"][L"on"]=Json(false);
            REQUIRE(read().config.At(L"port").Integer(1,65535)==80);
            const auto reject = [&] { try { read(); } catch (const Invalid&) { return true; } return false; };
            for (auto bad : {R"({"port":0})", R"({"port":65536})", R"({"text":"--flag"})", R"({"on":1})",
                    R"({"many":["b","b"]})", R"({"file":"..\\foo"})", R"({"profile":"z"})", R"({"unknown":true})"}) {
                overrides[L"settings"]=automation::ParseJson(bad);
                REQUIRE(reject());
            }
            overrides=Json::Object();
            auto& entry = doc[L"entry"];
            const auto separate = Join(form.package, L"separate");
            REQUIRE(CreateDirectoryW(separate.c_str(), nullptr));
            entry[L"workingDirectory"]=Json(L"separate");
            REQUIRE(read().directory==separate);
            entry[L"workingDirectory"]=Json(L"Addon.exe");
            REQUIRE(reject());
            entry[L"workingDirectory"]=Json(L"absent");
            REQUIRE(reject());
            entry.object.erase(L"workingDirectory");
            entry[L"path"]=Json(L"separate");
            REQUIRE(reject());
            entry[L"path"]=Json(L"Addon.exe");
            REQUIRE(read().directory==form.package);
            form.Save();
            {
                const auto candidate = chain::ReadRegistrationCandidate(doc.At(L"id").String(), form.manifest, overrides);
                REQUIRE(candidate.enabled && candidate.target == Join(form.package, L"Addon.exe"));
                REQUIRE(candidate.config.object.empty() && candidate.arguments.empty());
                const auto invalid = automation::ParseJson(R"({"settings":{"text":"--flag"}})");
                try { (void)chain::ReadRegistrationCandidate(candidate.id, form.manifest, invalid); REQUIRE(false); }
                catch (const Invalid& ex) { REQUIRE(std::string_view(ex.what()) == "invalid-companion-settings"); }
            }
            {
                chain::ManifestSnapshot snapshot;
                const auto saved = chain::ReadManifest(form.manifest, overrides, nullptr, &snapshot);
                REQUIRE(automation::WriteJson(snapshot.document)==automation::WriteJson(doc));
                REQUIRE(snapshot.bytes==automation::ReadBytes(form.manifest));
                REQUIRE(!snapshot.document.At(L"config").Has(L"port") && saved.config.Has(L"port"));
                REQUIRE(automation::WriteJson(saved.config)==automation::WriteJson(chain::ReadManifest(form.manifest).config));
            }

            auto& fields = doc[L"settings"].array;
            auto& choices = fields[3][L"choices"].array;
            choices.push_back(automation::ParseJson(R"({"value":"c","label":"C"})"));
            overrides[L"settings"]=automation::ParseJson(R"({"many":["b","b"]})");
            REQUIRE(reject());
            overrides[L"settings"]=automation::ParseJson(R"({"many":["b","c"]})");
            REQUIRE(read().config.At(L"many").array.size()==2);
            choices[1][L"value"]=Json(L"b");
            overrides=Json::Object();
            REQUIRE(reject());
            choices.pop_back();
            fields[2][L"when"]=automation::ParseJson(R"({"key":"on","equals":true})");
            fields[5][L"when"]=automation::ParseJson(R"({"key":"profile","equals":"a"})");
            overrides=automation::ParseJson(R"({"settings":{"on":false,"text":"changed"}})");
            REQUIRE(read().arguments[1]==L"safe"); // Hidden ancestor even though the parent equals "a".
            overrides[L"settings"][L"on"]=Json(true);
            REQUIRE(read().arguments[1]==L"changed");
            fields[5][L"when"][L"equals"]=Json(L"unknown");
            REQUIRE(reject());
            fields[5].object.erase(L"when");
            fields[2].object.erase(L"when");
            overrides=Json::Object();
            doc[L"config"][L"profile"]=Json(L"must-not-change");
            REQUIRE(reject());
            doc[L"config"].object.erase(L"profile");
            doc[L"settings"].array[1][L"when"][L"key"]=Json(L"port"); REQUIRE(reject());
            doc[L"settings"].array[1][L"when"][L"key"]=Json(L"on");
            doc[L"settings"].array[1][L"key"]=Json(L"on"); REQUIRE(reject());
            doc[L"settings"].array[1][L"key"]=Json(L"requestElevation"); REQUIRE(reject());
            puts("PASS six setting types, hidden defaults, invalid values, cycles, collisions, no elevation or switch injection");
        }
        Case slowStart(base, L"slow-start", self, L"ready");
        slowStart.Register();
        Write(Join(slowStart.paths.defaultDirectory, L"companion-policy.json"),
              automation::ParseJson(R"({"schemaVersion":1,"budgetMs":2300,"feedback":"quiet"})"));
        contextWrites = 0;
        slowContext = true;
        r = slowStart.Run();
        slowContext = false;
        REQUIRE(contextDelay == 1500 && !contextWrites);
        contextDelay = 0;
        REQUIRE(Last(r).At(L"status").String() == L"skipped-budget");
        REQUIRE(GetFileAttributesW(Join(slowStart.root, L"capture-1.json").c_str()) == INVALID_FILE_ATTRIBUTES);
        Case budget(base, L"budget", self, L"timeout"); budget.document[L"id"] = Json(L"org.example.a"); budget.Save(); budget.Register();
        budget.manifest = Join(budget.package, L"second.json"); budget.document[L"id"] = Json(L"org.example.b"); budget.Save(); budget.Register();
        Write(Join(budget.paths.defaultDirectory, L"companion-policy.json"), automation::ParseJson("{\"schemaVersion\":1,\"budgetMs\":1000,\"feedback\":\"quiet\"}"));
        r = budget.Run(); REQUIRE(r.At(L"entries").array.size() == 2 && Last(r).At(L"status").String() == L"skipped-budget");
        REQUIRE(CopyFileW(self, Join(budget.package, L"Other.exe").c_str(), TRUE));
        REQUIRE(setup::AddCompanionProgram(budget.paths, Join(budget.package, L"Other.exe")));
        r = budget.Run();
        REQUIRE(legacyCalls==1 && Last(r).At(L"status").String()==L"started-unverified" && r.At(L"entries").array.front().At(L"attempts").Integer(0,3)==0);
        legacyCalls=0;
        Case graph(base, L"graph", self, L"task"); graph.document[L"id"] = Json(L"org.example.a"); graph.Save(); graph.Register();
        {
            // Model case-sensitive id.json and id.JSON without changing Windows settings.
            Case aliases(base, L"alias-ids", self, L"task");
            aliases.Register();
            REQUIRE(CopyFileW(self, Join(aliases.package, L"Other.exe").c_str(), TRUE));
            REQUIRE(setup::AddCompanionProgram(aliases.paths, Join(aliases.package, L"Other.exe")));
            chain::duplicateId = chain::Duplicate::Active;
            const auto ambiguous = aliases.Run();
            REQUIRE(ambiguous.At(L"entries").array.size() == 2 && legacyCalls == 1);
            REQUIRE(ambiguous.At(L"entries").array.front().At(L"code").String() == L"invalid-graph");
            REQUIRE(Last(ambiguous).At(L"status").String() == L"started-unverified");
            REQUIRE(GetFileAttributesW(Join(aliases.root, L"capture-1.json").c_str()) == INVALID_FILE_ATTRIBUTES);
            chain::duplicateId = chain::Duplicate::Disabled;
            const auto valid = aliases.Run();
            chain::duplicateId = chain::Duplicate::None;
            REQUIRE(valid.At(L"exitCode").Integer(0, 255) == 0 && legacyCalls == 2);
            REQUIRE(valid.At(L"entries").array.size() == 3 && valid.At(L"entries").array[1].At(L"status").String() == L"disabled");
            legacyCalls = 0;
        }
        const auto aFile = graph.manifest; auto aDoc = graph.document;
        graph.manifest = Join(graph.package, L"b.json"); graph.document[L"id"] = Json(L"org.example.b"); graph.document[L"config"][L"capture"] = Json(Join(graph.root, L"capture-b"));
        graph.document[L"dependsOn"] = automation::ParseJson("[{\"id\":\"org.example.a\",\"minimumVersion\":\"1.0.0\"}]"); graph.Save(); graph.Register();
        companions::reserveScans = 0;
        r = graph.Run(); REQUIRE(r.At(L"entries").array.size() == 2 && r.At(L"entries").array[0].At(L"id").String() == L"org.example.a" && Last(r).At(L"status").String() == L"completed");
        REQUIRE(companions::reserveScans == 1);
        // Each isolated child creates its capture exclusively. Give the second run fresh destinations.
        aDoc[L"config"][L"capture"] = Json(Join(graph.root, L"ordinary-a"));
        Write(aFile, aDoc, true);
        graph.document[L"config"][L"capture"] = Json(Join(graph.root, L"ordinary-b"));
        graph.Save();
        chain::RunOptions ordinary{graph.paths.defaultDirectory, self, 0, false};
        const auto completed = chain::Run(ordinary, L"ChatGPT.exe", Legacy);
        REQUIRE(completed.type==Json::Type::Object && completed.object.empty());
        REQUIRE(GetFileAttributesW(Join(graph.root,L"ordinary-a-1.json").c_str())!=INVALID_FILE_ATTRIBUTES);
        REQUIRE(GetFileAttributesW(Join(graph.root,L"ordinary-b-1.json").c_str())!=INVALID_FILE_ATTRIBUTES);
        {
            const auto blockedPath = Join(Join(graph.paths.defaultDirectory, automation::contract::RegistryFolder), L"org.example.a.json");
            Handle held(CreateFileW(blockedPath.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr));
            REQUIRE(held);
            const auto partial = graph.Run();
            const auto& blocked = partial.At(L"entries").array;
            REQUIRE(blocked.size() == 2 && blocked[0].At(L"code").String() == L"read-failed");
            REQUIRE(blocked[1].At(L"status").String() == L"skipped-dependency");
        }
        aDoc[L"dependsOn"] = automation::ParseJson("[{\"id\":\"org.example.b\"}]"); Write(aFile, aDoc, true);
        r = graph.Run(); REQUIRE(r.At(L"exitCode").Integer(0, 255) == 10 && Last(r).At(L"code").String() == L"invalid-graph");
        aDoc.object.erase(L"dependsOn"); Write(aFile, aDoc, true);
        config[L"id"] = Json(L"org.example.a");
        REQUIRE(graph.Call(L"companion-configure", config).At(L"exitCode").Integer(0, 255) == 10);
        r = graph.Run(); REQUIRE(Last(r).At(L"status").String() == L"skipped-dependency");
        const auto unavailable = chain::Run(ordinary, L"ChatGPT.exe", Legacy);
        REQUIRE(unavailable.At(L"exitCode").Integer(0, 255) == 10 && unavailable.At(L"entries").array.size() == 1);
        REQUIRE(Last(unavailable).At(L"code").String() == L"dependency-unavailable");
        config[L"id"] = Json(L"org.example.b");
        Write(Join(Join(graph.paths.defaultDirectory, L"CompanionRegistry"), L"org.example.b.json"), Json::Object(), true);
        REQUIRE(graph.Call(L"companion-register").At(L"exitCode").Integer(0, 255) == 30);
        const auto foreignRemoval = graph.Call(L"companion-remove");
        REQUIRE(foreignRemoval.At(L"exitCode").Integer(0, 255) == 30 && !foreignRemoval.At(L"committed").Bool());
        REQUIRE(automation::ReadBytes(Join(Join(graph.paths.defaultDirectory, L"CompanionRegistry"), L"org.example.b.json")) == automation::WriteJson(Json::Object()));
        Case duplicate(base, L"legacy-duplicate", self, L"task"); duplicate.Register(); REQUIRE(setup::AddCompanionProgram(duplicate.paths, Join(duplicate.package, L"Addon.exe")));
        r = duplicate.Run(); REQUIRE(legacyCalls == 0 && Last(r).At(L"code").String() == L"legacy-entry-conflict" && r.At(L"entries").array[0].At(L"status").String() == L"completed");
        duplicate.document[L"config"][L"capture"] = Json(Join(duplicate.root, L"ordinary"));
        duplicate.Save();
        ordinary.root = duplicate.paths.defaultDirectory;
        const auto conflict = chain::Run(ordinary, L"ChatGPT.exe", Legacy);
        REQUIRE(!legacyCalls && conflict.At(L"exitCode").Integer(0, 255) == 10 && conflict.At(L"entries").array.size() == 1);
        REQUIRE(Last(conflict).At(L"code").String() == L"legacy-entry-conflict");
        REQUIRE(duplicate.Call(L"companion-register").At(L"exitCode").Integer(0, 255) == 30);
        {
            automation::UserLock lock; REQUIRE(lock.Acquire(Join(duplicate.paths.defaultDirectory, L"chain-start")) == 0);
            Json busy; std::thread other([&] { busy = duplicate.Run(); }); other.join();
            REQUIRE(busy.At(L"chainStatus").String() == L"skipped-busy" && busy.At(L"entries").array.empty());
        }
        denyChainLock=true;
        const auto refusedLaunch=duplicate.Run();
        denyChainLock=false;
        REQUIRE(refusedLaunch.At(L"chainStatus").String()==L"partial" && Last(refusedLaunch).At(L"code").String()==L"chain-lock-failed");
        REQUIRE(notifications == 0);
        chain::RunOptions emit; emit.feedback=1;
        chain::NotifyLaunch(emit,notice::Stage::Chain,0,&r);
        REQUIRE(notifications == 1 && lastNotice.stage == notice::Stage::Chain && lastNotice.total == 1);
        REQUIRE(lastNotice.items.size() == 1 && lastNotice.items[0].code == L"legacy-entry-conflict");
        chain::RunOptions feedback; feedback.feedback = 0;
        chain::NotifyLaunch(feedback,notice::Stage::Start,ERROR_ACCESS_DENIED);
        REQUIRE(notifications == 1);
        feedback.feedback = 1;
        chain::NotifyLaunch(feedback,notice::Stage::Start,ERROR_ACCESS_DENIED);
        REQUIRE(notifications == 2 && lastNotice.stage == notice::Stage::Start && lastNotice.error == ERROR_ACCESS_DENIED);
        chain::NotifyLaunch(emit,notice::Stage::Chain,0,&r,ERROR_DISK_FULL);
        REQUIRE(notifications==3 && lastNotice.total==1 && lastNotice.resultError==ERROR_DISK_FULL);
        {
            Case broken(base,L"bad-shortcut",self,L"task");
            REQUIRE(CreateDirectoryW(broken.paths.defaultDirectory.c_str(),nullptr));
            const auto directory=Join(broken.paths.defaultDirectory,companions::Folder);
            REQUIRE(CreateDirectoryW(directory.c_str(),nullptr));
            Write(Join(directory,L"broken.lnk"),Json::Object());
            const auto failure=broken.Run();
            REQUIRE(failure.At(L"chainStatus").String()==L"partial" && Last(failure).At(L"code").String()==L"shortcut-invalid");
            REQUIRE(notifications==3 && legacyCalls==0);
        }
        const auto inPlace=Join(base,L"in-place.json");
        {
            chain::Invocation finish;
            REQUIRE(finish.Parse((L"--launcher-chain --result "+automation::Quote(inPlace)+L" --feedback quiet --").c_str())==0);
            auto& resultRows=r[L"entries"].array;
            resultRows.resize(32,resultRows.front());
            const auto* original=resultRows.data();
            size_t copies=0,bytes=0;
            {
                memory_fault::Scope measure(-1);
                const Json copy=r;
                copies=memory_fault::calls;
                bytes=memory_fault::bytes;
                REQUIRE(copy.At(L"entries").array.data()!=original);
            }
            REQUIRE(finish.Finish(0,&r)==10 && r.At(L"entries").array.data()==original);
            printf("PASS result report reused: synthetic 32-entry copy would request %zu allocations, %zu bytes\n",copies,bytes);
        }
        REQUIRE(automation::ParseJson(automation::ReadBytes(inPlace)).At(L"entries").array.size()==32);
        REQUIRE(chain::DeploymentInfo(ready.paths.defaultDirectory).At(L"state").String() == L"not-deployed");
        {
            Case damaged(base,L"bad-registration",self,L"task");
            damaged.Register();
            const auto file=Join(Join(damaged.paths.defaultDirectory,automation::contract::RegistryFolder),L"org.example.addon.json");
            automation::Handle badEncoding(CreateFileW(file.c_str(),GENERIC_WRITE,0,nullptr,TRUNCATE_EXISTING,0,nullptr));
            REQUIRE(badEncoding);
            automation::WriteBytes(badEncoding.value,"\xff\xff");
            badEncoding.Reset();
            const auto failure=damaged.Run();
            REQUIRE(Last(failure).At(L"code").String()==L"invalid-utf8");
        }
        {
            Case checker(base,L"checker",self,L"task");
            const auto dir=updates::Directory(checker.paths.defaultDirectory);
            REQUIRE(CreateDirectoryW(checker.paths.defaultDirectory.c_str(),nullptr));
            REQUIRE(CreateDirectoryW(dir.c_str(),nullptr));
            REQUIRE(CopyFileW(self,updates::Image(checker.paths.defaultDirectory).c_str(),TRUE));
            checker.manifest=Join(dir,L"companion.json");
            checker.document[L"id"]=Json(updates::CheckerId);
            checker.document[L"entry"][L"path"]=Json(updates::CheckerFile);
            checker.document[L"entry"][L"arguments"].array[0]=Json(L"--check");
            checker.document[L"readiness"][L"timeoutMs"]=Json::Number(6500);
            checker.document[L"config"][L"mode"]=Json(L"checker");
            checker.document[L"config"][L"hours"]=Json(L"24");
            checker.document[L"config"][L"channel"]=Json(L"important");
            checker.document[L"config"][L"until"]=Json(Join(checker.root,L"legacy-started.json"));
            checker.Save(); checker.Register();
            checker.document[L"schemaVersion"]=Json::Number(2);
            checker.document[L"priority"]=Json(L"low");
            checker.Save();
            updates::notDue=true;
            const auto reads=chain::deploymentReads;
            companions::reserveScans = 0;
            const auto idle=checker.Run();
            REQUIRE(chain::deploymentReads==reads);
            REQUIRE(Last(idle).At(L"status").String()==L"completed" && Last(idle).At(L"attempts").Integer(0,3)==0);
            checker.document[L"config"][L"channel"]=Json(L"stable");
            checker.Save();
            updates::rateLimited = true;
            const auto limited = checker.Run();
            updates::rateLimited = false;
            REQUIRE(Last(limited).At(L"status").String() == L"completed" && Last(limited).At(L"attempts").Integer(0,3) == 0);
            REQUIRE(chain::deploymentReads == reads);
            REQUIRE(companions::reserveScans == 0);
            // The new channel must go through pinning even when the old one is current.
            REQUIRE(Last(checker.Run()).At(L"status").String()==L"failed");
            REQUIRE(chain::deploymentReads==reads);
            updates::notDue=false;
            updates::approved=true;
            // Only five seconds remain after the simulated context file delay.
            contextWrites = 0;
            slowContext=true;
            const auto deferred=checker.Run();
            slowContext=false;
            REQUIRE(contextDelay==1500 && !contextWrites);
            contextDelay=0;
            REQUIRE(Last(deferred).At(L"status").String()==L"completed" && Last(deferred).At(L"attempts").Integer(0,3)==0);
            REQUIRE(setup::AddCompanionProgram(checker.paths,Join(checker.package,L"Addon.exe")));
            releaseChecker=Join(checker.root,L"legacy-started.json");
            companions::reserveScans = 0;
            const auto result=checker.Run();
            REQUIRE(companions::reserveScans == 1);
            REQUIRE(chain::deploymentReads==reads+2);
            // Simulate one transient allocation failure during final collection.
            // Neither the public result nor the notification may contain an interim status.
            for (const bool includeSuccesses : {true, false}) {
                checker.document[L"config"][L"capture"] = Json(Join(checker.root, includeSuccesses ? L"failed" : L"quiet-failed"));
                checker.Save();
                failCheckerCollection = true;
                const auto interrupted = checker.Run(includeSuccesses);
                REQUIRE(!failCheckerCollection && interrupted.At(L"exitCode").Integer(0,255) == 10);
                REQUIRE(interrupted.At(L"chainStatus").String() == L"partial");
                const auto& partial = interrupted.At(L"entries").array;
                REQUIRE(partial.size() == (includeSuccesses ? 2u : 1u));
                REQUIRE(partial.front().At(L"id").String() == updates::CheckerId);
                REQUIRE(partial.front().At(L"status").String() == L"tracking-unknown");
                REQUIRE(partial.front().At(L"code").String() == L"exit-query-failed");
                REQUIRE(!includeSuccesses || partial.back().At(L"status").String() == L"started-unverified");
            }
            checker.document[L"config"][L"capture"] = Json(Join(checker.root, L"quiet"));
            checker.Save();
            const auto quiet = checker.Run(false);
            REQUIRE(quiet.type==Json::Type::Object && quiet.object.empty());
            REQUIRE(GetFileAttributesW(Join(checker.root, L"quiet-1.json").c_str()) != INVALID_FILE_ATTRIBUTES);
            releaseChecker.clear();
            updates::approved=false;
            REQUIRE(result.At(L"exitCode").Integer(0,255)==0 && result.At(L"entries").array.size()==2);
            REQUIRE(result.At(L"entries").array.front().At(L"attempts").Integer(0,3)==1);
        }
        const auto output = Join(base, L"chain-result.json");
        {
        chain::Invocation invocation;
        const std::wstring tail = L"--launcher-chain --result " + automation::Quote(output) + L" --feedback quiet --   --proxy-server=x  \"空 格\"  ";
        REQUIRE(invocation.Parse(tail.c_str()) == 0 && std::wstring(invocation.forwarded) == L"--proxy-server=x  \"空 格\"  ");
        REQUIRE(invocation.Finish(ERROR_FILE_NOT_FOUND) == 50);
        }
        REQUIRE(automation::ParseJson(automation::ReadBytes(output)).At(L"chatgpt").At(L"processCreated").Bool() == false);
        puts("PASS chain: real isolated child readiness, fresh-token retry, permanent failures, residual child/no duplicate, timeouts, bad tokens, early exit, existing instance, task exit codes, registry overrides/migration/remove, graph cycles, legacy conflict and notification handoff (helper mocked)");
        CoUninitialize(); return 0;
    } catch (const std::exception& e) { printf("FAIL exception: %s\n", e.what()); return 20; }
    catch (const automation::IoError& e) { printf("FAIL I/O: %lu\n", e.code); return 20; }
}
