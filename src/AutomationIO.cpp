// SPDX-License-Identifier: GPL-3.0-only
#include "AutomationIO.h"
#include "NativeMemory.h"
#include "SetupCore.h"
#include <sddl.h>
#include <cwctype>
#include <algorithm>
#include <string_view>
#include <cstring>
#include <utility>

namespace automation {
void AppendQuoted(std::wstring& out, std::wstring_view value) {
    if (!value.empty() && value.find_first_of(L" \t\r\n\"") == value.npos) {
        out.append(value);
        return;
    }
    if (out.empty()) out.reserve(value.size() + 2);
    out.push_back(L'"');
    // Copy runs verbatim. Only backslashes immediately before a literal or
    // closing quote need doubling. A literal quote itself needs one more.
    for (;;) {
        const auto quote = value.find(L'"');
        const auto run = value.substr(0, quote);
        out.append(run);
        size_t slash = run.size();
        while (slash && run[slash - 1] == L'\\') --slash;
        out.append(run.size() - slash + (quote != value.npos), L'\\');
        out.push_back(L'"');
        if (quote == value.npos) return;
        value.remove_prefix(quote + 1);
    }
}
std::wstring Quote(const std::wstring& value) {
    std::wstring out;
    AppendQuoted(out, value);
    return out;
}
bool SamePath(const std::wstring& a, const std::wstring& b) { return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL; }
std::wstring ParentPath(const std::wstring& path) { const auto n = path.find_last_of(L'\\'); return path.substr(0, n == 2 ? 3 : n); }
namespace {
// Check every parent on every walk. Cache only the address of the API in
// kernel32, never a path, a file identity or the result of an earlier check.
#if defined(NTDDI_WIN11_ZN) && NTDDI_VERSION >= NTDDI_WIN11_ZN
using StatByName = decltype(&GetFileInformationByName);
StatByName LookupStatByName() noexcept {
    const auto kernel = GetModuleHandleW(L"kernel32.dll");
    const auto address = kernel ? GetProcAddress(kernel, "GetFileInformationByName") : nullptr;
    StatByName query{};
    static_assert(sizeof(query) == sizeof(address));
    std::memcpy(&query, &address, sizeof(query));
    return query;
}
DWORD ParentAttributes(PCWSTR path, StatByName query) noexcept {
    if (query) {
        FILE_STAT_BASIC_INFORMATION info{};
        if (query(path, FileStatBasicByNameInfo, &info, sizeof(info))) {
            if (info.ReparseTag) return (info.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) | FILE_ATTRIBUTE_REPARSE_POINT;
            if (info.FileAttributes && info.FileAttributes != INVALID_FILE_ATTRIBUTES) return info.FileAttributes;
        } else {
            const auto error = GetLastError();
            // A missing parent does not by itself end a walk. Confirm it
            // through the original API before continuing to the next prefix.
            if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND &&
                error != ERROR_INVALID_FUNCTION && error != ERROR_NOT_SUPPORTED &&
                error != ERROR_CALL_NOT_IMPLEMENTED && error != ERROR_INVALID_PARAMETER)
                return INVALID_FILE_ATTRIBUTES;
        }
    }
    return GetFileAttributesW(path);
}
#endif
DWORD ParentAttributes(PCWSTR path) noexcept {
#if defined(NTDDI_WIN11_ZN) && NTDDI_VERSION >= NTDDI_WIN11_ZN
    static const auto query = LookupStatByName();
    return ParentAttributes(path, query);
#else
    return GetFileAttributesW(path);
#endif
}
// Most callers only inspect a path. Keep the normalized text alive on the
// same stack frame, including while checking each parent during cleanup.
class NormalizedPath {
    wchar_t local[512];
    std::wstring overflow;
    size_t length;
    PWSTR Data() noexcept { return overflow.empty() ? local : overflow.data(); }
public:
    explicit NormalizedPath(const std::wstring& input) {
        if (input.size() < 3 || input.size() >= 32767 || !((input[0] >= L'A' && input[0] <= L'Z') || (input[0] >= L'a' && input[0] <= L'z')) || input[1] != L':' || input[2] != L'\\'
            || input.find_first_of(L"\"<>|?*\r\n\t/") != input.npos || input.find(L'\0') != input.npos
            || input.find(L':', 2) != input.npos || std::any_of(input.begin(), input.end(), [](wchar_t c) { return c < 32; })) throw Invalid("invalid-local-path");
        DWORD written = GetFullPathNameW(input.c_str(), _countof(local), local, nullptr);
        if (!written || written > 32768) throw Invalid("invalid-local-path");
        if (written >= _countof(local)) {
            const DWORD capacity = written;
            overflow.resize(capacity);
            written = GetFullPathNameW(input.c_str(), capacity, overflow.data(), nullptr);
            if (!written || written >= capacity) throw Invalid("invalid-local-path");
        }
        auto* path = Data();
        length = written;
        while (length > 3 && path[length - 1] == L'\\') --length;
        path[length] = L'\0';
        const auto full = View();
        for (size_t start = 3; start < full.size();) {
            const auto end = full.find(L'\\', start);
            const auto part = full.substr(start, end == full.npos ? end : end - start);
            auto stem = part.substr(0, part.find(L'.'));
            wchar_t deviceName[4];
            if (stem.size() == 3 || stem.size() == 4) {
                for (size_t i = 0; i < stem.size(); ++i) deviceName[i] = static_cast<wchar_t>(towupper(stem[i]));
                stem = std::wstring_view(deviceName, stem.size());
            }
            if (part.empty() || part.back() == L'.' || part.back() == L' '
                || stem == L"CON" || stem == L"PRN" || stem == L"AUX" || stem == L"NUL"
                || (stem.size() == 4 && (stem.substr(0, 3) == L"COM" || stem.substr(0, 3) == L"LPT")
                    && ((stem[3] >= L'1' && stem[3] <= L'9') || stem[3] == L'\u00b9' || stem[3] == L'\u00b2' || stem[3] == L'\u00b3')))
                throw Invalid("invalid-path-component");
            if (end == full.npos) break;
            start = end + 1;
        }
    }
    std::wstring_view View() & noexcept { return {Data(), length}; }
    std::wstring Take() && {
        if (overflow.empty()) return std::wstring(local, length);
        overflow.resize(length);
        return std::move(overflow);
    }
    DWORD Check() {
        auto* data = Data();
        const auto full = View();
        for (size_t p = 3;;) {
            const auto end = full.find(L'\\', p);
            // Temporarily terminate each prefix instead of allocating a copy for every ancestor.
            if (end != full.npos) data[end] = L'\0';
            // Keep the original leaf query, including missing-file and placeholder semantics.
            const DWORD a = end == full.npos ? GetFileAttributesW(data) : ParentAttributes(data);
            const DWORD error = a == INVALID_FILE_ATTRIBUTES ? GetLastError() : ERROR_SUCCESS;
            if (end != full.npos) data[end] = L'\\';
            if (a == INVALID_FILE_ATTRIBUTES) {
                if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) throw IoError(error);
            } else if (a & FILE_ATTRIBUTE_REPARSE_POINT) throw Invalid("redirected-path");
            if (end == full.npos) return a;
            if (a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY)) throw IoError(ERROR_DIRECTORY);
            p = end + 1;
        }
    }
};
Handle OpenDirectory(const std::wstring& path) {
    return Handle(CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
}
bool FileIdUnsupported(DWORD error) {
    return error == ERROR_INVALID_PARAMETER || error == ERROR_INVALID_FUNCTION || error == ERROR_NOT_SUPPORTED;
}
std::wstring NormalizedHandlePath(HANDLE directory) {
    const DWORD size = GetFinalPathNameByHandleW(directory, nullptr, 0, FILE_NAME_NORMALIZED);
    if (!size || size > 32768) return {};
    std::wstring name(size, L'\0');
    const DWORD written = GetFinalPathNameByHandleW(directory, name.data(), size, FILE_NAME_NORMALIZED);
    if (!written || written >= size) return {};
    name.resize(written);
    return name;
}
bool SameRootDirectory(const std::wstring& root, const std::wstring& candidate) {
    const auto first = OpenDirectory(root), second = OpenDirectory(candidate);
    if (!first || !second) return false;
    FILE_ID_INFO a{}, b{};
    const bool haveFirst = GetFileInformationByHandleEx(first.value, FileIdInfo, &a, sizeof(a)) != FALSE;
    if (!haveFirst && !FileIdUnsupported(GetLastError())) return false;
    const bool haveSecond = GetFileInformationByHandleEx(second.value, FileIdInfo, &b, sizeof(b)) != FALSE;
    if (!haveSecond && !FileIdUnsupported(GetLastError())) return false;
    if (haveFirst && haveSecond)
        return a.VolumeSerialNumber == b.VolumeSerialNumber && std::memcmp(&a.FileId, &b.FileId, sizeof(a.FileId)) == 0;
    BY_HANDLE_FILE_INFORMATION left{}, right{};
    if (GetFileInformationByHandle(first.value, &left) && GetFileInformationByHandle(second.value, &right)
        && left.dwVolumeSerialNumber && right.dwVolumeSerialNumber
        && (left.nFileIndexHigh || left.nFileIndexLow) && (right.nFileIndexHigh || right.nFileIndexLow))
        return left.dwVolumeSerialNumber == right.dwVolumeSerialNumber
            && left.nFileIndexHigh == right.nFileIndexHigh && left.nFileIndexLow == right.nFileIndexLow;
    // Ask the filesystem for the spelling of the opened directories. Compare exactly
    // so a case-sensitive sibling can never be accepted by folding its name.
    const auto name = NormalizedHandlePath(first.value);
    return !name.empty() && name == NormalizedHandlePath(second.value);
}
}
std::wstring FullPath(const std::wstring& input) { return NormalizedPath(input).Take(); }
DWORD CheckPlainPath(const std::wstring& path) { return NormalizedPath(path).Check(); }
void CheckEntryPaths(const std::wstring& target, const std::wstring& directory) {
    NormalizedPath targetPath(target), directoryPath(directory);
    const auto file = targetPath.View(), folder = directoryPath.View();
    // The file walk also checks each exact ancestor. Never reuse a partial
    // name or a case-insensitive match, or any result from an earlier call.
    const bool ancestor = file.size() > folder.size() && file[folder.size()] == L'\\' &&
        file.compare(0, folder.size(), folder) == 0;
    const auto attrs = targetPath.Check();
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY)) throw Invalid("entry-missing");
    const auto dir = ancestor ? ParentAttributes(folder.data()) : directoryPath.Check();
    if (dir == INVALID_FILE_ATTRIBUTES || !(dir & FILE_ATTRIBUTE_DIRECTORY)) throw Invalid("working-directory-missing");
    if (dir & FILE_ATTRIBUTE_REPARSE_POINT) throw Invalid("redirected-path");
}
DWORD CheckPathUnderRoot(const std::wstring& path, const std::wstring& root) {
    NormalizedPath resolved(path);
    const auto full = resolved.View();
    if (root.empty()) throw Invalid("outside-test-root");
    const auto separator = root.back() == L'\\' ? root.size() - 1 : root.size();
    if (full.size() <= separator + 1 || full[separator] != L'\\') throw Invalid("outside-test-root");
    if (full.compare(0, root.size(), root) != 0) {
        const std::wstring candidate(full.substr(0, root.size()));
        if (!SamePath(root, candidate) || !SameRootDirectory(root, candidate)) throw Invalid("outside-test-root");
    }
    return resolved.Check();
}
static std::string ReadPlainBytes(const std::wstring& path, Handle& f, size_t maximum, DWORD flags, bool optional = false) {
    const auto attributes = CheckPlainPath(path);
    if (optional && attributes == INVALID_FILE_ATTRIBUTES) return {};
    f.Reset(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT | flags, nullptr));
    if (!f) throw IoError(GetLastError());
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(f.value, &info)) throw IoError(GetLastError());
    if (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) throw Invalid("not-plain-file");
    if ((flags & FILE_FLAG_OPEN_NO_RECALL) && (info.dwFileAttributes &
        (FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS)))
        throw Invalid("offline-file");
    if (info.nFileSizeHigh || info.nFileSizeLow > maximum) throw Invalid("file-too-large");
    std::string out(info.nFileSizeLow, '\0'); DWORD got = 0;
    if (!ReadFile(f.value, out.data(), static_cast<DWORD>(out.size()), &got, nullptr) || got != out.size()) throw IoError(ERROR_READ_FAULT);
    return out;
}
std::string ReadBytes(const std::wstring& path, size_t maximum) {
    Handle file;
    return ReadPlainBytes(path, file, maximum, 0);
}
bool ReadOptionalBytes(const std::wstring& path, std::string& bytes, size_t maximum) {
    Handle file;
    bytes = ReadPlainBytes(path, file, maximum, 0, true);
    return static_cast<bool>(file);
}
std::string ReadLockedBytes(const std::wstring& path, Handle& lock, size_t maximum) {
    return ReadPlainBytes(path, lock, maximum, FILE_FLAG_OPEN_NO_RECALL);
}
void WriteTemporaryBytes(HANDLE file, std::string_view bytes) {
    DWORD written = 0;
    if (bytes.size() > MAXDWORD) throw Invalid("output-too-large");
    if (!WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr)) throw IoError(GetLastError());
    if (written != bytes.size()) throw IoError(ERROR_WRITE_FAULT);
}
void WriteBytes(HANDLE file, std::string_view bytes) {
    WriteTemporaryBytes(file, bytes);
    if (!FlushFileBuffers(file)) throw IoError(GetLastError());
}
// Reserve the larger stack frame only during a large comparison. No heap allocation on rollback.
template<size_t Block>
__declspec(noinline) static void CompareBlocks(HANDLE file, std::string_view expected) {
    char buffer[Block];
    for (size_t offset = 0; offset < expected.size();) {
        const DWORD count = static_cast<DWORD>(std::min(sizeof(buffer), expected.size() - offset));
        DWORD got = 0;
        if (!ReadFile(file, buffer, count, &got, nullptr)) throw IoError(GetLastError());
        if (got != count) throw IoError(ERROR_READ_FAULT);
        if (memcmp(buffer, expected.data() + offset, count)) throw IoError(ERROR_RETRY);
        offset += count;
    }
}
void CheckFileContents(HANDLE file, std::string_view expected, const FileRevision* revision) {
    if (revision) {
        FILE_ID_INFO current{};
        if (!GetFileInformationByHandleEx(file, FileIdInfo, &current, sizeof(current))) throw IoError(GetLastError());
        FILE_BASIC_INFO basic{};
        if (!GetFileInformationByHandleEx(file, FileBasicInfo, &basic, sizeof(basic))) throw IoError(GetLastError());
        if (current.VolumeSerialNumber != revision->id.VolumeSerialNumber
            || memcmp(&current.FileId, &revision->id.FileId, sizeof(current.FileId))
            || basic.ChangeTime.QuadPart != revision->basic.ChangeTime.QuadPart
            || basic.LastWriteTime.QuadPart != revision->basic.LastWriteTime.QuadPart
            || basic.FileAttributes != revision->basic.FileAttributes) throw IoError(ERROR_RETRY);
    }
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(file, &info)) throw IoError(GetLastError());
    if ((info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))
        || info.nFileSizeHigh || info.nFileSizeLow != expected.size()) throw IoError(ERROR_RETRY);
    // Leave room for locals within the 16 KiB stack frame budget.
    constexpr size_t largeBlock = 15 * 1024;
    if (expected.size() >= largeBlock) CompareBlocks<largeBlock>(file, expected);
    else CompareBlocks<4096>(file, expected);
}
void RemoveUnchangedFile(const std::wstring& path, std::string_view expected, const FileRevision* revision) {
    CheckPlainPath(path);
    Handle file(CreateFileW(path.c_str(), GENERIC_READ | DELETE, FILE_SHARE_READ, nullptr,
        OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!file) throw IoError(GetLastError());
    CheckFileContents(file.value, expected, revision);
    FILE_DISPOSITION_INFO disposition{TRUE};
    if (!SetFileInformationByHandle(file.value, FileDispositionInfo, &disposition, sizeof(disposition)))
        throw IoError(GetLastError());
}
void ResultFile::Reserve(const std::wstring& input) {
    if (file) throw Invalid("result-already-reserved");
    const auto path = FullPath(input); CheckPlainPath(path);
    file.value = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (!file) throw IoError(GetLastError());
}
void ResultFile::Write(const Json& result) { WriteBytes(file.value, WriteJson(result)); }
DWORD TokenUserSid(HANDLE token, std::wstring& user) {
    // TOKEN_USER points to the SID in the remainder of the returned buffer.
    struct { TOKEN_USER info; BYTE sid[SECURITY_MAX_SID_SIZE]; } storage;
    DWORD size = 0;
    if (!GetTokenInformation(token, TokenUser, &storage, sizeof(storage), &size)) return GetLastError();
    if (size < sizeof(TOKEN_USER) || !storage.info.User.Sid) return ERROR_INVALID_SID;
    LPWSTR sid = nullptr;
    if (!ConvertSidToStringSidW(storage.info.User.Sid, &sid)) return GetLastError();
    native::LocalPtr<wchar_t> ownedSid(sid);
    user.assign(sid);
    return ERROR_SUCCESS;
}
DWORD CurrentUserSid(std::wstring& user) {
    return TokenUserSid(GetCurrentProcessToken(), user);
}
DWORD OpenUserMutex(const std::wstring& suffix, HANDLE& mutex) {
    mutex = nullptr;
    std::wstring user;
    if (const DWORD error = CurrentUserSid(user)) return error;
    std::wstring name, dacl;
    constexpr wchar_t prefix[] = L"Global\\Community.ChatGPTLauncher.", access[] = L"D:P(A;;GA;;;SY)(A;;GA;;;";
    name.reserve(_countof(prefix) + user.size() + suffix.size());
    name.append(prefix).append(user).push_back(L'.');
    name.append(suffix);
    dacl.reserve(_countof(access) + user.size());
    dacl.append(access).append(user).push_back(L')');
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(dacl.c_str(), SDDL_REVISION_1, &sd, nullptr)) return GetLastError();
    native::LocalPtr<void> ownedDescriptor(sd);
    SECURITY_ATTRIBUTES security{sizeof(security), sd, FALSE};
    mutex = CreateMutexW(&security, FALSE, name.c_str());
    const DWORD error = GetLastError();
    return mutex && error != ERROR_ALREADY_EXISTS ? ERROR_SUCCESS : error;
}
DWORD UserLock::Acquire(const std::wstring& identity, DWORD waitMs) {
    if (owned) return ERROR_SUCCESS;
    // Preserve the deployed writer lock's per-user/per-root name.
    unsigned long long hash = 14695981039346656037ull;
    for (auto c : identity) { hash ^= static_cast<unsigned>(towupper(c)); hash *= 1099511628211ull; }
    return AcquireNamed(std::to_wstring(hash), waitMs);
}
DWORD UserLock::AcquireForSetup(const setup::Paths& paths, bool isolated, DWORD waitMs) {
    if (!isolated) return Acquire(paths.settingsLink, waitMs);
    if (owned) return ERROR_SUCCESS;
    // The fixture root exists even on the first run, before state/settings.lnk is created.
    const auto rootPath = ParentPath(paths.defaultDirectory);
    const auto root = OpenDirectory(rootPath);
    if (!root) return GetLastError();
    FILE_ID_INFO id{};
    if (!GetFileInformationByHandleEx(root.value, FileIdInfo, &id, sizeof(id))) {
        const DWORD error = GetLastError();
        // Keep the previous locking behavior on filesystems without volume/file IDs.
        if (FileIdUnsupported(error)) return Acquire(paths.settingsLink, waitMs);
        return error;
    }
    auto name = L"Fixture." + std::to_wstring(id.VolumeSerialNumber) + L".";
    constexpr wchar_t hex[] = L"0123456789abcdef";
    for (const BYTE byte : id.FileId.Identifier) {
        name.push_back(hex[byte >> 4]);
        name.push_back(hex[byte & 15]);
    }
    return AcquireNamed(name, waitMs);
}
DWORD UserLock::AcquireNamed(const std::wstring& name, DWORD waitMs) {
    mutex.Reset();
    const DWORD error = OpenUserMutex(name, mutex.value);
    if (!mutex) return error;
    const DWORD result = WaitForSingleObject(mutex.value, waitMs);
    if (result == WAIT_OBJECT_0 || result == WAIT_ABANDONED) { owned = true; return ERROR_SUCCESS; }
    return result == WAIT_TIMEOUT ? ERROR_BUSY : GetLastError();
}
}
