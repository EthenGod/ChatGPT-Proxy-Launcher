// SPDX-License-Identifier: GPL-3.0-only
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <objbase.h>
#include <appmodel.h>
#include <stdio.h>
#include <map>
#include <string>
#include <vector>
#include "../src/TaskbarShortcut.h"
#include "../src/StartupApps.h"
#include "../src/LauncherAutomation.h"
#include "../src/PackagedChat.h"
#include "MemoryFault.h"
static constexpr wchar_t RealChat[] = L"C:\\Launcher Test\\Package\\app\\ChatGPT.exe";
static constexpr wchar_t TestAlias[] = L"C:\\Fixture\\WindowsApps\\chatgpt-desktop.exe";
static unsigned aliasCalls = 0, activationCalls = 0;
static bool aliasPresent = true;
static bool activatedWithoutCreation = false;
static DWORD activationStatus = 0, creationError = ERROR_ACCESS_DENIED;
static std::wstring activationId, activationArguments;
namespace packaged {
static std::wstring TestOpenAlias(PCWSTR executable, automation::Handle&) {
    ++aliasCalls;
    return aliasPresent && !wcscmp(executable, RealChat) ? TestAlias : L"";
}
static StartResult TestActivate(PCWSTR app, PCWSTR arguments) {
    ++activationCalls;
    activationId = app;
    activationArguments = arguments;
    return {activationStatus, !activationStatus || activatedWithoutCreation};
}
}
static unsigned companionCalls = 0;
static unsigned companionFailure = 0;
static bool testCompanion = false;
static DWORD companionStartCode = 0;
automation::Json chain::Run(RunOptions&, PCWSTR, companions::Start start) {
    if (companionFailure) {
        if (companionFailure == 2) memory_fault::remaining = 0;
        throw std::bad_alloc();
    }
    if (testCompanion) companionStartCode = start(L"C:\\Fixture\\companion.exe", L"", nullptr, -1, nullptr);
    ++companionCalls; auto result = automation::Json::Object(); result[L"entries"] = automation::Json::Array();
    result[L"chainStatus"] = automation::Json(L"completed"); result[L"exitCode"] = automation::Json::Number(0); return result;
}
std::wstring chain::RootDirectory() { return L"C:\\isolated-chain-tests"; }
static unsigned repairCalls = 0;
void RepairTaskbarShortcut(PCWSTR) noexcept { ++repairCalls; }

// Compile-time substitutions live only in this test translation unit.
static LONG WINAPI TestPackages(PCWSTR, UINT32*, PWSTR*, UINT32*, PWSTR);
static LONG WINAPI TestIdentity(PCWSTR, UINT32, UINT32*, BYTE*);
static LONG WINAPI TestPath(PCWSTR, UINT32*, PWSTR);
static BOOL WINAPI TestAttributes(PCWSTR, GET_FILEEX_INFO_LEVELS, LPVOID);
static BOOL WINAPI TestCreate(PCWSTR, PWSTR, LPSECURITY_ATTRIBUTES, LPSECURITY_ATTRIBUTES,
    BOOL, DWORD, LPVOID, PCWSTR, LPSTARTUPINFOW, LPPROCESS_INFORMATION);
static DWORD WINAPI TestMessage(DWORD, LPCVOID, DWORD, DWORD, LPWSTR, DWORD, va_list*);
static LPVOID WINAPI TestAllocate(HANDLE, DWORD, SIZE_T);
static BOOL WINAPI TestFree(HANDLE, DWORD, LPVOID);
static unsigned environmentReads = 0, environmentFrees = 0;
static bool failEnvironment = false;
static constexpr wchar_t inherited[] = L"z=last\0nOdE_uSe_EnV_pRoXy=0\0Https_Proxy=old\0HTTPS_PROXY=duplicate\0"
    L"HTTP_PROXY=http://http.invalid:3128\0No_Proxy=.internal.invalid\0=C:=C:\\fixture\0"
    L"工具Key=old\0bad-entry\0工具KEY=last=value\0";
static std::wstring fixtureEnvironment(inherited, _countof(inherited));
static LPWCH WINAPI TestEnvironment() {
    ++environmentReads;
    if (failEnvironment) { SetLastError(ERROR_ACCESS_DENIED); return nullptr; }
    return fixtureEnvironment.data();
}
static BOOL WINAPI TestFreeEnvironment(LPWCH value) {
    if (value != fixtureEnvironment.data()) return FALSE;
    ++environmentFrees;
    return TRUE;
}
static unsigned launchNotices = 0;
static notice::Stage lastStage{};
namespace chain {
static void TestNotifyLaunch(const RunOptions& options, notice::Stage stage, DWORD code,const Json* report=nullptr,DWORD=0) noexcept {
    if (options.feedback && (code || report)) { ++launchNotices; lastStage = stage; }
}
}
#define NotifyLaunch TestNotifyLaunch
#define GetPackagesByPackageFamily TestPackages
#define PackageIdFromFullName TestIdentity
#define GetPackagePathByFullName TestPath
#define GetFileAttributesExW TestAttributes
#define CreateProcessW TestCreate
#define FormatMessageW TestMessage
#define HeapAlloc TestAllocate
#define HeapFree TestFree
#define GetEnvironmentStringsW TestEnvironment
#define FreeEnvironmentStringsW TestFreeEnvironment
#define OpenAlias TestOpenAlias
#define Activate TestActivate
#define CHATGPT_NO_USER_REPAIR
#include "../src/ChatGPTProxyLauncher.cpp"
#undef NotifyLaunch
#undef Activate
#undef OpenAlias
#undef GetPackagesByPackageFamily
#undef PackageIdFromFullName
#undef GetPackagePathByFullName
#undef GetFileAttributesExW
#undef CreateProcessW
#undef FormatMessageW
#undef HeapAlloc
#undef HeapFree
#undef GetEnvironmentStringsW
#undef FreeEnvironmentStringsW

enum class Scenario { Normal, Empty, GrowOnce, GrowAlways, PathGoneOnce, PathGoneAlways,
    MissingExe, Denied, Directory, HugeCount, UnexpectedSuccess, BadIdentity, ResourcesOnly,
    Single, LargeList, IncompleteList, LargeIdentity, GrowingIdentity, HugeIdentity, ExcessIdentity };
static bool fakePackages = false, fakeCreate = false;
static Scenario scenario = Scenario::Normal;
static unsigned messageCalls = 0;
static unsigned packageCalls = 0, identityCalls = 0, pathCalls = 0;
static UINT32 packageRootUnits = 0;
static SIZE_T firstRequest=0, largestRequest=0;
static unsigned allocationCalls = 0, failAllocation = 0;
static unsigned liveAllocations = 0, createCalls = 0;
static bool createSuccess = false;
static HANDLE createdProcess = nullptr, createdThread = nullptr;
static std::wstring selected, workingDirectory, application, forwarded;
static unsigned customEnvironmentCalls = 0;
static std::wstring environmentRecipient, environmentCommand;
static std::vector<std::wstring> environmentEntries;
static bool observeChild = false;
static HANDLE observedChild = nullptr;
static const wchar_t Newest[] = L"OpenAI.Codex_10.2.0.0_x64__2p2nqsd0c76g0";
static const wchar_t Updated[] = L"OpenAI.Codex_11.0.0.0_x64__2p2nqsd0c76g0";

static const std::vector<std::wstring>& Packages() {
    static const std::vector<std::wstring> invalid{ L"invalid package identity" };
    static const std::vector<std::wstring> resources{ L"OpenAI.Codex_99.0.0.0_x64_en-us_2p2nqsd0c76g0" };
    static const std::vector<std::wstring> updated{ Updated }, single{ Newest };
    static const std::vector<std::wstring> multiple{ L"OpenAI.Codex_9.99.0.0_x64__2p2nqsd0c76g0", Newest,
        L"OpenAI.Codex_99.0.0.0_x64_en-us_2p2nqsd0c76g0",
        L"OpenAI.Codex_10.1.999.0_x64__2p2nqsd0c76g0",
        L"OpenAI.Other_99.0.0.0_x64__2p2nqsd0c76g0",
        L"OpenAI.Codex_99.0.0.0_x64__aaaaaaaaaaaaa" };
    static const auto large = [] {
        auto catalog = multiple;
        for (int i = 0; i < 4; ++i)
            catalog.push_back(L"OpenAI.Codex_3." + std::to_wstring(i) + L".0.0_x64__2p2nqsd0c76g0");
        return catalog;
    }();
    if (scenario == Scenario::BadIdentity) return invalid;
    if (scenario == Scenario::ResourcesOnly) return resources;
    if (scenario == Scenario::PathGoneOnce && packageCalls > 1) return updated;
    if (scenario == Scenario::Single) return single;
    if (scenario == Scenario::LargeList || scenario == Scenario::IncompleteList ||
        scenario == Scenario::GrowOnce || scenario == Scenario::GrowAlways)
        return large;
    return multiple;
}

