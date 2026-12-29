// SPDX-License-Identifier: GPL-3.0-only
// Exercise the launcher entry and the real chain with this test as both children.
// No real package discovery, taskbar change, notification or update request.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <appmodel.h>
#include <shlobj.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include "../src/DeploymentDiscovery.h"
#include "../src/LauncherAutomation.h"
#include "../src/PackagedChat.h"
#include "../src/SetupCore.h"
#include "../src/TaskbarShortcut.h"
#include "MemoryFault.h"

namespace {
std::wstring home, self, appDirectory, managedLauncher;
automation::Handle child;
LARGE_INTEGER beforeCreate{}, afterCreate{};
struct DispatchTimes {
    LARGE_INTEGER beforeDiscovery{}, afterDiscovery{}, beforeEntry{}, afterEntry{}, checkedExit{};
} dispatch;
bool notified = false;
LONG WINAPI Packages(PCWSTR, UINT32* count, PWSTR* names, UINT32* size, PWSTR buffer) {
    constexpr wchar_t name[] = L"OpenAI.Codex_1.0.0.0_x64__2p2nqsd0c76g0";
    if (!*count || *size < _countof(name)) return ERROR_INVALID_PARAMETER;
    *count = 1; *size = _countof(name);
    names[0] = buffer;
    CopyMemory(buffer, name, sizeof(name));
    return ERROR_SUCCESS;
}
LONG WINAPI PackagePath(PCWSTR, UINT32* size, PWSTR buffer) {
    if (*size <= home.size()) return ERROR_INVALID_PARAMETER;
    *size = static_cast<UINT32>(home.size() + 1);
    CopyMemory(buffer, home.c_str(), *size * sizeof(wchar_t));
    return ERROR_SUCCESS;
}
BOOL WINAPI StartFixture(PCWSTR app, PWSTR command, LPSECURITY_ATTRIBUTES, LPSECURITY_ATTRIBUTES,
    BOOL inherit, DWORD flags, LPVOID environment, PCWSTR cwd, LPSTARTUPINFOW startup, LPPROCESS_INFORMATION pi) {
    if (inherit || child || !environment || !(flags & CREATE_UNICODE_ENVIRONMENT) ||
        !app || self != app || !cwd || appDirectory != cwd) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    QueryPerformanceCounter(&beforeCreate);
    if (!CreateProcessW(self.c_str(), command, nullptr, nullptr, FALSE, flags | CREATE_NO_WINDOW, environment, cwd, startup, pi))
        return FALSE;
    QueryPerformanceCounter(&afterCreate);
    DuplicateHandle(GetCurrentProcess(), pi->hProcess, GetCurrentProcess(), &child.value, 0, FALSE, DUPLICATE_SAME_ACCESS);
    return TRUE;
}
BOOL WINAPI StartEntry(PCWSTR app, PWSTR command, LPSECURITY_ATTRIBUTES process, LPSECURITY_ATTRIBUTES thread,
    BOOL inherit, DWORD flags, LPVOID environment, PCWSTR cwd, LPSTARTUPINFOW startup, LPPROCESS_INFORMATION pi) {
    QueryPerformanceCounter(&dispatch.beforeEntry);
    const BOOL created = CreateProcessW(app, command, process, thread, inherit, flags, environment, cwd, startup, pi);
    const DWORD error = GetLastError();
    QueryPerformanceCounter(&dispatch.afterEntry);
    SetLastError(error);
    return created;
}
BOOL WINAPI CheckExit(HANDLE process, LPDWORD code) {
    if (!GetExitCodeProcess(process, code)) return FALSE;
    QueryPerformanceCounter(&dispatch.checkedExit);
    return TRUE;
}
}
namespace packaged {
static std::wstring FixtureAlias(PCWSTR, automation::Handle&) { return self; }
static StartResult RejectActivation(PCWSTR, PCWSTR) { return {ERROR_ACCESS_DENIED}; }
}
namespace chain {
static std::wstring FixtureRoot() { return home; }
static void FixtureNotice(const RunOptions&, notice::Stage, DWORD, const Json* = nullptr, DWORD = 0) { notified = true; }
static Json TimedDiscovery(const std::wstring& root) {
    QueryPerformanceCounter(&dispatch.beforeDiscovery);
    auto result = DeploymentInfo(root);
    QueryPerformanceCounter(&dispatch.afterDiscovery);
    return result;
}
}
// Compile the runner once, with timing probes only in this test executable.
#define DeploymentInfo TimedDiscovery
#define CreateProcessW StartEntry
#define GetExitCodeProcess CheckExit
#include "../src/CompanionRunner.cpp"
#undef GetExitCodeProcess
#undef CreateProcessW
#undef DeploymentInfo
namespace chain {
static Json FixtureRun(RunOptions& options, PCWSTR chat, companions::Start start) {
    if (!managedLauncher.empty()) options.launcher = managedLauncher;
    return Run(options, chat, start);
}
}
void RepairTaskbarShortcut(PCWSTR) noexcept {}
#define GetPackagesByPackageFamily Packages
#define GetPackagePathByFullName PackagePath
#define RootDirectory FixtureRoot
#define OpenAlias FixtureAlias
#define Activate RejectActivation
#define NotifyLaunch FixtureNotice
#define Run FixtureRun
#define CreateProcessW StartFixture
#define CHATGPT_NO_USER_REPAIR
#include "../src/ChatGPTProxyLauncher.cpp"
#undef CreateProcessW
#undef Run
#undef NotifyLaunch
#undef Activate
#undef OpenAlias
#undef RootDirectory
#undef GetPackagePathByFullName
#undef GetPackagesByPackageFamily

