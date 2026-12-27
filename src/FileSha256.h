// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <windows.h>
#include <bcrypt.h>
#include <cstring>
#pragma comment(lib, "bcrypt.lib")

namespace integrity {
// The caller bounds the length and keeps its file or stream locked.
// Share the same full-read checks for local files and the verified package stream.
template<class Read>
bool HashContents(ULONGLONG remaining, BYTE (&digest)[32], Read read) {
    BCRYPT_HASH_HANDLE hash{};
    if (!remaining || BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &hash, nullptr, 0, nullptr, 0, 0) < 0)
        return false;
    struct Release { BCRYPT_HASH_HANDLE h; ~Release() { BCryptDestroyHash(h); } } release{hash};
    // Don't retain a large buffer in a resident worker, or depend on an
    // allocation to verify a file. Only large inputs request temporary pages.
    constexpr DWORD largeBlock = 64 * 1024;
    struct Scratch {
        BYTE* data;
        ~Scratch() { if (data) VirtualFree(data, 0, MEM_RELEASE); }
    } pages{remaining >= largeBlock ? static_cast<BYTE*>(
        VirtualAlloc(nullptr, largeBlock, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE)) : nullptr};
    BYTE local[8192];
    const DWORD capacity = pages.data ? largeBlock : sizeof(local);
    BYTE* buffer = pages.data ? pages.data : local;
    while (remaining) {
        const DWORD request = remaining > capacity ? capacity : static_cast<DWORD>(remaining);
        DWORD bytes = 0;
        if (!read(buffer, request, &bytes) || bytes != request ||
            BCryptHashData(hash, buffer, bytes, 0) < 0) return false;
        remaining -= bytes;
    }
    return BCryptFinishHash(hash, digest, sizeof(digest), 0) >= 0;
}

inline bool MatchesSha256(HANDLE file, DWORD remaining, const void* expected) noexcept {
    BYTE digest[32];
    return expected && HashContents(remaining, digest, [file](BYTE* data, DWORD count, DWORD* actual) {
        return ReadFile(file, data, count, actual, nullptr);
    }) && !memcmp(expected, digest, sizeof(digest));
}
} // namespace integrity
