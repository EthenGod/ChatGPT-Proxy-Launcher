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
static bool failMove = false, failCopy = false;
static unsigned folderCalls = 0, networkProbes = 0, driveChecks = 0, attributeChecks = 0;
static PCWSTR folderPath = L"\\\\invalid.example\\redirected-programs";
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
#define MoveFileExW TestMove
#define CopyFileW TestCopy
#define SHChangeNotify TestNotify
#define SHGetKnownFolderPath TestFolder
#define GetDriveTypeW TestDriveType
#define GetFileAttributesW TestAttributes
#include "../src/TaskbarShortcut.cpp"
#undef MoveFileExW
#undef CopyFileW
#undef SHChangeNotify
#undef SHGetKnownFolderPath
#undef GetDriveTypeW
#undef GetFileAttributesW

#define REQUIRE(condition) do { ++checks; if (!(condition)) { printf("FAIL line %d: %s\n", __LINE__, #condition); return 20; } } while (0)
using namespace taskbar;
static const wchar_t* Old = L"C:\\Test Packages\\OpenAI.Codex_1.2.3.0_x64__2p2nqsd0c76g0\\app\\ChatGPT.exe";
static const wchar_t* Current = L"C:\\Test Packages\\OpenAI.Codex_2.0.0.0_x64__2p2nqsd0c76g0\\app\\ChatGPT.exe";
// Never look up a real execution alias. An event stands in for each locked file.
static unsigned aliasCalls = 0, goodAlias = 0;
static bool validAliasProbe = true;
static HRESULT WINAPI AliasFolder(REFKNOWNFOLDERID id, DWORD flags, HANDLE user, PWSTR* out) {
    constexpr wchar_t folder[] = L"C:\\示例 路径";
    if (id != FOLDERID_LocalAppData || flags != KF_FLAG_DONT_VERIFY || user) return E_FAIL;
    *out = static_cast<PWSTR>(CoTaskMemAlloc(sizeof(folder)));
    if (!*out) return E_OUTOFMEMORY;
    CopyMemory(*out, folder, sizeof(folder));
    return S_OK;
}
static HANDLE WINAPI AliasOpen(PCWSTR path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES security,
    DWORD disposition, DWORD flags, HANDLE file) {
    const auto expected = ++aliasCalls == 1 ?
        L"C:\\示例 路径\\Microsoft\\WindowsApps\\OpenAI.Codex_2p2nqsd0c76g0\\chatgpt-desktop.exe" :
        L"C:\\示例 路径\\Microsoft\\WindowsApps\\chatgpt-desktop.exe";
    if (wcscmp(path, expected) || access != GENERIC_READ || share != FILE_SHARE_READ || security ||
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
    if (code != FSCTL_GET_REPARSE_POINT || input || size || capacity != sizeof(packaged::AliasData) || pending)
        return FALSE;
    auto& data = *static_cast<packaged::AliasData*>(output);
    data.tag = aliasCalls == goodAlias || aliasCalls == 2 ? IO_REPARSE_TAG_APPEXECLINK : IO_REPARSE_TAG_SYMLINK;
    data.version = 3;
    auto* field = data.fields;
    // On the last negative probe return only the header. The preceding
    // probe left matching strings in memory outside this response.
    if (goodAlias || aliasCalls == 1) {
        for (PCWSTR value : {static_cast<PCWSTR>(packaged::Family), static_cast<PCWSTR>(packaged::MainApp), Current, L"0"}) {
            const auto length = wcslen(value) + 1;
            CopyMemory(field, value, length * sizeof(wchar_t));
            field += length;
        }
    }
    data.length = static_cast<WORD>(sizeof(DWORD) + (field - data.fields) * sizeof(wchar_t));
    *bytes = static_cast<DWORD>(offsetof(packaged::AliasData, version) + data.length);
    return TRUE;
}
static int AliasPaths() {
    DWORD before = 0, after = 0;
    REQUIRE(GetProcessHandleCount(GetCurrentProcess(), &before));
    for (goodAlias = 0; goodAlias <= 2; ++goodAlias) {
        aliasCalls = 0;
        automation::Handle file;
        memory_fault::Scope count;
        const auto path = packaged::OpenAlias(Current, file);
        REQUIRE(validAliasProbe && aliasCalls == (goodAlias == 1 ? 1u : 2u));
        REQUIRE(bool(file) == (goodAlias != 0) && path.empty() == !file);
        REQUIRE(memory_fault::calls <= 2);
        if (file) REQUIRE(WaitForSingleObject(file.value, 0) == WAIT_TIMEOUT);
    }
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
    REQUIRE(SUCCEEDED(Load(path, link, persist)));
    REQUIRE(CorrectId(link.Get()));
    std::vector<wchar_t> text(Capacity);
    REQUIRE(SUCCEEDED(ReadLocation(link.Get(), value, text.data())) && Stable(value, launcher));
    REQUIRE(SUCCEEDED(ReadArguments(link.Get(), value, text.data())));
    REQUIRE(value.arguments == args);
    wchar_t description[128]{}; int show = 0; WORD hotkey = 0;
    REQUIRE(SUCCEEDED(link->GetDescription(description, 128)) && wcscmp(description, L"保留说明") == 0);
    REQUIRE(SUCCEEDED(link->GetShowCmd(&show)) && show == SW_SHOWMINNOACTIVE);
    REQUIRE(SUCCEEDED(link->GetHotkey(&hotkey)) && hotkey == MAKEWORD('G', HOTKEYF_CONTROL | HOTKEYF_ALT));
    return 0;
}
static unsigned backupQueries = 0;
static HRESULT RepairFixture(const std::wstring& path, const std::wstring& backup,
    const std::wstring& launcher, const std::wstring& application) {
    return RepairLink(path, launcher, application, [&] {
        ++backupQueries;
        return backup;
    });
}

int wmain(int argc, wchar_t** argv) {
    // Separate process timing, still restricted to a caller-provided test fixture.
    if (argc == 5 && wcscmp(argv[1], L"--repair-once") == 0)
        return RepairFixture(argv[2], argv[3], argv[4], Current) == S_FALSE ? 0 : 30;
    REQUIRE(argc == 3);
    REQUIRE(AliasPaths() == 0);
    Apartment apartment;
    REQUIRE(SUCCEEDED(apartment.hr));
    RepairTaskbarShortcut(Current);
    REQUIRE(folderCalls == 1 && networkProbes == 0);
    REQUIRE(InFolder(FOLDERID_LocalAppData, L"\\backup").empty());
    folderPath = L"C:\\";
    REQUIRE(InFolder(FOLDERID_Programs, L"\\item").empty());
    REQUIRE(InFolder(FOLDERID_LocalAppData, L"\\backup") == L"C:\\\\backup");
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
        std::wstring field = L"preserve", oversized(Capacity, L'x');
        REQUIRE(FAILED(StoreField(field, oversized.c_str())) && field == L"preserve");
        oversized.resize(Capacity - 1);
        REQUIRE(SUCCEEDED(StoreField(field, oversized.c_str())) && field == oversized);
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
    REQUIRE(RepairLink(path, launcher, Current, [&] { return redirected + L"\\backup.lnk"; }) == S_FALSE);
    REQUIRE(driveChecks == 2 && networkProbes == 0 && Bytes(path) == original && !moves && !copies);
    REQUIRE(RepairFixture(path, backup, redirected + L"\\launcher.exe", Current) == S_FALSE);
    REQUIRE(networkProbes == 0 && !backupQueries);
    failCopy = true;
    REQUIRE(FAILED(RepairFixture(path, backup, launcher, Current)) && Bytes(path) == original);
    failCopy = false; failMove = true;
    REQUIRE(FAILED(RepairFixture(path, backup, launcher, Current)) && Bytes(path) == original);
    REQUIRE(Bytes(backup) == original && notifications == 0 && backupQueries == 2);
    failMove = false;
    REQUIRE(RepairFixture(path, backup, launcher, Current) == S_OK);
    REQUIRE(Verify(path, launcher, args) == 0 && backupQueries == 3);
    REQUIRE(notifications == 1);
    const auto stable = Bytes(path); const unsigned moved = moves, copied = copies;
    const std::wstring application(Current);
    {
        driveChecks = attributeChecks = 0;
        memory_fault::Scope fail(0);
        REQUIRE(RepairFixture(path, backup, launcher, application) == S_FALSE);
        REQUIRE(memory_fault::calls == 0 && driveChecks == 1 && attributeChecks == 1);
    }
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
    printf("Unchanged shortcut check: %.3f ms mean (100 in-process calls; excludes process startup).\n",
        (end.QuadPart - begin.QuadPart) * 1000.0 / frequency.QuadPart / 100.0);
    // Correct target alone must not conceal a changed icon, index or working directory.
    for (unsigned field = 0; field < 3; ++field) {
        const auto icon = field == 0 ? launcher + L".old" : launcher;
        const auto directory = field == 1 ? root + L" old" : root;
        REQUIRE(SUCCEEDED(Make(path, launcher, args, AppId, icon.c_str(), field == 2 ? 1 : 0, directory.c_str())));
        REQUIRE(RepairFixture(path, backup, launcher, application) == S_OK);
        REQUIRE(Verify(path, launcher, args) == 0 && Bytes(backup) == original);
    }
    // Simulate the updater replacing the link; keep the first backup untouched.
    for (const auto& sample : { std::wstring(), args, std::wstring(8191, L'中') }) {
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
    printf("PASS: taskbar shortcut repair (%u checks); real user shortcuts untouched.\n", checks);
    return 0;
}
