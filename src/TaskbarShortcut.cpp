// SPDX-License-Identifier: GPL-3.0-only
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "TaskbarShortcut.h"
#include "AutomationIO.h"
#include "FileSha256.h"
#include "NativeMemory.h"
#include <appmodel.h>
#include <bcrypt.h>
#include <shlobj.h>
#include <propkey.h>
#include <wrl/client.h>
#include <string>
#include <string_view>
#include <vector>
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "advapi32.lib")

namespace taskbar {
constexpr wchar_t AppId[] = L"com.openai.codex";
constexpr size_t Capacity = 32768;
using Microsoft::WRL::ComPtr;
struct Apartment {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ~Apartment() { if (SUCCEEDED(hr)) CoUninitialize(); }
};
struct Handle {
    HANDLE h = INVALID_HANDLE_VALUE;
    void Close() { if (h != INVALID_HANDLE_VALUE) { CloseHandle(h); h = INVALID_HANDLE_VALUE; } }
    ~Handle() { Close(); }
};
struct TempFile {
    wchar_t path[MAX_PATH]{};
    ~TempFile() { if (*path) DeleteFileW(path); }
};
bool Same(std::wstring_view a, std::wstring_view b) {
    return a.size() == b.size() && (a.empty() ||
        CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(), static_cast<int>(b.size()), TRUE) == CSTR_EQUAL);
}
std::wstring_view ParentView(std::wstring_view path) {
    const size_t pos = path.find_last_of(L'\\');
    return pos == path.npos ? std::wstring_view{} : path.substr(0, pos == 2 ? 3 : pos);
}
std::wstring Parent(std::wstring_view path) {
    return std::wstring(ParentView(path));
}
bool LocalPath(std::wstring_view path) {
    return path.size() > 3 && ((path[0] >= L'A' && path[0] <= L'Z')
        || (path[0] >= L'a' && path[0] <= L'z')) && path[1] == L':' && path[2] == L'\\';
}
// A drive letter can point at a share. Check each letter once per repair,
// before probing the shortcut, the launcher or a backup on that drive.
struct LocalDrives {
    unsigned verified = 0;
    bool Accept(std::wstring_view path) {
        if (!LocalPath(path)) return false;
        const unsigned bit = 1u << (path[0] - (path[0] >= L'a' ? L'a' : L'A'));
        if (verified & bit) return true;
        const wchar_t root[] = {path[0], L':', L'\\', 0};
        const auto type = GetDriveTypeW(root);
        if (type != DRIVE_FIXED && type != DRIVE_REMOVABLE && type != DRIVE_RAMDISK && type != DRIVE_CDROM)
            return false;
        verified |= bit;
        return true;
    }
};
bool PlainFile(PCWSTR path) {
    return automation::PlainFileAvailable(GetFileAttributesW(path));
}
// Accept only the current package's installation root and the exact package identity.
// No target resolution, disk search or execution of the shortcut is performed.
bool PackageTarget(std::wstring_view target, std::wstring_view application) {
    constexpr std::wstring_view suffix = L"\\app\\ChatGPT.exe";
    if (!LocalPath(target) || !LocalPath(application) || target.size() <= suffix.size()
        || application.size() <= suffix.size()
        || !Same(target.substr(target.size() - suffix.size()), suffix)
        || !Same(application.substr(application.size() - suffix.size()), suffix)) return false;
    target.remove_suffix(suffix.size());
    application.remove_suffix(suffix.size());
    if (!Same(ParentView(target), ParentView(application))) return false;
    const std::wstring name(target.substr(target.find_last_of(L'\\') + 1));
    alignas(PACKAGE_ID) BYTE local[512];
    UINT32 bytes = sizeof(local);
    auto* storage = local;
    std::vector<BYTE> large;
    auto result = PackageIdFromFullName(name.c_str(), PACKAGE_INFORMATION_BASIC, &bytes, storage);
    if (result == ERROR_INSUFFICIENT_BUFFER && bytes > sizeof(local) && bytes <= 131072) {
        large.resize(bytes);
        storage = large.data();
        result = PackageIdFromFullName(name.c_str(), PACKAGE_INFORMATION_BASIC, &bytes, storage);
    }
    if (result != ERROR_SUCCESS || bytes < sizeof(PACKAGE_ID)) return false;
    const auto* id = reinterpret_cast<const PACKAGE_ID*>(storage);
    return id->name && id->publisherId && id->resourceId && !*id->resourceId
        && wcscmp(id->name, L"OpenAI.Codex") == 0 && wcscmp(id->publisherId, L"2p2nqsd0c76g0") == 0;
}
HRESULT Load(PCWSTR path, ComPtr<IShellLinkW>& link, ComPtr<IPersistFile>& persist) {
    HRESULT hr = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link));
    if (SUCCEEDED(hr)) hr = link->QueryInterface(IID_PPV_ARGS(&persist));
    if (SUCCEEDED(hr)) hr = persist->Load(path, STGM_READ);
    return hr;
}
bool CorrectId(IShellLinkW* link) {
    ComPtr<IPropertyStore> properties;
    if (FAILED(link->QueryInterface(IID_PPV_ARGS(&properties)))) return false;
    PROPVARIANT value{};
    const HRESULT hr = properties->GetValue(PKEY_AppUserModel_ID, &value);
    const bool same = SUCCEEDED(hr) && value.vt == VT_LPWSTR && value.pwszVal
        && wcscmp(value.pwszVal, AppId) == 0;
    PropVariantClear(&value);
    return same;
}
struct Values { std::wstring target, icon, directory, arguments; int iconIndex = 0; };
// Shell can report success even for a truncated field. Leave space for a
// surrogate pair and retry ambiguous reads before using the value.
class FieldBuffer {
    wchar_t local[1024]{};
    std::vector<wchar_t> extended;
public:
    template<class Read>
    HRESULT Get(std::wstring& field, Read read, bool requireSuccess = false) {
        if (extended.empty()) {
            *local = 0;
            const auto hr = read(local, _countof(local));
            if (FAILED(hr) && hr != HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER)
                && hr != HRESULT_FROM_WIN32(ERROR_MORE_DATA)) return hr;
            const auto length = wcsnlen_s(local, _countof(local));
            if (hr == S_OK && length < _countof(local) - 2) {
                field.assign(local, length);
                return S_OK;
            }
            extended.resize(Capacity);
        }
        *extended.data() = 0;
        const auto hr = read(extended.data(), static_cast<int>(Capacity));
        if (FAILED(hr)) return hr;
        // An optional property can be absent. Never compare a partial value.
        if (hr != S_OK && (requireSuccess || extended.front())) return E_FAIL;
        const auto length = wcsnlen_s(extended.data(), Capacity);
        if (length == Capacity) return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
        field.assign(extended.data(), length);
        return S_OK;
    }
};
HRESULT ReadLocation(IShellLinkW* link, Values& value, FieldBuffer& text) {
    HRESULT hr = text.Get(value.target, [&](PWSTR p, int n) { return link->GetPath(p, n, nullptr, SLGP_RAWPATH); }, true);
    if (FAILED(hr)) return hr;
    hr = text.Get(value.icon, [&](PWSTR p, int n) {
        value.iconIndex = 0;
        return link->GetIconLocation(p, n, &value.iconIndex);
    });
    if (FAILED(hr)) return hr;
    return text.Get(value.directory, [&](PWSTR p, int n) { return link->GetWorkingDirectory(p, n); });
}
HRESULT ReadArguments(IShellLinkW* link, Values& value, FieldBuffer& text) {
    return text.Get(value.arguments, [&](PWSTR p, int n) { return link->GetArguments(p, n); });
}
bool Stable(const Values& value, std::wstring_view launcher) {
    return Same(value.target, launcher) && Same(value.icon, launcher) && value.iconIndex == 0
        && Same(value.directory, ParentView(launcher));
}
// A stable shortcut has three short, known values. Leave a spare character
// past the expected length. Any ambiguity falls back to the full repair read.
bool StableLocation(IShellLinkW* link, std::wstring_view launcher) {
    if (launcher.size() >= MAX_PATH - 1) return false;
    wchar_t text[MAX_PATH + 1]{};
    if (link->GetPath(text, MAX_PATH, nullptr, SLGP_RAWPATH) != S_OK || !Same(text, launcher)) return false;
    int index = 0;
    *text = 0;
    if (link->GetIconLocation(text, MAX_PATH, &index) != S_OK || index || !Same(text, launcher)) return false;
    *text = 0;
    return link->GetWorkingDirectory(text, MAX_PATH) == S_OK && Same(text, ParentView(launcher));
}
HRESULT LastErrorHr() { return HRESULT_FROM_WIN32(GetLastError()); }

