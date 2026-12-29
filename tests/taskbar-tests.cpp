// SPDX-License-Identifier: GPL-3.0-only
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shlobj.h>
#include <propkey.h>
#include <stdio.h>
#include <string>
#include <vector>
#include <winioctl.h>
#include "MemoryFault.h"

static unsigned moves = 0, copies = 0, notifications = 0, checks = 0;
static bool failMove = false, failCopy = false, denyStageLock = false;
static unsigned stageLocks = 0;
static HANDLE WINAPI TestOpen(PCWSTR path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES security,
    DWORD disposition, DWORD flags, HANDLE file) {
    const auto ext = wcsrchr(path, L'.');
    if (ext && !_wcsicmp(ext, L".tmp")) {
        ++stageLocks;
        if (denyStageLock) {
            SetLastError(ERROR_SHARING_VIOLATION);
            return INVALID_HANDLE_VALUE;
        }
    }
    return CreateFileW(path, access, share, security, disposition, flags, file);
}
static unsigned folderCalls = 0, networkProbes = 0, driveChecks = 0, attributeChecks = 0;
static PCWSTR folderPath = L"\\\\invalid.example\\redirected-programs";
static PCWSTR modulePath = L"C:\\Fixture\\launcher.exe";
static DWORD WINAPI TestModule(HMODULE, PWSTR out, DWORD capacity) {
    const auto length = static_cast<DWORD>(wcslen(modulePath));
    if (length >= capacity) return capacity;
    CopyMemory(out, modulePath, (length + 1) * sizeof(wchar_t));
    return length;
}
static wchar_t mappedDrive = 0;
static UINT mappedType = DRIVE_REMOTE;
static HRESULT WINAPI TestFolder(REFKNOWNFOLDERID, DWORD, HANDLE, PWSTR* out) {
    ++folderCalls;
    const size_t size = (wcslen(folderPath) + 1) * sizeof(wchar_t);
    *out = static_cast<PWSTR>(CoTaskMemAlloc(size));
    if (!*out) return E_OUTOFMEMORY;
    CopyMemory(*out, folderPath, size);
    return S_OK;
}
static UINT WINAPI TestDriveType(PCWSTR root) {
    ++driveChecks;
    if (!root || !*root || wcscmp(root + 1, L":\\")) return DRIVE_UNKNOWN;
    return *root == mappedDrive ? mappedType : DRIVE_FIXED;
}
static DWORD placeholder = 0;
static DWORD WINAPI TestAttributes(PCWSTR path) {
    ++attributeChecks;
    if (wcsncmp(path, L"\\\\", 2) == 0 || (mappedDrive && *path == mappedDrive)) {
        ++networkProbes; SetLastError(ERROR_BAD_NETPATH); return INVALID_FILE_ATTRIBUTES;
    }
    return GetFileAttributesW(path) | placeholder;
}
static BOOL WINAPI TestMove(PCWSTR from, PCWSTR to, DWORD flags) {
    ++moves;
    if (failMove && (flags & MOVEFILE_REPLACE_EXISTING)) { SetLastError(ERROR_ACCESS_DENIED); return FALSE; }
    return MoveFileExW(from, to, flags);
}
static BOOL WINAPI TestCopy(PCWSTR from, PCWSTR to, BOOL exclusive) {
    ++copies;
    if (failCopy) { SetLastError(ERROR_ACCESS_DENIED); return FALSE; }
    return CopyFileW(from, to, exclusive);
}
static void WINAPI TestNotify(LONG, UINT, LPCVOID, LPCVOID) { ++notifications; }
// Never touch HKCU in this test or its --repair-once child. Supply a single
// in-memory value and count actual COM initializations.
static struct {
    BYTE digest[32]{};
    DWORD size = 0;
    unsigned opens = 0, closes = 0, reads = 0, writes = 0, com = 0;
    bool valid = true, denyRead = false, denyWrite = false, conflict = false;
    PCWSTR profile = L"C:\\profile";
} hint;
static HKEY TestKey() { return reinterpret_cast<HKEY>(&hint); }
static LSTATUS WINAPI HintGet(HKEY key, PCWSTR path, PCWSTR name, DWORD flags, LPDWORD type, PVOID data, LPDWORD n) {
    ++hint.reads;
    if (key != HKEY_CURRENT_USER || wcscmp(path, L"Software\\ChatGPTLauncher.TaskbarSession") ||
        wcscmp(name, L"Stable.v1") || flags != RRF_RT_REG_BINARY || type || *n != sizeof(hint.digest)) {
        hint.valid = false;
        return ERROR_INVALID_PARAMETER;
    }
    if (hint.denyRead) return ERROR_ACCESS_DENIED;
    if (hint.conflict) return ERROR_UNSUPPORTED_TYPE;
    if (!hint.size) return ERROR_FILE_NOT_FOUND;
    if (hint.size > *n) return ERROR_MORE_DATA;
    CopyMemory(data, hint.digest, hint.size);
    *n = hint.size;
    return ERROR_SUCCESS;
}
static LSTATUS WINAPI HintCreate(HKEY key, PCWSTR path, DWORD reserved, PWSTR type, DWORD options, REGSAM access,
    LPSECURITY_ATTRIBUTES security, PHKEY out, LPDWORD disposition) {
    if (key != HKEY_CURRENT_USER || wcscmp(path, L"Software\\ChatGPTLauncher.TaskbarSession") ||
        reserved || type || options != REG_OPTION_VOLATILE || access != KEY_SET_VALUE || security || disposition)
        hint.valid = false;
    ++hint.opens;
    *out = TestKey();
    return ERROR_SUCCESS;
}
static LSTATUS WINAPI HintSet(HKEY key, PCWSTR name, DWORD reserved, DWORD type, const BYTE* data, DWORD size) {
    if (key != TestKey() || wcscmp(name, L"Stable.v1") || reserved || type != REG_BINARY || size != sizeof(hint.digest)) {
        hint.valid = false;
        return ERROR_INVALID_PARAMETER;
    }
    if (hint.denyWrite) return ERROR_ACCESS_DENIED;
    ++hint.writes;
    CopyMemory(hint.digest, data, size);
    hint.size = size;
    return ERROR_SUCCESS;
}
static LSTATUS WINAPI HintClose(HKEY key) {
    if (key != TestKey()) hint.valid = false;
    ++hint.closes;
    return ERROR_SUCCESS;
}
static DWORD WINAPI HintEnvironment(PCWSTR name, PWSTR buffer, DWORD size) {
    if (wcscmp(name, L"USERPROFILE") && wcscmp(name, L"APPDATA") && wcscmp(name, L"LOCALAPPDATA")) hint.valid = false;
    const auto count = static_cast<DWORD>(wcslen(hint.profile));
    if (count >= size) return count + 1;
    CopyMemory(buffer, hint.profile, (count + 1) * sizeof(wchar_t));
    return count;
}
static HRESULT WINAPI CountApartment(LPVOID reserved, DWORD mode) {
    ++hint.com;
    return CoInitializeEx(reserved, mode);
}
#define RegGetValueW HintGet
#define RegCreateKeyExW HintCreate
#define RegSetValueExW HintSet
#define RegCloseKey HintClose
#define GetEnvironmentVariableW HintEnvironment
#define CoInitializeEx CountApartment
#define CreateFileW TestOpen
#define GetModuleFileNameW TestModule
#define MoveFileExW TestMove
#define CopyFileW TestCopy
#define SHChangeNotify TestNotify
#define SHGetKnownFolderPath TestFolder
#define GetDriveTypeW TestDriveType
#define GetFileAttributesW TestAttributes
#include "../src/TaskbarShortcut.cpp"
#undef GetModuleFileNameW
#undef CreateFileW
#undef MoveFileExW
#undef CopyFileW
#undef SHChangeNotify
#undef SHGetKnownFolderPath
#undef GetDriveTypeW
#undef GetFileAttributesW
#undef CoInitializeEx
#undef GetEnvironmentVariableW
#undef RegCloseKey
#undef RegSetValueExW
#undef RegCreateKeyExW
#undef RegGetValueW

