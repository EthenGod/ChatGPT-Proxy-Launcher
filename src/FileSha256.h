// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <windows.h>
#include <bcrypt.h>
#include <cstring>
#pragma comment(lib, "bcrypt.lib")

namespace integrity {
// The caller has already checked the length on this read-locked handle.
// Short reads and media errors must not look like a complete file.
inline bool MatchesSha256(HANDLE file, DWORD remaining, const void* expected) noexcept {
    BCRYPT_HASH_HANDLE hash{};
    if (!expected || !remaining || BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &hash, nullptr, 0, nullptr, 0, 0) < 0)
        return false;
    struct Release { BCRYPT_HASH_HANDLE h; ~Release() { BCryptDestroyHash(h); } } release{hash};
    BYTE buffer[32768], digest[32];
    while (remaining) {
        const DWORD request = remaining > sizeof(buffer) ? static_cast<DWORD>(sizeof(buffer)) : remaining;
        DWORD bytes = 0;
        if (!ReadFile(file, buffer, request, &bytes, nullptr) || bytes != request ||
            BCryptHashData(hash, buffer, bytes, 0) < 0) return false;
        remaining -= bytes;
    }
    return BCryptFinishHash(hash, digest, sizeof(digest), 0) >= 0 && !memcmp(expected, digest, sizeof(digest));
}
} // namespace integrity