static LONG WINAPI TestPackages(PCWSTR family, UINT32* count, PWSTR* names, UINT32* chars, PWSTR buffer) {
    if (!fakePackages) return GetPackagesByPackageFamily(family, count, names, chars, buffer);
    ++packageCalls;
    if (scenario == Scenario::Empty) { *count = 0; return ERROR_SUCCESS; }
    if (scenario == Scenario::UnexpectedSuccess) { *count = 1; return ERROR_SUCCESS; }
    if (scenario == Scenario::HugeCount) { *count = 1025; *chars = 1; return ERROR_INSUFFICIENT_BUFFER; }
    const auto& packages = Packages();
    UINT32 needed = 0;
    for (const auto& name : packages) needed += static_cast<UINT32>(name.size() + 1);
    // Store updates can add a package after a size report but before the retry.
    const bool changed = scenario == Scenario::GrowAlways || (scenario == Scenario::GrowOnce && packageCalls == 2);
    if (!names || *count < packages.size() || *chars < needed || changed) {
        *count = static_cast<UINT32>(packages.size()) + (changed ? 1 : 0); *chars = needed + (changed ? 64 : 0);
        return ERROR_INSUFFICIENT_BUFFER;
    }
    for (size_t i = 0; i < packages.size(); ++i) {
        if (scenario == Scenario::IncompleteList && i + 1 == packages.size()) break;
        names[i] = buffer;
        CopyMemory(buffer, packages[i].c_str(), (packages[i].size() + 1) * sizeof(wchar_t));
        buffer += packages[i].size() + 1;
    }
    *count = static_cast<UINT32>(packages.size()); *chars = needed;
    return ERROR_SUCCESS;
}

static LONG WINAPI TestIdentity(PCWSTR name, UINT32 flags, UINT32* length, BYTE* buffer) {
    ++identityCalls;
    if (scenario == Scenario::HugeIdentity) { *length = 131073; return ERROR_INSUFFICIENT_BUFFER; }
    if (scenario == Scenario::ExcessIdentity) { ++*length; return ERROR_SUCCESS; }
    const UINT32 needed = scenario == Scenario::GrowingIdentity && !wcscmp(name, Newest) ? 2048u : 1024u;
    if ((scenario == Scenario::LargeIdentity || scenario == Scenario::GrowingIdentity) && *length < needed) {
        *length = needed;
        return ERROR_INSUFFICIENT_BUFFER;
    }
    return PackageIdFromFullName(name, flags, length, buffer);
}

static LONG WINAPI TestPath(PCWSTR name, UINT32* length, PWSTR path) {
    if (!fakePackages) return GetPackagePathByFullName(name, length, path);
    ++pathCalls;
    selected = name;
    if (packageRootUnits && *length < packageRootUnits) {
        *length = packageRootUnits;
        return ERROR_INSUFFICIENT_BUFFER;
    }
    if (scenario == Scenario::PathGoneAlways || (scenario == Scenario::PathGoneOnce && packageCalls == 1))
        return ERROR_NOT_FOUND;
    if (scenario == Scenario::Denied) return ERROR_ACCESS_DENIED;
    if (packageRootUnits) {
        wmemset(path, L'x', packageRootUnits - 1);
        path[packageRootUnits - 1] = 0;
        *length = packageRootUnits;
        return ERROR_SUCCESS;
    }
    const wchar_t root[] = L"C:\\Launcher Test\\Package";
    const UINT32 required = sizeof(root) / sizeof(wchar_t);
    if (*length < required) { *length = required; return ERROR_INSUFFICIENT_BUFFER; }
    CopyMemory(path, root, sizeof(root)); *length = required;
    return ERROR_SUCCESS;
}

static unsigned attributeReads = 0;
static BOOL WINAPI TestAttributes(PCWSTR path, GET_FILEEX_INFO_LEVELS level, LPVOID output) {
    if (!fakePackages) return GetFileAttributesExW(path, level, output);
    ++attributeReads;
    if (scenario == Scenario::MissingExe) { SetLastError(ERROR_FILE_NOT_FOUND); return FALSE; }
    if (level != GetFileExInfoStandard || !output) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    auto& data = *static_cast<WIN32_FILE_ATTRIBUTE_DATA*>(output);
    data.dwFileAttributes = scenario == Scenario::Directory ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
    data.ftLastWriteTime = {0xfedcba98, 0x01234567};
    return TRUE;
}

static BOOL WINAPI TestCreate(PCWSTR exe, PWSTR command, LPSECURITY_ATTRIBUTES pa, LPSECURITY_ATTRIBUTES ta,
    BOOL inherit, DWORD flags, LPVOID environment, PCWSTR directory, LPSTARTUPINFOW startup, LPPROCESS_INFORMATION process) {
    if (!fakeCreate) {
        const BOOL ok = CreateProcessW(exe, command, pa, ta, inherit, flags, environment, directory, startup, process);
        if (ok && observeChild) DuplicateHandle(GetCurrentProcess(), process->hProcess, GetCurrentProcess(),
            &observedChild, 0, FALSE, DUPLICATE_SAME_ACCESS);
        return ok;
    }
    ++createCalls;
    application = exe; forwarded = command; workingDirectory = directory;
    if (inherit || flags != (environment ? CREATE_UNICODE_ENVIRONMENT : 0u) || pa || ta || startup->dwFlags) {
        SetLastError(ERROR_INVALID_PARAMETER); return FALSE;
    }
    if (environment) {
        ++customEnvironmentCalls;
        environmentRecipient = exe;
        environmentCommand = command;
        environmentEntries.clear();
        for (PCWSTR entry = static_cast<PCWSTR>(environment); *entry; entry += wcslen(entry) + 1)
            environmentEntries.emplace_back(entry);
    }
    if (createSuccess) {
        createdProcess = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        createdThread = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!createdProcess || !createdThread) {
            if (createdProcess) CloseHandle(createdProcess);
            if (createdThread) CloseHandle(createdThread);
            SetLastError(ERROR_NOT_ENOUGH_MEMORY); return FALSE;
        }
        process->hProcess = createdProcess; process->hThread = createdThread;
        return TRUE;
    }
    SetLastError(creationError); return FALSE;
}

static DWORD WINAPI TestMessage(DWORD flags, LPCVOID source, DWORD error, DWORD language, LPWSTR buffer,
    DWORD size, va_list* arguments) {
    ++messageCalls;
    return FormatMessageW(flags, source, error, language, buffer, size, arguments);
}

static LPVOID WINAPI TestAllocate(HANDLE heap, DWORD flags, SIZE_T bytes) {
    if (!allocationCalls) firstRequest=largestRequest=bytes;
    if (bytes>largestRequest) largestRequest=bytes;
    if (++allocationCalls == failAllocation) return nullptr;
    LPVOID value = HeapAlloc(heap, flags, bytes);
    if (value) ++liveAllocations;
    return value;
}

static BOOL WINAPI TestFree(HANDLE heap, DWORD flags, LPVOID value) {
    const BOOL freed = HeapFree(heap, flags, value);
    if (freed && value) --liveAllocations;
    return freed;
}

#define REQUIRE(condition) do { if (!(condition)) { printf("FAIL at line %d: %s\n", __LINE__, #condition); return 20; } } while (0)

