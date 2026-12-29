// SPDX-License-Identifier: GPL-3.0-only
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <appmodel.h>
#include <optional>
#include <wchar.h>
#include "TaskbarShortcut.h"
#include "StartupApps.h"
#include "LauncherAutomation.h"
#include "Localization.h"
#include "ProcessEnvironment.h"
#include "PackagedChat.h"
#include "UpdateSchedule.h"

// Local tool, not an OpenAI product. No proxy settings are compiled in.
using packaged::Family;
static const size_t PathCapacity = 32768;

class Buffer {
    void* value;
public:
    explicit Buffer(size_t bytes) : value(HeapAlloc(GetProcessHeap(), 0, bytes)) {}
    ~Buffer() { if (value) HeapFree(GetProcessHeap(), 0, value); }
    void* get() const { return value; }
    Buffer(const Buffer&) = delete;
    Buffer& operator=(const Buffer&) = delete;
};

static bool PathChanged(DWORD error) {
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND
        || error == ERROR_NOT_FOUND || error == APPMODEL_ERROR_NO_PACKAGE;
}

static DWORD NewestPackage(PWSTR const* names, UINT32 count, PCWSTR& newest) {
    UINT64 newestVersion = 0;
    // Retain only the winning name from the enumeration, never pointers into
    // the decoded identity. Reuse any larger scratch space within this lookup.
    alignas(PACKAGE_ID) BYTE local[512];
    BYTE* data = local;
    UINT32 capacity = sizeof(local);
    std::optional<Buffer> overflow;
    for (UINT32 i = 0; i < count; ++i) {
        if (!names[i]) return ERROR_INVALID_DATA;
        UINT32 bytes = capacity;
        LONG result = PackageIdFromFullName(names[i], PACKAGE_INFORMATION_BASIC, &bytes, data);
        if (result == ERROR_INSUFFICIENT_BUFFER) {
            if (bytes <= capacity || bytes > 131072) return ERROR_INVALID_DATA;
            capacity = bytes;
            data = static_cast<BYTE*>(overflow.emplace(bytes).get());
            if (!data) return ERROR_NOT_ENOUGH_MEMORY;
            result = PackageIdFromFullName(names[i], PACKAGE_INFORMATION_BASIC, &bytes, data);
        }
        if (result != ERROR_SUCCESS) return result;
        if (bytes < sizeof(PACKAGE_ID) || bytes > capacity) return ERROR_INVALID_DATA;
        const auto* id = reinterpret_cast<const PACKAGE_ID*>(data);
        if (!id->name || !id->publisherId || !id->resourceId) return ERROR_INVALID_DATA;
        if (wcscmp(id->name, L"OpenAI.Codex") || wcscmp(id->publisherId, L"2p2nqsd0c76g0")
            || *id->resourceId) continue;
        if (!newest || id->version.Version > newestVersion) {
            newest = names[i];
            newestVersion = id->version.Version;
        }
    }
    return newest ? ERROR_SUCCESS : ERROR_NOT_FOUND;
}

