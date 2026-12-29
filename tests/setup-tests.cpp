// SPDX-License-Identifier: GPL-3.0-only
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <aclapi.h>
#include <sddl.h>
#include <stdio.h>
#include <string>
#include <vector>
#include <algorithm>
#include <functional>
#include "MemoryFault.h"
#include "../src/AutomationIO.h"
#include "../src/NativeMemory.h"

// Fault injection exists only in this translation unit, never in the release binary.
static unsigned moveCalls = 0, failMoveAt = 0, failSecondMoveAt = 0;
static unsigned throwMoveAt = 0, exhaustMemoryAfterMove = 0;
static PCWSTR collisionTarget = nullptr;
static PCWSTR redirectedPath = nullptr;
static PCWSTR failDeletePath = nullptr, replaceOnDeleteFailure = nullptr;
static PCWSTR fileToChange = nullptr, changeAfterTarget = nullptr;
static PCWSTR rejectedDestination = nullptr;
static std::function<void()> beforeRejection;
static bool inspectEnvStage = false;
static std::wstring stagedDacl;
enum class EnvReplaceFault { None, Partial, PartialUnknown, Unknown };
static EnvReplaceFault envReplaceFault = EnvReplaceFault::None;
static bool mismatchBackupId = false;
static unsigned deniedEnvRenames = 0;
static std::wstring envBackupPath, envStagePath;
static std::wstring FileDacl(PCWSTR path) {
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (GetNamedSecurityInfoW(path, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
        nullptr, nullptr, nullptr, nullptr, &descriptor)) return {};
    native::LocalPtr<void> ownDescriptor(descriptor);
    PWSTR text = nullptr;
    if (!ConvertSecurityDescriptorToStringSecurityDescriptorW(descriptor, SDDL_REVISION_1,
        DACL_SECURITY_INFORMATION, &text, nullptr)) return {};
    native::LocalPtr<wchar_t> ownText(text);
    return text;
}
struct ShellNotice {
    LONG event;
    UINT flags;
    wchar_t path[MAX_PATH];
    bool hasSecondItem;
    DWORD attributes;
    unsigned moves;
};
static ShellNotice shellNotices[16]{};
static size_t shellNoticeCount = 0;
// Never notify the real Shell from these tests. Fixed storage also works under OOM injection.
static void WINAPI TestNotify(LONG event, UINT flags, LPCVOID item1, LPCVOID item2) noexcept {
    if (shellNoticeCount < _countof(shellNotices)) {
        auto& notice = shellNotices[shellNoticeCount];
        notice.event = event; notice.flags = flags; notice.hasSecondItem = item2 != nullptr;
        notice.path[0] = L'\0';
        if (item1 && (flags & SHCNF_TYPE) == SHCNF_PATHW)
            wcsncpy_s(notice.path, static_cast<PCWSTR>(item1), _TRUNCATE);
        notice.attributes = GetFileAttributesW(notice.path);
        notice.moves = moveCalls;
    }
    ++shellNoticeCount;
}
static bool NoticeIs(size_t index, LONG event, const std::wstring& path) {
    if (index >= shellNoticeCount || index >= _countof(shellNotices)) return false;
    const auto& notice = shellNotices[index];
    return notice.event == event && notice.flags == (SHCNF_PATHW | SHCNF_FLUSHNOWAIT)
        && !notice.hasSecondItem && path == notice.path && notice.moves == moveCalls;
}
static void ReplaceFixture(PCWSTR path) {
    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) throw std::bad_alloc();
    DWORD written = 0;
    const BOOL ok = WriteFile(h, "foreign", 7, &written, nullptr); CloseHandle(h);
    if (!ok || written != 7) throw std::bad_alloc();
}
namespace automation {
static void TestRemoveUnchangedFile(const std::wstring& path, std::string_view expected, const FileRevision* revision = nullptr) {
    if (failDeletePath && !_wcsicmp(path.c_str(), failDeletePath)) {
        if (replaceOnDeleteFailure) { ReplaceFixture(replaceOnDeleteFailure); replaceOnDeleteFailure = nullptr; }
        throw IoError(ERROR_ACCESS_DENIED);
    }
    RemoveUnchangedFile(path, expected, revision);
}
static DWORD TestCheckPlainPath(const std::wstring& path) {
    if (redirectedPath && SamePath(path, redirectedPath)) throw Invalid("redirected-path");
    return CheckPlainPath(path);
}
}
static bool AllowFileCommit() {
    if (++moveCalls == failMoveAt || moveCalls == failSecondMoveAt) { SetLastError(ERROR_ACCESS_DENIED); return FALSE; }
    if (moveCalls == throwMoveAt) throw std::bad_alloc();
    return true;
}
static BOOL WINAPI TestMove(PCWSTR from, PCWSTR to, DWORD flags) {
    if (!AllowFileCommit()) return FALSE;
    if (rejectedDestination && !_wcsicmp(to, rejectedDestination)) {
        rejectedDestination = nullptr;
        if (beforeRejection) beforeRejection();
        SetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }
    if (collisionTarget && !_wcsicmp(to, collisionTarget)) {
        collisionTarget = nullptr;
        HANDLE h = CreateFileW(to, GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) return FALSE;
        DWORD written = 0;
        BOOL ok = WriteFile(h, "foreign", 7, &written, nullptr);
        CloseHandle(h);
        if (!ok || written != 7) return FALSE;
    }
    const BOOL moved = MoveFileExW(from, to, flags);
    if (moved && fileToChange && !_wcsicmp(to, changeAfterTarget)) {
        ReplaceFixture(fileToChange); fileToChange = nullptr;
    }
    if (moved && moveCalls == exhaustMemoryAfterMove) memory_fault::remaining = 0;
    return moved;
}
static BOOL WINAPI TestReplace(PCWSTR to, PCWSTR from, PCWSTR backup, DWORD flags, LPVOID exclude, LPVOID reserved) {
    if (!AllowFileCommit()) return FALSE;
    if (inspectEnvStage) stagedDacl = FileDacl(from);
    if (envReplaceFault != EnvReplaceFault::None || deniedEnvRenames) {
        envBackupPath = backup;
        envStagePath = from;
    }
    if (envReplaceFault == EnvReplaceFault::Partial || envReplaceFault == EnvReplaceFault::PartialUnknown) {
        // Return the layout documented for partial replacement using only the isolated fixture.
        if (!MoveFileW(to, backup)) return FALSE;
        mismatchBackupId = envReplaceFault == EnvReplaceFault::PartialUnknown;
        SetLastError(ERROR_UNABLE_TO_MOVE_REPLACEMENT_2);
        return FALSE;
    }
    const BOOL replaced = ReplaceFileW(to, from, backup, flags, exclude, reserved);
    mismatchBackupId = replaced && envReplaceFault == EnvReplaceFault::Unknown;
    return replaced;
}
static BOOL WINAPI TestSetInfo(HANDLE file, FILE_INFO_BY_HANDLE_CLASS kind, LPVOID data, DWORD size) {
    if (kind == FileRenameInfo) {
        if (!AllowFileCommit()) return FALSE;
        const auto& name = *static_cast<FILE_RENAME_INFO*>(data);
        const std::wstring_view target(name.FileName, name.FileNameLength / sizeof(wchar_t));
        if (deniedEnvRenames && target.size() >= 5 && target.substr(target.size() - 5) == L"\\.env") {
            --deniedEnvRenames;
            SetLastError(ERROR_ACCESS_DENIED);
            return FALSE;
        }
    }
    return SetFileInformationByHandle(file, kind, data, size);
}
static BOOL WINAPI TestGetInfo(HANDLE file, FILE_INFO_BY_HANDLE_CLASS kind, LPVOID data, DWORD size) {
    const BOOL ok = GetFileInformationByHandleEx(file, kind, data, size);
    if (ok && kind == FileIdInfo && mismatchBackupId) {
        static_cast<FILE_ID_INFO*>(data)->FileId.Identifier[0] ^= 1;
        mismatchBackupId = false;
    }
    return ok;
}
namespace folder_fixture {
enum : unsigned { Local = 1, Profile = 2, Startup = 4, Desktop = 8 };
static unsigned requested = 0, denied = 0;
static HRESULT WINAPI Lookup(REFKNOWNFOLDERID id, DWORD flags, HANDLE user, PWSTR* path) {
    *path = nullptr;
    if (flags || user) return E_INVALIDARG;
    const unsigned bit = id == FOLDERID_LocalAppData ? Local : id == FOLDERID_Profile ? Profile :
        id == FOLDERID_Startup ? Startup : id == FOLDERID_Desktop ? Desktop : 0;
    if (!bit || (requested & bit)) return E_UNEXPECTED;
    requested |= bit;
    if (denied & bit) return E_ACCESSDENIED;
    const PCWSTR folder = bit == Local ? L"C:\\Test User\\本地\\" : bit == Profile ? L"D:\\User Profile" :
        bit == Startup ? L"E:\\Startup" : L"F:\\Desktop";
    const auto bytes = (wcslen(folder) + 1) * sizeof(wchar_t);
    *path = static_cast<PWSTR>(CoTaskMemAlloc(bytes));
    if (!*path) return E_OUTOFMEMORY;
    CopyMemory(*path, folder, bytes);
    return S_OK;
}
}
#define MoveFileExW TestMove
#define ReplaceFileW TestReplace
#define SetFileInformationByHandle TestSetInfo
#define GetFileInformationByHandleEx TestGetInfo
#define RemoveUnchangedFile TestRemoveUnchangedFile
#define CheckPlainPath TestCheckPlainPath
#define SHChangeNotify TestNotify
#define SHGetKnownFolderPath folder_fixture::Lookup
#include "../src/SetupCore.cpp"
#undef SHGetKnownFolderPath
#undef SHChangeNotify
#undef CheckPlainPath
#undef MoveFileExW
#undef ReplaceFileW
#undef SetFileInformationByHandle
#undef GetFileInformationByHandleEx
#undef RemoveUnchangedFile
#include "../src/SetupResources.h"
#include "../src/AppVersion.h"
#include "../src/CodexEnv.h"