static int CheckLookup() {
    fakePackages = true;
    struct Case { Scenario state; DWORD result; unsigned calls; };
    const Case cases[] = {
        { Scenario::Normal, 0, 1 }, { Scenario::Empty, ERROR_NOT_FOUND, 1 },
        { Scenario::LargeList, 0, 2 }, { Scenario::LargeIdentity, 0, 1 },
        { Scenario::GrowingIdentity, 0, 1 }, { Scenario::HugeIdentity, ERROR_INVALID_DATA, 1 },
        { Scenario::IncompleteList, ERROR_INVALID_DATA, 2 }, { Scenario::ExcessIdentity, ERROR_INVALID_DATA, 1 },
        { Scenario::GrowOnce, 0, 4 }, { Scenario::GrowAlways, ERROR_RETRY, 6 },
        { Scenario::PathGoneOnce, 0, 2 }, { Scenario::PathGoneAlways, ERROR_NOT_FOUND, 3 },
        { Scenario::MissingExe, ERROR_FILE_NOT_FOUND, 3 }, { Scenario::Denied, ERROR_ACCESS_DENIED, 1 },
        { Scenario::Directory, ERROR_FILE_NOT_FOUND, 1 }, { Scenario::HugeCount, ERROR_INVALID_DATA, 1 },
        { Scenario::UnexpectedSuccess, ERROR_INVALID_DATA, 1 }, { Scenario::ResourcesOnly, ERROR_NOT_FOUND, 1 }
    };
    wchar_t path[32768];
    for (const auto& item : cases) {
        scenario = item.state; packageCalls = identityCalls = allocationCalls = 0; selected.clear();
        attributeReads = 0;
        ULONGLONG stamp = 1;
        REQUIRE(FindExecutable(path, 32768, &stamp) == item.result);
        REQUIRE(stamp == (item.result ? 0 : 0x01234567fedcba98ULL));
        if (!item.result) REQUIRE(attributeReads == 1);
        if (item.state == Scenario::MissingExe) REQUIRE(attributeReads == 3);
        REQUIRE(liveAllocations == 0);
        REQUIRE(packageCalls == item.calls);
        if (scenario == Scenario::Normal) REQUIRE(identityCalls == Packages().size() && allocationCalls == 0);
        if (scenario == Scenario::LargeIdentity || scenario == Scenario::GrowingIdentity) {
            const unsigned growths = scenario == Scenario::LargeIdentity ? 1u : 2u;
            REQUIRE(identityCalls == Packages().size() + growths && allocationCalls == growths);
        }
        if (!item.result) {
            REQUIRE(selected == (scenario == Scenario::PathGoneOnce ? Updated : Newest));
            REQUIRE(wcscmp(path, L"C:\\Launcher Test\\Package\\app\\ChatGPT.exe") == 0);
        }
        if (scenario == Scenario::MissingExe) REQUIRE(selected == Newest);
    }
    scenario = Scenario::BadIdentity;
    REQUIRE(FindExecutable(path, 32768) != 0);
    scenario = Scenario::Normal;
    REQUIRE(FindExecutable(path, 2) == ERROR_INSUFFICIENT_BUFFER);
    REQUIRE(FindExecutable(path, 30) == ERROR_FILENAME_EXCED_RANGE);
    for (auto overflow : { Scenario::LargeList, Scenario::LargeIdentity, Scenario::GrowingIdentity }) {
        scenario = overflow;
        failAllocation = allocationCalls = 0;
        REQUIRE(FindExecutable(path, _countof(path)) == 0 && allocationCalls > 0);
        const auto allocations = allocationCalls;
        for (unsigned failure = 1; failure <= allocations; ++failure) {
            allocationCalls = 0; failAllocation = failure;
            REQUIRE(FindExecutable(path, _countof(path)) == ERROR_NOT_ENOUGH_MEMORY);
            REQUIRE(liveAllocations == 0);
        }
    }
    failAllocation = 0;
    // Grow only the selected path. An update between sizing and reading
    // still requires a fresh catalog and verification of the new identity.
    constexpr UINT32 suffix = _countof(L"\\app\\ChatGPT.exe") - 1;
    for (UINT32 units : {512 - suffix, 513 - suffix, 620u, 32768 - suffix, 32769 - suffix}) {
        scenario = Scenario::Normal;
        packageRootUnits = units;
        packageCalls = identityCalls = pathCalls = allocationCalls = 0;
        const bool fits = units + suffix <= 32768, grows = fits && units + suffix > 512;
        {
            std::optional<Buffer> storage;
            const auto status = FindExecutable(path, 512, nullptr, &storage);
            const DWORD expected = fits ? ERROR_SUCCESS : ERROR_FILENAME_EXCED_RANGE;
            REQUIRE(status == expected);
            REQUIRE(packageCalls == 1 && identityCalls == Packages().size() && pathCalls == 1u + grows);
            REQUIRE(storage.has_value() == grows && allocationCalls == static_cast<unsigned>(grows));
            if (grows) REQUIRE(firstRequest == (units + suffix) * sizeof(wchar_t));
            if (fits) {
                const auto image = grows ? static_cast<PCWSTR>(storage->get()) : path;
                REQUIRE(wcslen(image) == units - 1 + suffix && !wcscmp(image + units - 1, L"\\app\\ChatGPT.exe"));
            }
        }
        REQUIRE(!liveAllocations);
    }
    packageRootUnits = 620;
    {
        std::optional<Buffer> storage;
        scenario = Scenario::PathGoneOnce;
        packageCalls = pathCalls = allocationCalls = 0;
        REQUIRE(!FindExecutable(path, 512, nullptr, &storage));
        REQUIRE(packageCalls == 2 && pathCalls == 3 && selected == Updated && allocationCalls == 1);
    }
    {
        std::optional<Buffer> storage;
        scenario = Scenario::Normal;
        allocationCalls = 0;
        failAllocation = 1;
        REQUIRE(FindExecutable(path, 512, nullptr, &storage) == ERROR_NOT_ENOUGH_MEMORY);
        REQUIRE(!liveAllocations);
        failAllocation = 0;
    }
    packageRootUnits = 0;
    fakePackages = false;
    return 0;
}

