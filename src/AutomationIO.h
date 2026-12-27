// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "AutomationJson.h"
#include <string_view>

namespace setup { struct Paths; }

namespace automation {
struct Handle {
    HANDLE value = INVALID_HANDLE_VALUE;
    Handle() = default;
    explicit Handle(HANDLE h) : value(h) {}
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() { if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value); }
    void Reset(HANDLE h = INVALID_HANDLE_VALUE) { if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value); value = h; }
    explicit operator bool() const { return value && value != INVALID_HANDLE_VALUE; }
};
struct IoError { DWORD code; explicit IoError(DWORD value) : code(value ? value : ERROR_GEN_FAILURE) {} };
bool SamePath(const std::wstring& a, const std::wstring& b);
std::wstring FullPath(const std::wstring& path);
std::wstring ParentPath(const std::wstring& path);
// The input must not point into out. Escape one Windows argv item and append it.
void AppendQuoted(std::wstring& out, std::wstring_view value);
std::wstring Quote(const std::wstring& value);
// Optional maintenance and verification must not fetch offline placeholders.
inline constexpr bool PlainFileAvailable(DWORD attributes) noexcept {
    constexpr DWORD reject = FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY |
        FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS;
    return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & reject);
}
// Reject existing reparse points. Only a missing leaf/path returns INVALID_FILE_ATTRIBUTES.
DWORD CheckPlainPath(const std::wstring& path);
void CheckEntryPaths(const std::wstring& target, const std::wstring& directory);
// Strict descendant. Return the checked leaf attributes, or INVALID_FILE_ATTRIBUTES if absent.
DWORD CheckPathUnderRoot(const std::wstring& path, const std::wstring& root);
std::string ReadBytes(const std::wstring& path, size_t maximum = contract::JsonBytes);
// False only when absent during path validation. Later open/read failures still throw.
bool ReadOptionalBytes(const std::wstring& path, std::string& bytes, size_t maximum);
// Hold the same read-only handle from the first byte through a local verification pass.
std::string ReadLockedBytes(const std::wstring& path, Handle& lock, size_t maximum = contract::JsonBytes);
// Only for per-attempt, disposable data. Persistent results also require a flush.
void WriteTemporaryBytes(HANDLE file, std::string_view bytes);
void WriteBytes(HANDLE file, std::string_view bytes);
DWORD TokenUserSid(HANDLE token, std::wstring& user);
DWORD CurrentUserSid(std::wstring& user);
// On success or ERROR_ALREADY_EXISTS the caller owns the open, unowned mutex handle.
DWORD OpenUserMutex(const std::wstring& suffix, HANDLE& mutex);
struct FileRevision { FILE_ID_INFO id{}; FILE_BASIC_INFO basic{}; };
// Compare from offset zero on a fresh handle. Reject a changed file or identity with ERROR_RETRY.
void CheckFileContents(HANDLE file, std::string_view expected, const FileRevision* revision = nullptr);
// Hold the same read/delete handle through comparison and deletion.
void RemoveUnchangedFile(const std::wstring& path, std::string_view expected, const FileRevision* revision = nullptr);
class ResultFile {
    Handle file;
public:
    void Reserve(const std::wstring& path);
    void Write(const Json& result);
    // A fixed response can still be flushed when there is no memory for a JSON tree.
    template<size_t N> void WriteLiteral(const char (&json)[N]) {
        if (!file) throw IoError(ERROR_INVALID_HANDLE);
        WriteBytes(file.value, {json, N - 1});
    }
    bool Ready() const { return static_cast<bool>(file); }
};
class UserLock {
    Handle mutex;
    bool owned = false;
    DWORD AcquireNamed(const std::wstring& name, DWORD waitMs);
public:
    ~UserLock() { if (owned) ReleaseMutex(mutex.value); }
    DWORD Acquire(const std::wstring& identity, DWORD waitMs = contract::LockWaitMs);
    DWORD AcquireForSetup(const setup::Paths& paths, bool isolated, DWORD waitMs = contract::LockWaitMs);
};
}
