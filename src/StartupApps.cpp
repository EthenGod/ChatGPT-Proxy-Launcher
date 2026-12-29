// SPDX-License-Identifier: GPL-3.0-only
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "StartupApps.h"
#include "ProcessEnvironment.h"
#include "AutomationContract.h"
#include <shlobj.h>
#include <wrl/client.h>
#include <optional>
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
// Keep a full Shell output window after the compacted path and directory.
// A long field can grow the vector, so retain only offsets until the last read.
template<class Link>
bool ReadShortcut(Link* link, std::vector<wchar_t>& text, PCWSTR& target, PCWSTR& args, PCWSTR& directory) {
    constexpr int capacity = 32768;
    if (text.empty()) text.resize(capacity + 2 * MAX_PATH);
    size_t used = 0;
    auto read = [&](auto get) {
        if (text.size() < used + capacity) text.resize(used + capacity);
        auto field = text.data() + used;
        *field = 0; // An absent property may leave the destination untouched.
        if (FAILED(get(field))) return false;
        const auto length = wcsnlen_s(field, capacity);
        if (length == capacity) return false;
        used += length + 1;
        return true;
    };
    if (!read([&](PWSTR p) { return link->GetPath(p, capacity, nullptr, 0); }) || !text[0]) return false;
    const auto cwd = used;
    if (!read([&](PWSTR p) { return link->GetWorkingDirectory(p, capacity); })) return false;
    const auto tail = used;
    if (!read([&](PWSTR p) { return link->GetArguments(p, capacity); })) return false;
    target = text.data();
    directory = text[cwd] ? text.data() + cwd : nullptr;
    args = text.data() + tail;
    return true;
}
using automation::contract::Guard;
// Keep the batch variable private to cmd.exe. Reuse the sorted block only
// inside this scan, replacing precisely the value before its terminating NUL.
class BatchEnvironment {
    std::vector<wchar_t> block;
    size_t offset = 0, length = 0;
public:
    std::vector<wchar_t>& For(PCWSTR path) {
        const auto size = wcslen(path);
        if (block.empty()) {
            // Leave room for slightly longer filenames in this directory.
            // A one-character increase would otherwise copy the entire block.
            auto initial = native::Environment({{Guard, L"1"}, {BatchPath, path}}, nullptr, 16);
            constexpr size_t key = _countof(BatchPath) - 1;
            for (PCWSTR p = initial.data(); *p;) {
                const auto* row = p;
                const auto chars = wcslen(p);
                p += chars + 1;
                if (chars != key + 1 + size || row[key] != L'=' ||
                    CompareStringOrdinal(row, key, BatchPath, key, TRUE) != CSTR_EQUAL) continue;
                offset = row - initial.data() + key + 1;
                length = size;
                block = std::move(initial);
                return block;
            }
            throw automation::IoError(ERROR_ENVVAR_NOT_FOUND);
        }
        const auto value = block.begin() + offset;
        if (size > length) block.insert(value, size - length, L'\0');
        else if (size < length) block.erase(value, value + (length - size));
        std::copy_n(path, size, block.data() + offset);
        length = size;
        return block;
    }
};
struct Dispatch {
    BatchEnvironment batch;
    std::vector<wchar_t> common;
    std::wstring parent, tail;
    HostCache hosts;
};
std::optional<DWORD> StartTarget(Kind kind, PCWSTR target, PCWSTR args, PCWSTR cwd, int show, Start start,
    Dispatch& state, ULONGLONG deadline) {
    // Shortcut resolution, host lookup and environment setup can consume the remaining budget.
    // A timeout returned by Start itself is still a per-entry error.
    const auto launch = [&](PCWSTR image, PCWSTR arguments, PWSTR environment) -> std::optional<DWORD> {
        if (GetTickCount64() >= deadline) return std::nullopt;
        return start(image, arguments, cwd, show, environment);
    };
    // Shell callbacks may reenter. Set the guard only in child environments.
    const auto ordinary = [&] {
        if (state.common.empty()) state.common = native::Environment({{Guard, L"1"}});
        return state.common.data();
    };
    if (kind == Kind::Exe) return launch(target, args, ordinary());
    const auto& host = state.hosts.Get(kind);
    if (host.empty()) return ERROR_MOD_NOT_FOUND;
    if (!cwd) {
        auto& parent = state.parent;
        const auto split = wcsrchr(target, L'\\') - target;
        parent.assign(target, split == 2 ? 3 : static_cast<size_t>(split));
        cwd = parent.c_str();
    }
    if (kind == Kind::Batch) {
        // Keep the command fixed. Never append a shortcut's argument tail to cmd /c.
        return launch(host.c_str(), BatchCommand, state.batch.For(target).data());
    }
    const std::wstring_view prefix = kind == Kind::PowerShell ? L"-NoLogo -NoProfile -File " :
        kind == Kind::Jar ? L"-jar " : kind == Kind::Wsh ? L"//Nologo " : L"";
    const std::wstring_view script(target), arguments(args);
    auto& tail = state.tail;
    const auto required = prefix.size() + script.size() + 2 + (arguments.empty() ? 0 : arguments.size() + 1);
    if (tail.capacity() < required) tail.reserve(required);
    tail = prefix;
    tail += L'"'; tail += script; tail += L'"';
    if (!arguments.empty()) { tail += L' '; tail += arguments; }
    return launch(host.c_str(), tail.c_str(), ordinary());
}
}
void RunFolder(const std::wstring& folder, PCWSTR chat, Start start, Observer* observer, ULONGLONG deadline) {
    if (!LocalPath(folder.c_str())) return;
    wchar_t flag[2];
    if (GetEnvironmentVariableW(Guard, flag, 2)) return;
    const DWORD attrs = GetFileAttributesW(folder.c_str());
    auto unreadable=[&] { if (observer) observer->Report(L"StartupApps",ERROR_READ_FAULT); };
    if (attrs==INVALID_FILE_ATTRIBUTES) {
        const auto error=GetLastError();
        if (error!=ERROR_FILE_NOT_FOUND && error!=ERROR_PATH_NOT_FOUND) unreadable();
        return;
    }
    if (!(attrs&FILE_ATTRIBUTE_DIRECTORY) || (attrs&FILE_ATTRIBUTE_REPARSE_POINT)) { unreadable(); return; }
    WIN32_FIND_DATAW file{};
    std::wstring path;
    path.reserve(folder.size() + 32);
    path.append(folder).append(L"\\*");
    Search search{FindFirstFileExW(path.c_str(), FindExInfoBasic, &file, FindExSearchNameMatch, nullptr, 0)};
    if (search.h==INVALID_HANDLE_VALUE) {
        if (GetLastError()!=ERROR_FILE_NOT_FOUND) unreadable();
        return;
    }
    Apartment com;
    Dispatch state;
    std::vector<wchar_t> shortcutText;
    const auto exhausted = [&] { if (observer) observer->BudgetExhausted(); };
    do {
        if (GetTickCount64() >= deadline) return exhausted();
        if (file.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        auto kind = FileKind(file.cFileName);
        if (kind == Kind::Unknown) continue;
        path.resize(folder.size() + 1);
        path += file.cFileName;
        PCWSTR exe = path.c_str(), args = L"", directory = nullptr;
        int show = -1;
        const bool fromShortcut = kind == Kind::Link;
        if (fromShortcut) {
            auto broken=[&] { if (observer) observer->Report(path.c_str(),ERROR_BAD_FORMAT); };
            if (!com.Ready()) { broken(); continue; }
            ComPtr<IShellLinkW> shortcut; ComPtr<IPersistFile> persist;
            if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&shortcut)))
                || FAILED(shortcut->QueryInterface(IID_PPV_ARGS(&persist)))
                || FAILED(persist->Load(path.c_str(), STGM_READ))
                || !ReadShortcut(shortcut.Get(), shortcutText, exe, args, directory)) { broken(); continue; }
            if (FAILED(shortcut->GetShowCmd(&show))) show = -1;
            kind = TargetKind(exe, args, directory ? directory : L"");
            if (kind == Kind::Unknown) continue;
        } else if (wcspbrk(file.cFileName, L"\"\r\n") || !AllowedLeaf(file.cFileName, args, kind)) continue;
        if (!_wcsicmp(exe, chat)) continue;
        if (observer && !observer->Allow(fromShortcut ? std::wstring_view(exe) : std::wstring_view(path))) {
            observer->Report(path.c_str(), ERROR_ALREADY_EXISTS);
            continue;
        }
        // CreateProcess validates EXEs, but for scripts it only validates the interpreter.
        if (fromShortcut && kind != Kind::Exe) {
            const DWORD targetAttrs = GetFileAttributesW(exe);
            if (targetAttrs == INVALID_FILE_ATTRIBUTES || (targetAttrs & FILE_ATTRIBUTE_DIRECTORY)) {
                const auto reason=targetAttrs==INVALID_FILE_ATTRIBUTES ? GetLastError() : ERROR_FILE_NOT_FOUND;
                if (observer) observer->Report(path.c_str(),reason);
                continue;
            }
        }
        std::optional<DWORD> error;
        if (!fromShortcut && kind != Kind::Exe) directory = folder.c_str();
        try { error = StartTarget(kind, exe, args, directory, show, start, state, deadline); }
        catch (const automation::IoError& ex) { error = ex.code; }
        if (!error) return exhausted();
        if (observer) observer->Report(path.c_str(), *error); // A broken entry does not block the next one.
    } while (FindNextFileW(search.h, &file));
    if (GetLastError()!=ERROR_NO_MORE_FILES) unreadable();
}
bool HasEntries(const std::wstring& folder, ULONGLONG deadline) {
    if (GetTickCount64() >= deadline || !LocalPath(folder.c_str())) return false;
    const auto attrs = GetFileAttributesW(folder.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY) || (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
    WIN32_FIND_DATAW file{};
    Search search{FindFirstFileExW((folder + L"\\*").c_str(), FindExInfoBasic, &file, FindExSearchNameMatch, nullptr, 0)};
    if (search.h == INVALID_HANDLE_VALUE) return false;
    do {
        if (GetTickCount64() >= deadline) return false;
        if (!(file.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) && FileKind(file.cFileName) != Kind::Unknown) return true;
    } while (FindNextFileW(search.h, &file));
    return false;
}
}