static int CheckPackageIdentity(const std::wstring& outputDir) {
    const FILETIME before{100,0}, after{200,0};
    REQUIRE(packaged::CheckActivation(before, after, {150,0}, packaged::MainApp) == 0);
    REQUIRE(packaged::CheckActivation(before, after, {99,0}, packaged::MainApp) == ERROR_ALREADY_EXISTS);
    REQUIRE(packaged::CheckActivation(before, after, before, packaged::MainApp) == ERROR_INVALID_DATA);
    REQUIRE(packaged::CheckActivation(before, after, {201,0}, packaged::MainApp) == ERROR_INVALID_DATA);
    REQUIRE(packaged::CheckActivation(before, after, {150,0}, L"OpenAI.Codex_2p2nqsd0c76g0!Skydive") == ERROR_INVALID_DATA);
    REQUIRE(packaged::VerifyActivation(0, before, after) == ERROR_PROCESS_ABORTED);
    // App and Skydive share an EXE. The launcher always needs the registered main app.
    const auto link = std::make_unique<packaged::AliasData>();
    const auto matches = [&](PCWSTR family, PCWSTR app, PCWSTR target, PCWSTR type = L"0") {
        std::wstring fields;
        for (const auto value : {family, app, target}) { fields += value; fields.push_back(0); }
        if (type) { fields += type; fields.push_back(0); }
        link->tag = IO_REPARSE_TAG_APPEXECLINK;
        link->version = 3;
        const auto size = fields.size() * sizeof(wchar_t);
        if (size > sizeof(link->fields)) return false;
        CopyMemory(link->fields, fields.data(), size);
        link->length = static_cast<WORD>(sizeof(DWORD) + size);
        return packaged::MatchesAlias(*link, static_cast<DWORD>(offsetof(packaged::AliasData, fields) + size), RealChat);
    };
    REQUIRE(!matches(L"wrong", packaged::MainApp, RealChat));
    REQUIRE(!matches(packaged::Family, L"OpenAI.Codex_2p2nqsd0c76g0!Skydive", RealChat));
    REQUIRE(!matches(packaged::Family, packaged::MainApp, L"C:\\Other\\ChatGPT.exe"));
    REQUIRE(!matches(packaged::Family, packaged::MainApp, RealChat, nullptr));
    REQUIRE(!matches(packaged::Family, packaged::MainApp, RealChat, L"1"));
    REQUIRE(matches(packaged::Family, packaged::MainApp, RealChat));
    const DWORD bytes = static_cast<DWORD>(offsetof(packaged::AliasData, version) + link->length);
    link->version = 4;
    REQUIRE(!packaged::MatchesAlias(*link, bytes, RealChat));
    link->version = 3;
    REQUIRE(!packaged::MatchesAlias(*link, bytes - 1, RealChat));
    REQUIRE(!packaged::MatchesAlias(*link, 0, RealChat));
    link->tag = IO_REPARSE_TAG_SYMLINK;
    REQUIRE(!packaged::MatchesAlias(*link, bytes, RealChat));
    link->tag = IO_REPARSE_TAG_APPEXECLINK;
    link->length = static_cast<WORD>(link->length - sizeof(wchar_t));
    REQUIRE(!packaged::MatchesAlias(*link, bytes - static_cast<DWORD>(sizeof(wchar_t)), RealChat));

    std::wstring arguments = L"--proxy-server=http://proxy.invalid:3128  --open-skydive \"\" --text=\"中文 空格\"";
    std::wstring check = L"--launcher-check " + arguments;
    createCalls = aliasCalls = activationCalls = companionCalls = environmentReads = launchNotices = 0;
    allocationCalls=0;
    REQUIRE(wWinMain(nullptr, nullptr, check.data(), 0) == 0);
    REQUIRE(!allocationCalls && !liveAllocations);
    packageRootUnits = 620;
    packageCalls = pathCalls = 0;
    REQUIRE(wWinMain(nullptr,nullptr,check.data(),0)==0);
    REQUIRE(firstRequest == 1272 && largestRequest == 1272 && !liveAllocations);
    REQUIRE(packageCalls == 1 && pathCalls == 2);
    packageRootUnits = 0;
    puts("PASS one package attribute read with timestamp, common path on stack, long paths on demand");
    REQUIRE(!aliasCalls && !activationCalls && !createCalls && !companionCalls && !environmentReads);
    REQUIRE(wWinMain(nullptr, nullptr, arguments.data(), 0) == 0);
    REQUIRE(aliasCalls == 1 && !activationCalls && createCalls == 1 && companionCalls == 1);
    REQUIRE(application == TestAlias && workingDirectory == L"C:\\Launcher Test\\Package\\app");
    REQUIRE(forwarded == std::wstring(L"\"") + RealChat + L"\" " + arguments);
    REQUIRE(environmentRecipient == TestAlias && environmentReads == 1);

    aliasPresent = false;
    auto appId = L"--launcher-fallback=app-id " + arguments;
    auto chain = L"--launcher-chain --result \"" + outputDir + L"\\activate.json\" -- --launcher-no-cloud-proxy " + appId;
    REQUIRE(wWinMain(nullptr, nullptr, chain.data(), 0) == 0);
    REQUIRE(activationId == L"OpenAI.Codex_2p2nqsd0c76g0!App" && activationArguments == arguments);
    REQUIRE(activationCalls == 1 && createCalls == 1 && companionCalls == 2 && environmentReads == 1);
    REQUIRE(!launchNotices);
    activationStatus = ERROR_ACCESS_DENIED;
    REQUIRE(wWinMain(nullptr, nullptr, appId.data(), 0) == ERROR_ACCESS_DENIED);
    REQUIRE(launchNotices == 1 && lastStage == notice::Stage::Start);
    REQUIRE(activationCalls == 2 && createCalls == 1 && companionCalls == 2);
    activationStatus = 0;
    aliasPresent = true;
    createSuccess = false;
    creationError = ERROR_FILE_NOT_FOUND;
    REQUIRE(wWinMain(nullptr, nullptr, appId.data(), 0) == 0);
    REQUIRE(activationCalls == 3 && createCalls == 2 && companionCalls == 3);
    creationError = ERROR_ACCESS_DENIED;
    REQUIRE(wWinMain(nullptr, nullptr, appId.data(), 0) == ERROR_ACCESS_DENIED);
    REQUIRE(activationCalls == 3 && createCalls == 3 && companionCalls == 3);
    createSuccess = true;
    auto direct = L"--launcher-fallback=direct " + arguments;
    auto stop = L"--launcher-fallback=stop " + arguments;
    for (auto command : {appId, direct, stop}) {
        REQUIRE(wWinMain(nullptr, nullptr, command.data(), 0) == 0);
        REQUIRE(application == TestAlias && forwarded == std::wstring(L"\"") + RealChat + L"\" " + arguments);
    }
    aliasPresent = false;
    createCalls = customEnvironmentCalls = companionCalls = activationCalls = 0;
    REQUIRE(wWinMain(nullptr, nullptr, direct.data(), 0) == 0);
    REQUIRE(application == RealChat && environmentRecipient == RealChat && customEnvironmentCalls == 1);
    REQUIRE(forwarded == std::wstring(L"\"") + RealChat + L"\" " + arguments && workingDirectory == L"C:\\Launcher Test\\Package\\app");
    const auto noticesBeforeStop = launchNotices;
    REQUIRE(wWinMain(nullptr, nullptr, arguments.data(), 0) == ERROR_NOT_FOUND);
    REQUIRE(launchNotices == noticesBeforeStop + 1 && lastStage == notice::Stage::Start);
    REQUIRE(wWinMain(nullptr, nullptr, stop.data(), 0) == ERROR_NOT_FOUND);
    const auto stoppedPath = outputDir + L"\\alias-unavailable.json";
    auto stoppedChain = L"--launcher-chain --result \"" + stoppedPath + L"\" -- " + arguments;
    REQUIRE(wWinMain(nullptr, nullptr, stoppedChain.data(), 0) == 50);
    const auto stopped = automation::ParseJson(automation::ReadBytes(stoppedPath));
    REQUIRE(!stopped.At(L"chatgpt").At(L"processCreated").Bool());
    REQUIRE(stopped.At(L"chatgpt").At(L"nativeError").Integer(0, MAXDWORD) == ERROR_NOT_FOUND);
    REQUIRE(stopped.At(L"chainStatus").String() == L"not-started" && stopped.At(L"entries").array.empty());
    REQUIRE(createCalls == 1 && companionCalls == 1 && !activationCalls);
    for (auto command : {L"--launcher-fallback=direct --launcher-no-cloud-proxy " + arguments, L"--launcher-no-cloud-proxy " + direct}) {
        REQUIRE(wWinMain(nullptr, nullptr, command.data(), 0) == 0);
        REQUIRE(forwarded == std::wstring(L"\"") + RealChat + L"\" " + arguments && customEnvironmentCalls == 1);
    }
    REQUIRE(createCalls == 3 && companionCalls == 3);
    for (PCWSTR raw : {L"--launcher-fallback=other", L"--launcher-fallback", L"--launcher-fallback=stop --launcher-fallback=direct",
                       L"--launcher-fallback=stop --launcher-check", L"--launcher-no-cloud-proxy --launcher-no-cloud-proxy"}) {
        std::wstring bad = raw;
        REQUIRE(wWinMain(nullptr, nullptr, bad.data(), 0) == 20);
    }
    REQUIRE(createCalls == 3 && companionCalls == 3 && !activationCalls);
    {
        auto count=launchNotices;
        std::wstring invalid=L"--launcher-fallback=bad";
        REQUIRE(wWinMain(nullptr,nullptr,invalid.data(),0)==20 && launchNotices==count+1 && lastStage==notice::Stage::Options);
        for (auto head : {L"--launcher-check ",L"--launcher-chain ",L"--launcher-info "}) {
            auto bad=head+invalid;
            REQUIRE(wWinMain(nullptr,nullptr,bad.data(),0)==20 && launchNotices==count+1);
        }
    }
    activatedWithoutCreation = true;
    for (const DWORD code : {ERROR_ALREADY_EXISTS, ERROR_INVALID_DATA, ERROR_ACCESS_DENIED}) {
        activationStatus = code;
        const auto previousNoticeCount = launchNotices;
        REQUIRE(wWinMain(nullptr, nullptr, appId.data(), 0) == 0);
        REQUIRE(launchNotices == previousNoticeCount);
        const auto path = outputDir + L"\\activation-" + std::to_wstring(code) + L".json";
        auto request = L"--launcher-chain --result \"" + path + L"\" -- " + appId;
        REQUIRE(wWinMain(nullptr, nullptr, request.data(), 0) == 50);
        REQUIRE(launchNotices == previousNoticeCount + 1 && lastStage == notice::Stage::Activation);
        const auto report = automation::ParseJson(automation::ReadBytes(path));
        REQUIRE(!report.At(L"chatgpt").At(L"processCreated").Bool());
        REQUIRE(report.At(L"chatgpt").At(L"nativeError").Integer(0, MAXDWORD) == code);
        REQUIRE(report.At(L"chainStatus").String() == L"not-started" && report.At(L"entries").array.empty());
    }
    REQUIRE(createCalls == 3 && companionCalls == 3 && activationCalls == 6);
    activatedWithoutCreation = false; activationStatus = 0; aliasPresent = true;
    createSuccess = false; creationError = ERROR_ACCESS_DENIED;
    REQUIRE(wWinMain(nullptr, nullptr, direct.data(), 0) == ERROR_ACCESS_DENIED);
    REQUIRE(createCalls == 4 && companionCalls == 3 && activationCalls == 6);
    creationError = ERROR_FILE_NOT_FOUND;
    REQUIRE(wWinMain(nullptr, nullptr, arguments.data(), 0) == ERROR_FILE_NOT_FOUND);
    REQUIRE(createCalls == 5 && companionCalls == 3 && activationCalls == 6);
    creationError = ERROR_ACCESS_DENIED; createSuccess = true;
    return 0;
}

static int CheckArgumentViews() {
    // No decoded token may outlive its owner. The raw tail must never change.
    const std::wstring first = L"\"--launcher-\"fallback=app-id ";
    for (PCWSTR server : {L"\"--proxy-server=http://fixture.invalid:80\"",
                          L"--proxy-server=\"http://fixture.invalid:80\"",
                          L"\"--proxy-\"server=http://fixture.invalid:80"}) {
        auto raw = first + server + L" \"\" \"two words\" --x=\"one two\" --p=\\\"a\\\" -- /proxy-server";
        chain::Invocation invocation;
        REQUIRE(invocation.Parse(raw.c_str()) == 0 && invocation.fallback == launch::Fallback::AppId);
        REQUIRE(invocation.forwarded == raw.c_str() + first.size());
        raw.assign(8192, L'!');
        REQUIRE(invocation.cloudProxy == L"http://fixture.invalid:80");
    }
    // Adjacent quotes and trailing slashes require Windows decoding.
    for (PCWSTR tail : {L" \"--no-\"proxy-server", L" /proxy-\"server\"=other",
                        L" \"--proxy-pac-url=dir\\\\\"", L" \"--invalid\\\""}) {
        auto raw = std::wstring(L"--proxy-server=http://fixture.invalid:80") + tail;
        chain::Invocation invocation;
        REQUIRE(invocation.Parse(raw.c_str()) == 0 && invocation.cloudProxy.empty());
    }
    std::wstring many = L"\"--proxy-server=http://fixture.invalid:80\"";
    for (unsigned i = 0; i < 128; ++i) many += L" \"--feature=two words\"";
    many += L" --xx=" + std::wstring(24000, L'x');
    chain::Invocation invocation;
    {
        memory_fault::Scope failSecond(1);
        REQUIRE(!invocation.Parse(many.c_str()) && invocation.cloudProxy == L"http://fixture.invalid:80");
    }
    return 0;
}

