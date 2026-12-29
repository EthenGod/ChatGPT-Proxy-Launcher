// SPDX-License-Identifier: GPL-3.0-only
#include "../src/AutomationIO.h"
#include "../extensions/chatroute/Context.h"
#include "MemoryFault.h"
#include <stdio.h>

static std::wstring probePath, renamePath;
static bool probe = false, writeBlocked = false, renameBlocked = false, failRemoval = false;
static unsigned dispositionCalls = 0, reads = 0, shortenAt = 0;
static std::wstring inspectedPath;
static DWORD inspectionError = ERROR_SUCCESS;
static DWORD WINAPI TestAttributes(PCWSTR path) {
    if (inspectedPath != path) return GetFileAttributesW(path);
    if (!inspectionError) return FILE_ATTRIBUTE_NORMAL;
    SetLastError(inspectionError);
    return INVALID_FILE_ATTRIBUTES;
}
static DWORD fileIdError = ERROR_SUCCESS;
static bool omitLegacyId = false;
static BOOL WINAPI TestFileInformation(HANDLE file, LPBY_HANDLE_FILE_INFORMATION info) {
    const auto ok = GetFileInformationByHandle(file, info);
    if (ok && omitLegacyId) { info->nFileIndexHigh = 0; info->nFileIndexLow = 0; }
    return ok;
}
static BOOL WINAPI TestGetInformationEx(HANDLE file, FILE_INFO_BY_HANDLE_CLASS kind, LPVOID data, DWORD bytes) {
    if (kind == FileIdInfo && fileIdError) { SetLastError(fileIdError); return FALSE; }
    return GetFileInformationByHandleEx(file, kind, data, bytes);
}
static BOOL WINAPI TestSetInformation(HANDLE file, FILE_INFO_BY_HANDLE_CLASS kind, LPVOID data, DWORD bytes) {
    if (kind == FileDispositionInfo) {
        ++dispositionCalls;
        if (probe) {
            HANDLE writer = CreateFileW(probePath.c_str(), GENERIC_WRITE,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
            writeBlocked = writer == INVALID_HANDLE_VALUE && GetLastError() == ERROR_SHARING_VIOLATION;
            if (writer != INVALID_HANDLE_VALUE) CloseHandle(writer);
            renameBlocked = !MoveFileExW(probePath.c_str(), renamePath.c_str(), 0)
                && GetLastError() == ERROR_SHARING_VIOLATION;
        }
        if (failRemoval) { SetLastError(ERROR_ACCESS_DENIED); return FALSE; }
    }
    return SetFileInformationByHandle(file, kind, data, bytes);
}
static BOOL WINAPI TestRead(HANDLE file, LPVOID data, DWORD count, LPDWORD got, LPOVERLAPPED overlapped) {
    ++reads;
    return ReadFile(file, data, reads == shortenAt && count ? count - 1 : count, got, overlapped);
}
static DWORD writeFault = ERROR_SUCCESS;
static ULONGLONG* expireOnWrite = nullptr;
static BOOL WINAPI TestWrite(HANDLE file, LPCVOID data, DWORD count, LPDWORD written, LPOVERLAPPED overlapped) {
    if (writeFault == ERROR_ACCESS_DENIED) { SetLastError(writeFault); return FALSE; }
    if (writeFault == ERROR_WRITE_FAULT && count) --count;
    if (expireOnWrite) *expireOnWrite = 0;
    return WriteFile(file, data, count, written, overlapped);
}
#define SetFileInformationByHandle TestSetInformation
#define GetFileAttributesW TestAttributes
#define ReadFile TestRead
#define WriteFile TestWrite
#define GetFileInformationByHandleEx TestGetInformationEx
#define GetFileInformationByHandle TestFileInformation
#include "../src/AutomationIO.cpp"
#undef GetFileInformationByHandle
#undef GetFileInformationByHandleEx
#undef SetFileInformationByHandle
#undef ReadFile
#undef WriteFile
#undef GetFileAttributesW

#define REQUIRE(x) do { if (!(x)) { printf("FAIL file line %d: %s\n", __LINE__, #x); return 20; } } while (0)
static void Write(const std::wstring& path, const std::string& value) {
    automation::Handle file(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr));
    if (!file) throw automation::IoError(GetLastError());
    automation::WriteBytes(file.value, value);
}
static DWORD Remove(const std::wstring& path, std::string_view expected) {
    try { automation::RemoveUnchangedFile(path, expected); return 0; }
    catch (const automation::IoError& error) { return error.code; }
}
static int CheckRouteReplies(const std::wstring& root) {
    const auto deadline = GetTickCount64() + 10000;
    for (const DWORD error : {ERROR_ACCESS_DENIED, ERROR_WRITE_FAULT, ERROR_SUCCESS}) {
        route::Context attempt;
        attempt.reply = root + L"\\attempt-" + std::to_wstring(error) + L".json";
        attempt.deadline = deadline;
        writeFault = error;
        // A complete write can also finish after the attempt's deadline.
        if (!error) expireOnWrite = &attempt.deadline;
        DWORD failed = ERROR_SUCCESS;
        try { REQUIRE(!attempt.Send(L"ready")); }
        catch (const automation::IoError& e) { failed = e.code; }
        writeFault = ERROR_SUCCESS;
        expireOnWrite = nullptr;
        REQUIRE(failed == error && !attempt.Send(L"ready"));
        REQUIRE(GetFileAttributesW(attempt.reply.c_str()) == INVALID_FILE_ATTRIBUTES);
        const auto size = automation::WriteJson(attempt.response).size();
        REQUIRE(automation::ReadBytes(attempt.reply + L".tmp").size() ==
            (error == ERROR_ACCESS_DENIED ? 0 : size - (error == ERROR_WRITE_FAULT)));
    }
    route::Context first, second, third;
    first.reply = second.reply = third.reply = root + L"\\reply.json";
    first.deadline = second.deadline = third.deadline = deadline;
    REQUIRE(first.Send(L"ready") && !first.Send(L"failed"));
    REQUIRE(!second.Send(L"failed") && !third.Send(L"ready"));
    REQUIRE(automation::ReadBytes(first.reply) == automation::WriteJson(first.response));
    REQUIRE(automation::ReadBytes(second.reply + L".tmp") == automation::WriteJson(second.response));
    return 0;
}
#if defined(NTDDI_WIN11_ZN) && NTDDI_VERSION >= NTDDI_WIN11_ZN
static DWORD statError = 0, statTag = 0, statAttributes = FILE_ATTRIBUTE_DIRECTORY;
static BOOL WINAPI TestStat(PCWSTR, FILE_INFO_BY_NAME_CLASS kind, PVOID buffer, ULONG size) {
    if (kind != FileStatBasicByNameInfo || size != sizeof(FILE_STAT_BASIC_INFORMATION)) {
        SetLastError(ERROR_BAD_LENGTH);
        return FALSE;
    }
    if (statError) { SetLastError(statError); return FALSE; }
    auto& info = *static_cast<FILE_STAT_BASIC_INFORMATION*>(buffer);
    info.FileAttributes = statAttributes;
    info.ReparseTag = statTag;
    return TRUE;
}
#endif
int wmain(int argc, wchar_t** argv) {
    if (argc != 2) return 2;
    try {
        const auto root = std::wstring(argv[1]) + L"\\files-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
        REQUIRE(CreateDirectoryW(root.c_str(), nullptr));
        REQUIRE(!CheckRouteReplies(root));
        auto alias = root;
        alias.replace(alias.rfind(L'\\') + 1, 5, L"FILES");
        if (GetFileAttributesW(alias.c_str()) != INVALID_FILE_ATTRIBUTES) {
            const auto other = root + L"-other";
            REQUIRE(CreateDirectoryW(other.c_str(), nullptr));
            fileIdError = ERROR_NOT_SUPPORTED;
            for (const bool pathOnly : {false, true}) {
                omitLegacyId = pathOnly;
                automation::CheckPathUnderRoot(alias + L"\\child.exe", root);
                REQUIRE(!automation::SameRootDirectory(root, other));
            }
            omitLegacyId = false;
            fileIdError = ERROR_ACCESS_DENIED;
            bool refused = false;
            try { automation::CheckPathUnderRoot(alias + L"\\child.exe", root); } catch (const automation::Invalid&) { refused = true; }
            REQUIRE(refused);
            fileIdError = ERROR_SUCCESS;
        }
        const auto changed = root + L"\\changed.json"; Write(changed, "foreign");
#if defined(NTDDI_WIN11_ZN) && NTDDI_VERSION >= NTDDI_WIN11_ZN
        // The binding can be missing or a filesystem can reject the information class.
        const auto path = root.c_str();
        const auto ordinary = GetFileAttributesW(path);
        REQUIRE(automation::ParentAttributes(path, nullptr) == ordinary);
        REQUIRE(automation::ParentAttributes(path) == ordinary);
        for (const DWORD error : {ERROR_INVALID_FUNCTION, ERROR_NOT_SUPPORTED, ERROR_CALL_NOT_IMPLEMENTED,
                                  ERROR_INVALID_PARAMETER, ERROR_FILE_NOT_FOUND, ERROR_PATH_NOT_FOUND}) {
            statError = error;
            REQUIRE(automation::ParentAttributes(path, TestStat) == ordinary);
        }
        for (const DWORD error : {ERROR_ACCESS_DENIED, ERROR_SHARING_VIOLATION}) {
            statError = error;
            REQUIRE(automation::ParentAttributes(path, TestStat) == INVALID_FILE_ATTRIBUTES && GetLastError() == error);
        }
        statError = 0;
        for (const auto tag : {IO_REPARSE_TAG_MOUNT_POINT, IO_REPARSE_TAG_SYMLINK}) {
            statTag = tag;
            REQUIRE(automation::ParentAttributes(path, TestStat) == (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT));
        }
        statTag = 0;
        statAttributes = FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY;
        REQUIRE(automation::ParentAttributes(path, TestStat) == statAttributes);
        statAttributes = 0;
        REQUIRE(automation::ParentAttributes(path, TestStat) == ordinary);
#endif
        // Common checks must still work while the C++ allocator is failing.
        // In particular, this path is used during exception unwinding.
        if (changed.size() < 512) {
            memory_fault::Scope deny(0);
            REQUIRE(automation::CheckPlainPath(root) & FILE_ATTRIBUTE_DIRECTORY);
            REQUIRE(automation::CheckPathUnderRoot(changed, root) != INVALID_FILE_ATTRIBUTES);
            automation::CheckEntryPaths(changed, root);
            REQUIRE(!memory_fault::calls);
        }
        // Exercise both sides of the inline capacity without accessing long paths.
        for (const size_t length : {size_t(511), size_t(512), size_t(513), size_t(2048)}) {
            auto sample = root.substr(0, 3);
            while (sample.size() + 80 < length) sample.append(79, L'a').push_back(L'\\');
            sample.append(length - sample.size(), L'b');
            REQUIRE(automation::FullPath(sample) == sample);
            REQUIRE(automation::FullPath(sample + L"\\") == sample);
            bool rejected = false;
            try { automation::FullPath(sample + L"\\NuL.dat"); }
            catch (const automation::Invalid&) { rejected = true; }
            REQUIRE(rejected);
        }
        REQUIRE(automation::CheckPlainPath(root) & FILE_ATTRIBUTE_DIRECTORY);
        REQUIRE(automation::CheckPlainPath(changed) == GetFileAttributesW(changed.c_str()));
        REQUIRE(automation::CheckPathUnderRoot(changed, root) != INVALID_FILE_ATTRIBUTES);
        const auto absent = root + L"\\absent.json";
        REQUIRE(automation::CheckPlainPath(absent) == INVALID_FILE_ATTRIBUTES);
        REQUIRE(automation::CheckPathUnderRoot(absent, root) == INVALID_FILE_ATTRIBUTES);
        std::string bytes = "stale";
        REQUIRE(!automation::ReadOptionalBytes(absent, bytes, 64) && bytes.empty());
        REQUIRE(automation::ReadOptionalBytes(changed, bytes, 64) && bytes == "foreign");
        bool conflict = false;
        try { automation::CheckPathUnderRoot(changed + L"\\child.json", root); }
        catch (const automation::IoError& e) { conflict = e.code == ERROR_DIRECTORY; }
        REQUIRE(conflict);
        // The file was present at inspection but vanished before opening, or was inaccessible.
        inspectedPath = absent;
        for (DWORD code : {ERROR_SUCCESS, ERROR_ACCESS_DENIED}) {
            inspectionError = code;
            DWORD failed = ERROR_SUCCESS;
            try { REQUIRE(automation::CheckPlainPath(absent) == FILE_ATTRIBUTE_NORMAL); }
            catch (const automation::IoError& e) { failed = e.code; }
            REQUIRE(failed == code);
            failed = ERROR_SUCCESS;
            try { automation::ReadOptionalBytes(absent, bytes, 64); }
            catch (const automation::IoError& e) { failed = e.code; }
            REQUIRE(failed == (code ? code : ERROR_FILE_NOT_FOUND));
        }
        inspectedPath.clear();
        REQUIRE(Remove(changed, "managed") == ERROR_RETRY && dispositionCalls == 0);
        REQUIRE(automation::ReadBytes(changed) == "foreign");
        REQUIRE(Remove(changed, "different size") == ERROR_RETRY && dispositionCalls == 0);
        const auto locked = root + L"\\locked.json"; Write(locked, "managed");
        {
            automation::Handle reader(CreateFileW(locked.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr));
            REQUIRE(reader && Remove(locked, "managed") == ERROR_SHARING_VIOLATION);
        }
        REQUIRE(automation::ReadBytes(locked) == "managed");
        shortenAt = reads + 1; const DWORD readError = Remove(locked, "managed"); shortenAt = 0;
        REQUIRE(readError == ERROR_READ_FAULT && automation::ReadBytes(locked) == "managed");
        failRemoval = true; const DWORD deleteError = Remove(locked, "managed"); failRemoval = false;
        REQUIRE(deleteError == ERROR_ACCESS_DENIED && automation::ReadBytes(locked) == "managed");

        const std::string large(1024 * 1024 + 3, 'x');
        probePath = root + L"\\verified.json"; renamePath = root + L"\\replaced.json";
        Write(probePath, large);
        auto mismatch = large;
        mismatch[15 * 1024] ^= 1;
        reads = 0;
        REQUIRE(Remove(probePath, mismatch) == ERROR_RETRY && reads == 2);
        mismatch = large;
        mismatch.back() ^= 1;
        reads = 0;
        REQUIRE(Remove(probePath, mismatch) == ERROR_RETRY && reads == 69);
        reads = 0; shortenAt = 69;
        REQUIRE(Remove(probePath, large) == ERROR_READ_FAULT && reads == 69);
        reads = shortenAt = 0;
        probe = true;
        DWORD handlesBefore = 0, handlesAfter = 0;
        REQUIRE(GetProcessHandleCount(GetCurrentProcess(), &handlesBefore));
        size_t allocated = 0;
        {
            memory_fault::Scope count;
            automation::RemoveUnchangedFile(probePath, large);
            allocated = memory_fault::bytes;
        }
        probe = false;
        REQUIRE(GetProcessHandleCount(GetCurrentProcess(), &handlesAfter) && handlesBefore == handlesAfter);
        REQUIRE(writeBlocked && renameBlocked && reads == 69 && allocated < large.size());
        REQUIRE(GetFileAttributesW(probePath.c_str()) == INVALID_FILE_ATTRIBUTES);
        REQUIRE(GetFileAttributesW(renamePath.c_str()) == INVALID_FILE_ATTRIBUTES);
        const auto empty = root + L"\\empty.json"; Write(empty, "");
        REQUIRE(automation::ReadOptionalBytes(empty, bytes, 0) && bytes.empty());
        REQUIRE(Remove(empty, {}) == 0 && GetFileAttributesW(empty.c_str()) == INVALID_FILE_ATTRIBUTES);
        REQUIRE(Remove(empty, {}) == ERROR_FILE_NOT_FOUND);
        printf("PASS verified file removal: concurrent write/rename blocked, content/size mismatch, locked file, short read, delete failure, empty file and handle lifetime; optional read races, 1 MiB comparison (69 reads) allocated %zu bytes\n", allocated);
        return 0;
    } catch (...) { puts("FAIL unexpected file test exception"); return 20; }
}