#define REQUIRE(condition) do { ++checks; if (!(condition)) { printf("FAIL line %d: %s\n", __LINE__, #condition); return 20; } } while (0)
using namespace taskbar;
static const wchar_t* Old = L"C:\\Test Packages\\OpenAI.Codex_1.2.3.0_x64__2p2nqsd0c76g0\\app\\ChatGPT.exe";
static const wchar_t* Current = L"C:\\Test Packages\\OpenAI.Codex_2.0.0.0_x64__2p2nqsd0c76g0\\app\\ChatGPT.exe";
// Never look up a real execution alias. An event stands in for each locked file.
static unsigned aliasCalls = 0, goodAlias = 0;
static unsigned aliasReads = 0;
static DWORD aliasShortError = ERROR_MORE_DATA;
static PCWSTR aliasTarget = Current;
static constexpr wchar_t DefaultRoot[] = L"C:\\示例 路径";
static constexpr wchar_t Scoped[] = L"\\Microsoft\\WindowsApps\\OpenAI.Codex_2p2nqsd0c76g0\\chatgpt-desktop.exe";
static constexpr wchar_t Unscoped[] = L"\\Microsoft\\WindowsApps\\chatgpt-desktop.exe";
static PCWSTR aliasRoot = DefaultRoot;
static bool staleScoped = false;
static bool validAliasProbe = true;
static HRESULT WINAPI AliasFolder(REFKNOWNFOLDERID id, DWORD flags, HANDLE user, PWSTR* out) {
    if (id != FOLDERID_LocalAppData || flags != KF_FLAG_DONT_VERIFY || user) return E_FAIL;
    const auto bytes = (wcslen(aliasRoot) + 1) * sizeof(wchar_t);
    *out = static_cast<PWSTR>(CoTaskMemAlloc(bytes));
    if (!*out) return E_OUTOFMEMORY;
    CopyMemory(*out, aliasRoot, bytes);
    return S_OK;
}
static HANDLE WINAPI AliasOpen(PCWSTR path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES security,
    DWORD disposition, DWORD flags, HANDLE file) {
    const auto expected = ++aliasCalls == 1 ? Scoped : Unscoped;
    const auto root = wcslen(aliasRoot);
    if (wcsncmp(path, aliasRoot, root) || wcscmp(path + root, expected) ||
        access != GENERIC_READ || share != FILE_SHARE_READ || security ||
        disposition != OPEN_EXISTING || flags != FILE_FLAG_OPEN_REPARSE_POINT || file) validAliasProbe = false;
    return CreateEventW(nullptr, TRUE, FALSE, nullptr);
}
static BOOL WINAPI AliasRead(HANDLE, DWORD, LPVOID, DWORD, LPVOID, DWORD, LPDWORD, LPOVERLAPPED);
#define SHGetKnownFolderPath AliasFolder
#define CreateFileW AliasOpen
#define DeviceIoControl AliasRead
#include "../src/PackagedChat.h"
#undef DeviceIoControl
#undef CreateFileW
#undef SHGetKnownFolderPath
static BOOL WINAPI AliasRead(HANDLE, DWORD code, LPVOID input, DWORD size, LPVOID output, DWORD capacity,
    LPDWORD bytes, LPOVERLAPPED pending) {
    ++aliasReads;
    if (code != FSCTL_GET_REPARSE_POINT || input || size || pending ||
        (capacity != sizeof(packaged::SmallAlias) && capacity != sizeof(packaged::AliasData)))
        return FALSE;
    packaged::AliasData data;
    data.tag = staleScoped || aliasCalls == goodAlias || aliasCalls == 2 ? IO_REPARSE_TAG_APPEXECLINK : IO_REPARSE_TAG_SYMLINK;
    data.version = 3;
    auto* field = data.fields;
    // On the last negative probe return only the header. The preceding
    // probe left matching strings in memory outside this response.
    if (goodAlias || aliasCalls == 1) {
        const auto target = staleScoped && aliasCalls == 1 ? Old : aliasTarget;
        for (PCWSTR value : {static_cast<PCWSTR>(packaged::Family), static_cast<PCWSTR>(packaged::MainApp), target, L"0"}) {
            const auto length = wcslen(value) + 1;
            CopyMemory(field, value, length * sizeof(wchar_t));
            field += length;
        }
    }
    data.length = static_cast<WORD>(sizeof(DWORD) + (field - data.fields) * sizeof(wchar_t));
    data.reserved = 0;
    *bytes = static_cast<DWORD>(offsetof(packaged::AliasData, version) + data.length);
    if (capacity < *bytes) {
        CopyMemory(output, &data, capacity);
        SetLastError(aliasShortError);
        return FALSE;
    }
    CopyMemory(output, &data, *bytes);
    return TRUE;
}
static int AliasPaths() {
    DWORD before = 0, after = 0;
    REQUIRE(GetProcessHandleCount(GetCurrentProcess(), &before));
    for (goodAlias = 0; goodAlias <= 2; ++goodAlias) {
        aliasCalls = aliasReads = 0;
        automation::Handle file;
        memory_fault::Scope fail(0);
        const auto path = packaged::OpenAlias(Current, file);
        REQUIRE(validAliasProbe && aliasCalls == (goodAlias == 1 ? 1u : 2u));
        REQUIRE(bool(file) == (goodAlias != 0) && path.empty() == !file);
        REQUIRE(aliasReads == aliasCalls && !memory_fault::calls);
        if (file) REQUIRE(WaitForSingleObject(file.value, 0) == WAIT_TIMEOUT);
    }
    // The scoped alias can still point at a previous Store version. Verify
    // the fallback independently at both sides of the inline path boundary.
    staleScoped = true;
    constexpr size_t inlineRoot = MAX_PATH - _countof(Scoped);
    for (const auto units : {inlineRoot, inlineRoot + 1, size_t{500}}) {
        const auto root = L"C:\\" + std::wstring(units - 3, L'字');
        aliasRoot = root.c_str();
        const auto expected = root + Unscoped;
        const bool extended = units > inlineRoot;
        aliasCalls = aliasReads = 0;
        goodAlias = 2;
        automation::Handle file;
        {
            memory_fault::Scope count;
            const auto path = packaged::OpenAlias(Current, file);
            REQUIRE(validAliasProbe && file && aliasCalls == 2 && aliasReads == 2);
            REQUIRE(path.c_str() == expected && memory_fault::calls == (extended ? 1u : 0u));
        }
        if (extended) {
            aliasCalls = aliasReads = 0;
            memory_fault::Scope fail(0);
            try {
                packaged::OpenAlias(Current, file);
                REQUIRE(false);
            } catch (const std::bad_alloc&) {
                REQUIRE(!file && !aliasCalls && !aliasReads);
            }
        }
    }
    staleScoped = false;
    aliasRoot = DefaultRoot;
    const std::wstring oversized = L"C:\\" + std::wstring(650, L'x') + L"\\app\\ChatGPT.exe";
    aliasTarget = oversized.c_str();
    goodAlias = 2;
    for (DWORD status : {ERROR_MORE_DATA, ERROR_INSUFFICIENT_BUFFER, ERROR_ACCESS_DENIED, ERROR_SUCCESS}) {
        aliasShortError = status;
        aliasCalls = aliasReads = 0;
        automation::Handle file;
        memory_fault::Scope count;
        const auto path = packaged::OpenAlias(aliasTarget, file);
        const bool retry = status == ERROR_MORE_DATA || status == ERROR_INSUFFICIENT_BUFFER;
        REQUIRE(validAliasProbe && aliasCalls == 2 && aliasReads == (retry ? 3u : 2u));
        REQUIRE(bool(file) == retry && path.empty() == !retry && memory_fault::calls == (retry ? 1u : 0u));
    }
    {
        aliasShortError = ERROR_MORE_DATA;
        aliasCalls = aliasReads = 0;
        automation::Handle file;
        memory_fault::Scope fail(0);
        try {
            packaged::OpenAlias(aliasTarget, file);
            REQUIRE(false);
        } catch (const std::bad_alloc&) {
            REQUIRE(!file && aliasCalls == 1 && aliasReads == 1);
        }
    }
    aliasTarget = Current;
    REQUIRE(GetProcessHandleCount(GetCurrentProcess(), &after) && after <= before);
    return 0;
}

