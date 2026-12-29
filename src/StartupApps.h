// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <windows.h>
#include <array>
#include <cwchar>
#include <optional>
#include <string>
#include <string_view>

namespace companions {
inline constexpr wchar_t Root[] = L"ChatGPTProxyLauncher";
inline constexpr wchar_t Folder[] = L"StartupApps";
inline constexpr wchar_t DisabledFolder[] = L".cgl-disabled";
inline constexpr wchar_t BatchPath[] = L"CHATGPT_PROXY_LAUNCHER_BATCH_PATH";
inline constexpr wchar_t BatchCommand[] = L"/d /v:off /s /c \"\"%CHATGPT_PROXY_LAUNCHER_BATCH_PATH%\"\"";
enum class Kind { Unknown, Exe, Link, Batch, PowerShell, Wsh, Python, PythonWindow, Node, Jar, Count };
struct Format { PCWSTR ext; Kind kind; };
inline constexpr Format Formats[] = {
    {L".exe", Kind::Exe}, {L".lnk", Kind::Link}, {L".bat", Kind::Batch}, {L".cmd", Kind::Batch},
    {L".ps1", Kind::PowerShell}, {L".vbs", Kind::Wsh}, {L".js", Kind::Wsh}, {L".wsf", Kind::Wsh},
    {L".py", Kind::Python}, {L".pyw", Kind::PythonWindow}, {L".cjs", Kind::Node}, {L".mjs", Kind::Node}, {L".jar", Kind::Jar}
};
inline Kind FileKind(PCWSTR path) {
    PCWSTR ext = wcsrchr(path, L'.');
    if (!ext) return Kind::Unknown;
    for (const auto& f : Formats) if (!_wcsicmp(ext, f.ext)) return f.kind;
    return Kind::Unknown;
}
inline bool LocalPath(PCWSTR path) {
    return path && ((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z'))
        && path[1] == L':' && path[2] == L'\\' && !wcschr(path, L'"') && !wcspbrk(path, L"\r\n");
}
// A direct directory entry already has a checked local parent and a known
// file kind. Shortcut targets and caller-supplied paths need the full check.
inline bool AllowedLeaf(PCWSTR leaf, PCWSTR args, Kind kind) {
    if (kind == Kind::Exe) return _wcsicmp(leaf, L"ChatGPTProxyLauncher.exe") &&
        _wcsicmp(leaf, L"ChatGPTLauncherSetup.exe") && _wcsicmp(leaf, L"ChatGPTLauncherNotice.exe");
    return kind != Kind::Unknown && kind != Kind::Link && (kind != Kind::Batch || !*args);
}
inline Kind TargetKind(PCWSTR path, PCWSTR args, PCWSTR cwd) {
    if (!LocalPath(path) || (*cwd && !LocalPath(cwd))) return Kind::Unknown;
    PCWSTR leaf = wcsrchr(path, L'\\') + 1;
    const auto kind = FileKind(leaf);
    return AllowedLeaf(leaf, args, kind) ? kind : Kind::Unknown;
}
inline bool ValidTarget(PCWSTR path, PCWSTR args, PCWSTR cwd) {
    return TargetKind(path, args, cwd) != Kind::Unknown;
}
// Only inspect explicit local PATH entries. Do not search the current directory, use file
// associations, trigger WindowsApps installation aliases, or modify the user's environment.
inline PCWSTR PathHost(Kind kind) {
    switch (kind) {
    case Kind::Python: return L"python.exe";
    case Kind::PythonWindow: return L"pythonw.exe";
    case Kind::Node: return L"node.exe";
    case Kind::Jar: return L"java.exe";
    default: return nullptr;
    }
}
inline bool HostFile(const std::wstring& path) {
    DWORD a = GetFileAttributesW(path.c_str());
    if (a == INVALID_FILE_ATTRIBUTES || (a & FILE_ATTRIBUTE_DIRECTORY)) return false;
    if (!(a & FILE_ATTRIBUTE_REPARSE_POINT)) return true;
    WIN32_FIND_DATAW f{};
    HANDLE h = FindFirstFileW(path.c_str(), &f);
    if (h == INVALID_HANDLE_VALUE) return false;
    FindClose(h);
    return f.dwReserved0 == IO_REPARSE_TAG_SYMLINK;
}
inline std::wstring FindHost(Kind kind) {
    if (PCWSTR name = PathHost(kind)) {
        DWORD n = GetEnvironmentVariableW(L"PATH", nullptr, 0);
        if (!n || n > 32768) return {};
        std::wstring paths(n, L'\0');
        DWORD got = GetEnvironmentVariableW(L"PATH", &paths[0], n);
        if (!got || got >= n) return {};
        // Borrow the PATH entries, but terminate each candidate before LocalPath.
        std::wstring_view remaining(paths.data(), got);
        std::wstring host;
        while (!remaining.empty()) {
            const auto end = remaining.find(L';');
            auto part = remaining.substr(0, end);
            if (part.size() > 1 && part.front() == L'"' && part.back() == L'"') part = part.substr(1, part.size() - 2);
            host.assign(part);
            if (LocalPath(host.c_str())) {
                host.push_back(L'\\');
                host += name;
                if (HostFile(host)) return host;
            }
            if (end == remaining.npos) break;
            remaining.remove_prefix(end + 1);
        }
        return {};
    }
    PCWSTR suffix = kind == Kind::PowerShell ? L"\\WindowsPowerShell\\v1.0\\powershell.exe" :
        kind == Kind::Batch ? L"\\cmd.exe" : kind == Kind::Wsh ? L"\\wscript.exe" : nullptr;
    wchar_t system[MAX_PATH];
    const UINT n = suffix ? GetSystemDirectoryW(system, MAX_PATH) : 0;
    if (!n || n >= MAX_PATH) return {};
    std::wstring host;
    host.reserve(n + wcslen(suffix));
    host.assign(system, n);
    host += suffix;
    if (HostFile(host)) return host;
    return {};
}
// One bounded cache per dispatch. An empty path is a cached lookup failure.
class HostCache {
    std::array<std::optional<std::wstring>, static_cast<size_t>(Kind::Count)> hosts;
public:
    const std::wstring& Get(Kind kind) {
        auto& slot = hosts.at(static_cast<size_t>(kind));
        if (!slot) slot.emplace(FindHost(kind));
        return *slot;
    }
};
// RunFolder never retains the callbacks or the environment after Start returns.
using Start = DWORD (*)(PCWSTR exe, PCWSTR args, PCWSTR workingDirectory, int show, PWSTR environment);
struct Observer {
    virtual bool Allow(std::wstring_view target) = 0;
    virtual void Report(PCWSTR entry, DWORD error) = 0;
    virtual void BudgetExhausted() = 0;
protected:
    ~Observer() = default;
};
bool HasEntries(const std::wstring& folder, ULONGLONG deadline);
void RunFolder(const std::wstring& folder, PCWSTR chatExecutable, Start start,
    Observer* observer = nullptr, ULONGLONG deadline = MAXULONGLONG);
}
