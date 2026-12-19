// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "NoticeBinary.h"
#include "AutomationIO.h"
#include "StartupApps.h"

namespace notice {
// Open only on failure. Do not search PATH or launch a different same-named file.
inline bool StartNotice(const std::wstring& payload) noexcept try {
    wchar_t path[MAX_PATH];
    const auto length=GetModuleFileNameW(nullptr,path,MAX_PATH);
    if (!length) return false;
    std::wstring module;
    if (length<MAX_PATH) module.assign(path,length);
    else {
        module.resize(32768);
        const auto size=GetModuleFileNameW(nullptr,module.data(),static_cast<DWORD>(module.size()));
        if (!size || size>=module.size()) return false;
        module.resize(size);
    }
    if (!companions::LocalPath(module.c_str())) return false;
    const auto folder = automation::ParentPath(module);
    if (folder.empty()) return false;
    const auto program = folder + (folder.back() == L'\\' ? L"" : L"\\") + Program;
    automation::CheckPlainPath(program);
    automation::Handle file(CreateFileW(program.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,
        OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    if (!file || !GetFileInformationByHandle(file.value,&info)
        || (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY))
        || info.nFileSizeHigh || !info.nFileSizeLow || info.nFileSizeLow > MaxProgramBytes) return false;
    if (!MatchesFile(file.value,info.nFileSizeLow)) return false;
    auto command = automation::Quote(program) + L" --notify " + automation::Quote(payload);
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(program.c_str(),command.data(),nullptr,nullptr,FALSE,0,nullptr,folder.c_str(),&si,&pi))
        return false;
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    return true;
} catch (...) { return false; } // Invalid paths and low memory must not bypass the failure return.
} // namespace notice
