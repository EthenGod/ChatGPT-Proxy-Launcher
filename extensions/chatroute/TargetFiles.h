// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <windows.h>
#include <string>

namespace route::relay {
enum class Match { Unavailable, Different, Exact };
Match matchFile(HANDLE file,LONGLONG expected,const char* hex);

inline constexpr wchar_t skyFamily[]=L"OpenAI.Codex_2p2nqsd0c76g0";
// Prepared once by the worker before opening the capture handle. No writable
// cache, configuration override or handle to the installation survives.
struct StoreImage {
    std::wstring package,path;
    LONGLONG size{};
    char hash[65]{};
    bool matches(const wchar_t* fullName,const wchar_t* image) const {
        return size>0 && !package.empty() && !path.empty() && fullName && image && package==fullName && path==image;
    }
};
StoreImage updatedSkydive(UINT64 baseline,LONGLONG knownSize,const char (&knownHash)[65]) noexcept;
} // namespace route::relay