static std::vector<BYTE> Bytes(const std::wstring& path) {
    Handle file;
    file.h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file.h == INVALID_HANDLE_VALUE) return {};
    const DWORD size = GetFileSize(file.h, nullptr);
    if (size == INVALID_FILE_SIZE || size > 1024 * 1024) return {};
    std::vector<BYTE> data(size); DWORD read = 0;
    if (!ReadFile(file.h, data.data(), size, &read, nullptr) || read != size) return {};
    return data;
}
static HRESULT Make(const std::wstring& path, const std::wstring& target, const std::wstring& args,
    PCWSTR id = AppId, PCWSTR icon = L"C:\\old icon.ico", int index = 2, PCWSTR directory = L"C:\\old dir") {
    ComPtr<IShellLinkW> link; ComPtr<IPersistFile> persist; ComPtr<IPropertyStore> props;
    HRESULT hr = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link));
    if (FAILED(hr)) return hr;
    if (FAILED(hr = link->SetPath(target.c_str())) || FAILED(hr = link->SetArguments(args.c_str()))
        || FAILED(hr = link->SetIconLocation(icon, index))
        || FAILED(hr = link->SetWorkingDirectory(directory))
        || FAILED(hr = link->SetDescription(L"保留说明"))
        || FAILED(hr = link->SetShowCmd(SW_SHOWMINNOACTIVE))
        || FAILED(hr = link->SetHotkey(MAKEWORD('G', HOTKEYF_CONTROL | HOTKEYF_ALT)))) return hr;
    if (FAILED(hr = link->QueryInterface(IID_PPV_ARGS(&props)))) return hr;
    if (id) {
        PROPVARIANT value{}; value.vt = VT_LPWSTR; value.pwszVal = const_cast<PWSTR>(id);
        if (FAILED(hr = props->SetValue(PKEY_AppUserModel_ID, value)) || FAILED(hr = props->Commit())) return hr;
    }
    if (FAILED(hr = link->QueryInterface(IID_PPV_ARGS(&persist)))) return hr;
    return persist->Save(path.c_str(), TRUE);
}
static int Verify(const std::wstring& path, const std::wstring& launcher, const std::wstring& args) {
    ComPtr<IShellLinkW> link; ComPtr<IPersistFile> persist; Values value;
    REQUIRE(SUCCEEDED(Load(path.c_str(), link, persist)));
    REQUIRE(CorrectId(link.Get()));
    FieldBuffer text;
    REQUIRE(SUCCEEDED(ReadLocation(link.Get(), value, text)) && Stable(value, launcher));
    REQUIRE(SUCCEEDED(ReadArguments(link.Get(), value, text)));
    REQUIRE(value.arguments == args);
    std::vector<wchar_t> full(Capacity);
    REQUIRE(SUCCEEDED(link->GetArguments(full.data(), static_cast<int>(full.size()))) && args == full.data());
    wchar_t description[128]{}; int show = 0; WORD hotkey = 0;
    REQUIRE(SUCCEEDED(link->GetDescription(description, 128)) && wcscmp(description, L"保留说明") == 0);
    REQUIRE(SUCCEEDED(link->GetShowCmd(&show)) && show == SW_SHOWMINNOACTIVE);
    REQUIRE(SUCCEEDED(link->GetHotkey(&hotkey)) && hotkey == MAKEWORD('G', HOTKEYF_CONTROL | HOTKEYF_ALT));
    return 0;
}
static unsigned backupQueries = 0;
static HRESULT RepairFixture(const std::wstring& path, const std::wstring& backup,
    const std::wstring& launcher, const std::wstring& application) {
    return RepairLink(path.c_str(), launcher.c_str(), application, [&](auto& out) {
        ++backupQueries;
        return backup.size() < _countof(out) && !wcscpy_s(out, backup.c_str());
    });
}

