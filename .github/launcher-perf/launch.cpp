// SPDX-License-Identifier: GPL-3.0-only
#include "fixture.h"
#include <appmodel.h>
#include <shlobj.h>
#include <psapi.h>
#include "src/TaskbarShortcut.h"
#include "src/LauncherAutomation.h"

struct Observation {
    LONGLONG entry, repairBegin, repairEnd, mainBegin, mainCreated, firstCompanion;
    LONGLONG chainEnd, returned, cpu100ns, peakCommit, companionCount, shellUpdates, workerCount, chainCode;
    LONGLONG legacyCreated, registeredBegin;
};
static Observation observation{};
static std::wstring fixtureTrial, fixturePackage, fixtureChat, fixtureState, fixtureModule, fixtureLegacy, fixtureAddons;
static bool compareWorker = false;
static_assert(sizeof(Observation) == 16 * sizeof(LONGLONG));

static HRESULT WINAPI FixtureFolder(REFKNOWNFOLDERID id, DWORD, HANDLE, PWSTR* result) {
    *result = nullptr;
    std::wstring path;
    if (IsEqualGUID(id, FOLDERID_Programs)) path = fixtureTrial + L"\\programs";
    else if (IsEqualGUID(id, FOLDERID_LocalAppData)) path = fixtureTrial + L"\\local";
    else return E_INVALIDARG;
    const auto bytes = (path.size() + 1) * sizeof(wchar_t);
    *result = static_cast<PWSTR>(CoTaskMemAlloc(bytes));
    if (!*result) return E_OUTOFMEMORY;
    CopyMemory(*result, path.c_str(), bytes);
    return S_OK;
}
static void WINAPI FixtureNotify(LONG, UINT, LPCVOID, LPCVOID) { ++observation.shellUpdates; }

static BOOL WINAPI ObserveCreate(PCWSTR exe, PWSTR command, LPSECURITY_ATTRIBUTES pa, LPSECURITY_ATTRIBUTES ta,
    BOOL inherit, DWORD flags, LPVOID env, PCWSTR cwd, LPSTARTUPINFOW startup, LPPROCESS_INFORMATION process) {
    const bool primary = !_wcsicmp(exe, fixtureChat.c_str());
    const bool extension = !_wcsnicmp(exe, fixtureAddons.c_str(), fixtureAddons.size());
    const bool legacy = !_wcsicmp(exe, fixtureLegacy.c_str());
    if (inherit || (!primary && !extension && !legacy)) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    const auto began = Ticks();
    if (primary) observation.mainBegin = began;
    if (!CreateProcessW(exe, command, pa, ta, inherit, flags, env, cwd, startup, process)) return FALSE;
    if (primary) observation.mainCreated = Ticks();
    else {
        if (observation.companionCount == 0) observation.firstCompanion = began;
        ++observation.companionCount;
        if (legacy) observation.legacyCreated = Ticks();
        else if (observation.registeredBegin == 0) observation.registeredBegin = began;
    }
    return TRUE;
}

#define SHGetKnownFolderPath FixtureFolder
#define SHChangeNotify FixtureNotify
#include "src/TaskbarShortcut.cpp"
#undef SHChangeNotify
#define CreateProcessW ObserveCreate
#include "src/CompanionRunner.cpp"
#undef CreateProcessW
#undef SHGetKnownFolderPath

static void TimedRepair(PCWSTR application) noexcept {
    observation.repairBegin = Ticks();
    RepairTaskbarShortcut(application);
    observation.repairEnd = Ticks();
}
static LONG WINAPI FixturePackages(PCWSTR family, UINT32* count, PWSTR* names, UINT32* length, PWSTR data) {
    if (wcscmp(family, L"OpenAI.Codex_2p2nqsd0c76g0")) return ERROR_INVALID_PARAMETER;
    const bool fits = *count >= 1 && *length >= _countof(LocalPackage) && names && data;
    *count = 1;
    *length = _countof(LocalPackage);
    if (!fits) return ERROR_INSUFFICIENT_BUFFER;
    CopyMemory(data, LocalPackage, sizeof(LocalPackage));
    names[0] = data;
    return ERROR_SUCCESS;
}
static LONG WINAPI FixturePackagePath(PCWSTR name, UINT32* length, PWSTR data) {
    if (wcscmp(name, LocalPackage)) return ERROR_NOT_FOUND;
    const auto required = static_cast<UINT32>(fixturePackage.size() + 1);
    const bool fits = *length >= required && data;
    *length = required;
    if (!fits) return ERROR_INSUFFICIENT_BUFFER;
    CopyMemory(data, fixturePackage.c_str(), required * sizeof(wchar_t));
    return ERROR_SUCCESS;
}
namespace chain {
Json TimedRun(const RunOptions& options, PCWSTR application, companions::Start start) {
    if (compareWorker) {
        // Prototype only. Empty profiles stay in the original process. This fixture has
        // a fixed registry workload, so no options or user-controlled work are handed off.
        if (GetFileAttributesW(Join(options.root, rules::RegistryFolder).c_str()) != INVALID_FILE_ATTRIBUTES) {
            auto command = automation::Quote(fixtureModule) + L" --fixture-worker";
            STARTUPINFOW startup{sizeof(startup)};
            PROCESS_INFORMATION worker{};
            if (CreateProcessW(fixtureModule.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, fixtureTrial.c_str(), &startup, &worker)) {
                CloseHandle(worker.hThread);
                CloseHandle(worker.hProcess);
                ++observation.workerCount;
                return {};
            }
        }
    }
    auto report = Run(options, application, start);
    observation.chainEnd = Ticks();
    if (report.Has(L"exitCode")) observation.chainCode = report.At(L"exitCode").Integer(0, 255);
    if (EnvironmentValue(L"CGL_PERF_REPORT") == L"1") {
        const auto bytes = automation::WriteJson(report);
        if (!Publish(fixtureTrial + L"\\chain-report.json", bytes.data(), static_cast<DWORD>(bytes.size())))
            throw automation::Invalid("could-not-publish-test-report");
    }
    return report;
}
}

