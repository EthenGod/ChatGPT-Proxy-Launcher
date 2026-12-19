// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <windows.h>
#include <bcrypt.h>
#include <cstring>
#include <string>
#pragma comment(lib, "bcrypt.lib")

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
    BCRYPT_HASH_HANDLE hash{};
    if (BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE,&hash,nullptr,0,nullptr,0,0)<0) return false;
    struct Release { BCRYPT_HASH_HANDLE h; ~Release(){ BCryptDestroyHash(h); } } release{hash};
    BYTE buffer[8192],digest[32];
    while (remaining) {
        const DWORD request=remaining>sizeof(buffer) ? static_cast<DWORD>(sizeof(buffer)) : remaining;
        DWORD bytes=0;
        if (!ReadFile(file,buffer,request,&bytes,nullptr) || bytes!=request ||
            BCryptHashData(hash,buffer,bytes,0)<0) return false;
        remaining-=bytes;
    }
    return BCryptFinishHash(hash,digest,sizeof(digest),0)>=0 && !memcmp(expected,digest,sizeof(digest));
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