namespace {
#define Check(condition) do { if (!(condition)) { printf("FAIL line %d\n", __LINE__); throw automation::Invalid("startup-test"); } } while (0)
void NewFile(const std::wstring& path, const std::string& content = {}) {
    automation::Handle file(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
    Check(!!file);
    if (!content.empty()) automation::WriteBytes(file.value, content);
}
constexpr wchar_t ControlLink[] = L"Previous settings.lnk";
void SaveLink(PCWSTR marker, bool previous = false) {
    // These are ordinary files under the fixture root, never shell folders.
    Check(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)));
    struct Apartment { ~Apartment() { CoUninitialize(); } } apartment;
    Microsoft::WRL::ComPtr<IShellLinkW> link;
    Microsoft::WRL::ComPtr<IPersistFile> file;
    Check(SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))));
    Check(SUCCEEDED(link->SetPath(managedLauncher.c_str())) && SUCCEEDED(link->SetDescription(marker)));
    Check(SUCCEEDED(link->SetWorkingDirectory(home.c_str())) && SUCCEEDED(link->SetIconLocation(managedLauncher.c_str(), 0)));
    Check(SUCCEEDED(link->SetArguments(L"--title=\"中文 空格\"")));
    if (!previous) automation::PreferFixedSettingsPath(*link.Get());
    Check(SUCCEEDED(link.As(&file)));
    Check(SUCCEEDED(file->Save(chain::Join(home, previous ? ControlLink : automation::contract::SettingsLink).c_str(), TRUE)));
}
void MakeManaged() {
    // Both test entry points run from the repository root after build.cmd.
    // Require the versioned image as data only. Neither child executes it.
    managedLauncher = chain::Join(home, setup::LauncherName);
    Check(CopyFileW(chain::Join(L"outputs", setup::LauncherName).c_str(), managedLauncher.c_str(), TRUE));
    const auto version = automation::ReadAppVersion(managedLauncher);
    Check(!version.empty());
    NewFile(chain::Join(home, automation::contract::DiscoveryFile),
        automation::WriteJson(automation::MakeDiscoveryRecord(managedLauncher, version)));
    SaveLink(setup::Marker, true);
    Check(automation::ReadDeploymentInfo(home, chain::Join(home, ControlLink)).At(L"state").String() == L"managed");
    SaveLink(setup::Marker);
}
void Configure(const std::wstring& signal) {
    auto folder = chain::Join(home, automation::contract::RegistryFolder);
    Check(CreateDirectoryW(folder.c_str(), nullptr));
    Check(CopyFileW(self.c_str(), chain::Join(home, L"Task.exe").c_str(), TRUE));
    const auto file = chain::Join(home, L"companion.json");
    auto manifest = automation::ParseJson(R"({"schemaVersion":2,"id":"org.example.startup","name":"Test","version":"1.0.0","priority":"normal","requires":[],"entry":{"runtime":"exe","path":"Task.exe","window":"hidden","arguments":["--entry-child"]},"readiness":{"mode":"exit-code","timeoutMs":5000}})");
    manifest[L"entry"][L"arguments"].array.emplace_back(signal);
    NewFile(file, automation::WriteJson(manifest));
    auto registration = automation::ParseJson(R"({"schemaVersion":1,"id":"org.example.startup","managedBy":"ChatGPTProxyLauncher","overrides":{}})");
    registration[L"manifestPath"] = automation::Json(file);
    NewFile(chain::Join(folder, L"org.example.startup.json"), automation::WriteJson(registration));
}
bool IsValue(PCWSTR name, std::wstring_view expected) {
    wchar_t value[128]{};
    return GetEnvironmentVariableW(name, value, _countof(value)) == expected.size() && expected == value;
}
void Measure(HANDLE signal, bool registered, bool benchmark, PCWSTR state = L"standalone") {
    LARGE_INTEGER frequency{};
    QueryPerformanceFrequency(&frequency);
    std::wstring args = L"--proxy-server=http://proxy.invalid:3128 --launch-child";
    constexpr size_t count = 13;
    std::array<double, count> pre{}, create{}, post{}, total{};
    std::array<double, count> prepare{}, discovery{}, entry{}, wait{}, cleanup{};
    std::array<ULONG64, count> cycles{};
    size_t calls = 0, bytes = 0;
    const size_t samples = benchmark ? count : 1;
    for (size_t i = 0; i <= samples; ++i) {
        // Verify the actual context in the untimed warm-up only. Timed
        // children keep the original minimal event-and-exit workload.
        if (registered && i <= 1) Check(SetEnvironmentVariableW(L"CGL_FLOW_EXPECT_STATE", i ? nullptr : state));
        dispatch = {};
        LARGE_INTEGER start{}, end{};
        ULONG64 first{}, last{};
        Check(QueryProcessCycleTime(GetCurrentProcess(), &first));
        QueryPerformanceCounter(&start);
        {
            memory_fault::Scope measure;
            Check(!wWinMain(nullptr, nullptr, args.data(), 0));
            calls = memory_fault::calls; bytes = memory_fault::bytes;
        }
        QueryPerformanceCounter(&end);
        Check(QueryProcessCycleTime(GetCurrentProcess(), &last));
        Check(child && WaitForSingleObject(child.value, 5000) == WAIT_OBJECT_0 && !notified);
        DWORD code = 0;
        Check(GetExitCodeProcess(child.value, &code) && !code);
        child.Reset();
        Check(WaitForSingleObject(signal, 0) == (registered ? WAIT_OBJECT_0 : WAIT_TIMEOUT));
        if (registered) {
            Check(dispatch.beforeDiscovery.QuadPart >= afterCreate.QuadPart &&
                  dispatch.afterDiscovery.QuadPart >= dispatch.beforeDiscovery.QuadPart &&
                  dispatch.beforeEntry.QuadPart >= dispatch.afterDiscovery.QuadPart &&
                  dispatch.afterEntry.QuadPart >= dispatch.beforeEntry.QuadPart &&
                  dispatch.checkedExit.QuadPart >= dispatch.afterEntry.QuadPart && end.QuadPart >= dispatch.checkedExit.QuadPart);
        } else Check(!dispatch.beforeDiscovery.QuadPart && !dispatch.beforeEntry.QuadPart);
        if (!i) continue;
        const auto us = [&](LARGE_INTEGER a, LARGE_INTEGER b) { return (b.QuadPart - a.QuadPart) * 1e6 / frequency.QuadPart; };
        pre[i-1] = us(start, beforeCreate);
        create[i-1] = us(beforeCreate, afterCreate);
        post[i-1] = us(afterCreate, end);
        total[i-1] = us(start, end);
        cycles[i-1] = last - first;
        if (registered) {
            prepare[i-1] = us(afterCreate, dispatch.beforeEntry);
            discovery[i-1] = us(dispatch.beforeDiscovery, dispatch.afterDiscovery);
            entry[i-1] = us(dispatch.beforeEntry, dispatch.afterEntry);
            wait[i-1] = us(dispatch.afterEntry, dispatch.checkedExit);
            cleanup[i-1] = us(dispatch.checkedExit, end);
        }
    }
    if (!benchmark) return;
    const auto median = [](auto& v) { std::sort(v.begin(), v.end()); return v[v.size() / 2]; };
    if (managedLauncher.empty()) printf("FLOW registered=%d samples=%zu pre_us=%.3f create_us=%.3f post_us=%.3f total_us=%.3f parent_cycles=%llu last_allocations=%zu last_bytes=%zu\n",
        int(registered), samples, median(pre), median(create), median(post), median(total), median(cycles), calls, bytes);
    if (registered) printf("FLOW_POST state=%ls samples=%zu post_us=%.3f prepare_us=%.3f discovery_in_prepare_us=%.3f entry_create_us=%.3f wait_exit_us=%.3f cleanup_us=%.3f\n",
        state, samples, median(post), median(prepare), median(discovery), median(entry), median(wait), median(cleanup));
}
}
int wmain(int argc, wchar_t** argv) try {
    // Repeat in fresh processes against a completed flow fixture to separate
    // first-use Shell cost from the warm in-process dispatch measurements.
    if (argc == 3 && (!wcscmp(argv[2], L"--deployment-once") || !wcscmp(argv[2], L"--deployment-control"))) {
        LARGE_INTEGER frequency{};
        QueryPerformanceFrequency(&frequency);
        const auto root = automation::FullPath(argv[1]);
        Check(root.compare(root.find_last_of(L'\\') + 1, 5, L"flow-") == 0);
        const auto name = !wcscmp(argv[2], L"--deployment-control") ? ControlLink : automation::contract::SettingsLink;
        QueryPerformanceCounter(&dispatch.beforeDiscovery);
        const auto info = automation::ReadDeploymentInfo(root, chain::Join(root, name));
        QueryPerformanceCounter(&dispatch.afterDiscovery);
        Check(info.At(L"state").String() == L"managed");
        printf("DISCOVERY first_us=%.3f\n", (dispatch.afterDiscovery.QuadPart - dispatch.beforeDiscovery.QuadPart)
            * 1e6 / frequency.QuadPart);
        return 0;
    }
    if (argc == 3 && !wcscmp(argv[2], L"--launch-child"))
        return !wcscmp(argv[1], L"--proxy-server=http://proxy.invalid:3128") &&
            IsValue(L"HTTPS_PROXY", L"http://proxy.invalid:3128") && IsValue(L"NODE_USE_ENV_PROXY", L"1") ? 0 : 1;
    if (argc == 3 && !wcscmp(argv[1], L"--entry-child")) {
        Check(IsValue(L"CGL_ENTRY_ID", L"org.example.startup") && IsValue(automation::contract::Guard, L"1"));
        Check(std::wstring_view(argv[2]).find(L"Local\\LauncherFlow") == 0);
        wchar_t expected[32]{};
        if (const DWORD length = GetEnvironmentVariableW(L"CGL_FLOW_EXPECT_STATE", expected, _countof(expected))) {
            Check(length < _countof(expected));
            wchar_t context[1024]{};
            const DWORD n = GetEnvironmentVariableW(L"CGL_CONTEXT_FILE", context, _countof(context));
            Check(n && n < _countof(context));
            const auto record = automation::ParseJson(automation::ReadBytes(context));
            Check(record.At(L"launcher").At(L"deploymentState").String() == expected);
        }
        automation::Handle event(OpenEventW(EVENT_MODIFY_STATE, FALSE, argv[2]));
        return event && SetEvent(event.value) ? 0 : 1;
    }
    const bool benchmark = argc == 3 && !wcscmp(argv[2], L"--benchmark-flow");
    if (argc != 2 && !benchmark) return 2;
    Check(!GetEnvironmentVariableW(automation::contract::Guard, nullptr, 0));
    wchar_t module[1024]{};
    const DWORD n = GetModuleFileNameW(nullptr, module, _countof(module));
    Check(n && n < _countof(module));
    self.assign(module, n);
    const auto id = std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
    home = chain::Join(automation::FullPath(argv[1]), L"flow-" + id);
    automation::CheckPlainPath(home);
    appDirectory = home + L"\\app";
    Check(CreateDirectoryW(home.c_str(), nullptr) && CreateDirectoryW(appDirectory.c_str(), nullptr));
    Check(SetEnvironmentVariableW(L"TMP", home.c_str()) && SetEnvironmentVariableW(L"TEMP", home.c_str()));
    NewFile(home + L"\\app\\ChatGPT.exe");
    const auto name = L"Local\\LauncherFlow" + id;
    automation::Handle event(CreateEventW(nullptr, FALSE, FALSE, name.c_str()));
    Check(event && GetLastError() != ERROR_ALREADY_EXISTS);
    Measure(event.value, false, benchmark);
    TOKEN_ELEVATION elevation{};
    DWORD size = 0;
    Check(GetTokenInformation(GetCurrentProcessToken(), TokenElevation, &elevation, sizeof(elevation), &size));
    if (elevation.TokenIsElevated) {
        puts("SKIP registered startup flow: dispatch requires a standard user");
        return benchmark ? 2 : 0;
    }
    Configure(name);
    Measure(event.value, true, benchmark);
    MakeManaged();
    Measure(event.value, true, benchmark, L"managed");
    SaveLink(L"Changed fixture");
    Measure(event.value, true, false, L"unknown");
    SaveLink(setup::Marker);
    Measure(event.value, true, false, L"managed");
    puts("PASS startup flow: synthetic package, isolated client, real chain task, verified child exit, managed and changed links");
    return 0;
} catch (...) { puts("FAIL startup flow"); return 1; }
