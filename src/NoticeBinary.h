// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "FileSha256.h"
#include <string>

namespace notice {
inline constexpr wchar_t Program[] = L"ChatGPTLauncherNotice.exe";
inline constexpr int DigestResource = 104;
inline constexpr DWORD MaxProgramBytes = 8 * 1024 * 1024;
inline const void* ExpectedHash(HMODULE launcher) noexcept {
    HRSRC resource = FindResourceW(launcher, MAKEINTRESOURCEW(DigestResource), RT_RCDATA);
    if (!resource || SizeofResource(launcher,resource)!=32) return nullptr;
    const auto loaded = LoadResource(launcher, resource);
    return loaded ? LockResource(loaded) : nullptr;
}
inline bool MatchesBuild(HMODULE launcher, const BYTE* data, DWORD size) noexcept {
    const auto* expected=ExpectedHash(launcher);
    if (!expected || !data || !size || size>MaxProgramBytes) return false;
    BYTE digest[32]{};
    const auto result = BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, const_cast<BYTE*>(data), size, digest, sizeof(digest));
    return result >= 0 && memcmp(expected, digest, sizeof(digest)) == 0;
}
// Read through the locked handle. A short read or media failure must be a
// normal verification failure, not a fault while paging a mapped executable.
inline bool MatchesFile(HANDLE file,DWORD remaining) noexcept {
    const auto* expected=ExpectedHash(nullptr);
    if (!expected || !remaining || remaining>MaxProgramBytes) return false;
    return integrity::MatchesSha256(file, remaining, expected);
}
inline bool MatchesInstalled(const std::wstring& launcher, const BYTE* data, size_t size) noexcept {
    if (size > MaxProgramBytes) return false;
    const auto file = LoadLibraryExW(launcher.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    if (!file) return false;
    const bool match = MatchesBuild(file, data, static_cast<DWORD>(size));
    FreeLibrary(file);
    return match;
}
} // namespace notice