// A new launcher process would otherwise initialize Shell COM on every
// unchanged link. This disposable hint can only skip maintenance. Never use it
// to select an executable, authorize writes or accept an unverified backup.
struct StableHint {
    static constexpr wchar_t Key[] = L"Software\\ChatGPTLauncher.TaskbarSession";
    static constexpr wchar_t Value[] = L"Stable.v1";
    static constexpr PCWSTR Roots[] = {L"USERPROFILE", L"LOCALAPPDATA", L"APPDATA"};
    BYTE digest[32];
    bool ready = false;

    bool Capture(HANDLE file, const BY_HANDLE_FILE_INFORMATION& info, std::wstring_view path,
        std::wstring_view launcher, std::wstring_view application) noexcept {
        // Bound the entire observation. Long paths, big files and all read
        // failures retain the original Shell check. Read only known path roots.
        wchar_t block[4096];
        static_assert((3 + _countof(Roots)) * MAX_PATH < _countof(block));
        size_t used = 0;
        for (const auto part : {path, launcher, application}) {
            if (part.size() >= MAX_PATH || !LocalPath(part) || part.find(L'%') != part.npos) return false;
            CopyMemory(block + used, part.data(), part.size() * sizeof(wchar_t));
            used += part.size();
            block[used++] = 0;
        }
        for (const auto root : Roots) {
            const DWORD count = GetEnvironmentVariableW(root, block + used, MAX_PATH);
            if (!count || count >= MAX_PATH || wcschr(block + used, L'%')) return false;
            used += count + 1;
        }
        const DWORD prefix = static_cast<DWORD>(used * sizeof(wchar_t));
        const DWORD size = info.nFileSizeLow;
        if (!size || info.nFileSizeHigh || size > 128 * 1024) return false;
        if (size <= sizeof(block) - prefix) {
            DWORD read = 0;
            return ReadFile(file, block + used, size, &read, nullptr) && read == size &&
                BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, reinterpret_cast<BYTE*>(block), prefix + size,
                    digest, sizeof(digest)) >= 0;
        }
        // A long argument list can exceed the small scratch block. Stream
        // exactly the same prefix and locked bytes through the bounded reader.
        return integrity::HashContents(prefix + size, digest,
            [file, &block, first = prefix](BYTE* data, DWORD count, DWORD* read) mutable {
                if (first > count) return false;
                if (first) CopyMemory(data, block, first);
                if (!ReadFile(file, data + first, count - first, read, nullptr)) return false;
                *read += first;
                first = 0;
                return true;
            });
    }
    bool Matches(HANDLE file, const BY_HANDLE_FILE_INFORMATION& info, std::wstring_view path,
        std::wstring_view launcher, std::wstring_view application) noexcept {
        if (!Capture(file, info, path, launcher, application)) return false;
        BYTE saved[sizeof(digest)];
        DWORD bytes = sizeof(saved);
        const auto status = RegGetValueW(HKEY_CURRENT_USER, Key, Value, RRF_RT_REG_BINARY, nullptr, saved, &bytes);
        const bool present = status == ERROR_SUCCESS && bytes == sizeof(saved);
        ready = present || status == ERROR_FILE_NOT_FOUND || status == ERROR_PATH_NOT_FOUND;
        return present && !memcmp(saved, digest, sizeof(saved));
    }
    static bool KnownIcon(std::wstring_view text) noexcept {
        if (text.empty() || text.front() != L'%') return false;
        const auto end = text.find(L'%', 1);
        if (end == text.npos || end + 2 >= text.size() || text[end + 1] != L'\\' ||
            text.find(L'%', end + 1) != text.npos) return false;
        for (const auto root : Roots) if (Same(text.substr(1, end - 1), root)) return true;
        return false;
    }
    static bool StaticLocation(IShellLinkW* link) noexcept {
        ComPtr<IShellLinkDataList> data;
        DWORD flags = 0;
        constexpr DWORD required = SLDF_HAS_ID_LIST | SLDF_HAS_LINK_INFO | SLDF_HAS_WORKINGDIR |
            SLDF_HAS_ICONLOCATION | SLDF_UNICODE;
        constexpr DWORD allowed = required | SLDF_HAS_NAME | SLDF_HAS_RELPATH | SLDF_HAS_ARGS | SLDF_HAS_EXP_ICON_SZ;
        if (FAILED(link->QueryInterface(IID_PPV_ARGS(&data))) || data->GetFlags(&flags) != S_OK ||
            (flags & required) != required || (flags & ~allowed)) return false;
        // Shell often stores an absolute icon under %USERPROFILE%. Only
        // accept the known roots already included in this observation.
        if (!(flags & SLDF_HAS_EXP_ICON_SZ)) return true;
        void* raw = nullptr;
        const auto hr = data->CopyDataBlock(EXP_SZ_ICON_SIG, &raw);
        native::LocalPtr<EXP_SZ_LINK> icon(static_cast<EXP_SZ_LINK*>(raw));
        if (hr != S_OK || !icon || LocalSize(icon.get()) < sizeof(EXP_SZ_LINK) ||
            icon->cbSize != sizeof(EXP_SZ_LINK) || icon->dwSignature != EXP_SZ_ICON_SIG)
            return false;
        const size_t n = wcsnlen_s(icon->swzTarget, MAX_PATH);
        return n < MAX_PATH && KnownIcon({icon->swzTarget, n});
    }
    void Remember(IShellLinkW* link) const noexcept {
        if (!ready || !StaticLocation(link)) return;
        // Request a volatile key on creation. Existing keys keep their
        // lifetime, so correctness never relies on expiry at logoff.
        HKEY key{};
        if (RegCreateKeyExW(HKEY_CURRENT_USER, Key, 0, nullptr, REG_OPTION_VOLATILE, KEY_SET_VALUE,
            nullptr, &key, nullptr) != ERROR_SUCCESS) return;
        RegSetValueExW(key, Value, 0, REG_BINARY, digest, sizeof(digest));
        RegCloseKey(key);
    }
};