static int DynamicLocation(const std::wstring& root, const std::wstring& launcher) {
    const auto path = root + L"\\dynamic.lnk", backup = root + L"\\dynamic-original.lnk";
    // Shell can report three stable absolute values and still store an
    // extra icon block referring to an unknown, process-local variable.
    constexpr auto name = L"CGL_TASKBAR_TEST_DIRECTORY";
    constexpr auto variable = L"%CGL_TASKBAR_TEST_DIRECTORY%";
    REQUIRE(SetEnvironmentVariableW(name, root.c_str()));
    REQUIRE(SUCCEEDED(Make(path, launcher, L"", AppId, launcher.c_str(), 0, root.c_str())));
    {
        ComPtr<IShellLinkW> link; ComPtr<IPersistFile> persist; ComPtr<IShellLinkDataList> data;
        DWORD flags = 0;
        REQUIRE(SUCCEEDED(Load(path.c_str(), link, persist)) && SUCCEEDED(link.As(&data)) && SUCCEEDED(data->GetFlags(&flags)));
        EXP_SZ_LINK icon{};
        icon.cbSize = sizeof(icon);
        icon.dwSignature = EXP_SZ_ICON_SIG;
        REQUIRE(!wcscpy_s(icon.swzTarget, L"%CGL_TASKBAR_TEST_DIRECTORY%\\launcher with spaces.exe"));
        REQUIRE(WideCharToMultiByte(CP_ACP, 0, icon.swzTarget, -1, icon.szTarget, MAX_PATH, nullptr, nullptr));
        wchar_t expanded[MAX_PATH];
        REQUIRE(ExpandEnvironmentStringsW(icon.swzTarget, expanded, MAX_PATH) == launcher.size() + 1 && launcher == expanded);
        if (flags & SLDF_HAS_EXP_ICON_SZ) REQUIRE(SUCCEEDED(data->RemoveDataBlock(EXP_SZ_ICON_SIG)));
        REQUIRE(SUCCEEDED(data->AddDataBlock(&icon)) && SUCCEEDED(data->SetFlags(flags | SLDF_HAS_EXP_ICON_SZ)));
        REQUIRE(SUCCEEDED(persist->Save(path.c_str(), TRUE)));
    }
    {
        ComPtr<IShellLinkW> link; ComPtr<IPersistFile> persist;
        REQUIRE(SUCCEEDED(Load(path.c_str(), link, persist)) && StableLocation(link.Get(), launcher));
        REQUIRE(!StableHint::StaticLocation(link.Get()));
    }
    const auto writes = hint.writes, com = hint.com;
    REQUIRE(RepairFixture(path, backup, launcher, Current) == S_FALSE && hint.writes == writes);
    REQUIRE(SetEnvironmentVariableW(name, (root + L"\\changed").c_str()));
    REQUIRE(SUCCEEDED(RepairFixture(path, backup, launcher, Current)) && hint.com == com + 2 && hint.writes == writes);
    // A variable working directory initially expands to the same directory.
    // It must be normalized via Shell instead of seeding a static hint.
    REQUIRE(SetEnvironmentVariableW(name, root.c_str()));
    REQUIRE(SUCCEEDED(Make(path, launcher, L"", AppId, launcher.c_str(), 0, variable)));
    REQUIRE(RepairFixture(path, backup, launcher, Current) == S_OK && hint.writes == writes + 1);
    REQUIRE(SetEnvironmentVariableW(name, (root + L"\\changed").c_str()));
    REQUIRE(Verify(path, launcher, L"") == 0);
    REQUIRE(SetEnvironmentVariableW(name, nullptr));
    return 0;
}