static DWORD FindExecutable(wchar_t* executable, size_t capacity, ULONGLONG* stamp = nullptr,
                            std::optional<Buffer>* extended = nullptr) {
    if (stamp) *stamp = 0;
    constexpr wchar_t suffix[] = L"\\app\\ChatGPT.exe";
    // Leave room for the suffix on the growable path. A fixed caller still
    // gets the original distinction between a short root and a short suffix.
    const size_t reserve = extended ? _countof(suffix) - 1 : 0;
    if (capacity <= reserve) return ERROR_INSUFFICIENT_BUFFER;
    DWORD lastError = ERROR_RETRY;
    // A store update can replace the package between enumeration and path lookup.
    for (int attempt = 0; attempt < 3; ++attempt) {
        PWSTR localNames[8]{};
        wchar_t localStrings[_countof(localNames) * (PACKAGE_FULL_NAME_MAX_LENGTH + 1)];
        PWSTR* names = localNames;
        UINT32 nameCapacity = _countof(localNames), stringCapacity = _countof(localStrings);
        UINT32 count = nameCapacity, characters = stringCapacity;
        std::optional<Buffer> overflow;
        LONG result = GetPackagesByPackageFamily(Family, &count, names, &characters, localStrings);
        if (result == ERROR_INSUFFICIENT_BUFFER) {
            if (!count || count > 1024 || !characters || characters > 2097152) return ERROR_INVALID_DATA;
            nameCapacity = count;
            stringCapacity = characters;
            names = static_cast<PWSTR*>(overflow.emplace(count * sizeof(PWSTR) + characters * sizeof(wchar_t)).get());
            if (!names) return ERROR_NOT_ENOUGH_MEMORY;
            ZeroMemory(names, nameCapacity * sizeof(PWSTR)); // Same missing-entry guard as localNames.
            auto* strings = reinterpret_cast<PWSTR>(names + nameCapacity);
            result = GetPackagesByPackageFamily(Family, &count, names, &characters, strings);
            if (result == ERROR_INSUFFICIENT_BUFFER) { lastError = ERROR_RETRY; continue; }
        }
        if (result != ERROR_SUCCESS) return result;
        if (count > nameCapacity || characters > stringCapacity || (count && !characters)) return ERROR_INVALID_DATA;
        PCWSTR newest = nullptr;
        result = NewestPackage(names, count, newest);
        if (result != ERROR_SUCCESS) return result;
        UINT32 pathLength = static_cast<UINT32>(capacity - reserve);
        result = GetPackagePathByFullName(newest, &pathLength, executable);
        if (extended && (result == ERROR_INSUFFICIENT_BUFFER || result == ERROR_FILENAME_EXCED_RANGE)) {
            // Retry just the path with the already verified full package name.
            // Disappearance still invalidates the whole package observation.
            if (pathLength > PathCapacity - reserve) return ERROR_FILENAME_EXCED_RANGE;
            if (pathLength <= capacity - reserve) pathLength = static_cast<UINT32>(PathCapacity - reserve);
            capacity = pathLength + reserve;
            executable = static_cast<PWSTR>(extended->emplace(capacity * sizeof(wchar_t)).get());
            if (!executable) return ERROR_NOT_ENOUGH_MEMORY;
            result = GetPackagePathByFullName(newest, &pathLength, executable);
        }
        if (PathChanged(result)) { lastError = result; continue; }
        if (result != ERROR_SUCCESS) return result;
        if (!pathLength || pathLength > capacity - reserve) return ERROR_INVALID_DATA;
        const size_t length = wcsnlen_s(executable, pathLength);
        if (!length || length == pathLength) return ERROR_INVALID_DATA;
        if (length + sizeof(suffix) / sizeof(wchar_t) > capacity) return ERROR_FILENAME_EXCED_RANGE;
        CopyMemory(executable + length, suffix, sizeof(suffix));
        WIN32_FILE_ATTRIBUTE_DATA data{};
        if (!GetFileAttributesExW(executable, GetFileExInfoStandard, &data)) {
            lastError = GetLastError();
            if (PathChanged(lastError)) continue;
            return lastError;
        }
        if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) return ERROR_FILE_NOT_FOUND;
        // Bind the optional repair trigger to the same package observation.
        if (stamp) *stamp = (static_cast<ULONGLONG>(data.ftLastWriteTime.dwHighDateTime) << 32)
            | data.ftLastWriteTime.dwLowDateTime;
        return ERROR_SUCCESS;
    }
    return lastError;
}

static size_t CommandCapacity(std::wstring_view executable, std::wstring_view arguments) {
    const size_t pathLength = executable.size(), argumentLength = arguments.size();
    if (!pathLength || pathLength > 32767 || argumentLength > 32767) return 0;
    const size_t required = pathLength + argumentLength + (argumentLength ? 4 : 3);
    return required <= 32767 ? required : 0;
}