#define REQUIRE(condition) do { if (!(condition)) { printf("FAIL at line %d: %s\n", __LINE__, #condition); return 20; } } while (0)
static int RepairPathTests() {
    using namespace folder_fixture;
    setup::Paths full;
    requested = denied = 0;
    REQUIRE(setup::GetPaths(full) && requested == (Local | Profile | Startup | Desktop));
    REQUIRE(!full.startupLink.empty() && !full.desktopLink.empty());
    auto repair = full;
    requested = 0;
    denied = Startup | Desktop;
    REQUIRE(setup::GetRepairPaths(repair) && requested == (Local | Profile));
    // The exact same settingsLink is the per-user deployment writer lock key.
    REQUIRE(repair.defaultDirectory == full.defaultDirectory && repair.settingsLink == full.settingsLink);
    REQUIRE(repair.settingsLink == L"C:\\Test User\\本地\\ChatGPTProxyLauncher\\Launcher settings.lnk");
    REQUIRE(repair.codexEnvFile == full.codexEnvFile && repair.codexEnvFile == L"D:\\User Profile\\.codex\\.env");
    REQUIRE(repair.startupLink.empty() && repair.legacyStartupLink.empty() &&
        repair.desktopLink.empty() && repair.legacyDesktopLink.empty());
    requested = 0;
    REQUIRE(!setup::GetPaths(full) && requested == (Local | Startup));
    requested = 0;
    denied = Profile;
    REQUIRE(setup::GetRepairPaths(repair) && repair.codexEnvFile.empty() && requested == (Local | Profile));
    requested = 0;
    denied = Local;
    REQUIRE(!setup::GetRepairPaths(repair) && requested == Local && repair.settingsLink.empty());
    requested = denied = 0;
    puts("PASS offline repair paths: shared writer identity, no Startup or Desktop lookup, folder failures");
    return 0;
}
// Compare observable arguments using Windows' parser, not private tokenizer structures.
static bool DecodeArguments(const std::wstring& text, std::vector<std::wstring>& values) {
    int count = 0;
    struct Arguments {
        LPWSTR* value;
        ~Arguments() { if (value) LocalFree(value); }
    } args{CommandLineToArgvW((L"program " + text).c_str(), &count)};
    if (!args.value || count < 1) return false;
    values.assign(args.value + 1, args.value + count);
    return true;
}
static int DesktopNotificationTests(const std::wstring& root, setup::Payload payload) {
    using namespace setup;
    const auto base = Join(root, L"desktop-notifications");
    const auto desktop = Join(base, L"redirected\\桌面 Desktop");
    Paths paths{base, Join(base, L"startup.lnk"), Join(base, L"settings.lnk"), Join(desktop, LinkName), {}};
    Options options; options.directory = base; options.startup = options.proxy = options.codexEnv = false;
    options.desktop = true;
    std::wstring target;
    shellNoticeCount = 0;
    REQUIRE(Preflight(paths, options, payload) && shellNoticeCount == 0);
    REQUIRE(!Exists(paths.desktopLink));

    // A failed final rename has no desktop change to publish.
    moveCalls = 0; failMoveAt = 3;
    const auto failed = Apply(paths, options, payload, target);
    failMoveAt = 0;
    REQUIRE(!failed && failed.commit == CommitState::RolledBack && shellNoticeCount == 0);
    REQUIRE(!Exists(paths.desktopLink));

    REQUIRE(Apply(paths, options, payload, target));
    REQUIRE(shellNoticeCount == 2 && NoticeIs(0, SHCNE_CREATE, paths.desktopLink) && NoticeIs(1, SHCNE_UPDATEDIR, desktop));
    REQUIRE(shellNotices[0].attributes != INVALID_FILE_ATTRIBUTES);
    REQUIRE(!(shellNotices[0].attributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_DIRECTORY)));
    Link link;
    REQUIRE(ReadLink(paths.desktopLink, link) && link.target == target && link.description == Marker);
    // Only the internal settings record has a fixed absolute path. The links
    // users open must retain the Shell's normal known-folder behavior.
    const auto fixed = [](const std::wstring& path) {
        Microsoft::WRL::ComPtr<IShellLinkW> shortcut;
        Microsoft::WRL::ComPtr<IPersistFile> file;
        Microsoft::WRL::ComPtr<IShellLinkDataList> data;
        DWORD flags = 0;
        if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&shortcut))) ||
            FAILED(shortcut.As(&file)) || FAILED(file->Load(path.c_str(), STGM_READ)) ||
            FAILED(shortcut.As(&data)) || FAILED(data->GetFlags(&flags))) return -1;
        return int((flags & SLDF_DISABLE_KNOWNFOLDER_RELATIVE_TRACKING) != 0);
    };
    REQUIRE(fixed(paths.settingsLink) == 1 && fixed(paths.desktopLink) == 0);

    shellNoticeCount = 0;
    Loaded loaded;
    REQUIRE(Load(paths, loaded) && Preflight(paths, options, payload) && shellNoticeCount == 0);
    options.extra = L"--title=\"中文 空格\"";
    REQUIRE(Apply(paths, options, payload, target));
    REQUIRE(shellNoticeCount == 2 && NoticeIs(0, SHCNE_UPDATEITEM, paths.desktopLink) && NoticeIs(1, SHCNE_UPDATEDIR, desktop));
    std::wstring arguments;
    REQUIRE(BuildArguments(options, arguments) && ReadLink(paths.desktopLink, link) && link.arguments == arguments);
    options.startup = true;
    REQUIRE(Apply(paths, options, payload, target) && fixed(paths.startupLink) == 0);
    REQUIRE(ReadLink(paths.settingsLink, link) && link.arguments == arguments && link.target == target);

    shellNoticeCount = 0;
    options.desktop = false;
    REQUIRE(Apply(paths, options, payload, target));
    REQUIRE(shellNoticeCount == 2 && NoticeIs(0, SHCNE_DELETE, paths.desktopLink) && NoticeIs(1, SHCNE_UPDATEDIR, desktop));
    REQUIRE(shellNotices[0].attributes == INVALID_FILE_ATTRIBUTES && !Exists(paths.desktopLink));
    shellNoticeCount = 0;
    REQUIRE(Apply(paths, options, payload, target) && shellNoticeCount == 0);
    puts("PASS desktop Shell notifications: final committed paths, create/update/delete, redirected Unicode folders, visible attributes and read-only/no-change silence");
    return 0;
}
static int ShortcutMigrationTests(const std::wstring& root, setup::Payload payload) {
    using namespace setup;
    REQUIRE(std::wstring(LinkName) == L"ChatGPT Launcher.lnk");
    for (int scenario = 0; scenario <= 10; ++scenario) {
        const auto base = Join(root, L"rename-" + std::to_wstring(scenario));
        Paths paths{base, Join(Join(base, L"Startup"), LinkName), Join(base, L"settings.lnk"),
            Join(Join(base, L"桌面 Desktop"), LinkName), {}};
        paths.legacyStartupLink = Join(Parent(paths.startupLink), LegacyLinkName);
        paths.legacyDesktopLink = Join(Parent(paths.desktopLink), LegacyLinkName);
        Paths old = paths; old.startupLink = paths.legacyStartupLink; old.desktopLink = paths.legacyDesktopLink;
        old.legacyStartupLink.clear(); old.legacyDesktopLink.clear();
        Options options; options.directory = base; options.startup = options.desktop = options.proxy = true;
        options.codexEnv = false; options.port = L"12345"; options.extra = L"--title=\"中文 空格\" \"\"";
        std::wstring target, arguments;
        REQUIRE(Apply(old, options, payload, target) && BuildArguments(options, arguments));
        Loaded loaded;
        REQUIRE(Load(paths, loaded) && loaded.options.startup && loaded.options.desktop && loaded.options.port == options.port);
        std::vector<std::wstring> restoredArgs, originalArgs;
        REQUIRE(DecodeArguments(loaded.options.extra, restoredArgs) && DecodeArguments(options.extra, originalArgs) && restoredArgs == originalArgs);
        Snapshot startup, desktop, settings, current;
        REQUIRE(ReadFileBytes(old.startupLink, startup) && ReadFileBytes(old.desktopLink, desktop)
            && ReadFileBytes(old.settingsLink, settings));
        shellNoticeCount = 0;
        REQUIRE(Preflight(paths, options, payload) && shellNoticeCount == 0);
        REQUIRE(!Exists(paths.startupLink) && !Exists(paths.desktopLink) && Exists(old.startupLink) && Exists(old.desktopLink));
        if (scenario == 1) options.startup = options.desktop = false;
        if (scenario == 2) {
            REQUIRE(WriteLink(paths.startupLink, {target, L"", base, L"foreign"}));
            const auto conflict = Apply(paths, options, payload, target);
            REQUIRE(!conflict && conflict.conflictDirectory == Parent(paths.startupLink));
            REQUIRE(ReadFileBytes(old.startupLink, current) && current.data == startup.data);
            continue;
        }
        if (scenario == 3 || scenario == 10) {
            const Link other{Join(base, L"Other.exe"), L"", base, scenario == 3 ? L"foreign" : Marker};
            REQUIRE(WriteLink(old.startupLink, other) && WriteLink(old.desktopLink, other));
            REQUIRE(ReadFileBytes(old.startupLink, startup) && ReadFileBytes(old.desktopLink, desktop));
        }
        if (scenario == 4 || scenario == 7) failDeletePath = old.desktopLink.c_str();
        if (scenario == 7) replaceOnDeleteFailure = old.startupLink.c_str();
        if (scenario == 5) { options.directory = Join(base, L"new-target"); moveCalls = 0; failMoveAt = 5; }
        if (scenario == 6) { fileToChange = old.startupLink.c_str(); changeAfterTarget = paths.desktopLink.c_str(); }
        if (scenario == 8) {
            redirectedPath = old.startupLink.c_str();
            REQUIRE(!Preflight(paths, options, payload)); redirectedPath = nullptr;
            REQUIRE(ReadFileBytes(old.startupLink, current) && current.data == startup.data);
            continue;
        }
        if (scenario == 9) {
            const std::wstring preferred = L"--proxy-server=http://127.0.0.1:12346";
            REQUIRE(WriteLink(paths.startupLink, {target, preferred, base, Marker}));
            REQUIRE(Load(paths, loaded) && loaded.options.port == L"12346");
            options = loaded.options; options.codexEnv = false;
        }
        shellNoticeCount = 0;
        const auto saved = Apply(paths, options, payload, target);
        failDeletePath = replaceOnDeleteFailure = fileToChange = changeAfterTarget = nullptr; failMoveAt = 0;
        if (scenario >= 4 && scenario <= 7) {
            REQUIRE(!saved && saved.commit == (scenario == 7 ? CommitState::Incomplete : CommitState::RolledBack));
            REQUIRE(shellNoticeCount == 1 && NoticeIs(0, SHCNE_UPDATEDIR, Parent(paths.desktopLink)));
            REQUIRE(ReadFileBytes(old.startupLink, current) && current.exists);
            REQUIRE((scenario == 6 || scenario == 7) ? current.data == std::vector<BYTE>({'f','o','r','e','i','g','n'}) : current.data == startup.data);
            REQUIRE(ReadFileBytes(old.desktopLink, current) && current.data == desktop.data);
            REQUIRE(ReadFileBytes(old.settingsLink, current) && current.data == settings.data);
            REQUIRE(!Exists(paths.startupLink) && !Exists(paths.desktopLink));
        } else {
            REQUIRE(saved && Load(paths, loaded) && loaded.options.startup == options.startup && loaded.options.desktop == options.desktop);
            if (scenario == 1) {
                REQUIRE(shellNoticeCount == 2 && NoticeIs(0, SHCNE_DELETE, old.desktopLink));
            } else if (scenario == 3 || scenario == 10) {
                REQUIRE(shellNoticeCount == 2 && NoticeIs(0, SHCNE_CREATE, paths.desktopLink));
            } else {
                REQUIRE(shellNoticeCount == 3 && NoticeIs(0, SHCNE_CREATE, paths.desktopLink) && NoticeIs(1, SHCNE_DELETE, old.desktopLink));
            }
            REQUIRE(NoticeIs(shellNoticeCount - 1, SHCNE_UPDATEDIR, Parent(paths.desktopLink)));
            if (scenario == 3 || scenario == 10) {
                REQUIRE(ReadFileBytes(old.startupLink, current) && current.data == startup.data);
                REQUIRE(ReadFileBytes(old.desktopLink, current) && current.data == desktop.data);
            } else REQUIRE(!Exists(old.startupLink) && !Exists(old.desktopLink));
            if (options.startup) { Link link; REQUIRE(ReadLink(paths.startupLink, link) && link.target == target && link.description == Marker); }
        }
    }
    puts("PASS shortcut rename: legacy choices/arguments, current-name priority, opt-out, ownership, conflicts, concurrent edits and complete/incomplete rollback");
    return 0;
}
static int ShortcutRemovalTests(const std::wstring& root, setup::Payload payload) {
    using namespace setup;
    const std::vector<BYTE> foreign{'f','o','r','e','i','g','n'};
    for (unsigned scenario = 0; scenario != 4; ++scenario) {
        const auto base = Join(root, L"remove-" + std::to_wstring(scenario));
        Paths paths{base, Join(base, L"startup.lnk"), Join(base, L"settings.lnk"), Join(base, L"desktop.lnk"), {}};
        Options options; options.directory = base; options.startup = options.desktop = true;
        options.proxy = options.codexEnv = false;
        std::wstring target;
        REQUIRE(Apply(paths, options, payload, target));
        Snapshot startup, desktop, settings, current;
        REQUIRE(ReadFileBytes(paths.startupLink, startup) && ReadFileBytes(paths.desktopLink, desktop)
            && ReadFileBytes(paths.settingsLink, settings));
        options.startup = options.desktop = false;
        const auto& changed = scenario == 0 || scenario == 2 ? paths.startupLink : paths.desktopLink;
        if (scenario < 2) {
            fileToChange = changed.c_str(); changeAfterTarget = paths.settingsLink.c_str();
        } else {
            if (scenario == 3) {
                paths.legacyDesktopLink = Join(base, L"legacy-desktop.lnk");
                REQUIRE(WriteLink(paths.legacyDesktopLink, {target, L"", base, Marker}));
            }
            failDeletePath = scenario == 2 ? paths.desktopLink.c_str() : paths.legacyDesktopLink.c_str();
            replaceOnDeleteFailure = changed.c_str();
        }
        const auto saved = Apply(paths, options, payload, target);
        failDeletePath = replaceOnDeleteFailure = fileToChange = changeAfterTarget = nullptr;
        REQUIRE(!saved && saved.commit == (scenario < 2 ? CommitState::RolledBack : CommitState::Incomplete));
        REQUIRE(saved.code == static_cast<DWORD>(scenario < 2 ? ERROR_RETRY : ERROR_ACCESS_DENIED));
        REQUIRE(ReadFileBytes(changed, current) && current.exists && current.data == foreign);
        const bool changedStartup = scenario == 0 || scenario == 2;
        REQUIRE(ReadFileBytes(changedStartup ? paths.desktopLink : paths.startupLink, current)
            && current.data == (changedStartup ? desktop.data : startup.data));
        REQUIRE(ReadFileBytes(paths.settingsLink, current) && current.data == settings.data);
    }
    puts("PASS shortcut removal: concurrent edits stop removal; rollback restores removed links without overwriting new files");
    return 0;
}
static int EnvTests() {
    using namespace setup;
    Options options; options.proxy = true; options.port = L"12345";
    std::vector<BYTE> merged, again;
    REQUIRE(MergeCodexEnv({}, options, merged));
    const std::string expected = "all_proxy=http://127.0.0.1:12345\r\nALL_PROXY=http://127.0.0.1:12345\r\nHTTP_PROXY=http://127.0.0.1:12345\r\nHTTPS_PROXY=http://127.0.0.1:12345\r\n";
    REQUIRE(std::string(merged.begin(), merged.end()) == expected);
    REQUIRE(MergeCodexEnv(merged, options, again) && again == merged);
    const std::string reset = "# desktop\nKEEP=1\nHTTP_PROXY=\n";
    REQUIRE(MergeCodexEnv({reset.begin(),reset.end()},options,again,true));
    REQUIRE(std::string(again.begin(),again.end()).find("# desktop\nKEEP=1\nHTTP_PROXY=http://127.0.0.1:12345\n")==0);
    REQUIRE(MergeCodexEnv(again,options,merged,true) && again==merged);
    const std::string changed="HTTPS_PROXY=http://127.0.0.1:9999\n";
    REQUIRE(!MergeCodexEnv({changed.begin(),changed.end()},options,merged,true) && again==merged);
    const std::string old = "\xef\xbb\xbf# keep comment\nOTHER=value\nTEXT=\"first\nHTTP_PROXY=literal\nlast\"\n export ALL_PROXY = 'http://old:1'  # keep inline\nHTTP_PROXY=http://old:1\nHTTP_PROXY=http://old:2\nexport\thttps_proxy=http://old:3\nTAIL=中文";
    options.protocol = L"socks5"; options.host = L"[::1]";
    REQUIRE(MergeCodexEnv({old.begin(), old.end()}, options, merged));
    const std::string text(merged.begin(), merged.end());
    REQUIRE(text.find("\xef\xbb\xbf# keep comment\nOTHER=value\nTEXT=\"first\nHTTP_PROXY=literal\nlast\"\n") == 0);
    REQUIRE(text.find(" export ALL_PROXY =socks5://[::1]:12345  # keep inline\n") != std::string::npos);
    REQUIRE(text.find("old:") == std::string::npos && text.find("TAIL=中文\n") != std::string::npos);
    REQUIRE(text.find("export\thttps_proxy=socks5://[::1]:12345\n") != std::string::npos);
    REQUIRE(text.find("HTTPS_PROXY=socks5://[::1]:12345\n") != std::string::npos);
    REQUIRE(text.find('\r') == std::string::npos);
    REQUIRE(MergeCodexEnv(merged, options, again) && again == merged);
    options.protocol = L"https"; options.host = L"proxy.example.com";
    REQUIRE(MergeCodexEnv({}, options, merged));
    REQUIRE(std::string(merged.begin(), merged.end()).find("https://proxy.example.com:12345") != std::string::npos);
    const auto beforeFailure = merged;
    REQUIRE(!MergeCodexEnv({0xff, 0xfe, 0, 0}, options, merged));
    REQUIRE(merged == beforeFailure);
    const std::string broken = "TEXT=\"unterminated";
    REQUIRE(!MergeCodexEnv({broken.begin(), broken.end()}, options, merged));
    const std::string multilineProxy = "HTTP_PROXY=\"first\nlast\"";
    REQUIRE(!MergeCodexEnv({multilineProxy.begin(), multilineProxy.end()}, options, merged));
    // A bare CR must not cause the following unrelated variable to be swallowed as a proxy value.
    const std::string bareCr = "HTTP_PROXY=old\rKEEP=value\r";
    REQUIRE(!MergeCodexEnv({bareCr.begin(), bareCr.end()}, options, merged));
    REQUIRE(!MergeCodexEnv(std::vector<BYTE>(1024 * 1024 + 1, 'a'), options, merged));
    // Filling missing keys and expanding existing ones must not create an
    // oversized file that a subsequent save can no longer read.
    const auto limit = 1024u * 1024u;
    std::string exact = "#" + std::string(limit - beforeFailure.size() - 3, 'x') + "\r\n";
    REQUIRE(MergeCodexEnv({exact.begin(), exact.end()}, options, again) && again.size() == limit);
    REQUIRE(MergeCodexEnv(again, options, merged) && merged == again);
    exact.insert(1, 1, 'x');
    REQUIRE(MergeCodexEnv({exact.begin(), exact.end()}, options, merged).code == ERROR_FILE_TOO_LARGE);
    const std::string grow = "#" + std::string(limit - 18, 'x') + "\r\nHTTP_PROXY=x\r\n";
    REQUIRE(MergeCodexEnv({grow.begin(), grow.end()}, options, merged).code == ERROR_FILE_TOO_LARGE);
    REQUIRE(merged == again);
    options.host = L"bad${VALUE}";
    REQUIRE(!MergeCodexEnv({}, options, merged));
    puts("PASS Codex env generation, UTF-8/BOM, multiline preservation, duplicate keys, idempotence and protocol selection");
    return 0;
}
static int ParameterTests() {
    using namespace setup;
    Options options;
    std::wstring args, directory;
    REQUIRE(BuildArguments(options, args) && args.empty());
    options.proxy = true; options.port = L"7897"; options.silent = true;
    options.bypass = L"localhost;*.example.com";
    options.extra = L"--label=\"中文 空格\"  \"\" --literal=\"& | > %PATH%\"";
    REQUIRE(BuildArguments(options, args));
    REQUIRE(args == L"--proxy-server=http://127.0.0.1:7897 --no-startup-window --proxy-bypass-list=localhost;*.example.com --label=\"中文 空格\"  \"\" --literal=\"& | > %PATH%\"");
    Options parsed;
    REQUIRE(ParseArguments(args, parsed));
    REQUIRE(parsed.proxy && parsed.silent && parsed.protocol == L"http" && parsed.port == L"7897");
    REQUIRE(parsed.bypass == options.bypass);
    REQUIRE(parsed.extra == options.extra);
    std::vector<std::wstring> originalTokens, restoredTokens;
    REQUIRE(DecodeArguments(args, originalTokens));
    REQUIRE(BuildArguments(parsed, args));
    REQUIRE(DecodeArguments(args, restoredTokens));
    REQUIRE(originalTokens == restoredTokens);
    const std::wstring legacyArgs = args;
    REQUIRE(parsed.cloudCodex);
    for (const auto fallback : {launch::Fallback::AppId, launch::Fallback::Direct, launch::Fallback::Stop}) {
        for (const bool cloud : {false,true}) {
            Options saved = options;
            saved.fallback = fallback; saved.cloudCodex = cloud;
            REQUIRE(BuildArguments(saved, args) && ParseArguments(args, parsed));
            REQUIRE(parsed.fallback == fallback && parsed.cloudCodex == cloud && parsed.extra == options.extra);
            if (fallback == launch::Fallback::Stop) REQUIRE(args.find(launch::Prefix) == args.npos);
            else REQUIRE(args.find(std::wstring(launch::Prefix) + launch::Name(fallback) + L" ") == 0);
            std::wstring again;
            REQUIRE(BuildArguments(parsed, again) && again == args);
        }
    }
    parsed.fallback = launch::Fallback::AppId;
    REQUIRE(ParseArguments(legacyArgs, parsed) && parsed.fallback == launch::Fallback::Stop);
    REQUIRE(ParseArguments(L"--launcher-fallback=stop " + legacyArgs, parsed) && parsed.fallback == launch::Fallback::Stop);
    Options reserved;
    reserved.extra = L"\"--launcher-fallback=direct\"";
    REQUIRE(!BuildArguments(reserved, args));
    reserved.extra = L"-- --launcher-fallback=stop";
    REQUIRE(BuildArguments(reserved, args) && ParseArguments(args, parsed) && parsed.extra == reserved.extra);
    options.cloudCodex = false;
    REQUIRE(BuildArguments(options, args) && args == L"--launcher-no-cloud-proxy " + legacyArgs);
    REQUIRE(ParseArguments(args, parsed) && !parsed.cloudCodex && parsed.extra == options.extra);
    REQUIRE(BuildArguments(parsed, args) && args == L"--launcher-no-cloud-proxy " + legacyArgs);
    REQUIRE(ParseArguments(legacyArgs, parsed) && parsed.cloudCodex);
    REQUIRE(BuildArguments(parsed, args) && args == legacyArgs);
    for (const auto useProxy : {false, true}) {
        Options off;
        off.cloudCodex = false; off.proxy = useProxy; off.protocol = L"socks5"; off.port = L"1080";
        REQUIRE(BuildArguments(off, args) && ParseArguments(args, parsed));
        REQUIRE(!parsed.cloudCodex && parsed.proxy == useProxy);
    }
    for (const std::wstring& sample : { L"", L"plain", L"two words", L"中文 引号\"尾部\\", L"\\\"", L"\"\"", L"ends with \\\\" }) {
        int count = 0;
        LPWSTR* argv = CommandLineToArgvW((L"stub " + QuoteArgument(sample)).c_str(), &count);
        REQUIRE(argv && count == 2);
        const bool matches = sample == argv[1]; LocalFree(argv); REQUIRE(matches);
    }
    unsigned seed = 7;
    const std::wstring alphabet = L"a b\\\"\t中";
    for (int i = 0; i < 500; ++i) {
        std::wstring sample;
        for (int n = 0; n < i % 31; ++n) { seed = seed * 1664525u + 1013904223u; sample += alphabet[seed % alphabet.size()]; }
        std::vector<std::wstring> tokens;
        REQUIRE(DecodeArguments(QuoteArgument(sample), tokens));
        REQUIRE(tokens.size() == 1 && tokens[0] == sample);
        Options original, roundTrip;
        original.extra = L"--note=" + QuoteArgument(sample) + L"  \"\"";
        std::wstring encoded, restored;
        REQUIRE(BuildArguments(original, encoded) && ParseArguments(encoded, roundTrip));
        REQUIRE(BuildArguments(roundTrip, restored) && restored == encoded);
    }
    options = {}; options.proxy = true;
    for (const auto& bad : { L"", L"0", L"65536", L"123456", L"abc", L"80 80" }) {
        options.port = bad; REQUIRE(!BuildArguments(options, args));
    }
    options.port = L"65535"; REQUIRE(BuildArguments(options, args));
    options.host = L"[::1]"; options.protocol = L"socks5"; REQUIRE(BuildArguments(options, args));
    REQUIRE(ParseArguments(args, parsed) && parsed.host == L"[::1]" && parsed.protocol == L"socks5");
    options.host = L"http://example.com"; REQUIRE(!BuildArguments(options, args));
    options = {}; options.extra = std::wstring(MaxArguments, L'x'); REQUIRE(BuildArguments(options, args));
    options.extra += L'x'; REQUIRE(!BuildArguments(options, args));
    for (const auto& bad : { L"--launcher-check", L"--test=\"unfinished", L"one\ntwo", L"--no-startup-window --no-startup-window" }) {
        options.extra = bad; REQUIRE(!BuildArguments(options, args));
    }
    options.extra = L"--proxy-server=http://127.0.0.1:80"; options.proxy = true; options.port = L"81";
    REQUIRE(!BuildArguments(options, args));
    options = {}; options.extra = L"--launcher-check-extra"; REQUIRE(BuildArguments(options, args));
    options.extra = L"\"--launcher-check\""; REQUIRE(!BuildArguments(options, args));
    options.extra = L"\"--\" --launcher-check"; REQUIRE(BuildArguments(options, args));
    const std::wstring mixed = L"C:\\jobs\\plain\\\t\"\"\t\"中文\\\"尾\"";
    REQUIRE(ParseArguments(L"\"--no-startup-window\" " + mixed, parsed));
    REQUIRE(parsed.silent && parsed.extra == mixed);
    REQUIRE(ParseArguments(L"--unknown=\"中文 \\\"引号\\\"\" \"\"", parsed));
    REQUIRE(BuildArguments(parsed, args) && args == L"--unknown=\"中文 \\\"引号\\\"\" \"\"");
    REQUIRE(ParseArguments(L"--proxy-server=custom-route --no-startup-window", parsed));
    REQUIRE(!parsed.proxy && parsed.silent && parsed.extra == L"--proxy-server=custom-route");
    REQUIRE(ParseArguments(L"--proxy-bypass-list=\"\" -- --no-startup-window", parsed));
    REQUIRE(!parsed.silent);
    REQUIRE(BuildArguments(parsed, args) && args == L"--proxy-bypass-list=\"\" -- --no-startup-window");
    REQUIRE(ParseArguments(L"--proxy-server=http://127.0.0.1:80 --proxy-server=http://127.0.0.1:81", parsed));
    REQUIRE(!BuildArguments(parsed, args));
    REQUIRE(NormalizeDirectory(L"C:\\Launcher 中文\\", directory) && directory == L"C:\\Launcher 中文");
    REQUIRE(NormalizeDirectory(L"D:\\", directory) && directory == L"D:\\");
    for (const auto& bad : { L"relative", L"C:relative", L"\\\\server\\share", L"C:\\bad?name", L"C:\\NUL", L"C:\\folder.", L"C:\\folder " })
        REQUIRE(!NormalizeDirectory(bad, directory));
    REQUIRE(!NormalizeDirectory(L"C:\\" + std::wstring(250, L'x'), directory));
    printf("PASS parameter generation, import, quoting (500 randomized cases), validation and paths\n");
    return 0;
}