static int CheckEnvironmentOrder() {
    const auto compare = [](std::wstring_view a, std::wstring_view b) {
        return CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(), static_cast<int>(b.size()), TRUE);
    };
    for (size_t index : {0u, 1u, 7u, 8u, 9u, 15u, 16u, 17u, 63u}) {
        const auto prefix = std::wstring(index, L'A');
        for (wchar_t x : std::wstring_view(L"!09:AZ[az_{Éé中文")) {
            for (wchar_t y : std::wstring_view(L"09:AZ[az_{Éé中文")) {
                const auto a = prefix + x + L".X", b = prefix + y + L".x";
                REQUIRE(native::EnvironmentKeyOrder(a, b) == compare(a, b));
                REQUIRE(native::EnvironmentKeyOrder(a, prefix) == compare(a, prefix));
            }
        }
    }
    const auto saved = fixtureEnvironment;
    for (unsigned count : {94u, 95u, 96u, 97u, 192u, 409u}) {
        for (bool disordered : {false, true}) {
            fixtureEnvironment.clear();
            const auto less = [compare](const auto& x, const auto& y) { return compare(x, y) == CSTR_LESS_THAN; };
            std::map<std::wstring, std::wstring, decltype(less)> reference(less);
            const auto add = [&](const std::wstring& key, const std::wstring& value) {
                fixtureEnvironment.append(key).push_back(L'=');
                fixtureEnvironment.append(value).push_back(0);
                reference[std::wstring(NodeProxyName(key))] = value;
            };
            add(L"=C:", L"C:\\test");
            add(L"hTTps_proxy", L"ignored");
            for (unsigned i = 0; i < count; ++i) {
                auto key = L"KEY_" + std::to_wstring(1000 + i);
                add(key, i % 9 ? L"short=值" : L"");
                if (i == 94 || i % 41 == 0) { key[0] = L'k'; add(key, L"last"); }
                if (i % 29 == 5) fixtureEnvironment.append(L"malformed").push_back(0);
            }
            add(L"nOde_usE_env_proxy", L"0");
            add(L"no_proxy", L"first");
            add(L"NO_PROXY", L"last");
            if (disordered) { add(L"key_1004", L"late"); add(L"a", L"first"); }
            fixtureEnvironment.push_back(0);
            reference[L"HTTPS_PROXY"] = L"http://fixture.invalid:80";
            reference[L"KEY_1029"] = L"overridden";
            reference[L"KEY_1030_extra"] = L"new";
            reference[L"KEY_1093"] = L"boundary";
            reference[L"NODE_USE_ENV_PROXY"] = L"1";
            std::wstring expected;
            for (const auto& [key, value] : reference) {
                expected.append(key).push_back(L'=');
                expected.append(value).push_back(0);
            }
            expected.push_back(0);
            auto build = [] {
                return native::Environment({{L"HTTPS_PROXY", L"http://fixture.invalid:80"}, {L"KEY_1029", L"overridden"},
                    {L"KEY_1030_extra", L"new"}, {L"KEY_1093", L"boundary"}, {L"NODE_USE_ENV_PROXY", L"1"}, {L"skip", L"", false}}, NodeProxyName);
            };
            const auto block = build();
            REQUIRE(std::equal(block.begin(), block.end(), expected.begin(), expected.end()));
            for (const auto fail : {0, 1}) {
                const auto frees = environmentFrees;
                try { memory_fault::Scope reject(fail); (void)build(); } catch (const std::bad_alloc&) {}
                REQUIRE(environmentFrees == frees + 1);
            }
        }
    }
    fixtureEnvironment = saved;
    return 0;
}

static int CheckCloudDispatch(const std::wstring& outputDir) {
    REQUIRE(!CheckEnvironmentOrder());
    REQUIRE(!CheckArgumentViews());
    const std::wstring args = L"\"--proxy-server=https://[::1]:9443\"\t --text=\"中文 空格\" \"\" -- --no-proxy-server";
    const std::wstring disabled = L"\"--launcher-no-cloud-proxy\"   " + args;
    const std::vector<std::wstring> expected{L"=C:=C:\\fixture", L"HTTPS_PROXY=https://[::1]:9443",
        L"HTTP_PROXY=http://http.invalid:3128", L"NODE_USE_ENV_PROXY=1", L"NO_PROXY=.internal.invalid", L"z=last",
        L"工具Key=last=value"};
    {
        const auto saved=fixtureEnvironment;
        constexpr wchar_t disorder[]=L"z=last\0First=old\0a=1\0first=new=value\0=C:=C:\\dir\0bad\0空=\0";
        fixtureEnvironment.assign(disorder,_countof(disorder));
        constexpr wchar_t merged[]=L"=C:=C:\\dir\0a=2\0B=added\0First=new=value\0z=last\0空=\0";
        const auto block=native::Environment({{L"A",L"2"},{L"B",L"added"}});
        REQUIRE(block==std::vector<wchar_t>(merged,merged+_countof(merged)));
        // Exercise both sides of the inline workspace and its allocation failure path.
        for (const unsigned count : {1u, 93u, 94u, 95u, 96u, 97u, 640u}) {
            fixtureEnvironment.clear();
            for (unsigned i = 0; i < count; ++i) {
                fixtureEnvironment += L"KEY_" + std::to_wstring(1000 + i) + L"=value=文";
                fixtureEnvironment.push_back(0);
            }
            fixtureEnvironment.push_back(0);
            auto wanted = std::wstring(L"A=first");
            wanted.push_back(0);
            wanted += fixtureEnvironment;
            wanted.pop_back();
            wanted += L"Z=last";
            wanted.append(2, 0);
            const auto build = [] { return native::Environment({{L"Z",L"last"}, {L"A",L"first"}}); };
            const auto result = build();
            REQUIRE(std::equal(result.begin(), result.end(), wanted.begin(), wanted.end()));
            const auto reads = environmentReads;
            const auto frees = environmentFrees;
            bool failed = false;
            try { memory_fault::Scope fail(0); (void)build(); }
            catch (const std::bad_alloc&) { failed = true; }
            REQUIRE(failed && environmentReads == reads + 1 && environmentFrees == frees + 1);
        }
        fixtureEnvironment=saved;
    }
    testCompanion = true;
    for (auto command : {args, L"--launcher-chain --result \"" + outputDir + L"\\cloud.json\" -- " + args}) {
        createCalls = customEnvironmentCalls = environmentReads = environmentFrees = 0;
        REQUIRE(wWinMain(nullptr, nullptr, command.data(), 0) == 0);
        REQUIRE(createCalls == 2 && customEnvironmentCalls == 1 && companionStartCode == 0);
        REQUIRE(environmentRecipient == TestAlias);
        REQUIRE(environmentCommand == std::wstring(L"\"") + RealChat + L"\" " + args);
        REQUIRE(environmentEntries == expected && environmentReads == 1 && environmentFrees == 1);
    }
    testCompanion = false;
    std::wstring padded = L"\"\u3000--proxy-server=https://[::1]:9443 \" \"--proxy-bypass-list= \t\""
        L" \"\u00a0--\u3000\" --proxy-bypass-list=example.invalid --no-proxy-server";
    createCalls = customEnvironmentCalls = 0;
    REQUIRE(wWinMain(nullptr, nullptr, padded.data(), 0) == 0);
    REQUIRE(createCalls == 1 && customEnvironmentCalls == 1 && environmentEntries == expected);
    REQUIRE(environmentCommand == std::wstring(L"\"") + RealChat + L"\" " + padded);
    for (auto command : {disabled, L"--launcher-chain --result \"" + outputDir + L"\\no-cloud.json\" -- " + disabled}) {
        createCalls = customEnvironmentCalls = environmentReads = 0;
        REQUIRE(wWinMain(nullptr, nullptr, command.data(), 0) == 0);
        REQUIRE(createCalls == 1 && !customEnvironmentCalls && !environmentReads);
        REQUIRE(forwarded == std::wstring(L"\"") + RealChat + L"\" " + args);
    }
    createCalls = repairCalls = companionCalls = environmentReads = customEnvironmentCalls = 0;
    for (auto check : {L"--launcher-check " + args, L"--launcher-check " + disabled}) {
        REQUIRE(wWinMain(nullptr, nullptr, check.data(), 0) == 0);
        chain::Invocation diagnostic;
        REQUIRE(diagnostic.Parse(check.c_str()) == 0 && diagnostic.forwarded == args);
    }
    std::wstring nested = L"--launcher-no-cloud-proxy \"--launcher-check\"";
    REQUIRE(wWinMain(nullptr, nullptr, nested.data(), 0) == 20);
    REQUIRE(!environmentReads && !repairCalls && !createCalls && !companionCalls);
    for (PCWSTR tail : {L"", L"--", L"--no-proxy-server", L"--proxy-server=socks5://proxy.invalid:1080",
        L"--proxy-server=http://userinfo@proxy.invalid:3128", L"--proxy-server=http://proxy.invalid:0",
        L"--proxy-server=http://proxy.invalid:3128 --proxy-server=http://second.invalid:3128",
        L"--proxy-server=http://proxy.invalid:3128 \"-NO-PROXY-SERVER\"",
        L"--proxy-server=http://proxy.invalid:3128 /proxy-auto-detect",
        L"--proxy-server=http://proxy.invalid:3128 --proxy-bypass-list=*",
        L"--proxy-server=http://proxy.invalid:3128 --proxy-bypass-list=localhost;*.example.com",
        L"--proxy-server=http://proxy.invalid:3128 \"/PrOxY-ByPaSs-LiSt=<local>\"",
        L"--proxy-server=http://proxy.invalid:3128 \"\u3000--no-proxy-server \"",
        L"--proxy-server=http://proxy.invalid:3128 \"\u00a0-Proxy-Server=http://other.invalid:3128\"",
        L"--proxy-server=http://proxy.invalid:3128 --proxy-pac-url=fixture", L"--proxy-server=http://host.0xff:80",
        L"--proxy-server=http://proxy.invalid:3128 --text=\"unfinished",
        L"\"--proxy-server=http://proxy.invalid:3128", L"--unrelated --proxy-server=http://proxy.invalid:3128",
        L"--proxy-server=http://proxy.invalid:3128 --launcher-no-cloud-proxy"}) {
        std::wstring command = tail;
        REQUIRE(wWinMain(nullptr, nullptr, command.data(), 0) == 0);
        REQUIRE(forwarded == std::wstring(L"\"") + RealChat + L"\"" + (*tail ? L" " : L"") + tail);
    }
    REQUIRE(!environmentReads && !customEnvironmentCalls);
    createCalls = companionCalls = 0;
    failEnvironment = true;
    std::wstring command = args;
    REQUIRE(wWinMain(nullptr, nullptr, command.data(), 0) == ERROR_ACCESS_DENIED);
    REQUIRE(!createCalls && !companionCalls && environmentReads == 1);
    failEnvironment = false;
    return 0;
}