static DWORD BuildCommand(std::wstring_view executable, std::wstring_view arguments, wchar_t* command, size_t capacity) {
    const size_t required = CommandCapacity(executable, arguments);
    if (!required || required > capacity) return ERROR_FILENAME_EXCED_RANGE;
    const size_t pathLength = executable.size(), argumentLength = arguments.size();
    // Explicit application path plus a quoted argv[0]. Preserve the argument tail exactly.
    command[0] = L'"';
    CopyMemory(command + 1, executable.data(), pathLength * sizeof(wchar_t));
    command[pathLength + 1] = L'"';
    size_t offset = pathLength + 2;
    if (argumentLength) {
        command[offset++] = L' ';
        CopyMemory(command + offset, arguments.data(), argumentLength * sizeof(wchar_t));
    }
    command[offset + argumentLength] = L'\0';
    return ERROR_SUCCESS;
}

static DWORD StartWithEnvironment(PCWSTR executable, PCWSTR arguments, PCWSTR cwd, int show, wchar_t* environment,
                                  PCWSTR alias = nullptr) {
    const std::wstring_view image(executable), tail(arguments);
    const size_t required = CommandCapacity(image, tail);
    if (!required) return ERROR_FILENAME_EXCED_RANGE;
    PCWSTR separator = wcsrchr(executable, L'\\');
    if (!separator) return ERROR_BAD_PATHNAME;
    // CreateProcessW may modify the command. Do not reuse it across calls.
    wchar_t local[512];
    size_t directoryLength = static_cast<size_t>(separator - executable);
    if (directoryLength == 2 && executable[1] == L':') ++directoryLength; // Keep the slash in C:\.
    const size_t units = required + (cwd ? 0 : directoryLength + 1);
    std::optional<Buffer> storage;
    PWSTR command = units <= _countof(local) ? local
        : static_cast<PWSTR>(storage.emplace(units * sizeof(wchar_t)).get());
    if (!command) return ERROR_NOT_ENOUGH_MEMORY;
    DWORD result = BuildCommand(image, tail, command, required);
    if (result) return result;
    if (!cwd) {
        PWSTR directory = command + required;
        CopyMemory(directory, executable, directoryLength * sizeof(wchar_t));
        directory[directoryLength] = L'\0';
        cwd = directory;
    }
    STARTUPINFOW startup = {};
    startup.cb = sizeof(startup);
    if (show >= 0) { startup.dwFlags = STARTF_USESHOWWINDOW; startup.wShowWindow = static_cast<WORD>(show); }
    PROCESS_INFORMATION process = {};
    // The alias supplies package identity. Keep the real EXE for argv[0] and the working directory.
    if (!CreateProcessW(alias ? alias : executable, command, nullptr, nullptr, FALSE,
        environment ? CREATE_UNICODE_ENVIRONMENT : 0, environment, cwd, &startup, &process)) return GetLastError();
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return ERROR_SUCCESS;
}

static DWORD StartApplication(PCWSTR executable, PCWSTR arguments, PCWSTR cwd = nullptr, int show = -1, PWSTR environment = nullptr) {
    return StartWithEnvironment(executable, arguments, cwd, show, environment);
}

static std::wstring_view NodeProxyName(std::wstring_view key) noexcept {
    // Windows matches environment keys without case. Node Worker copies use case-sensitive keys.
    if (key == L"no_proxy") return key;
    for (const std::wstring_view name : {L"NODE_USE_ENV_PROXY", L"HTTPS_PROXY", L"NO_PROXY"}) {
        if (key.size()==name.size() && CompareStringOrdinal(key.data(),static_cast<int>(key.size()),
            name.data(),static_cast<int>(name.size()),TRUE)==CSTR_EQUAL) return name;
    }
    return key;
}