static int PayloadMemoryTests(const std::wstring& root, setup::Payload launcher) {
    using namespace setup;
    const auto folder = Join(root, L"payload-memory");
    const Paths paths{folder, Join(folder, L"startup.lnk"), Join(folder, L"settings.lnk"), Join(folder, L"desktop.lnk"), {}};
    Options options;
    options.directory = folder;
    options.startup = options.desktop = options.proxy = options.codexEnv = false;
    std::vector<BYTE> image(launcher.data, launcher.data + launcher.size);
    image.resize(4 * 1024 * 1024 + 37, 0x5a);
    const Payload payload{image.data(), image.size()};
    std::wstring target;
    size_t first, preview, repeated;
    {
        memory_fault::Scope count;
        REQUIRE(Apply(paths, options, payload, target));
        first = memory_fault::bytes;
    }
    {
        memory_fault::Scope count;
        REQUIRE(Preflight(paths, options, payload));
        preview = memory_fault::bytes;
    }
    {
        memory_fault::Scope count;
        REQUIRE(Apply(paths, options, payload, target));
        repeated = memory_fault::bytes;
    }
    printf("Payload heap requests: first=%zu preflight=%zu repeated=%zu for %zu bytes\n", first, preview, repeated, image.size());
    REQUIRE(first < image.size() / 2 && preview < image.size() / 2 && repeated < image.size() / 2);
    // Same size, mismatch in the final partial chunk. A later write fails after replacing the EXE.
    image.back() ^= 0xff;
    moveCalls = 0; failMoveAt = 2;
    const auto failed = Apply(paths, options, payload, target);
    failMoveAt = 0;
    REQUIRE(!failed && failed.commit == CommitState::RolledBack);
    const auto path = Join(folder, LauncherName);
    Snapshot restored;
    REQUIRE(ReadFileBytes(path, restored) && restored.exists);
    image.back() ^= 0xff;
    REQUIRE(restored.data == image);
    // Readback must detect the foreign write. The old version is no longer safe to restore over it.
    image.back() ^= 0xff;
    fileToChange = changeAfterTarget = path.c_str();
    const auto corrupt = Apply(paths, options, payload, target);
    fileToChange = changeAfterTarget = nullptr;
    REQUIRE(!corrupt && corrupt.code == ERROR_CRC && corrupt.commit == CommitState::Incomplete);
    REQUIRE(target.empty() && automation::ReadBytes(path) == "foreign");
    return 0;
}

