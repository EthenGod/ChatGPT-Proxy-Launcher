// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <string>
#include <string_view>
#include <optional>
#include <vector>
#include "LaunchFallback.h"

namespace setup {
inline constexpr wchar_t LauncherName[] = L"ChatGPTProxyLauncher.exe";
inline constexpr wchar_t LinkName[] = L"ChatGPT Launcher.lnk";
inline constexpr wchar_t LegacyLinkName[] = L"ChatGPT Proxy Launcher.lnk";
inline constexpr wchar_t Marker[] = L"ChatGPT Launcher Setup / v1";
inline constexpr size_t MaxArguments = 8191; // Conservative, verified by Shell round trip.
struct Options {
    bool startup = false, silent = false, proxy = false, desktop = false;
    bool codexEnv = true;
    bool cloudCodex = true;
    launch::Fallback fallback = launch::DefaultFallback;
    std::wstring protocol = L"http", host = L"127.0.0.1", port;
    std::wstring bypass, extra, directory;
    // One save only. Never serialized to a shortcut or a remembered preference.
    std::wstring downgradeFrom{}, downgradeTarget{};
};
struct Paths {
    std::wstring defaultDirectory, startupLink, settingsLink, desktopLink, codexEnvFile;
    // Explicit paths keep legacy migration inside the caller's/test's chosen folders.
    std::wstring legacyStartupLink{}, legacyDesktopLink{};
};
struct Link { std::wstring target, arguments, directory, description; };
struct LinkIcon { std::wstring path; int index = 0; };
enum class CommitState { NotStarted, Committed, RolledBack, Incomplete };
struct Result {
    DWORD code = 0;
    std::wstring message;
    std::wstring conflictDirectory{}; // Only ownership conflicts offer an Explorer location.
    CommitState commit = CommitState::NotStarted;
    explicit operator bool() const { return code == 0; }
};
struct Loaded {
    Options options;
    std::wstring managedTarget, notice, deployedVersion;
    bool deployed = false, hasSettings = false;
    bool validArguments = true;
};
struct Payload {
    const BYTE* data;
    size_t size;
    const BYTE* noticeData = nullptr;
    size_t noticeSize = 0;
};
Payload EmbeddedPayload(HMODULE module) noexcept;
std::wstring ErrorText(DWORD error);
std::wstring Join(const std::wstring& directory, const std::wstring& file);

// Paths and companion shortcuts (SetupCore.cpp).
Result GetPaths(Paths& paths);
// Use the same deployment root and writer lock without resolving shortcut destinations.
Result GetRepairPaths(Paths& paths);
Result EnsureCompanionFolder(const Paths& paths, std::wstring& folder);
std::wstring CompanionShortcutPath(const std::wstring& folder, const std::wstring& program);
Result AddCompanionProgram(const Paths& paths, const std::wstring& program);
Result NormalizeDirectory(const std::wstring& input, std::wstring& output);

// Text conversion only; no file writes or process launches (SetupArguments.cpp).
std::wstring QuoteArgument(const std::wstring& value);
Result BuildArguments(const Options& options, std::wstring& arguments);
Result ParseArguments(const std::wstring& arguments, Options& options);

// All three byte ranges remain immutable and owned by the caller throughout
// this synchronous transaction, including validation, commit and rollback.
Result ReplaceCodexConfig(const std::wstring& path, std::string_view expected,
    std::string_view replacement, const std::wstring& backupId, std::optional<std::string_view> rebased,
    bool updateReceipt = false);
// Only reuse storage within one scan. Never retain a Shell object, result or pointer into the buffer.
class LinkReader {
    static constexpr int Capacity = 32768;
    std::vector<wchar_t> text;
public:
    Result Read(const std::wstring& path, Link& link, bool expandedTarget = false, LinkIcon* icon = nullptr);
};
Result ReadLink(const std::wstring& path, Link& link, bool expandedTarget = false, LinkIcon* icon = nullptr);
Result Load(const Paths& paths, Loaded& loaded);
Result Apply(const Paths& paths, const Options& options, Payload payload,
    std::wstring& deployedTarget, bool isolated = false);
Result RestoreManagedEnv(const Paths& paths,const Options& options);
Result PublishManaged(const std::wstring& path,std::string_view bytes,const std::string* previous);
Result RestoreSavedEnv(const Paths& paths, std::string_view expectedLink);
Result UpdateInstalled(const Paths& paths, Payload payload, const std::wstring& directory,
    const std::wstring& from, bool isolated);
Result Preflight(const Paths& paths, const Options& options, Payload payload);
} // namespace setup