static DWORD StartChat(PCWSTR executable, const chain::Invocation& invocation, PCWSTR alias) {
    if (invocation.cloudProxy.empty())
        return StartWithEnvironment(executable, invocation.forwarded, nullptr, -1, nullptr, alias);
    try {
        auto environment = native::Environment({{L"HTTPS_PROXY", invocation.cloudProxy}, {L"NODE_USE_ENV_PROXY", L"1"}}, NodeProxyName);
        return StartWithEnvironment(executable, invocation.forwarded, nullptr, -1, environment.data(), alias);
    } catch (const automation::IoError& error) { return error.code; }
      catch (const std::bad_alloc&) { return ERROR_NOT_ENOUGH_MEMORY; }
}

static packaged::StartResult StartPackagedChat(PCWSTR executable, const chain::Invocation& invocation) {
    automation::Handle file;
    const auto alias = packaged::OpenAlias(executable, file);
    DWORD status = ERROR_NOT_FOUND;
    if (!alias.empty()) {
        status = StartChat(executable, invocation, alias.c_str());
        // Never retry a successful launch or a permission/policy failure.
        if (!PathChanged(status) && status != ERROR_BAD_EXE_FORMAT && status != ERROR_SHARING_VIOLATION
            && status != ERROR_INVALID_REPARSE_DATA && status != ERROR_CANT_ACCESS_FILE) return {status};
        file.Reset();
    }
    if (invocation.fallback == launch::Fallback::Stop) return {status};
    // Only explicit opt-in permits launching without MSIX identity.
    if (invocation.fallback == launch::Fallback::Direct) return {StartChat(executable, invocation, nullptr)};
    return packaged::Activate(packaged::MainApp, invocation.forwarded);
}

static void WriteText(DWORD stream, PCWSTR text) {
    HANDLE output = GetStdHandle(stream);
    if (!output || output == INVALID_HANDLE_VALUE) return;
    const int length = static_cast<int>(wcslen(text));
    DWORD mode = 0, written = 0;
    if (GetConsoleMode(output, &mode)) {
        WriteConsoleW(output, text, length, &written, nullptr);
        return;
    }
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, text, length, nullptr, 0, nullptr, nullptr);
    if (!bytes) return;
    char local[512];
    std::optional<Buffer> storage;
    char* encoded = bytes <= static_cast<int>(sizeof(local)) ? local
        : static_cast<char*>(storage.emplace(bytes).get());
    if (!encoded || WideCharToMultiByte(CP_UTF8, 0, text, length, encoded, bytes, nullptr, nullptr) != bytes) return;
    WriteFile(output, encoded, bytes, &written, nullptr);
}

static int ReportError(DWORD error) {
    if (!error) return 0;
    const HANDLE output = GetStdHandle(STD_ERROR_HANDLE);
    if (!output || output == INVALID_HANDLE_VALUE) return static_cast<int>(error);
    l10n::Initialize(); // No locale lookup on the normal successful launch path.
    PWSTR message = nullptr;
    const DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS;
    if (!FormatMessageW(flags, nullptr, error, l10n::SystemLanguage(), reinterpret_cast<PWSTR>(&message), 0, nullptr))
        FormatMessageW(flags, nullptr, error, 0, reinterpret_cast<PWSTR>(&message), 0, nullptr);
    if (message) {
        WriteText(STD_ERROR_HANDLE, message);
        LocalFree(message);
    }
    return static_cast<int>(error);
}