static int CheckEntryAndLifetime(const std::wstring& outputDir) {
    fakePackages = true; fakeCreate = true; createSuccess = true; scenario = Scenario::Normal;
    const HANDLE oldOut = GetStdHandle(STD_OUTPUT_HANDLE), oldError = GetStdHandle(STD_ERROR_HANDLE);
    HANDLE sink = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_EXISTING, 0, nullptr);
    REQUIRE(sink != INVALID_HANDLE_VALUE);
    REQUIRE(SetStdHandle(STD_OUTPUT_HANDLE, sink) && SetStdHandle(STD_ERROR_HANDLE, sink));
    struct EntryCase { PCWSTR tail; bool check; };
    const EntryCase cases[] = {
        { L"--launcher-check", true }, { L"--launcher-check\t--value=\"中文 空格\"", true },
        { L"--launcher-check --proxy-server=http://127.0.0.1:7897", true },
        { L"\"--launcher-check\"", true }, { L" \t\"--launcher-check\"  \"\" \"中文 空格\"", true },
        { L"--\"launcher\"-check\t--flag=\"a b\"", true },
        { L"", false }, { L"--launcher-check-extra", false }, { L"--launcher-check=value", false },
        { L" \"--launcher-check-extra\" \"\"", false }, { L"\"--launcher-check value\"", false },
        { L"\"\" --launcher-check", false },
        { L"--proxy-server=http://127.0.0.1:7897 --no-startup-window", false }
    };
    for (const auto& item : cases) {
        std::wstring tail = item.tail;
        createCalls = 0; messageCalls = 0; repairCalls = 0; companionCalls = 0;
        REQUIRE(wWinMain(nullptr, nullptr, &tail[0], 0) == 0);
        REQUIRE(createCalls == (item.check ? 0u : 1u));
        REQUIRE(repairCalls == (item.check ? 0u : 1u));
        REQUIRE(companionCalls == (item.check ? 0u : 1u));
        REQUIRE(messageCalls == 0 && liveAllocations == 0);
        if (!item.check) {
            REQUIRE(application == TestAlias);
            REQUIRE(forwarded == std::wstring(L"\"C:\\Launcher Test\\Package\\app\\ChatGPT.exe\"")
                + (tail.empty() ? L"" : L" ") + tail);
            DWORD flags = 0;
            REQUIRE(!GetHandleInformation(createdProcess, &flags) && GetLastError() == ERROR_INVALID_HANDLE);
            REQUIRE(!GetHandleInformation(createdThread, &flags) && GetLastError() == ERROR_INVALID_HANDLE);
        }
    }
    chain::Invocation diagnostic;
    REQUIRE(diagnostic.Parse(L" \t\"--launcher-check\"\t \"\"  --value=\"中文 空格\"  ") == 0);
    REQUIRE(diagnostic.mode == chain::Invocation::Mode::Check
        && std::wstring_view(diagnostic.forwarded) == L"\"\"  --value=\"中文 空格\"  ");
    REQUIRE(environmentReads == 1 && customEnvironmentCalls == 1);
    REQUIRE(CheckCloudDispatch(outputDir) == 0);
    REQUIRE(CheckPackageIdentity(outputDir) == 0);
    createSuccess = false; createCalls = 0; companionCalls = 0;
    std::wstring launch = L"--test";
    REQUIRE(wWinMain(nullptr, nullptr, &launch[0], 0) == ERROR_ACCESS_DENIED);
    REQUIRE(!companionCalls);
    REQUIRE(createCalls == 1 && liveAllocations == 0);
    createSuccess = true;
    std::wstring check = L"--launcher-check";
    launchNotices = 0;
    allocationCalls = 0; failAllocation = 1; createCalls = 0;
    packageRootUnits = 620;
    REQUIRE(wWinMain(nullptr, nullptr, &check[0], 0) == ERROR_NOT_ENOUGH_MEMORY);
    packageRootUnits = 0;
    REQUIRE(createCalls == 0 && liveAllocations == 0);
    failAllocation = 0;
    scenario = Scenario::Empty;
    REQUIRE(wWinMain(nullptr, nullptr, &check[0], 0) == ERROR_NOT_FOUND);
    REQUIRE(createCalls == 0 && liveAllocations == 0);
    REQUIRE(!launchNotices);
    REQUIRE(wWinMain(nullptr, nullptr, launch.data(), 0) == ERROR_NOT_FOUND);
    REQUIRE(launchNotices == 1 && lastStage == notice::Stage::Find);
    scenario = Scenario::Normal;
    REQUIRE(SetStdHandle(STD_OUTPUT_HANDLE, oldOut) && SetStdHandle(STD_ERROR_HANDLE, oldError));
    CloseHandle(sink);
    wchar_t path[32768];
    for (unsigned i = 0; i < 1000; ++i) {
        REQUIRE(FindExecutable(path, 32768) == 0);
        REQUIRE(StartApplication(path, L"--test") == 0);
        REQUIRE(liveAllocations == 0);
    }
    for (unsigned failure = 1; failure <= 2; ++failure) {
        companionFailure = failure;
        const auto output = outputDir + L"\\failure-" + std::to_wstring(failure) + L".json";
        for (unsigned explicitChain = 0; explicitChain <= 1; ++explicitChain) {
            std::wstring tail = explicitChain ? L"--launcher-chain --result \"" + output + L"\" --feedback quiet --" : L"--test";
            int code = -1;
            { memory_fault::Scope fault; code = wWinMain(nullptr, nullptr, tail.data(), 0); }
            const int expected = explicitChain ? 10 : 0;
            if (code != expected) printf("Failure case %u, explicit chain %u: expected %d, got %d\n", failure, explicitChain, expected, code);
            REQUIRE(code == expected);
            if (explicitChain) {
                const auto bytes = automation::ReadBytes(output);
                const auto result = automation::ParseJson(bytes);
                REQUIRE(bytes == automation::WriteJson(result));
                REQUIRE(result.At(L"schemaVersion").Integer(1, 1) == automation::contract::ChainProtocol);
                REQUIRE(result.At(L"operation").String() == L"chain-run" && result.At(L"exitCode").Integer(0, 255) == code);
                REQUIRE(result.At(L"chainStatus").String() == L"partial" &&
                        result.At(L"entries").type == automation::Json::Type::Array && result.At(L"entries").array.empty());
                REQUIRE(result.At(L"chatgpt").At(L"processCreated").Bool() &&
                        result.At(L"chatgpt").At(L"nativeError").Integer(0, MAXDWORD) == 0);
            }
            REQUIRE(liveAllocations == 0);
        }
    }
    companionFailure = 0;
    {
        chain::Invocation missing;
        memory_fault::Scope fault(0);
        REQUIRE(missing.Finish(0) == 70 && missing.writeError == ERROR_INVALID_HANDLE && !memory_fault::calls);
    }
    puts("PASS launcher allocation failure: client success retained, partial result flushed without heap, missing output returns 70");
    fakePackages = false; fakeCreate = false; createSuccess = false;
    return 0;
}

