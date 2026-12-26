// SPDX-License-Identifier: GPL-3.0-only
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "StartupApps.h"
#include "NativeMemory.h"
#include "AutomationContract.h"
#include <shlobj.h>
#include <wrl/client.h>
#include <string>
#include <vector>

namespace companions {
namespace {
using Microsoft::WRL::ComPtr;
struct Search {
    HANDLE h;
    ~Search() { if (h != INVALID_HANDLE_VALUE) FindClose(h); }
};
struct Apartment {
    HRESULT hr = E_PENDING;
    bool Ready() {
        if (hr == E_PENDING) hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        return SUCCEEDED(hr) || hr == RPC_E_CHANGED_MODE;
    }
    ~Apartment() { if (SUCCEEDED(hr)) CoUninitialize(); }
};
using automation::contract::Guard;
struct ChildGuard {
    bool set = false;
    ~ChildGuard() { if (set) SetEnvironmentVariableW(Guard, nullptr); }
};
struct HostCache {
    struct Item { bool lookedUp = false; std::wstring path; } items[static_cast<size_t>(Kind::Count)];
    const std::wstring& Get(Kind kind) {
        auto& item = items[static_cast<size_t>(kind)];
        if (!item.lookedUp) { item.path = FindHost(kind); item.lookedUp = true; }
        return item.path;
    }
};
DWORD StartTarget(Kind kind, PCWSTR target, PCWSTR args, PCWSTR cwd, int show, Start start, HostCache& hosts) {
    if (kind == Kind::Exe) return start(target, args, cwd, show);
    const auto& host = hosts.Get(kind);
    if (host.empty()) return ERROR_MOD_NOT_FOUND;
    std::wstring parent;
    if (!cwd) {
        const auto split = wcsrchr(target, L'\\') - target;
        parent.assign(target, split == 2 ? 3 : static_cast<size_t>(split));
        cwd = parent.c_str();
    }
    if (kind != Kind::Batch) {
        PCWSTR prefix = kind == Kind::PowerShell ? L"-NoLogo -NoProfile -File " :
            kind == Kind::Jar ? L"-jar " : kind == Kind::Wsh ? L"//Nologo " : L"";
        std::wstring tail = std::wstring(prefix) + L"\"" + target + L"\"";
        if (*args) { tail += L' '; tail += args; }
        return start(host.c_str(), tail.c_str(), cwd, show);
    } else {
        // Fixed command only. Expand the quoted path once, with delayed expansion and AutoRun off.
        // Never append a shortcut's user-supplied argument tail to cmd /c.
        constexpr wchar_t var[] = L"CHATGPT_PROXY_LAUNCHER_BATCH_PATH";
        if (SetEnvironmentVariableW(var, target)) {
            const DWORD result = start(host.c_str(), L"/d /v:off /s /c \"\"%CHATGPT_PROXY_LAUNCHER_BATCH_PATH%\"\"", cwd, show);
            SetEnvironmentVariableW(var, nullptr);
            return result;
        }
        return GetLastError();
    }
}
void Dispatch(const std::wstring& folder, PCWSTR chat, Start start, Observe observe = nullptr, ULONGLONG deadline = MAXULONGLONG, Allow allow = nullptr) {
    if (!LocalPath(folder.c_str())) return;
    wchar_t flag[2];
    if (GetEnvironmentVariableW(Guard, flag, 2)) return;
    const DWORD attrs = GetFileAttributesW(folder.c_str());
    auto unreadable=[&] { if (observe) observe(L"StartupApps",ERROR_READ_FAULT); };
    if (attrs==INVALID_FILE_ATTRIBUTES) {
        const auto error=GetLastError();
        if (error!=ERROR_FILE_NOT_FOUND && error!=ERROR_PATH_NOT_FOUND) unreadable();
        return;
    }
    if (!(attrs&FILE_ATTRIBUTE_DIRECTORY) || (attrs&FILE_ATTRIBUTE_REPARSE_POINT)) { unreadable(); return; }
    WIN32_FIND_DATAW file{};
    Search search{FindFirstFileExW((folder + L"\\*").c_str(), FindExInfoBasic, &file, FindExSearchNameMatch, nullptr, 0)};
    if (search.h==INVALID_HANDLE_VALUE) {
        if (GetLastError()!=ERROR_FILE_NOT_FOUND) unreadable();
        return;
    }
    Apartment com;
    ChildGuard guard;
    HostCache hosts;
    // Allocate shortcut buffers once, and only when there is a shortcut to read.
    std::vector<wchar_t> buffers;
    do {
        if (GetTickCount64() >= deadline) { if (observe) observe(L"budget", ERROR_TIMEOUT); return; }
        if (file.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        auto kind = FileKind(file.cFileName);
        if (kind == Kind::Unknown) continue;
        const std::wstring path = folder + L"\\" + file.cFileName;
        PCWSTR exe = path.c_str(), args = L"", directory = nullptr;
        int show = -1;
        const bool fromShortcut = kind == Kind::Link;
        if (fromShortcut) {
            auto broken=[&] { if (observe) observe(path.c_str(),ERROR_BAD_FORMAT); };
            if (!com.Ready()) { broken(); continue; }
            ComPtr<IShellLinkW> shortcut; ComPtr<IPersistFile> persist;
            if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&shortcut)))
                || FAILED(shortcut->QueryInterface(IID_PPV_ARGS(&persist)))
                || FAILED(persist->Load(path.c_str(), STGM_READ))) { broken(); continue; }
            constexpr int capacity = 32768;
            if (buffers.empty()) buffers.resize(3 * capacity);
            auto target = buffers.data(), tail = target + capacity, cwd = tail + capacity;
            *target = *tail = *cwd = 0;
            if (FAILED(shortcut->GetPath(target, capacity, nullptr, 0))
                || FAILED(shortcut->GetArguments(tail, capacity)) || FAILED(shortcut->GetWorkingDirectory(cwd, capacity)) || !*target) { broken(); continue; }
            if (FAILED(shortcut->GetShowCmd(&show))) show = -1;
            exe = target; args = tail; directory = *cwd ? cwd : nullptr; kind = FileKind(target);
        }
        if (!_wcsicmp(exe, chat) || !ValidTarget(exe, args, directory ? directory : L"")) continue;
        if (allow && !allow(exe)) { if (observe) observe(path.c_str(), ERROR_ALREADY_EXISTS); continue; }
        // CreateProcess validates EXEs, but for scripts it only validates the interpreter.
        if (fromShortcut && kind != Kind::Exe) {
            const DWORD targetAttrs = GetFileAttributesW(exe);
            if (targetAttrs == INVALID_FILE_ATTRIBUTES || (targetAttrs & FILE_ATTRIBUTE_DIRECTORY)) {
                const auto reason=targetAttrs==INVALID_FILE_ATTRIBUTES ? GetLastError() : ERROR_FILE_NOT_FOUND;
                if (observe) observe(path.c_str(),reason);
                continue;
            }
        }
        // Descendants must not run the companion list again, including renamed copies of this launcher.
        if (!guard.set && !(guard.set = SetEnvironmentVariableW(Guard, L"1") != FALSE)) {
            if (observe) observe(path.c_str(),GetLastError());
            return;
        }
        const DWORD error = StartTarget(kind, exe, args, directory, show, start, hosts);
        if (observe) observe(path.c_str(), error); // A broken entry does not block the next one.
    } while (FindNextFileW(search.h, &file));
    if (GetLastError()!=ERROR_NO_MORE_FILES) unreadable();
}
}
bool HasEntries(const std::wstring& folder) {
    if (!LocalPath(folder.c_str())) return false;
    const auto attrs = GetFileAttributesW(folder.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY) || (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
    WIN32_FIND_DATAW file{};
    Search search{FindFirstFileExW((folder + L"\\*").c_str(), FindExInfoBasic, &file, FindExSearchNameMatch, nullptr, 0)};
    if (search.h == INVALID_HANDLE_VALUE) return false;
    do {
        if (!(file.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) && FileKind(file.cFileName) != Kind::Unknown) return true;
    } while (FindNextFileW(search.h, &file));
    return false;
}
void RunFolder(const std::wstring& folder, PCWSTR chat, Start start, Observe observe, ULONGLONG deadline, Allow allow) {
    Dispatch(folder, chat, start, observe, deadline, allow);
}
void Run(PCWSTR chat, Start start) noexcept {
    try {
        PWSTR raw = nullptr;
        const HRESULT hr = SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DONT_VERIFY, nullptr, &raw);
        native::TaskPtr<wchar_t> local(raw);
        if (SUCCEEDED(hr) && local)
            Dispatch(std::wstring(local.get()) + L"\\" + Root + L"\\" + Folder, chat, start);
    } catch (...) {} // Optional programs never change the outcome of launching ChatGPT.
}
}