int WINAPI wWinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ PWSTR arguments, _In_ int) try {
    chain::Invocation invocation;
    const int parsed = invocation.Parse(arguments);
    if (parsed) {
        // Never display a window for check/info or a request that failed protocol validation.
        if (invocation.mode==chain::Invocation::Mode::Normal && parsed==20)
            chain::NotifyLaunch(invocation.options,notice::Stage::Options,ERROR_INVALID_PARAMETER);
        return parsed;
    }
    if (invocation.mode == chain::Invocation::Mode::Info) return invocation.Info();
    PCWSTR forwarded = invocation.forwarded;
    const bool explicitChain = invocation.mode == chain::Invocation::Mode::Chain;
    auto error = [&](DWORD code, notice::Stage stage = notice::Stage::Start) {
        const int status=explicitChain ? invocation.Finish(code) : ReportError(code);
        if (invocation.mode!=chain::Invocation::Mode::Check)
            chain::NotifyLaunch(invocation.options,stage,code,nullptr,invocation.writeError);
        return status;
    };
    // Most package paths fit in 1 KiB. Keep the existing long-path ceiling on overflow.
    wchar_t local[512];
    std::optional<Buffer> storage;
    ULONGLONG stamp = 0;
    const DWORD result = FindExecutable(local, _countof(local), &stamp, &storage);
    if (result) return error(result, notice::Stage::Find);
    const auto chat = storage ? static_cast<PCWSTR>(storage->get()) : local;
    if (invocation.mode == chain::Invocation::Mode::Check) {
        if (!CommandCapacity(chat, forwarded))
            return ReportError(ERROR_FILENAME_EXCED_RANGE);
        WriteText(STD_OUTPUT_HANDLE, L"Executable=");
        WriteText(STD_OUTPUT_HANDLE, chat);
        WriteText(STD_OUTPUT_HANDLE, L"\r\nArguments=");
        WriteText(STD_OUTPUT_HANDLE, forwarded);
        WriteText(STD_OUTPUT_HANDLE, L"\r\n");
        return 0;
    }
    if (!CommandCapacity(chat, forwarded))
        return error(ERROR_FILENAME_EXCED_RANGE);
#ifndef CHATGPT_NO_USER_REPAIR
    updates::BeforeLaunch([&]() -> const std::wstring& {
        auto& root = invocation.options.root;
        if (root.empty()) root = chain::RootDirectory();
        return root;
    }, stamp, [&]() noexcept { RepairTaskbarShortcut(chat); });
#else
    RepairTaskbarShortcut(chat);
#endif
    packaged::StartResult start{};
    try { start=StartPackagedChat(chat,invocation); }
    catch (const std::bad_alloc&) { return error(ERROR_NOT_ENOUGH_MEMORY); }
    catch (const automation::IoError& e) { return error(e.code); }
    catch (...) { return error(ERROR_GEN_FAILURE); }
    if (start.error) {
        if (start.activated && !explicitChain) return 0;
        return error(start.error, start.activated ? notice::Stage::Activation : notice::Stage::Start);
    }
    try {
        if (invocation.options.root.empty()) invocation.options.root = chain::RootDirectory();
        invocation.options.needResult=explicitChain;
        auto report=chain::Run(invocation.options,chat,StartApplication);
        storage.reset();
        if (!explicitChain && report.object.empty()) return 0;
        const auto& state=report.At(L"chainStatus").String();
        const bool partial=state==L"partial", busy=state==L"skipped-busy";
        // The chain lock is released. A single handoff carries both errors, if any.
        const int status=explicitChain ? invocation.Finish(0,&report) : 0;
        if (partial || busy)
            chain::NotifyLaunch(invocation.options,notice::Stage::Chain,busy ? ERROR_BUSY : 0,
                partial ? &report : nullptr,invocation.writeError);
        else if (invocation.writeError)
            chain::NotifyLaunch(invocation.options,notice::Stage::Result,invocation.writeError);
        return status;
    } catch (...) {
        const int status=explicitChain ? invocation.Finish(0) : 0;
        chain::NotifyLaunch(invocation.options,notice::Stage::Chain,ERROR_GEN_FAILURE,nullptr,invocation.writeError);
        return status;
    }
} catch (...) {
    // Even an empty JSON value can allocate. Do not allocate another error report here.
    return 70;
}
