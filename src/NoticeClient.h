// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "NoticeBinary.h"
#include "NoticeReport.h"
#include "AutomationIO.h"
#include "StartupApps.h"
#include <memory>

namespace notice {
// Open only on failure. Do not search PATH or launch a different same-named file.
inline bool StartNotice(const std::wstring& payload) noexcept try {
    // Encode never emits backslashes, quotes or NULs. Require that invariant
    // before wrapping the single bounded argument without an escaping pass.
    if (payload.empty() || payload.size()>Limit || payload.find_first_of(L"\\\"\0",0,3)!=payload.npos) return false;
    wchar_t path[MAX_PATH];
    const auto length=GetModuleFileNameW(nullptr,path,MAX_PATH);
    if (!length) return false;
    std::unique_ptr<wchar_t[]> extended;
    auto* folder=path;
    if (length>=MAX_PATH) {
        extended.reset(new wchar_t[32768]);
        folder=extended.get();
        const auto size=GetModuleFileNameW(nullptr,folder,32768);
        if (!size || size>=32768) return false;
    }
    if (!companions::LocalPath(folder)) return false;
    auto* separator=wcsrchr(folder,L'\\');
    if (!separator) return false;
    const auto prefix=static_cast<size_t>(separator-folder)+1;
    std::wstring program;
    program.reserve(prefix+_countof(Program)-1);
    program.append(folder,prefix).append(Program);
    // Reuse the module buffer for the working directory. Keep C:\ intact.
    folder[prefix==3 ? 3 : prefix-1]=0;
    constexpr wchar_t middle[]=L"\" --notify \"";
    constexpr size_t overhead=_countof(middle)+2; // Opening quote, separator, final quote, NUL.
    const size_t required=program.size()+payload.size()+overhead;
    if (required>32767) return false;
    if (!automation::PlainFileAvailable(automation::CheckPlainPath(program))) return false;
    automation::Handle file(CreateFileW(program.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,
        OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_OPEN_NO_RECALL,nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    if (!file || !GetFileInformationByHandle(file.value,&info)
        || !automation::PlainFileAvailable(info.dwFileAttributes)
        || info.nFileSizeHigh || !info.nFileSizeLow || info.nFileSizeLow > MaxProgramBytes) return false;
    if (!MatchesFile(file.value,info.nFileSizeLow)) return false;
    wchar_t local[MAX_PATH+Limit+overhead];
    std::unique_ptr<wchar_t[]> large;
    if (required>_countof(local)) large.reset(new wchar_t[required]);
    auto* command=large ? large.get() : local;
    auto* cursor=command;
    *cursor++=L'"';
    for (const auto part : {std::wstring_view(program),std::wstring_view(middle),std::wstring_view(payload)}) {
        CopyMemory(cursor,part.data(),part.size()*sizeof(wchar_t));
        cursor+=part.size();
    }
    *cursor++=L'"';
    *cursor=0;
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(program.c_str(),command,nullptr,nullptr,FALSE,0,nullptr,folder,&si,&pi))
        return false;
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    return true;
} catch (...) { return false; } // Invalid paths and low memory must not bypass the failure return.
} // namespace notice