// Paths supplied explicitly so all repair tests use isolated directories.
// S_OK: repaired; S_FALSE: unchanged/skipped; failure: original link left intact.
template<class GetBackupPath>
HRESULT RepairLink(PCWSTR path, PCWSTR launcher,
    std::wstring_view application, GetBackupPath getBackupPath) {
    LocalDrives drives;
    const std::wstring_view location(path), module(launcher);
    if (location.size() >= MAX_PATH || module.size() >= MAX_PATH || Same(module, application)
        || !drives.Accept(location) || !PlainFile(path) || !drives.Accept(module)) return S_FALSE;
    // The stable and wrong-ID paths do not need to stat the launcher. Preserve
    // the skip result for a missing or unsuitable launcher even on load errors.
    const auto loadFailure = [&](HRESULT error) { return PlainFile(launcher) ? error : S_FALSE; };
    // Hold a read lock while loading, checking and preparing the replacement.
    Handle original;
    original.h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr,
        OPEN_EXISTING, FILE_FLAG_OPEN_NO_RECALL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (original.h == INVALID_HANDLE_VALUE) return loadFailure(LastErrorHr());
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(original.h, &info))
        return loadFailure(LastErrorHr());
    if (!automation::PlainFileAvailable(info.dwFileAttributes)) return S_FALSE;
    StableHint stableHint;
    if (stableHint.Matches(original.h, info, location, module, application)) return S_FALSE;
    Apartment apartment;
    if (FAILED(apartment.hr)) return loadFailure(apartment.hr);
    ComPtr<IShellLinkW> link;
    ComPtr<IPersistFile> persist;
    HRESULT hr = Load(path, link, persist);
    if (FAILED(hr)) return loadFailure(hr);
    if (!CorrectId(link.Get())) return S_FALSE;
    if (StableLocation(link.Get(), module)) {
        stableHint.Remember(link.Get());
        return S_FALSE;
    }
    if (!PlainFile(launcher)) return S_FALSE;
    Values before;
    // One scratch buffer serves the original, the staged link and any existing backup.
    FieldBuffer text;
    if (FAILED(hr = ReadLocation(link.Get(), before, text))) return hr;
    if (!Same(before.target, module) && !PackageTarget(before.target, application)) return S_FALSE;
    if (Stable(before, module)) return S_FALSE;
    wchar_t backup[MAX_PATH]{};
    if (!getBackupPath(backup) || backup[MAX_PATH - 1] || !drives.Accept(backup)) return S_FALSE;
    if (FAILED(hr = ReadArguments(link.Get(), before, text))) return hr;
    if (FAILED(hr = link->SetPath(launcher))
        || FAILED(hr = link->SetIconLocation(launcher, 0))
        || FAILED(hr = link->SetWorkingDirectory(Parent(module).c_str()))) return hr;
    // Never persist this invocation's arguments. Retain the shortcut's own arguments.
    TempFile temp;
    if (!GetTempFileNameW(Parent(location).c_str(), L"cgt", 0, temp.path)) return LastErrorHr();
    if (FAILED(hr = persist->Save(temp.path, FALSE))) return hr;
    // A successful repair already reloads and checks the new link. Only seed
    // a hint if the same bytes stay locked throughout that check. Failing to
    // obtain this optional lock must not change the repair result.
    Handle staged;
    if (stableHint.ready) staged.h = CreateFileW(temp.path, GENERIC_READ, FILE_SHARE_READ, nullptr,
        OPEN_EXISTING, FILE_FLAG_OPEN_NO_RECALL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    ComPtr<IShellLinkW> verify;
    ComPtr<IPersistFile> verifyPersist;
    if (FAILED(hr = Load(temp.path, verify, verifyPersist))) return hr;
    Values after;
    if (FAILED(hr = ReadLocation(verify.Get(), after, text))
        || FAILED(hr = ReadArguments(verify.Get(), after, text))) return hr;
    if (!CorrectId(verify.Get()) || !Stable(after, module) || after.arguments != before.arguments)
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    // Keep the first original outside the Start menu. Never overwrite this backup.
    const DWORD attributes = GetFileAttributesW(backup);
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        const DWORD error = GetLastError();
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) return HRESULT_FROM_WIN32(error);
        const auto directory = Parent(backup);
        const int created = SHCreateDirectoryExW(nullptr, directory.c_str(), nullptr);
        if (created != ERROR_SUCCESS && created != ERROR_ALREADY_EXISTS && created != ERROR_FILE_EXISTS)
            return HRESULT_FROM_WIN32(created);
        TempFile backupTemp;
        if (!GetTempFileNameW(directory.c_str(), L"cgb", 0, backupTemp.path)) return LastErrorHr();
        if (!CopyFileW(path, backupTemp.path, FALSE)) return LastErrorHr();
        if (!MoveFileExW(backupTemp.path, backup, MOVEFILE_WRITE_THROUGH)) return LastErrorHr();
        *backupTemp.path = L'\0';
    } else {
        if (!automation::PlainFileAvailable(attributes)) return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
        ComPtr<IShellLinkW> saved; ComPtr<IPersistFile> savedPersist;
        Values savedValues;
        if (FAILED(hr = Load(backup, saved, savedPersist))) return hr;
        if (!CorrectId(saved.Get())) return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
        if (FAILED(hr = ReadLocation(saved.Get(), savedValues, text))) return hr;
        if (!Same(savedValues.target, module) && !PackageTarget(savedValues.target, application))
            return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    }
    // The staging file is in the same directory. Bind the observation to the
    // final path. The next launch must still lock and hash the published file.
    const bool remember = staged.h != INVALID_HANDLE_VALUE && GetFileInformationByHandle(staged.h, &info)
        && automation::PlainFileAvailable(info.dwFileAttributes) && StableLocation(verify.Get(), module)
        && stableHint.Capture(staged.h, info, location, module, application);
    // Single-file atomic replacement; a failed move never requires deleting the original.
    staged.Close();
    original.Close();
    if (!MoveFileExW(temp.path, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return LastErrorHr();
    *temp.path = L'\0';
    if (remember) stableHint.Remember(verify.Get());
    SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW | SHCNF_FLUSHNOWAIT, path, nullptr);
    return S_OK;
}
bool InFolder(REFKNOWNFOLDERID id, std::wstring_view suffix, wchar_t (&path)[MAX_PATH]) {
    PWSTR value = nullptr;
    const HRESULT hr = SHGetKnownFolderPath(id, KF_FLAG_DONT_VERIFY, nullptr, &value);
    native::TaskPtr<wchar_t> folder(value);
    // Reject redirected network paths before even probing file attributes.
    if (FAILED(hr) || !folder) return false;
    const std::wstring_view root(folder.get());
    if (root.empty() || root.size() >= MAX_PATH || suffix.size() >= MAX_PATH - root.size() ||
        (id == FOLDERID_Programs && !LocalPath(root))) return false;
    CopyMemory(path, root.data(), root.size() * sizeof(wchar_t));
    CopyMemory(path + root.size(), suffix.data(), suffix.size() * sizeof(wchar_t));
    const size_t length = root.size() + suffix.size();
    path[length] = 0;
    // LocalAppData may be a drive root. Always require a local final path.
    return LocalPath({path, length});
}
} // namespace taskbar

void RepairTaskbarShortcut(PCWSTR application) noexcept {
    try {
        wchar_t module[MAX_PATH]{};
        const DWORD length = GetModuleFileNameW(nullptr, module, MAX_PATH);
        if (!length || length >= MAX_PATH) return;
        wchar_t link[MAX_PATH];
        if (!taskbar::InFolder(FOLDERID_Programs, L"\\ChatGPT.lnk", link)) return;
        taskbar::RepairLink(link, module, application, [](auto& backup) {
            return taskbar::InFolder(FOLDERID_LocalAppData, L"\\ChatGPTProxyLauncher\\TaskbarShortcut.original.lnk", backup);
        });
    } catch (...) {
        // Icon maintenance must not prevent normal launching, even on allocation failure.
    }
}