static int RepairPressure(const std::wstring& root, const std::wstring& launcher) {
    const auto path = root + L"\\ChatGPT.lnk";
    const auto backup = root + L"\\ChatGPTProxyLauncher\\TaskbarShortcut.original.lnk";
    const std::wstring args = L"--test \"中文 空格\" \"\"";
    folderPath = root.c_str();
    modulePath = launcher.c_str();
    REQUIRE(SUCCEEDED(Make(path, Old, args)));
    const auto original = Bytes(path);
    RepairTaskbarShortcut(Current);
    REQUIRE(!original.empty() && Bytes(backup) == original && Verify(path, launcher, args) == 0);
    // Measure once with the existing backup, then fail each allocation in
    // turn. Include the reload of the staged link and the backup check.
    REQUIRE(CopyFileW(backup.c_str(), path.c_str(), FALSE));
    {
        memory_fault::Scope count;
        RepairTaskbarShortcut(Current);
    }
    const auto allocations = memory_fault::calls;
    const auto bytes = memory_fault::bytes;
    REQUIRE(allocations && Verify(path, launcher, args) == 0);
    const auto previousMoves = moves, previousLocks = stageLocks, previousNotices = notifications;
    REQUIRE(CopyFileW(backup.c_str(), path.c_str(), FALSE));
    hint.size = 0;
    for (size_t i = 0; i < allocations; ++i) {
        {
            memory_fault::Scope fail(static_cast<std::ptrdiff_t>(i));
            RepairTaskbarShortcut(Current);
        }
        REQUIRE(memory_fault::calls == i + 1 && moves == previousMoves && notifications == previousNotices);
        REQUIRE(!hint.size && Bytes(path) == original && Bytes(backup) == original);
        Handle exclusive;
        exclusive.h = CreateFileW(path.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        REQUIRE(exclusive.h != INVALID_HANDLE_VALUE);
    }
    REQUIRE(stageLocks > previousLocks);
    RepairTaskbarShortcut(Current);
    REQUIRE(Verify(path, launcher, args) == 0 && Bytes(backup) == original && hint.size == sizeof(hint.digest));
    printf("Taskbar repair allocation failures checked: %zu (%zu bytes)\n", allocations, bytes);
    return 0;
}

// Optional sixth argument for --repair-once. Seed only the registry double.
// The measured call must still lock and read the complete, isolated .lnk.
static int MeasureStableOnce(const std::wstring& path, const std::wstring& backup, const std::wstring& launcher,
    std::wstring_view seed) {
    if (seed != L"-") {
        constexpr std::wstring_view hex = L"0123456789abcdef";
        if (seed.size() != sizeof(hint.digest) * 2 || seed.find_first_not_of(hex) != seed.npos) return 2;
        hint.size = sizeof(hint.digest);
        for (size_t i = 0; i < hint.size; ++i)
            hint.digest[i] = static_cast<BYTE>(hex.find(seed[2*i]) * 16 + hex.find(seed[2*i+1]));
    }
    const std::wstring app(Current);
    LARGE_INTEGER start{}, end{}, frequency{};
    ULONG64 before{}, after{};
    REQUIRE(QueryPerformanceFrequency(&frequency) && QueryProcessCycleTime(GetCurrentProcess(), &before));
    QueryPerformanceCounter(&start);
    const auto result = RepairFixture(path, backup, launcher, app);
    QueryPerformanceCounter(&end);
    REQUIRE(QueryProcessCycleTime(GetCurrentProcess(), &after));
    REQUIRE(result == S_FALSE && hint.valid && hint.reads == 1 && hint.size == sizeof(hint.digest));
    REQUIRE(hint.com == hint.writes && hint.opens == hint.closes);
    printf("first_us=%.3f cycles=%llu hit=%d com=%u digest=",
        (end.QuadPart - start.QuadPart) * 1e6 / frequency.QuadPart, after - before, !hint.com, hint.com);
    for (auto value : hint.digest) printf("%02x", value);
    puts("");
    return 0;
}

int wmain(int argc, wchar_t** argv) {
    // Separate process timing, still restricted to a caller-provided test fixture.
    if (argc == 5 && wcscmp(argv[1], L"--repair-once") == 0)
        return RepairFixture(argv[2], argv[3], argv[4], Current) == S_FALSE ? 0 : 30;
    if (argc == 6 && wcscmp(argv[1], L"--repair-once") == 0)
        return MeasureStableOnce(argv[2], argv[3], argv[4], argv[5]);
    REQUIRE(argc == 3);
    REQUIRE(AliasPaths() == 0);
    Apartment apartment;
    REQUIRE(SUCCEEDED(apartment.hr));
    REQUIRE(StableHint::KnownIcon(L"%UserProfile%\\App.exe") && StableHint::KnownIcon(L"%LOCALAPPDATA%\\app\\App.exe"));
    for (PCWSTR icon : {L"", L"..\\app.exe", L"%MOVED%\\app.exe", L"%USERPROFILE%", L"%APPDATA%\\%SUB%\\app.exe",
        L"%APPDATA%\\", L"%APPDATA%other\\app.exe", L"\\\\host\\app.exe"})
        REQUIRE(!StableHint::KnownIcon(icon));
    RepairTaskbarShortcut(Current);
    REQUIRE(folderCalls == 1 && networkProbes == 0);
    wchar_t joined[MAX_PATH];
    REQUIRE(!InFolder(FOLDERID_LocalAppData, L"\\backup", joined));
    folderPath = L"C:\\";
    REQUIRE(!InFolder(FOLDERID_Programs, L"\\item", joined));
    REQUIRE(InFolder(FOLDERID_LocalAppData, L"\\backup", joined) && !wcscmp(joined, L"C:\\\\backup"));
    REQUIRE(InFolder(FOLDERID_LocalAppData, std::wstring(MAX_PATH - 4, L'x'), joined) && wcslen(joined) == MAX_PATH - 1);
    REQUIRE(!InFolder(FOLDERID_LocalAppData, std::wstring(MAX_PATH - 3, L'x'), joined));
    LocalDrives drives;
    REQUIRE(drives.Accept(L"C:\\item") && drives.Accept(L"c:\\other") && driveChecks == 1);
    mappedDrive = argv[1][0] == L'z' || argv[1][0] == L'Z' ? L'Y' : L'Z';
    const std::wstring redirected = std::wstring(1, mappedDrive) + L":\\redirected-programs";
    folderPath = redirected.c_str();
    for (UINT type : {DRIVE_REMOTE, DRIVE_NO_ROOT_DIR, DRIVE_UNKNOWN}) {
        mappedType = type;
        driveChecks = attributeChecks = 0;
        RepairTaskbarShortcut(Current);
        REQUIRE(driveChecks == 1 && attributeChecks == 0 && networkProbes == 0);
    }
    mappedType = DRIVE_REMOTE;
    {
        FieldBuffer text;
        std::wstring field = L"preserve", oversized(Capacity, L'x');
        const auto copy = [&](PWSTR p, int n) { wmemcpy(p, oversized.c_str(), n); return S_OK; };
        REQUIRE(FAILED(text.Get(field, copy)) && field == L"preserve");
        oversized.resize(Capacity - 1);
        REQUIRE(SUCCEEDED(text.Get(field, copy)) && field == oversized);
        REQUIRE(SUCCEEDED(text.Get(field, [](PWSTR, int) { return S_OK; })) && field.empty());
        FieldBuffer shortText;
        int reads = 0;
        REQUIRE(shortText.Get(field, [&](PWSTR, int) { ++reads; return E_ACCESSDENIED; }) == E_ACCESSDENIED && reads == 1);
        REQUIRE(SUCCEEDED(shortText.Get(field, [&](PWSTR p, int n) {
            if (n < static_cast<int>(Capacity)) return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
            return copy(p, n);
        })) && field == oversized);
        REQUIRE(FAILED(shortText.Get(field, [](PWSTR p, int) {
            p[0] = L'x'; p[1] = 0;
            return S_FALSE;
        })) && field == oversized);
        const auto missing = [](PWSTR, int) { return S_FALSE; };
        REQUIRE(SUCCEEDED(shortText.Get(field, missing)) && field.empty());
        REQUIRE(FAILED(shortText.Get(field, missing, true)));
        FieldBuffer split;
        // Simulate a Shell that drops the whole pair instead of returning
        // only its first code unit when there is one slot before the NUL.
        const auto pair = std::wstring(1022, L'中') + L"\U0001F680";
        REQUIRE(SUCCEEDED(split.Get(field, [&](PWSTR p, int n) {
            const size_t length = n == 1024 ? 1022 : pair.size();
            wmemcpy(p, pair.data(), length); p[length] = 0;
            return S_OK;
        })) && field == pair);
    }
    const std::wstring root = std::wstring(argv[1]) + L"\\taskbar-tests-" + std::to_wstring(GetCurrentProcessId())
        + L"-" + std::to_wstring(GetTickCount64()) + L" 中文";
    REQUIRE(CreateDirectoryW(root.c_str(), nullptr));
    const std::wstring launcher = root + L"\\launcher with spaces.exe";
    REQUIRE(CopyFileW(argv[2], launcher.c_str(), TRUE));
    const std::wstring path = root + L"\\ChatGPT.lnk", backup = root + L"\\backup\\original.lnk";
    const std::wstring args = L"--proxy-server=http://127.0.0.1:7897  --value=\"中文 空格\\\"引用\" \"\" --url=%TEMP%";
    REQUIRE(RepairFixture(path, backup, launcher, Current) == S_FALSE); // absent: no creation
    REQUIRE(GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES && backupQueries == 0);
    REQUIRE(PackageTarget(Old, Current));
    for (PCWSTR bad : { L"C:\\Other\\OpenAI.Codex_1.2.3.0_x64__2p2nqsd0c76g0\\app\\ChatGPT.exe",
        L"C:\\Test Packages\\OpenAI.Other_1.2.3.0_x64__2p2nqsd0c76g0\\app\\ChatGPT.exe",
        L"C:\\Test Packages\\OpenAI.Codex_1.2.3.0_x64_en-us_2p2nqsd0c76g0\\app\\ChatGPT.exe",
        L"C:\\Test Packages\\OpenAI.Codex_1.2.3.0_x64__aaaaaaaaaaaaa\\app\\ChatGPT.exe",
        L"C:\\Test Packages\\garbage\\app\\ChatGPT.exe", L"\\\\host\\share\\ChatGPT.exe",
        L"C:\\Test Packages\\OpenAI.Codex_1.2.3.0_x64__2p2nqsd0c76g0\\app\\other.exe" }) {
        REQUIRE(!PackageTarget(bad, Current));
        REQUIRE(SUCCEEDED(Make(path, bad, args)));
        const auto before = Bytes(path);
        REQUIRE(RepairFixture(path, backup, launcher, Current) == S_FALSE && Bytes(path) == before);
    }
    for (PCWSTR id : { L"other.app", static_cast<PCWSTR>(nullptr) }) {
        REQUIRE(SUCCEEDED(Make(path, Old, args, id)));
        const auto before = Bytes(path);
        driveChecks = attributeChecks = 0;
        REQUIRE(RepairFixture(path, backup, launcher, Current) == S_FALSE && Bytes(path) == before);
        REQUIRE(driveChecks == 1 && attributeChecks == 1);
    }
    REQUIRE(SUCCEEDED(Make(path, Old, args)));
    const auto original = Bytes(path); REQUIRE(!original.empty());
    for (const auto attr : {FILE_ATTRIBUTE_OFFLINE, FILE_ATTRIBUTE_RECALL_ON_OPEN, FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS}) {
        placeholder = attr;
        attributeChecks = 0;
        REQUIRE(RepairFixture(path, backup, launcher, Current) == S_FALSE);
        REQUIRE(attributeChecks == 1 && !moves && !copies && !backupQueries);
    }
    placeholder = 0;
    driveChecks = 0;
    REQUIRE(RepairLink(path.c_str(), launcher.c_str(), Current, [&](auto& out) {
        return !wcscpy_s(out, (redirected + L"\\backup.lnk").c_str());
    }) == S_FALSE);
    REQUIRE(driveChecks == 2 && networkProbes == 0 && Bytes(path) == original && !moves && !copies);
    REQUIRE(RepairFixture(path, backup, redirected + L"\\launcher.exe", Current) == S_FALSE);
    REQUIRE(networkProbes == 0 && !backupQueries);
    failCopy = true;
    REQUIRE(FAILED(RepairFixture(path, backup, launcher, Current)) && Bytes(path) == original);
    failCopy = false; failMove = true;
    REQUIRE(FAILED(RepairFixture(path, backup, launcher, Current)) && Bytes(path) == original);
    REQUIRE(Bytes(backup) == original && notifications == 0 && backupQueries == 2 && !hint.writes);
    failMove = false;
    REQUIRE(RepairFixture(path, backup, launcher, Current) == S_OK);
    REQUIRE(Verify(path, launcher, args) == 0 && backupQueries == 3);
    REQUIRE(notifications == 1);
    const auto stable = Bytes(path); const unsigned moved = moves, copied = copies;
    const std::wstring application(Current);
    const auto firstCom = hint.com;
    REQUIRE(hint.writes == 1 && hint.valid && stageLocks == 3);
    {
        driveChecks = attributeChecks = 0;
        memory_fault::Scope fail(0);
        REQUIRE(RepairFixture(path, backup, launcher, application) == S_FALSE);
        REQUIRE(memory_fault::calls == 0 && driveChecks == 1 && attributeChecks == 1);
    }
    REQUIRE(hint.com == firstCom && hint.writes == 1 && hint.size == sizeof(hint.digest));
    // Include the public entry's folder lookup and path construction. A
    // swallowed bad_alloc would leave the read count unchanged.
    folderPath = root.c_str();
    modulePath = launcher.c_str();
    const auto beforeEntry = hint.reads;
    {
        memory_fault::Scope fail(0);
        RepairTaskbarShortcut(Current);
        REQUIRE(!memory_fault::calls && hint.reads == beforeEntry + 1 && hint.com == firstCom);
    }
    const auto stableReads = hint.reads;
    WIN32_FILE_ATTRIBUTE_DATA beforeTime{}, afterTime{};
    REQUIRE(GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &beforeTime));
    DWORD handlesBefore = 0, handlesAfter = 0;
    REQUIRE(GetProcessHandleCount(GetCurrentProcess(), &handlesBefore));
    LARGE_INTEGER begin{}, end{}, frequency{};
    QueryPerformanceFrequency(&frequency); QueryPerformanceCounter(&begin);
    for (unsigned i = 0; i < 100; ++i) REQUIRE(RepairFixture(path, backup, launcher, application) == S_FALSE);
    QueryPerformanceCounter(&end);
    REQUIRE(GetProcessHandleCount(GetCurrentProcess(), &handlesAfter));
    REQUIRE(handlesAfter <= handlesBefore + 1);
    REQUIRE(GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &afterTime));
    REQUIRE(CompareFileTime(&beforeTime.ftLastWriteTime, &afterTime.ftLastWriteTime) == 0);
    REQUIRE(Bytes(path) == stable && moves == moved && copies == copied && notifications == 1 && backupQueries == 3);
    REQUIRE(hint.reads == stableReads + 100 && hint.com == firstCom && hint.writes == 1);
    printf("Unchanged shortcut check: %.3f ms mean (100 in-process calls; excludes process startup).\n",
        (end.QuadPart - begin.QuadPart) * 1000.0 / frequency.QuadPart / 100.0);
    // Mismatches, invalid data and access failures never suppress the Shell check.
    const auto checkStable = [&](bool hit) {
        const auto previous = hint.com;
        return RepairFixture(path, backup, launcher, application) == S_FALSE &&
            hint.com == previous + (hit ? 0u : 1u);
    };
    hint.digest[2] ^= 1;
    REQUIRE(checkStable(false) && checkStable(true));
    hint.size = sizeof(hint.digest) + 1;
    REQUIRE(checkStable(false) && hint.size == sizeof(hint.digest) + 1);
    hint.size = 4;
    REQUIRE(checkStable(false) && hint.size == 4);
    hint.size = 0;
    hint.denyWrite = true;
    REQUIRE(checkStable(false) && hint.size == 0);
    hint.denyWrite = false;
    REQUIRE(checkStable(false) && checkStable(true));
    hint.denyRead = true;
    REQUIRE(checkStable(false));
    hint.denyRead = false;
    REQUIRE(checkStable(true));
    const auto written = hint.writes;
    hint.conflict = true;
    REQUIRE(checkStable(false) && hint.writes == written);
    hint.conflict = false;
    hint.profile = L"%HOME%\\profile";
    REQUIRE(checkStable(false) && hint.writes == written);
    hint.profile = L"C:\\other-user";
    REQUIRE(checkStable(false) && checkStable(true));
    hint.profile = L"C:\\profile";
    REQUIRE(checkStable(false) && checkStable(true));
    REQUIRE(RepairFixture(path, backup, launcher, Old) == S_FALSE);
    REQUIRE(checkStable(false) && checkStable(true));
    const auto clone = root + L"\\other.lnk";
    REQUIRE(CopyFileW(path.c_str(), clone.c_str(), TRUE));
    REQUIRE(RepairFixture(clone, backup, launcher, application) == S_FALSE);
    REQUIRE(checkStable(false) && checkStable(true));
    const auto beforeMissing = hint.com;
    REQUIRE(RepairFixture(path, backup, root + L"\\absent.exe", application) == S_FALSE && hint.com == beforeMissing + 1);
    const auto beforeRelative = hint.reads;
    REQUIRE(RepairFixture(path, backup, L"..\\launcher.exe", application) == S_FALSE);
    REQUIRE(RepairFixture(path, backup, launcher, L".\\app\\ChatGPT.exe") == S_FALSE);
    REQUIRE(RepairFixture(path, backup, launcher, L"C:\\%ROOT%\\app\\ChatGPT.exe") == S_FALSE);
    REQUIRE(hint.reads == beforeRelative);
    REQUIRE(checkStable(true));
    // A cached match never bypasses the open/lock or placeholder gates.
    const auto beforeLocked = hint.reads;
    {
        Handle lock;
        lock.h = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        REQUIRE(lock.h != INVALID_HANDLE_VALUE);
        REQUIRE(FAILED(RepairFixture(path, backup, launcher, application)));
    }
    placeholder = FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS;
    REQUIRE(RepairFixture(path, backup, launcher, application) == S_FALSE);
    placeholder = 0;
    REQUIRE(hint.reads == beforeLocked && Bytes(path) == stable && moves == moved && copies == copied);
    REQUIRE(SUCCEEDED(Make(path, launcher, args, L"com.example.unknown", launcher.c_str(), 0, root.c_str())));
    REQUIRE(checkStable(false) && checkStable(false));
    for (PCWSTR target : {L".\\relative-unrelated.exe", L"%CGL_UNKNOWN_ROOT%\\unrelated.exe"}) {
        REQUIRE(SUCCEEDED(Make(path, target, args, AppId, launcher.c_str(), 0, root.c_str())));
        const auto beforeTarget = Bytes(path);
        REQUIRE(checkStable(false) && checkStable(false) && Bytes(path) == beforeTarget);
    }
    // The old scratch block could not cover long arguments. A change in
    // the final block must miss, even if the first 8 KiB remain identical.
    std::wstring largeArgs(8191, L'中');
    REQUIRE(SUCCEEDED(Make(path, launcher, largeArgs, AppId, launcher.c_str(), 0, root.c_str())));
    REQUIRE(checkStable(false) && checkStable(true));
    largeArgs.back() = L'文';
    REQUIRE(SUCCEEDED(Make(path, launcher, largeArgs, AppId, launcher.c_str(), 0, root.c_str())));
    REQUIRE(checkStable(false) && checkStable(true));
    {
        Handle locked;
        locked.h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        BY_HANDLE_FILE_INFORMATION info{};
        REQUIRE(locked.h != INVALID_HANDLE_VALUE && GetFileInformationByHandle(locked.h, &info));
        StableHint candidate;
        ++info.nFileSizeLow;
        REQUIRE(!candidate.Capture(locked.h, info, path, launcher, application));
        info.nFileSizeLow = 128 * 1024 + 1;
        REQUIRE(!candidate.Capture(locked.h, info, path, launcher, application));
    }
    // Correct target alone must not conceal a changed icon, index or working directory.
    for (unsigned field = 0; field < 3; ++field) {
        const auto icon = field == 0 ? launcher + L".old" : launcher;
        const auto directory = field == 1 ? root + L" old" : root;
        REQUIRE(SUCCEEDED(Make(path, launcher, args, AppId, icon.c_str(), field == 2 ? 1 : 0, directory.c_str())));
        {
            Handle changed;
            changed.h = CreateFileW(path.c_str(), FILE_WRITE_ATTRIBUTES, 0, nullptr, OPEN_EXISTING, 0, nullptr);
            REQUIRE(changed.h != INVALID_HANDLE_VALUE &&
                SetFileTime(changed.h, nullptr, nullptr, &beforeTime.ftLastWriteTime));
        }
        REQUIRE(RepairFixture(path, backup, launcher, application) == S_OK);
        REQUIRE(Verify(path, launcher, args) == 0 && Bytes(backup) == original);
        REQUIRE(checkStable(true));
    }
    // Failure to lock the staging file or persist its digest cannot block
    // repair. The first subsequent observation must do a full Shell check.
    for (bool denyLock : {true, false}) {
        REQUIRE(SUCCEEDED(Make(path, Old, args)));
        const auto previousLocks = stageLocks;
        const auto previousWrites = hint.writes;
        hint.size = 0;
        denyStageLock = denyLock;
        hint.denyWrite = !denyLock;
        REQUIRE(RepairFixture(path, backup, launcher, application) == S_OK);
        denyStageLock = hint.denyWrite = false;
        REQUIRE(stageLocks == previousLocks + 1 && hint.writes == previousWrites && !hint.size);
        REQUIRE(Verify(path, launcher, args) == 0 && Bytes(backup) == original);
        REQUIRE(checkStable(false) && checkStable(true));
    }
    // Simulate the updater replacing the link; keep the first backup untouched.
    for (const auto& sample : { std::wstring(), args, std::wstring(1022, L'中'), std::wstring(1023, L'中'),
            std::wstring(1022, L'中') + L"\U0001F680", largeArgs }) {
        REQUIRE(SUCCEEDED(Make(path, Current, sample)));
        REQUIRE(RepairFixture(path, backup, launcher, Current) == S_OK);
        REQUIRE(Verify(path, launcher, sample) == 0);
        REQUIRE(Bytes(backup) == original);
    }
    REQUIRE(SUCCEEDED(Make(path, Old, args)));
    const auto lockedBytes = Bytes(path);
    {
        Handle lock;
        lock.h = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        REQUIRE(lock.h != INVALID_HANDLE_VALUE);
        REQUIRE(FAILED(RepairFixture(path, backup, launcher, Current)));
        REQUIRE(RepairFixture(path, backup, root + L"\\missing.exe", Current) == S_FALSE);
    }
    REQUIRE(Bytes(path) == lockedBytes);
    const std::wstring blocked = root + L"\\backup-directory.lnk";
    REQUIRE(CreateDirectoryW(blocked.c_str(), nullptr));
    REQUIRE(FAILED(RepairFixture(path, blocked, launcher, Current)) && Bytes(path) == lockedBytes);
    REQUIRE(RepairFixture(path, backup, std::wstring(260, L'x'), Current) == S_FALSE);
    REQUIRE(RepairFixture(path, backup, root + L"\\missing.exe", Current) == S_FALSE);
    REQUIRE(RepairFixture(path, backup, Current, Current) == S_FALSE);
    REQUIRE(RepairFixture(root, backup, launcher, Current) == S_FALSE);
    const std::wstring corrupt = root + L"\\corrupt.lnk";
    REQUIRE(CopyFileW(launcher.c_str(), corrupt.c_str(), TRUE));
    const auto corruptBytes = Bytes(corrupt);
    REQUIRE(RepairFixture(corrupt, backup, root + L"\\missing.exe", Current) == S_FALSE);
    REQUIRE(FAILED(RepairFixture(corrupt, backup, launcher, Current)) && Bytes(corrupt) == corruptBytes);
    REQUIRE(FAILED(RepairFixture(path, corrupt, launcher, Current)) && Bytes(path) == lockedBytes);
    REQUIRE(Bytes(corrupt) == corruptBytes);
    REQUIRE(RepairFixture(path, backup, launcher, Current) == S_OK);
    REQUIRE(DynamicLocation(root, launcher) == 0);
    REQUIRE(RepairPressure(root, launcher) == 0);
    REQUIRE(hint.valid && hint.opens == hint.closes);
    printf("PASS: taskbar shortcut repair (%u checks); real user shortcuts untouched.\n", checks);
    return 0;
}