#define GetPackagesByPackageFamily FixturePackages
#define GetPackagePathByFullName FixturePackagePath
#define CreateProcessW ObserveCreate
#define RepairTaskbarShortcut TimedRepair
#define wWinMain LauncherEntry
#define Run TimedRun
#include "src/ChatGPTProxyLauncher.cpp"
#undef Run
#undef wWinMain
#undef RepairTaskbarShortcut
#undef CreateProcessW
#undef GetPackagePathByFullName
#undef GetPackagesByPackageFamily

static LONGLONG Time100ns(FILETIME time) {
    return static_cast<LONGLONG>((static_cast<ULONGLONG>(time.dwHighDateTime) << 32) | time.dwLowDateTime);
}
int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, PWSTR args, int show) try {
    observation.entry = Ticks();
    fixtureTrial = TrialDirectory();
    if (fixtureTrial.empty()) return 90;
    fixturePackage = fixtureTrial + L"\\" + LocalPackage;
    fixtureChat = fixturePackage + L"\\app\\ChatGPT.exe";
    fixtureState = fixtureTrial + L"\\local\\ChatGPTProxyLauncher";
    wchar_t executable[MAX_PATH]{};
    const DWORD length = GetModuleFileNameW(nullptr, executable, MAX_PATH);
    if (!length || length >= MAX_PATH) return 91;
    fixtureModule.assign(executable, length);
    fixtureLegacy = fixtureState + L"\\StartupApps\\legacy-probe.exe";
    fixtureAddons = fixtureTrial + L"\\extensions\\";
    if (!wcscmp(args, L"--fixture-hold-lock")) {
        automation::UserLock lock;
        if (lock.Acquire(chain::Join(fixtureState, L"chain-start"), 0) != ERROR_SUCCESS) return 106;
        const auto ready = Ticks();
        if (!Publish(fixtureTrial + L"\\lock.bin", &ready, sizeof(ready))) return 107;
        const auto release = fixtureTrial + L"\\release-lock";
        const auto deadline = GetTickCount64() + 10000;
        while (GetFileAttributesW(release.c_str()) == INVALID_FILE_ATTRIBUTES) {
            if (GetTickCount64() >= deadline) return 108;
            Sleep(5);
        }
        return 0;
    }
    const bool worker = !wcscmp(args, L"--fixture-worker");
    compareWorker = !wcscmp(args, FixtureArgs) && EnvironmentValue(L"CGL_PERF_WORKER") == L"1";
    int status = 0;
    if (worker) {
        const chain::RunOptions options{fixtureState, fixtureModule, 0};
        status = static_cast<int>(chain::TimedRun(options, fixtureChat.c_str(), StartApplication).At(L"exitCode").Integer(0, 255));
    } else {
        status = LauncherEntry(instance, previous, args, show);
    }
    observation.returned = Ticks();
    FILETIME born{}, died{}, kernel{}, user{};
    PROCESS_MEMORY_COUNTERS_EX memory{};
    memory.cb = sizeof(memory);
    if (!GetProcessTimes(GetCurrentProcess(), &born, &died, &kernel, &user)
        || !GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory)))
        return 92;
    observation.cpu100ns = Time100ns(kernel) + Time100ns(user);
    observation.peakCommit = static_cast<LONGLONG>(memory.PeakPagefileUsage);
    return Publish(fixtureTrial + (worker ? L"\\worker.bin" : L"\\launcher.bin"), &observation, sizeof(observation)) ? status : 93;
} catch (...) {
    return 94;
}