static int EnvTransactionTests(const std::wstring& root, setup::Payload payload) {
    using namespace setup;
    std::wstring user;
    REQUIRE(automation::CurrentUserSid(user) == ERROR_SUCCESS);
    const auto acl = L"D:P(A;;FA;;;" + user + L")";
    PSECURITY_DESCRIPTOR raw = nullptr;
    REQUIRE(ConvertStringSecurityDescriptorToSecurityDescriptorW(acl.c_str(), SDDL_REVISION_1, &raw, nullptr));
    native::LocalPtr<void> descriptor(raw);
    enum Outcome { Save, Undo, Edited, Replaced, AttributesChanged, Locked, RestoreDenied, RecoveryDenied };
    for (bool existing : {false, true}) for (const auto outcome : {Save, Undo, Edited, Replaced, AttributesChanged,
        Locked, RestoreDenied, RecoveryDenied}) {
        if (!existing && (outcome == RestoreDenied || outcome == RecoveryDenied)) continue;
        const auto base = Join(root, L"env-transaction-" + std::to_wstring(existing) + std::to_wstring(outcome));
        REQUIRE(EnsureDirectory(base));
        Paths paths{base, Join(base, L"start.lnk"), Join(base, L"settings.lnk"), {}, Join(base, L".env")};
        Options options; options.directory = base; options.startup = options.desktop = false;
        options.proxy = options.codexEnv = true; options.port = L"12345";
        const auto& file = paths.codexEnvFile;
        const auto stream = file + L":fixture";
        const std::vector<BYTE> original{'#', 't', '\n'};
        std::wstring originalDacl;
        if (existing) {
            REQUIRE(WriteAtomic(file, original));
            REQUIRE(SetFileSecurityW(file.c_str(), PROTECTED_DACL_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, raw));
            originalDacl = FileDacl(file.c_str());
            REQUIRE(!originalDacl.empty() && originalDacl != FileDacl(paths.defaultDirectory.c_str()));
            REQUIRE(SetFileAttributesW(file.c_str(), FILE_ATTRIBUTE_HIDDEN));
            automation::Handle marker(CreateFileW(stream.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr));
            REQUIRE(marker); automation::WriteBytes(marker.value, "fixture");
        }
        const auto discovery = Join(base, L"discovery.json");
        if (outcome != Save) rejectedDestination = discovery.c_str();
        Snapshot foreign;
        bool updated = false;
        automation::Handle reader;
        beforeRejection = [&] {
            if (outcome == Edited) {
                automation::Handle editor(CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr));
                if (!editor) return;
                automation::WriteBytes(editor.value, "fixture edit");
                if (!SetEndOfFile(editor.value)) return;
            }
            if (outcome == Replaced) {
                const auto moved = Join(base, L"previous.env");
                if (!ReadFileBytes(file, foreign) || !MoveFileW(file.c_str(), moved.c_str())
                    || !WriteAtomic(file, foreign.data, false)) return;
            }
            if (outcome == AttributesChanged && !SetFileAttributesW(file.c_str(), FILE_ATTRIBUTE_NOT_CONTENT_INDEXED)) return;
            if (outcome == Locked) {
                reader.Reset(CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr));
                if (!reader) return;
            }
            if (outcome != Undo) updated = ReadFileBytes(file, foreign) && foreign.exists;
        };
        deniedEnvRenames = outcome == RestoreDenied ? 1 : outcome == RecoveryDenied ? 2 : 0;
        inspectEnvStage = existing;
        stagedDacl.clear();
        std::wstring target;
        const auto result = Apply(paths, options, payload, target, true);
        reader.Reset();
        REQUIRE(!deniedEnvRenames);
        inspectEnvStage = false; beforeRejection = {};
        REQUIRE(!rejectedDestination);
        if (existing) REQUIRE(stagedDacl == originalDacl);
        Snapshot after;
        REQUIRE(ReadFileBytes(file, after));
        if (outcome == Save || outcome == Undo) {
            REQUIRE(outcome == Save ? result && result.commit == CommitState::Committed
                : !result && result.commit == CommitState::RolledBack);
            REQUIRE(after.exists == (existing || outcome == Save));
            if (outcome == Undo && existing) REQUIRE(after.data == original);
            if (existing) {
                const auto currentDacl = FileDacl(file.c_str());
                REQUIRE(currentDacl.find(L"D:P") == 0 && currentDacl.substr(currentDacl.find(L'(')) == originalDacl.substr(originalDacl.find(L'(')));
                REQUIRE(GetFileAttributesW(file.c_str()) & FILE_ATTRIBUTE_HIDDEN);
                Snapshot marker; REQUIRE(ReadFileBytes(stream, marker) && Bytes(marker.data) == "fixture");
                if (outcome == Save) {
                    REQUIRE(SetFileAttributesW(file.c_str(), FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN));
                    options.port = L"12346";
                    const auto denied = Apply(paths, options, payload, target, true);
                    Snapshot unchanged;
                    REQUIRE(!denied && denied.code == ERROR_ACCESS_DENIED);
                    REQUIRE(ReadFileBytes(file, unchanged) && unchanged.data == after.data && FileDacl(file.c_str()) == currentDacl);
                }
            } else if (outcome == Save) REQUIRE(FileDacl(file.c_str()).find(L"D:P") == 0);
        } else {
            REQUIRE(!result && result.commit == CommitState::Incomplete && target.empty());
            REQUIRE(updated);
            if (outcome == RecoveryDenied) {
                Snapshot retained;
                REQUIRE(!after.exists && ReadFileBytes(envStagePath, retained) && retained.exists && retained.data == foreign.data);
                REQUIRE(result.message.find(envStagePath) != std::wstring::npos);
            } else REQUIRE(after.exists && after.data == foreign.data);
            if (outcome == AttributesChanged) REQUIRE(GetFileAttributesW(file.c_str()) & FILE_ATTRIBUTE_NOT_CONTENT_INDEXED);
            if (outcome == RestoreDenied || outcome == RecoveryDenied) {
                Snapshot saved;
                REQUIRE(ReadFileBytes(envBackupPath, saved) && saved.exists && saved.data == original);
                REQUIRE(FileDacl(envBackupPath.c_str()) == originalDacl);
                REQUIRE(result.message.find(envBackupPath) != std::wstring::npos);
            }
            REQUIRE(!Exists(paths.settingsLink) && !Exists(Join(base, LauncherName)));
        }
    }
    for (const auto fault : {EnvReplaceFault::Partial, EnvReplaceFault::PartialUnknown, EnvReplaceFault::Unknown}) {
        const auto base = Join(root, L"env-replace-fault-" + std::to_wstring(static_cast<int>(fault)));
        REQUIRE(EnsureDirectory(base));
        Paths paths{base, Join(base, L"start.lnk"), Join(base, L"settings.lnk"), {}, Join(base, L".env")};
        const std::vector<BYTE> original{'#', 't', '\n'};
        REQUIRE(WriteAtomic(paths.codexEnvFile, original));
        REQUIRE(SetFileSecurityW(paths.codexEnvFile.c_str(), PROTECTED_DACL_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, raw));
        const auto protectedAcl = FileDacl(paths.codexEnvFile.c_str());
        Options options; options.directory = base; options.startup = options.desktop = false;
        options.proxy = options.codexEnv = true; options.port = L"12345";
        envReplaceFault = fault;
        std::wstring target;
        const auto result = Apply(paths, options, payload, target, true);
        envReplaceFault = EnvReplaceFault::None;
        REQUIRE(!result && target.empty() && !mismatchBackupId);
        Snapshot published, backup, stage;
        REQUIRE(ReadFileBytes(paths.codexEnvFile, published));
        REQUIRE(ReadFileBytes(envBackupPath, backup) && ReadFileBytes(envStagePath, stage));
        if (fault == EnvReplaceFault::Partial) {
            REQUIRE(result.commit == CommitState::RolledBack);
            REQUIRE(published.exists && published.data == original && !backup.exists && !stage.exists);
            REQUIRE(FileDacl(paths.codexEnvFile.c_str()) == protectedAcl);
        } else {
            REQUIRE(result.commit == CommitState::Incomplete);
            REQUIRE(backup.exists && backup.data == original && FileDacl(envBackupPath.c_str()) == protectedAcl);
            REQUIRE(result.message.find(envBackupPath) != std::wstring::npos);
            if (fault == EnvReplaceFault::PartialUnknown) {
                REQUIRE(!published.exists && stage.exists && stage.data != original);
                REQUIRE(FileDacl(envStagePath.c_str()) == protectedAcl);
                REQUIRE(result.message.find(envStagePath) != std::wstring::npos);
            } else REQUIRE(published.exists && published.data != original && !stage.exists);
        }
    }
    puts("PASS isolated env: protected copies, verified backup identity, locked destination and recovery after failed restore");
    return 0;
}