static int CheckRandomCommands(PCWSTR executable) {
    unsigned random = 0x2468u;
    const wchar_t alphabet[] = L"abZ09 \\\"\t;&|<>%中文";
    for (unsigned iteration = 0; iteration < 500; ++iteration) {
        random = random * 1664525u + 1013904223u;
        std::wstring args(random % 4096, L' ');
        for (auto& character : args) {
            random = random * 1664525u + 1013904223u;
            character = alphabet[random % (sizeof(alphabet) / sizeof(wchar_t) - 1)];
        }
        const std::wstring expected = std::wstring(L"\"") + executable + L"\"" + (args.empty() ? L"" : L" ") + args;
        const size_t capacity = expected.size() + 1;
        std::vector<wchar_t> guarded(capacity + 2, L'!');
        REQUIRE(BuildCommand(executable, args.c_str(), guarded.data() + 1, capacity - 1) == ERROR_FILENAME_EXCED_RANGE);
        for (wchar_t value : guarded) REQUIRE(value == L'!');
        REQUIRE(BuildCommand(executable, args.c_str(), guarded.data() + 1, capacity) == 0);
        REQUIRE(guarded.front() == L'!' && guarded.back() == L'!');
        REQUIRE(expected == guarded.data() + 1);
    }
    return 0;
}

static bool VariableEquals(PCWSTR name, PCWSTR expected) {
    wchar_t actual[128]{};
    const auto count = GetEnvironmentVariableW(name, actual, _countof(actual));
    return count && count < _countof(actual) && wcscmp(actual, expected) == 0;
}
static bool HasFixtureEnvironment(bool enabled) {
    return VariableEquals(L"HTTPS_PROXY", enabled ? L"http://proxy.invalid:3128" : L"http://old.invalid:8080") &&
        VariableEquals(L"NODE_USE_ENV_PROXY", enabled ? L"1" : L"0") &&
        VariableEquals(L"HTTP_PROXY", L"http://http.invalid:3128") && VariableEquals(L"NO_PROXY", L".internal.invalid");
}
static int CheckCloudChildren(PCWSTR executable) {
    // This test process and its children use synthetic proxy values throughout the probe.
    REQUIRE(SetEnvironmentVariableW(L"HTTPS_PROXY", L"http://old.invalid:8080"));
    REQUIRE(SetEnvironmentVariableW(L"NODE_USE_ENV_PROXY", L"0"));
    REQUIRE(SetEnvironmentVariableW(L"HTTP_PROXY", L"http://http.invalid:3128"));
    REQUIRE(SetEnvironmentVariableW(L"NO_PROXY", L".internal.invalid"));
    observeChild = true;
    for (PCWSTR command : {
        L"--proxy-server=http://proxy.invalid:3128 --test-cloud-enabled",
        L"--launcher-no-cloud-proxy --proxy-server=http://proxy.invalid:3128 --test-cloud-disabled",
        L"--proxy-server=http://proxy.invalid:3128 --proxy-bypass-list=.internal.invalid --test-cloud-disabled",
        L"--proxy-server=socks5://proxy.invalid:1080 --test-cloud-disabled", L"--test-cloud-disabled"}) {
        chain::Invocation invocation;
        REQUIRE(invocation.Parse(command) == 0);
        REQUIRE(StartChat(executable, invocation, nullptr) == 0 && observedChild);
        automation::Handle child(observedChild);
        observedChild = nullptr;
        REQUIRE(WaitForSingleObject(child.value, 10000) == WAIT_OBJECT_0);
        DWORD code = 0;
        REQUIRE(GetExitCodeProcess(child.value, &code) && code == 0);
        REQUIRE(HasFixtureEnvironment(false));
    }
    observeChild = false;
    return 0;
}

static int BenchmarkArguments() {
    const std::wstring proxy = L"--proxy-server=http://127.0.0.1:3128";
    const std::wstring fallback = L"--launcher-fallback=stop ";
    const auto measure = [](const char* name, const std::wstring& args, const unsigned runs, size_t skip = 0) -> int {
        size_t calls = 0, bytes = 0;
        {
            chain::Invocation invocation;
            memory_fault::Scope count;
            REQUIRE(!invocation.Parse(args.c_str()) && invocation.forwarded == args.c_str() + skip);
            REQUIRE(invocation.cloudProxy == L"http://127.0.0.1:3128");
            calls = memory_fault::calls;
            bytes = memory_fault::bytes;
        }
        LARGE_INTEGER frequency{}, start{}, end{};
        QueryPerformanceFrequency(&frequency);
        QueryPerformanceCounter(&start);
        for (unsigned i = 0; i < runs; ++i) {
            chain::Invocation invocation;
            REQUIRE(!invocation.Parse(args.c_str()) && invocation.cloudProxy == L"http://127.0.0.1:3128");
        }
        QueryPerformanceCounter(&end);
        printf("ARGS %s runs=%u us=%.4f calls=%zu bytes=%zu\n", name, runs,
            (end.QuadPart - start.QuadPart) * 1e6 / frequency.QuadPart / runs, calls, bytes);
        return 0;
    };
    REQUIRE(!measure("default", proxy + L" --no-startup-window", 60000));
    REQUIRE(!measure("fallback", fallback + proxy + L" --no-startup-window", 60000, fallback.size()));
    std::wstring many = L"\"" + proxy + L"\"";
    for (unsigned i = 0; i < 128; ++i) many += L" \"--feature-" + std::to_wstring(i) + L"=中文 测试\"";
    REQUIRE(!measure("quoted128", many, 1000));
    REQUIRE(!measure("long", proxy + L" " + std::wstring(32000, L'x'), 600));
    REQUIRE(!measure("mixed", proxy + L" --text=\"中文 空格\" --mode=\\\"raw\\\" -- /proxy-server", 25000));
    return 0;
}

static int BenchmarkEnvironment() {
    // A sorted 64-variable snapshot. No caller or machine settings enter either measurement.
    fixtureEnvironment = L"=C:=C:\\fixture";
    fixtureEnvironment.push_back(0);
    for (unsigned i = 0; i < 60; ++i) {
        const auto index = std::to_wstring(100 + i);
        fixtureEnvironment += L"FIXTURE_KEY_" + index + L"=C:\\fixture path\\package-" + index + L"\\bin";
        fixtureEnvironment.push_back(0);
    }
    std::wstring expected = fixtureEnvironment;
    constexpr wchar_t before[] = L"hTTps_PrOxY=stale\0Node_Use_Env_Proxy=0\0no_proxy=.fixture.invalid\0";
    constexpr wchar_t after[] = L"HTTPS_PROXY=http://proxy.invalid:3128\0NODE_USE_ENV_PROXY=1\0no_proxy=.fixture.invalid\0";
    fixtureEnvironment.append(before, _countof(before));
    expected.append(after, _countof(after));
    auto prepare = [&] {
        // Include construction of the two production overrides in the measured operation.
        auto block = native::Environment({
            {L"HTTPS_PROXY", L"http://proxy.invalid:3128"}, {L"NODE_USE_ENV_PROXY", L"1"}
        }, NodeProxyName);
        return std::equal(block.begin(), block.end(), expected.begin(), expected.end());
    };
    size_t allocations = 0, bytes = 0;
    {
        memory_fault::Scope count;
        REQUIRE(prepare());
        allocations = memory_fault::calls;
        bytes = memory_fault::bytes;
    }

    fakePackages = true; scenario = Scenario::Single; fakeCreate = true; createSuccess = true;
    std::wstring args = L"--proxy-server=http://proxy.invalid:3128 --no-startup-window";
    auto launch = [&] { return wWinMain(nullptr, nullptr, args.data(), 0) == 0; };
    LARGE_INTEGER frequency{};
    REQUIRE(QueryPerformanceFrequency(&frequency));
    constexpr unsigned iterations = 2000, warmups = 100;
    const auto measure = [&](auto sample, double& average) {
        LARGE_INTEGER begin{}, end{};
        for (unsigned i = 0; i < warmups; ++i) if (!sample()) return false;
        QueryPerformanceCounter(&begin);
        for (unsigned i = 0; i < iterations; ++i) if (!sample()) return false;
        QueryPerformanceCounter(&end);
        average = 1e6 * (end.QuadPart - begin.QuadPart) / frequency.QuadPart / iterations;
        return true;
    };
    double prepareUs = 0, launchUs = 0;
    REQUIRE(measure(prepare, prepareUs) && measure(launch, launchUs));
    REQUIRE(selected == Newest && createCalls == iterations + warmups && createCalls == customEnvironmentCalls);
    REQUIRE(repairCalls == createCalls && companionCalls == createCalls && environmentReads == environmentFrees);
    REQUIRE(environmentCommand == L"\"C:\\Launcher Test\\Package\\app\\ChatGPT.exe\" " + args);
    printf("variables=64 overrides=2 iterations=%u environment_us=%.3f environment_allocations=%zu "
        "environment_allocated_bytes=%zu synthetic_launch_us=%.3f\n", iterations, prepareUs, allocations, bytes, launchUs);
    return 0;
}

// Opt-in only. Query the current user's real registration without activating
// either app, repairing shortcuts, reading proxy settings or printing paths.
static int CheckInstalledAlias() {
    wchar_t executable[PathCapacity];
    const DWORD result = FindExecutable(executable, PathCapacity);
    if (result) {
        printf("Package lookup failed: %lu\n", result);
        return 1;
    }
    automation::Handle file;
    if (packaged::OpenAlias(executable, file).empty() || !file) {
        puts("No verified desktop alias. The configured fallback applies.");
        return 2;
    }
    puts("PASS: installed ChatGPT desktop alias matches the registered main app and executable.");
    return 0;
}

int wmain(int argc, wchar_t** argv) {
    if (argc == 2 && !wcscmp(argv[1], L"--check-installed-alias")) return CheckInstalledAlias();
    if (argc == 2 && !wcscmp(argv[1], L"--benchmark-arguments")) return BenchmarkArguments();
    if (argc == 2 && !wcscmp(argv[1], L"--benchmark-environment")) return BenchmarkEnvironment();
    if (argc == 2 && !wcscmp(argv[1], L"--test-cloud-disabled")) return HasFixtureEnvironment(false) ? 0 : 1;
    if (argc == 4 && !wcscmp(argv[1], L"--proxy-server=http://proxy.invalid:3128") &&
        !wcscmp(argv[2], L"--proxy-bypass-list=.internal.invalid") && !wcscmp(argv[3], L"--test-cloud-disabled"))
        return HasFixtureEnvironment(false) ? 0 : 1;
    if (argc == 3 && (!wcscmp(argv[1], L"--proxy-server=http://proxy.invalid:3128") ||
        !wcscmp(argv[1], L"--proxy-server=socks5://proxy.invalid:1080"))) {
        if (!wcscmp(argv[2], L"--test-cloud-enabled")) return HasFixtureEnvironment(true) ? 0 : 1;
        if (!wcscmp(argv[2], L"--test-cloud-disabled")) return HasFixtureEnvironment(false) ? 0 : 1;
    }
    if (argc == 2 && wcscmp(argv[1], L"--benchmark-lookup") == 0) {
        fakePackages = true;
        wchar_t path[32768];
        LARGE_INTEGER frequency, begin, end;
        REQUIRE(QueryPerformanceFrequency(&frequency));
        constexpr unsigned iterations = 20000;
        for (auto catalog : { Scenario::Single, Scenario::Normal }) {
            scenario = catalog;
            for (int warmup = 0; warmup < 100; ++warmup) REQUIRE(FindExecutable(path, _countof(path)) == 0);
            packageCalls = identityCalls = allocationCalls = 0;
            QueryPerformanceCounter(&begin);
            for (unsigned i = 0; i < iterations; ++i) REQUIRE(FindExecutable(path, _countof(path)) == 0);
            QueryPerformanceCounter(&end);
            REQUIRE(selected == Newest && liveAllocations == 0);
            printf("packages=%zu lookup_us=%.3f enumeration=%u identity=%u allocations=%u\n", Packages().size(),
                1e6 * (end.QuadPart - begin.QuadPart) / frequency.QuadPart / iterations,
                packageCalls / iterations, identityCalls / iterations, allocationCalls / iterations);
        }
        return 0;
    }
    if (argc >= 3 && wcscmp(argv[1], L"--capture") == 0) {
        HANDLE file = CreateFileW(argv[2], GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) return 1;
        const wchar_t* line = GetCommandLineW();
        DWORD written = 0;
        WriteFile(file, line, static_cast<DWORD>(wcslen(line) * sizeof(wchar_t)), &written, nullptr);
        CloseHandle(file);
        return 0;
    }
    if (argc != 2) return 2;
    // Windows reuses PIDs. Results must be new files, and a capture must come from this run.
    GUID runId{};
    wchar_t id[39]{};
    REQUIRE(SUCCEEDED(CoCreateGuid(&runId)) && StringFromGUID2(runId, id, _countof(id)));
    const auto outputDir = std::wstring(argv[1]) + L"-" + id;
    REQUIRE(CreateDirectoryW(outputDir.c_str(), nullptr));
    REQUIRE(CheckLookup() == 0);
    REQUIRE(CheckEntryAndLifetime(outputDir) == 0);
    messageCalls = 0;
    REQUIRE(ReportError(0) == 0 && messageCalls == 0);
    wchar_t executable[32768], command[32768];
    if (!GetModuleFileNameW(nullptr, executable, 32768)) return 3;
    REQUIRE(CheckRandomCommands(executable) == 0);
    const wchar_t* cases[] = {
        L"", L"--proxy-server=http://127.0.0.1:7897 --no-startup-window",
        L"--proxy-server=\"socks5://127.0.0.1:1080\" --proxy-bypass-list=\"localhost;*.example.com\"",
        L"--example=\"C:\\some folder\\中文\\\"\"  --value=\"quoted \\\"text\\\"\"\t--flag",
        L"--startup --check --plan --stdout --launcher-check-extra",
        L"--value=\"中文 空格\" --literal=\"& | > %PATH%\""
    };
    for (const auto tail : cases) {
        const std::wstring expected = std::wstring(L"\"") + executable + L"\"" + (*tail ? L" " : L"") + tail;
        if (BuildCommand(executable, tail, command, 32768) || expected != command) return 4;
    }
    std::wstring oversized(32767, L'x');
    if (BuildCommand(executable, oversized.c_str(), command, 32768) != ERROR_FILENAME_EXCED_RANGE) return 5;
    if (BuildCommand(executable, L"", command, 2) != ERROR_FILENAME_EXCED_RANGE) return 6;
    const std::wstring boundary(32767 - wcslen(executable) - 4, L'x');
    REQUIRE(BuildCommand(executable, boundary.c_str(), command, 32767) == 0);
    REQUIRE(wcslen(command) == 32766);
    REQUIRE(BuildCommand(executable, (boundary + L"x").c_str(), command, 32768) == ERROR_FILENAME_EXCED_RANGE);
    REQUIRE(BuildCommand(executable, L"", command, wcslen(executable) + 3) == 0);
    const wchar_t slice[] = {L'测', L'试', L' ', L'"', L'a', L'"', L'X'};
    REQUIRE(BuildCommand(executable, std::wstring_view(slice, 6), command, 32768) == 0);
    REQUIRE(command == std::wstring(L"\"") + executable + L"\" 测试 \"a\"");
    REQUIRE(StartApplication(L"missing.exe", L"") == ERROR_BAD_PATHNAME);
    fakeCreate = true;
    allocationCalls = 0; failAllocation = 1;
    const std::wstring longTail(1024, L'x');
    REQUIRE(StartApplication(L"C:\\child.exe", longTail.c_str()) == ERROR_NOT_ENOUGH_MEMORY);
    failAllocation = 0;
    REQUIRE(StartApplication(L"C:\\child.exe", longTail.c_str()) == ERROR_ACCESS_DENIED);
    REQUIRE(forwarded == L"\"C:\\child.exe\" " + longTail && allocationCalls == 2 && !liveAllocations);
    allocationCalls = 0;
    REQUIRE(StartApplication(L"C:\\child.exe", L"--value=\"中文 空格\"") == ERROR_ACCESS_DENIED);
    REQUIRE(!allocationCalls && liveAllocations == 0);
    REQUIRE(workingDirectory == L"C:\\" && application == L"C:\\child.exe");
    REQUIRE(forwarded == L"\"C:\\child.exe\" --value=\"中文 空格\"");
    REQUIRE(StartApplication(L"C:\\test folder\\child.exe", L"") == ERROR_ACCESS_DENIED);
    REQUIRE(workingDirectory == L"C:\\test folder");
    allocationCalls = 0;
    REQUIRE(StartApplication(L"C:\\child.exe", L"", L"D:\\working folder") == ERROR_ACCESS_DENIED);
    REQUIRE(workingDirectory == L"D:\\working folder" && !allocationCalls && liveAllocations == 0);
    fakeCreate = false;
    DWORD missing = StartApplication(L"C:\\nonexistent-launcher-test-123\\missing.exe", L"");
    if (missing != ERROR_FILE_NOT_FOUND && missing != ERROR_PATH_NOT_FOUND && missing != ERROR_DIRECTORY) {
        printf("Unexpected error: %lu\n", missing);
        return 7;
    }

    // Quotes, spaces and Unicode in the path are received by an actual child, not a shell.
    unsigned index = 0;
    for (const auto tail : cases) {
        const auto capturePath = outputDir + L"\\capture with spaces-" + std::to_wstring(index++) + L".txt";
        const std::wstring args = std::wstring(L"--capture \"") + capturePath + L"\" " + tail;
        const DWORD result = StartApplication(executable, args.c_str());
        if (result) return static_cast<int>(result);
        HANDLE capture = INVALID_HANDLE_VALUE;
        for (int retry = 0; retry < 100; ++retry) {
            capture = CreateFileW(capturePath.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (capture != INVALID_HANDLE_VALUE) break;
            Sleep(20);
        }
        if (capture == INVALID_HANDLE_VALUE) return 8;
        DWORD bytes = 0;
        ZeroMemory(command, sizeof(command));
        const BOOL read = ReadFile(capture, command, sizeof(command) - sizeof(wchar_t), &bytes, nullptr);
        CloseHandle(capture);
        const std::wstring expected = std::wstring(L"\"") + executable + L"\" " + args;
        if (!read || expected != command) return 9;
    }
    REQUIRE(CheckCloudChildren(executable) == 0);
    REQUIRE(liveAllocations == 0);
    puts("PASS: package selection, retries, entry dispatch, allocation/handle lifetime, 500 randomized commands, boundaries and real child forwarding.");
    puts("PASS: cloud proxy parsing, child-only environment, companion scope and isolated child probes.");
    return 0;
}