static int IntegrationTests(PCWSTR rootArg, PCWSTR launcherArg, PCWSTR setupArg) {
    using namespace setup;
    Snapshot payloadBytes;
    REQUIRE(ReadFileBytes(launcherArg, payloadBytes) && payloadBytes.exists);
    HMODULE module = LoadLibraryExW(setupArg, nullptr, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    REQUIRE(module);
    HRSRC resource = FindResourceW(module, MAKEINTRESOURCEW(IDR_LAUNCHER), RT_RCDATA);
    REQUIRE(resource);
    HGLOBAL loadedResource = LoadResource(module, resource);
    const BYTE* data = static_cast<const BYTE*>(LockResource(loadedResource));
    REQUIRE(data && SizeofResource(module, resource) == payloadBytes.data.size());
    REQUIRE(memcmp(data, payloadBytes.data.data(), payloadBytes.data.size()) == 0);
    const auto embedded = EmbeddedPayload(module);
    REQUIRE(embedded.noticeData && embedded.noticeSize && embedded.size == payloadBytes.data.size());
    const std::vector<BYTE> helper(embedded.noticeData,embedded.noticeData+embedded.noticeSize);
    FreeLibrary(module);
    const Payload payload{ payloadBytes.data.data(), payloadBytes.data.size() };
    const std::wstring root = Join(rootArg, L"setup-tests-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    REQUIRE(EnsureDirectory(root));
    {
        const auto dir = Join(root,L"notice pair");
        REQUIRE(EnsureDirectory(dir));
        Paths paths{dir,Join(dir,L"start.lnk"),Join(dir,L"settings.lnk"),{},{}};
        Options options; options.directory = dir; options.startup = options.desktop = false;
        const auto exe = Join(dir,LauncherName), extra = Join(dir,notice::Program);
        const Payload pair{payload.data,payload.size,helper.data(),helper.size()};
        REQUIRE(Preflight(paths,options,pair));
        std::wstring target;
        moveCalls = 0; failMoveAt = 3;
        auto failed = Apply(paths,options,pair,target,true);
        failMoveAt = 0;
        REQUIRE(!failed && failed.commit == CommitState::RolledBack && target.empty());
        Snapshot state;
        REQUIRE(ReadFileBytes(exe,state) && !state.exists);
        REQUIRE(ReadFileBytes(extra,state) && !state.exists);
        auto wrong = helper; wrong.back() ^= 1;
        REQUIRE(!Apply(paths,options,{payload.data,payload.size,wrong.data(),wrong.size()},target,true));
        REQUIRE(ReadFileBytes(exe,state) && !state.exists);
        REQUIRE(ReadFileBytes(extra,state) && !state.exists);
        REQUIRE(Apply(paths,options,pair,target,true));
        REQUIRE(ReadFileBytes(extra,state) && state.exists && state.data == helper);
        REQUIRE(notice::MatchesInstalled(exe,helper.data(),helper.size()));
        REQUIRE(Apply(paths,options,pair,target,true));
        REQUIRE(WriteAtomic(extra,wrong));
        REQUIRE(!Preflight(paths,options,pair) && !Apply(paths,options,pair,target,true));
        REQUIRE(ReadFileBytes(extra,state) && state.exists && state.data == wrong);
        puts("PASS paired notice installation, digest, rollback and foreign file preservation");
    }
    for (const bool upgrade : {false, true}) {
        const auto folder = Join(root, upgrade ? L"upgrade-race" : L"install-race");
        REQUIRE(EnsureDirectory(folder));
        Paths paths{folder,Join(folder,L"startup.lnk"),Join(folder,L"settings.lnk"),{},{}};
        Options options;
        options.directory = folder;
        const auto exe = Join(folder, LauncherName), extra = Join(folder, notice::Program);
        const Payload pair{payload.data,payload.size,helper.data(),helper.size()};
        std::wstring destination;
        if (upgrade) {
            REQUIRE(Apply(paths,options,pair,destination,true));
            auto previous = payloadBytes.data;
            previous.push_back(1);
            REQUIRE(WriteAtomic(exe,previous));
        }
        const auto& changed = upgrade ? exe : extra;
        rejectedDestination = paths.settingsLink.c_str();
        beforeRejection = [&] { ReplaceFixture(changed.c_str()); };
        const auto failure = Apply(paths,options,pair,destination,true);
        beforeRejection = {};
        REQUIRE(!rejectedDestination && !failure && failure.commit == CommitState::Incomplete);
        REQUIRE(destination.empty() && automation::ReadBytes(changed) == "foreign");
        if (!upgrade) REQUIRE(!Exists(exe));
    }
    {
        const auto path = Join(root, L"late-update.exe");
        const std::vector<BYTE> original{1, 2, 3}, other{1, 2, 4};
        REQUIRE(WriteAtomic(path,other,false));
        const auto result = WriteAtomicBytes(path,payload.data,payload.size,true,Bytes(original));
        Snapshot after;
        REQUIRE(!result && result.code == ERROR_RETRY && ReadFileBytes(path,after) && after.data == other);
    }
    puts("PASS late replacement and rollback preserve concurrent edits to both new and upgraded programs");
    REQUIRE(EnvTransactionTests(root, payload) == 0);
    REQUIRE(PayloadMemoryTests(root, payload) == 0);
    REQUIRE(DesktopNotificationTests(root, payload) == 0);
    REQUIRE(ShortcutRemovalTests(root, payload) == 0);
    REQUIRE(ShortcutMigrationTests(root, payload) == 0);
    {
        const std::string expected = APP_VERSION_TEXT;
        const std::wstring current(expected.begin(), expected.end());
        REQUIRE(automation::ReadAppVersion(launcherArg) == current && automation::ReadAppVersion(setupArg) == current);
        const std::wstring base = Join(root, L"version 中文");
        REQUIRE(EnsureDirectory(base));
        Paths versionPaths{base, Join(base, L"startup.lnk"), Join(base, L"settings.lnk"), {}, {}};
        const auto file = Join(base, LauncherName);
        REQUIRE(WriteAtomic(file, payloadBytes.data));
        Loaded installed;
        REQUIRE(Load(versionPaths, installed) && !installed.deployed && installed.deployedVersion.empty());
        REQUIRE(WriteLink(versionPaths.settingsLink, {file, L"", base, Marker}));
        REQUIRE(Load(versionPaths, installed) && installed.deployed && installed.deployedVersion == L"" APP_RELEASE_VERSION);
        // Give the isolated EXE a different numeric version, leaving its text version unchanged.
        HMODULE image = LoadLibraryExW(file.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
        REQUIRE(image);
        HRSRC version = FindResourceW(image, MAKEINTRESOURCEW(1), RT_VERSION);
        REQUIRE(version);
        const auto raw = static_cast<const BYTE*>(LockResource(LoadResource(image, version)));
        REQUIRE(raw);
        std::vector<BYTE> resourceBytes(raw, raw + SizeofResource(image, version));
        FreeLibrary(image);
        const BYTE signature[]{0xbd, 0x04, 0xef, 0xfe};
        const auto at = std::search(resourceBytes.begin(), resourceBytes.end(), std::begin(signature), std::end(signature));
        REQUIRE(at != resourceBytes.end() && static_cast<size_t>(resourceBytes.end() - at) >= sizeof(VS_FIXEDFILEINFO));
        VS_FIXEDFILEINFO fixed{}; CopyMemory(&fixed, &*at, sizeof(fixed));
        fixed.dwFileVersionMS = MAKELONG(3, 2); fixed.dwFileVersionLS = MAKELONG(5, 4);
        CopyMemory(&*at, &fixed, sizeof(fixed));
        HANDLE edit = BeginUpdateResourceW(file.c_str(), TRUE); REQUIRE(edit);
        const BOOL updated = UpdateResourceW(edit, RT_VERSION, MAKEINTRESOURCEW(1), MAKELANGID(LANG_NEUTRAL, SUBLANG_NEUTRAL),
            resourceBytes.data(), static_cast<DWORD>(resourceBytes.size()));
        const BOOL committed = EndUpdateResourceW(edit, !updated); REQUIRE(updated && committed);
        REQUIRE(Load(versionPaths, installed) && installed.deployedVersion == L"2.3.4.5");
        // Old executables without version resources remain usable, with an unknown version.
        edit = BeginUpdateResourceW(file.c_str(), TRUE); REQUIRE(edit && EndUpdateResourceW(edit, FALSE));
        REQUIRE(Load(versionPaths, installed) && installed.deployed && installed.deployedVersion.empty());
        Options fresh; fresh.directory = base;
        std::wstring savedTarget;
        REQUIRE(Apply(versionPaths, fresh, payload, savedTarget));
        REQUIRE(Load(versionPaths, installed) && installed.deployedVersion == L"" APP_RELEASE_VERSION);
        REQUIRE(WriteAtomic(file, {1, 2, 3, 4}));
        REQUIRE(Load(versionPaths, installed) && installed.deployed && installed.deployedVersion.empty());
        REQUIRE(DeleteFileW(file.c_str()));
        REQUIRE(Load(versionPaths, installed) && installed.hasSettings && !installed.deployed && installed.deployedVersion.empty());
        REQUIRE(CreateDirectoryW(file.c_str(), nullptr));
        REQUIRE(Load(versionPaths, installed) && !installed.deployed && installed.deployedVersion.empty());
        puts("PASS deployed version: shared build metadata, managed target only, different numeric version, versionless/corrupt/missing file and refresh after save");
    }
    // A file arriving after preflight belongs to someone else, even during first deployment.
    for (unsigned index = 0; index < 5; ++index) {
        const auto base = Join(root, L"late-conflict-" + std::to_wstring(index));
        Paths late{base, Join(base, L"startup.lnk"), Join(base, L"settings.lnk"), Join(base, L"desktop.lnk"), Join(base, L".env")};
        Options first; first.directory = base; first.startup = true; first.desktop = true;
        first.proxy = true; first.port = L"12345";
        const std::wstring destinations[] = {Join(base, LauncherName), late.settingsLink, late.startupLink, late.desktopLink, late.codexEnvFile};
        collisionTarget = destinations[index].c_str();
        std::wstring deployed;
        auto result = Apply(late, first, payload, deployed);
        REQUIRE(!collisionTarget && !result && result.conflictDirectory == base && deployed.empty());
        for (unsigned i = 0; i < 5; ++i) {
            Snapshot file; REQUIRE(ReadFileBytes(destinations[i], file));
            REQUIRE(i == index ? file.exists && file.data.size() == 7 && !memcmp(file.data.data(), "foreign", 7) : !file.exists);
        }
    }
    const Paths paths{ Join(root, L"settings"), Join(root, L"startup\\Managed.lnk"), Join(root, L"settings\\State.lnk"),
        Join(Join(root, L"桌面 Desktop"), LinkName), Join(root, L"profile\\.codex\\.env") };
    Loaded state;
    REQUIRE(Load(paths, state) && !state.hasSettings && state.options.startup && state.options.silent);
    REQUIRE(!state.options.desktop);
    Options options; options.directory = Join(root, L"部署 目录");
    options.startup = true; options.silent = true; options.proxy = true; options.port = L"7897";
    options.desktop = true;
    options.extra = L"--title=\"中文 空格\" \"\"";
    std::wstring target, arguments;
    {
        const auto exe = Join(options.directory, LauncherName);
        redirectedPath = exe.c_str(); moveCalls = 0;
        const auto rejected = Preflight(paths, options, payload);
        redirectedPath = nullptr;
        REQUIRE(!rejected && rejected.code == ERROR_BAD_PATHNAME && moveCalls == 0);
    }
    REQUIRE(Apply(paths, options, payload, target));
    {
        Options removal = options; removal.desktop = false;
        redirectedPath = paths.desktopLink.c_str(); moveCalls = 0;
        const auto rejected = Preflight(paths, removal, payload);
        redirectedPath = nullptr;
        REQUIRE(!rejected && rejected.code == ERROR_BAD_PATHNAME && moveCalls == 0);
    }
    puts("PASS preflight checks redirected launcher files and desktop shortcuts being removed");
    Snapshot envBefore, envAfter;
    REQUIRE(ReadFileBytes(paths.codexEnvFile, envBefore) && envBefore.exists);
    REQUIRE(std::string(envBefore.data.begin(), envBefore.data.end()).find("all_proxy=http://127.0.0.1:7897") == 0);
    const std::string unrelatedEnv = "# keep\nOTHER=fixture-value\n";
    REQUIRE(WriteAtomic(paths.codexEnvFile, {unrelatedEnv.begin(), unrelatedEnv.end()}));
    REQUIRE(Apply(paths, options, payload, target));
    REQUIRE(ReadFileBytes(paths.codexEnvFile, envAfter));
    const std::string appendedEnv = unrelatedEnv + "all_proxy=http://127.0.0.1:7897\nALL_PROXY=http://127.0.0.1:7897\n"
        "HTTP_PROXY=http://127.0.0.1:7897\nHTTPS_PROXY=http://127.0.0.1:7897\n";
    REQUIRE(std::string(envAfter.data.begin(), envAfter.data.end()) == appendedEnv);
    {
        const auto saved=automation::ReadBytes(paths.settingsLink);
        Link alternate;
        REQUIRE(ReadLink(paths.startupLink,alternate));
        auto other=options;
        other.port=L"65001";
        REQUIRE(BuildArguments(other,alternate.arguments));
        REQUIRE(WriteLink(paths.startupLink,alternate));
        REQUIRE(Load(paths,state) && state.options.port==other.port);
        REQUIRE(WriteAtomic(paths.codexEnvFile,{unrelatedEnv.begin(),unrelatedEnv.end()}));
        bool refused=false;
        try { RestoreSavedEnv(paths,"stale-link"); }
        catch (const automation::IoError& e) { refused=e.code==ERROR_RETRY; }
        REQUIRE(refused && automation::ReadBytes(paths.codexEnvFile)==unrelatedEnv);
        REQUIRE(RestoreSavedEnv(paths,saved));
        REQUIRE(automation::ReadBytes(paths.codexEnvFile)==appendedEnv);
        REQUIRE(Apply(paths,options,payload,target));
        puts("PASS repair uses the pinned saved proxy, ignores edited startup arguments and rejects stale links");
    }
    {
        const auto file=Join(root,L"config.toml");
        const auto owner=file+L".launcher-owner";
        const std::string marker="# ChatGPT Launcher MCP v1 "+std::string(32,'1')+" "+std::string(64,'2')+" "+std::string(64,'3');
        const auto managed=marker+"\n# fixture\n";
        const std::vector<BYTE> enabled(managed.begin(),managed.end()),plain{'#','\n'};
        REQUIRE(WriteAtomic(file,enabled,false) && WriteAtomic(owner,{marker.begin(),marker.end()},false));
        automation::Handle lockOwner(CreateFileW(owner.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr));
        REQUIRE(lockOwner);
        const auto refused=ReplaceCodexConfig(file,Bytes(enabled),Bytes(plain),L"",std::nullopt,true);
        REQUIRE(!refused && refused.commit==CommitState::RolledBack);
        REQUIRE(automation::ReadBytes(file)==managed && automation::ReadBytes(owner)==marker);
        lockOwner.Reset();
        REQUIRE(ReplaceCodexConfig(file,Bytes(enabled),Bytes(plain),L"",std::nullopt,true));
        REQUIRE(automation::ReadBytes(owner)=="launcher-disabled");
        const std::wstring key(32,L'0');
        REQUIRE(WriteAtomic(file+L".launcher-"+key+L".bak",plain,false));
        const auto conflict=ReplaceCodexConfig(file,Bytes(plain),Bytes(enabled),key,std::nullopt,true);
        REQUIRE(!conflict && conflict.commit==CommitState::RolledBack);
        REQUIRE(automation::ReadBytes(owner)=="launcher-disabled" && automation::ReadBytes(file)==Bytes(plain));
        puts("PASS locked receipt and failed backup restore both the MCP document and its authorization");
    }
    // An existing file with only one proxy key is updated in place; the other three
    // requested keys are appended without disturbing unrelated values or comments.
    const std::string partialEnv = "# keep\nOTHER=fixture-value\nHTTP_PROXY=http://old:1 # proxy comment\n";
    REQUIRE(WriteAtomic(paths.codexEnvFile, {partialEnv.begin(), partialEnv.end()}));
    REQUIRE(Apply(paths, options, payload, target));
    REQUIRE(ReadFileBytes(paths.codexEnvFile, envAfter));
    const std::string filledEnv = "# keep\nOTHER=fixture-value\nHTTP_PROXY=http://127.0.0.1:7897 # proxy comment\n"
        "all_proxy=http://127.0.0.1:7897\nALL_PROXY=http://127.0.0.1:7897\nHTTPS_PROXY=http://127.0.0.1:7897\n";
    REQUIRE(std::string(envAfter.data.begin(), envAfter.data.end()) == filledEnv);
    REQUIRE(Apply(paths, options, payload, target));
    REQUIRE(ReadFileBytes(paths.codexEnvFile, envAfter));
    REQUIRE(std::string(envAfter.data.begin(), envAfter.data.end()) == filledEnv);
    REQUIRE(WriteAtomic(paths.codexEnvFile, envBefore.data));
    options.codexEnv = false; options.port = L"7898";
    REQUIRE(Apply(paths, options, payload, target));
    REQUIRE(ReadFileBytes(paths.codexEnvFile, envAfter) && envAfter.data == envBefore.data);
    options.codexEnv = true; options.proxy = false;
    REQUIRE(Apply(paths, options, payload, target));
    REQUIRE(ReadFileBytes(paths.codexEnvFile, envAfter) && envAfter.data == envBefore.data);
    options.proxy = true; options.port = L"7897";
    REQUIRE(Apply(paths, options, payload, target));
    {
        Snapshot settings, startup, desktop, file;
        REQUIRE(ReadFileBytes(paths.settingsLink, settings) && ReadFileBytes(paths.startupLink, startup)
            && ReadFileBytes(paths.desktopLink, desktop));
        Options changed = options; changed.port = L"12345";
        changed.directory = Join(root, L"env-rollback-new");
        const std::string bareCr = "HTTP_PROXY=old\rKEEP=value\r";
        const std::vector<BYTE> invalidEnv(bareCr.begin(), bareCr.end());
        REQUIRE(WriteAtomic(paths.codexEnvFile, invalidEnv));
        moveCalls = 0;
        REQUIRE(!Apply(paths, changed, payload, target) && moveCalls == 0);
        REQUIRE(ReadFileBytes(paths.codexEnvFile, file) && file.data == invalidEnv);
        REQUIRE(WriteAtomic(paths.codexEnvFile, envBefore.data));
        // The EXE and all three shortcuts committed before the final env write fails.
        moveCalls = 0; failMoveAt = 5;
        const auto envFailure = Apply(paths, changed, payload, target); failMoveAt = 0;
        REQUIRE(!envFailure && envFailure.commit == CommitState::RolledBack);
        REQUIRE(!Exists(Join(changed.directory, LauncherName)));
        REQUIRE(ReadFileBytes(paths.settingsLink, file) && file.data == settings.data);
        REQUIRE(ReadFileBytes(paths.startupLink, file) && file.data == startup.data);
        REQUIRE(ReadFileBytes(paths.desktopLink, file) && file.data == desktop.data);
        REQUIRE(ReadFileBytes(paths.codexEnvFile, file) && file.data == envBefore.data);
        // Discovery is the last commit. Its failure must restore the env and links too.
        Snapshot discoveryBefore; const auto discoveryPath = Join(paths.defaultDirectory, L"discovery.json");
        REQUIRE(ReadFileBytes(discoveryPath, discoveryBefore));
        moveCalls = 0; failMoveAt = 6;
        const auto discoveryFailure = Apply(paths, changed, payload, target); failMoveAt = 0;
        REQUIRE(!discoveryFailure && discoveryFailure.commit == CommitState::RolledBack);
        REQUIRE(ReadFileBytes(discoveryPath, file) && file.data == discoveryBefore.data);
        REQUIRE(ReadFileBytes(paths.codexEnvFile, file) && file.data == envBefore.data);
        REQUIRE(ReadFileBytes(paths.settingsLink, file) && file.data == settings.data);
        REQUIRE(!Exists(Join(changed.directory, LauncherName)));
        // Exceptions after any earlier commit must follow the same rollback path as API errors.
        for (unsigned step = 2; step <= 6; ++step) {
            moveCalls = 0; throwMoveAt = step;
            Result failure; bool escaped = false;
            try { failure = Apply(paths, changed, payload, target); }
            catch (...) { escaped = true; }
            throwMoveAt = 0;
            REQUIRE(!escaped && !failure && failure.commit == CommitState::RolledBack && target.empty());
            REQUIRE(ReadFileBytes(discoveryPath, file) && file.data == discoveryBefore.data);
            REQUIRE(ReadFileBytes(paths.codexEnvFile, file) && file.data == envBefore.data);
            REQUIRE(ReadFileBytes(paths.desktopLink, file) && file.data == desktop.data);
            REQUIRE(ReadFileBytes(paths.startupLink, file) && file.data == startup.data);
            REQUIRE(ReadFileBytes(paths.settingsLink, file) && file.data == settings.data);
            REQUIRE(!Exists(Join(changed.directory, LauncherName)));
        }
        // One failed restore must not skip the remaining files.
        moveCalls = 0; failMoveAt = 6; throwMoveAt = 7;
        const auto restoreFailure = Apply(paths, changed, payload, target);
        failMoveAt = 0; throwMoveAt = 0;
        REQUIRE(!restoreFailure && restoreFailure.commit == CommitState::Incomplete && target.empty());
        REQUIRE(ReadFileBytes(paths.desktopLink, file) && file.data == desktop.data);
        REQUIRE(ReadFileBytes(paths.startupLink, file) && file.data == startup.data);
        REQUIRE(ReadFileBytes(paths.settingsLink, file) && file.data == settings.data);
        REQUIRE(!Exists(Join(changed.directory, LauncherName)));
        REQUIRE(WriteAtomic(paths.codexEnvFile, envBefore.data));
        // Persistent OOM must still remove the new EXE and notify any changed desktop directory.
        for (const unsigned step : {2u, 4u}) {
            moveCalls = 0; exhaustMemoryAfterMove = step; shellNoticeCount = 0;
            Result exhausted; bool escaped = false;
            {
                memory_fault::Scope fault;
                try { exhausted = Apply(paths, changed, payload, target); }
                catch (...) { escaped = true; }
            }
            exhaustMemoryAfterMove = 0;
            REQUIRE(!escaped && !exhausted && exhausted.code == ERROR_NOT_ENOUGH_MEMORY);
            REQUIRE(exhausted.commit == CommitState::Incomplete && !exhausted.message.empty() && target.empty());
            REQUIRE(!Exists(Join(changed.directory, LauncherName)));
            if (step == 4) REQUIRE(shellNoticeCount == 1 && NoticeIs(0, SHCNE_UPDATEDIR, Parent(paths.desktopLink)));
            else {
                REQUIRE(shellNoticeCount == 0);
                REQUIRE(ReadFileBytes(paths.startupLink, file) && file.data == startup.data);
                REQUIRE(ReadFileBytes(paths.desktopLink, file) && file.data == desktop.data);
            }
            REQUIRE(WriteAtomic(paths.settingsLink, settings.data));
            REQUIRE(WriteAtomic(paths.startupLink, startup.data));
            REQUIRE(WriteAtomic(paths.desktopLink, desktop.data));
        }
        puts("PASS deployment exceptions: all commit boundaries, independent rollback and persistent allocation failure");
        // A read lock permits preflight but blocks atomic replacement: all link changes roll back.
        changed.directory = options.directory;
        HANDLE envLock = CreateFileW(paths.codexEnvFile.c_str(), GENERIC_READ, FILE_SHARE_READ,
            nullptr, OPEN_EXISTING, 0, nullptr);
        REQUIRE(envLock != INVALID_HANDLE_VALUE);
        const Result locked = Apply(paths, changed, payload, target); CloseHandle(envLock);
        REQUIRE(!locked);
        REQUIRE(ReadFileBytes(paths.settingsLink, file) && file.data == settings.data);
        REQUIRE(ReadFileBytes(paths.startupLink, file) && file.data == startup.data);
        REQUIRE(ReadFileBytes(paths.desktopLink, file) && file.data == desktop.data);
        REQUIRE(ReadFileBytes(paths.codexEnvFile, file) && file.data == envBefore.data);
        Paths unavailable = paths; unavailable.codexEnvFile.clear();
        REQUIRE(!Apply(unavailable, options, payload, target));
        Options skipped = options; skipped.codexEnv = false;
        REQUIRE(Apply(unavailable, skipped, payload, target));
        skipped.codexEnv = true; skipped.proxy = false;
        REQUIRE(Apply(unavailable, skipped, payload, target));
        REQUIRE(ReadFileBytes(paths.codexEnvFile, file) && file.data == envBefore.data);
        REQUIRE(Apply(paths, options, payload, target));
        puts("PASS isolated Codex env opt-out, missing profile, locked file, full rollback and late-file collision protection");
    }
    REQUIRE(Load(paths, state) && state.deployed && state.options.startup);
    REQUIRE(state.options.directory == options.directory && state.options.extra == options.extra);
    REQUIRE(BuildArguments(options, arguments));
    Link link;
    REQUIRE(ReadLink(paths.startupLink, link) && link.arguments == arguments && link.target == target && link.directory == options.directory);
    REQUIRE(state.options.desktop);
    REQUIRE(ReadLink(paths.desktopLink, link) && link.arguments == arguments && link.target == target && link.directory == options.directory);
    {
        ComPtr<IShellLinkW> shell; ComPtr<IPersistFile> persist;
        REQUIRE(SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&shell))));
        REQUIRE(SUCCEEDED(shell->QueryInterface(IID_PPV_ARGS(&persist))));
        REQUIRE(SUCCEEDED(persist->Load(paths.desktopLink.c_str(), STGM_READ)));
        wchar_t icon[MAX_PATH]{}; int index = -1;
        REQUIRE(SUCCEEDED(shell->GetIconLocation(icon, MAX_PATH, &index)) && target == icon && index == 0);
    }
    Snapshot disk;
    REQUIRE(ReadFileBytes(target, disk) && disk.data == payloadBytes.data);
    options.startup = false;
    REQUIRE(Apply(paths, options, payload, target));
    REQUIRE(!Exists(paths.startupLink));
    REQUIRE(ReadLink(paths.desktopLink, link) && link.target == target);
    REQUIRE(Load(paths, state) && state.deployed && !state.options.startup && state.options.extra == options.extra);
    options.startup = true; options.directory = Join(root, L"新目录 new");
    const std::wstring oldTarget = state.managedTarget;
    REQUIRE(Apply(paths, options, payload, target));
    REQUIRE(Exists(oldTarget)); // Never sweep or remove an old deployment directory.
    REQUIRE(ReadLink(paths.startupLink, link) && link.target == target);
    REQUIRE(ReadLink(paths.desktopLink, link) && link.target == target && link.directory == options.directory);
    // Import manually appended unknown options from the actual managed startup link.
    link.arguments += L" --manual=\"保留 此项\"";
    REQUIRE(WriteLink(paths.startupLink, link));
    REQUIRE(Load(paths, state) && state.options.extra.find(L"--manual") != std::wstring::npos);
    options = state.options;
    // A failed shortcut commit must restore the previous settings and leave the old startup link intact.
    Snapshot settingsBefore, startupBefore;
    REQUIRE(ReadFileBytes(paths.settingsLink, settingsBefore)); REQUIRE(ReadFileBytes(paths.startupLink, startupBefore));
    options.silent = false;
    moveCalls = 0; failMoveAt = 2;
    REQUIRE(!Apply(paths, options, payload, target)); failMoveAt = 0;
    REQUIRE(ReadFileBytes(paths.settingsLink, disk) && disk.data == settingsBefore.data);
    REQUIRE(ReadFileBytes(paths.startupLink, disk) && disk.data == startupBefore.data);
    // A rollback write failure must be distinct from a complete rollback.
    moveCalls = 0; failMoveAt = 2; failSecondMoveAt = 3;
    const auto incomplete = Apply(paths, options, payload, target); failMoveAt = 0; failSecondMoveAt = 0;
    REQUIRE(!incomplete && incomplete.commit == CommitState::Incomplete);
    REQUIRE(WriteAtomic(paths.settingsLink, settingsBefore.data));
    REQUIRE(Load(paths, state) && state.options.silent);
    // New destination copied, settings committed, then shortcut failure: both preceding changes roll back.
    options.directory = Join(root, L"rollback-new");
    const std::wstring rollbackTarget = Join(options.directory, LauncherName);
    moveCalls = 0; failMoveAt = 3;
    REQUIRE(!Apply(paths, options, payload, target)); failMoveAt = 0;
    REQUIRE(!Exists(rollbackTarget));
    REQUIRE(ReadFileBytes(paths.settingsLink, disk) && disk.data == settingsBefore.data);
    REQUIRE(ReadFileBytes(paths.startupLink, disk) && disk.data == startupBefore.data);
    // Read-locked startup link prevents disabling it; previously saved settings are restored.
    options = state.options; options.startup = false;
    HANDLE lock = CreateFileW(paths.startupLink.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    REQUIRE(lock != INVALID_HANDLE_VALUE);
    REQUIRE(!Apply(paths, options, payload, target)); CloseHandle(lock);
    REQUIRE(ReadFileBytes(paths.settingsLink, disk) && disk.data == settingsBefore.data);
    REQUIRE(ReadFileBytes(paths.startupLink, disk) && disk.data == startupBefore.data);
    // Unknown executable and unrelated shortcut must remain byte-for-byte unchanged.
    options = state.options;
    Snapshot desktopBefore;
    REQUIRE(ReadFileBytes(paths.desktopLink, desktopBefore));
    options.extra += L" --desktop-test";
    moveCalls = 0; failMoveAt = 3; // Settings and startup succeeded; desktop commit fails.
    REQUIRE(!Apply(paths, options, payload, target)); failMoveAt = 0;
    REQUIRE(ReadFileBytes(paths.settingsLink, disk) && disk.data == settingsBefore.data);
    REQUIRE(ReadFileBytes(paths.startupLink, disk) && disk.data == startupBefore.data);
    REQUIRE(ReadFileBytes(paths.desktopLink, disk) && disk.data == desktopBefore.data);
    options.directory = Join(root, L"desktop-rollback-new");
    moveCalls = 0; failMoveAt = 4; // A new EXE was written before the three link commits.
    REQUIRE(!Apply(paths, options, payload, target)); failMoveAt = 0;
    REQUIRE(!Exists(Join(options.directory, LauncherName)));
    REQUIRE(ReadFileBytes(paths.settingsLink, disk) && disk.data == settingsBefore.data);
    REQUIRE(ReadFileBytes(paths.startupLink, disk) && disk.data == startupBefore.data);
    REQUIRE(ReadFileBytes(paths.desktopLink, disk) && disk.data == desktopBefore.data);
    options = state.options; options.desktop = false;
    lock = CreateFileW(paths.desktopLink.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    REQUIRE(lock != INVALID_HANDLE_VALUE);
    REQUIRE(!Apply(paths, options, payload, target)); CloseHandle(lock);
    REQUIRE(ReadFileBytes(paths.settingsLink, disk) && disk.data == settingsBefore.data);
    REQUIRE(ReadFileBytes(paths.startupLink, disk) && disk.data == startupBefore.data);
    REQUIRE(ReadFileBytes(paths.desktopLink, disk) && disk.data == desktopBefore.data);
    REQUIRE(Apply(paths, options, payload, target));
    REQUIRE(!Exists(paths.desktopLink) && Exists(paths.startupLink));
    REQUIRE(Load(paths, state) && !state.options.desktop);
    options.desktop = true;
    REQUIRE(Apply(paths, options, payload, target));
    REQUIRE(Load(paths, state) && state.options.desktop);
    REQUIRE(ReadLink(paths.desktopLink, link));
    link.description = L"Another tool";
    REQUIRE(WriteLink(paths.desktopLink, link));
    REQUIRE(ReadFileBytes(paths.desktopLink, desktopBefore));
    Result desktopConflict = Apply(paths, options, payload, target);
    REQUIRE(!desktopConflict && desktopConflict.conflictDirectory == Parent(paths.desktopLink));
    options.desktop = false; // An unrelated desktop link must not block opting out.
    REQUIRE(Apply(paths, options, payload, target));
    REQUIRE(ReadFileBytes(paths.desktopLink, disk) && disk.data == desktopBefore.data);
    REQUIRE(Load(paths, state) && !state.options.desktop);
    Paths unavailableDesktop = paths; unavailableDesktop.desktopLink.clear();
    REQUIRE(Apply(unavailableDesktop, options, payload, target));
    options.desktop = true;
    REQUIRE(!Apply(unavailableDesktop, options, payload, target));
    options.desktop = false;
    printf("PASS desktop shortcut opt-in, icon, argument sync, migration, opt-out, ownership and rollback (isolated folders)\n");
    options.directory = Join(root, L"foreign"); REQUIRE(EnsureDirectory(options.directory));
    const std::wstring foreign = Join(options.directory, LauncherName);
    const std::vector<BYTE> unrelated{ 1, 3, 5, 7 };
    REQUIRE(WriteAtomic(foreign, unrelated));
    Result conflict = Apply(paths, options, payload, target);
    REQUIRE(!conflict && conflict.code == ERROR_ALREADY_EXISTS && conflict.conflictDirectory == options.directory);
    REQUIRE(ReadFileBytes(foreign, disk) && disk.data == unrelated);
    options = state.options;
    link.description = L"Not owned by this tool";
    REQUIRE(WriteLink(paths.startupLink, link));
    REQUIRE(ReadFileBytes(paths.startupLink, startupBefore));
    conflict = Apply(paths, options, payload, target);
    REQUIRE(!conflict && conflict.conflictDirectory == Parent(paths.startupLink));
    REQUIRE(ReadFileBytes(paths.startupLink, disk) && disk.data == startupBefore.data);
    const Payload invalid{ unrelated.data(), unrelated.size() };
    const Result invalidResult = Apply(paths, options, invalid, target);
    REQUIRE(!invalidResult && invalidResult.conflictDirectory.empty());
    REQUIRE(WriteLink(paths.settingsLink, link));
    conflict = Load(paths, state);
    REQUIRE(!conflict && conflict.conflictDirectory == Parent(paths.settingsLink));
    // Real Shell round trip at the supported limit, including an empty argument.
    Link boundary{ oldTarget, std::wstring(MaxArguments - 3, L'x') + L" \"\"", Parent(oldTarget), Marker };
    const std::wstring boundaryLink = Join(root, L"boundary.lnk");
    REQUIRE(WriteLink(boundaryLink, boundary));
    REQUIRE(ReadLink(boundaryLink, link) && link.arguments == boundary.arguments);
    printf("PASS embedded payload equality, real deployment and Shell links, restore, migration, ownership, rollback and length round trip\n");
    printf("Test artifacts remain under work; no ChatGPT or real startup entry was launched or changed.\n");
    return 0;
}
int wmain(int argc, wchar_t** argv) {
    if (argc != 4) return 2;
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(com)) return 3;
    int result = RepairPathTests();
    if (!result) result = EnvTests();
    if (!result) result = ParameterTests();
    if (!result) result = IntegrationTests(argv[1], argv[2], argv[3]);
    CoUninitialize();
    return result;
}
