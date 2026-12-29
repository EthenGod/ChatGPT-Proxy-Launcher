// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "AutomationIO.h"
#include "NativeMemory.h"
#include "StartupApps.h"
#include <appmodel.h>
#include <shlobj.h>
#include <winioctl.h>
#include <wrl/client.h>
#include <cstddef>
#include <memory>
#include <string_view>
#include <utility>

namespace packaged {
inline constexpr wchar_t Family[] = L"OpenAI.Codex_2p2nqsd0c76g0";
inline constexpr wchar_t MainApp[] = L"OpenAI.Codex_2p2nqsd0c76g0!App";

// Only interpret the known v3 desktop AppExecLink layout. A different layout
// must go through Windows activation instead of being treated as a verified EXE.
template<size_t Capacity>
struct AliasBlock {
    DWORD tag;
    WORD length, reserved;
    DWORD version;
    wchar_t fields[(Capacity - 12) / sizeof(wchar_t)];
};
using AliasData = AliasBlock<MAXIMUM_REPARSE_DATA_BUFFER_SIZE>;
using SmallAlias = AliasBlock<1024>;
static_assert(sizeof(AliasData) == MAXIMUM_REPARSE_DATA_BUFFER_SIZE);
static_assert(sizeof(SmallAlias) == 1024);

template<size_t Capacity>
inline bool MatchesAlias(const AliasBlock<Capacity>& data, DWORD bytes, PCWSTR executable) noexcept {
    constexpr size_t header = offsetof(AliasBlock<Capacity>, fields);
    if (bytes < header || bytes > sizeof(data) || data.tag != IO_REPARSE_TAG_APPEXECLINK || data.version != 3 ||
        data.length != bytes - offsetof(AliasBlock<Capacity>, version) || (bytes - header) % sizeof(wchar_t)) return false;
    std::wstring_view fields(data.fields, (bytes - header) / sizeof(wchar_t));
    for (PCWSTR expected : {Family, MainApp, executable, L"0"}) { // 0 = desktop application
        const auto end = fields.find(L'\0');
        if (!end || end == fields.npos ||
            CompareStringOrdinal(fields.data(), static_cast<int>(end), expected, -1, TRUE) != CSTR_EQUAL) return false;
        fields.remove_prefix(end + 1);
    }
    return true;
}

// Own the selected path until CreateProcessW returns. A normal WindowsApps
// path needs no C++ heap allocation, including the second (unscoped) probe.
struct AliasPath {
    wchar_t local[MAX_PATH]{};
    std::unique_ptr<wchar_t[]> extended;
    PCWSTR c_str() const noexcept { return extended ? extended.get() : local; }
    bool empty() const noexcept { return !*c_str(); }
};

// Keep the checked file open without write/delete sharing until CreateProcessW returns.
inline AliasPath OpenAlias(PCWSTR executable, automation::Handle& file) {
    file.Reset();
    PWSTR raw = nullptr;
    const HRESULT hr = SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DONT_VERIFY, nullptr, &raw);
    native::TaskPtr<wchar_t> folder(raw);
    if (FAILED(hr) || !raw || !companions::LocalPath(raw)) return {};
    constexpr wchar_t directory[] = L"\\Microsoft\\WindowsApps\\";
    constexpr wchar_t alias[] = L"chatgpt-desktop.exe";
    const size_t local = wcslen(raw);
    // The family terminator is replaced by a slash in the longer form.
    const size_t root = local + _countof(directory) - 1;
    const size_t units = root + _countof(Family) + _countof(alias);
    AliasPath path;
    if (units > _countof(path.local)) path.extended.reset(new wchar_t[units]);
    auto* text = path.extended ? path.extended.get() : path.local;
    CopyMemory(text, raw, local * sizeof(wchar_t));
    CopyMemory(text + local, directory, sizeof(directory));
    // The four normal fields fit in 1 KiB. Never parse a partial driver
    // response. Retry larger data on the same locked handle.
    SmallAlias localData;
    std::unique_ptr<AliasData> large;
    for (const bool scoped : {true, false}) {
        auto* leaf = text + root;
        if (scoped) {
            CopyMemory(leaf, Family, sizeof(Family));
            leaf[_countof(Family) - 1] = L'\\';
            leaf += _countof(Family);
        }
        CopyMemory(leaf, alias, sizeof(alias));
        automation::Handle probe(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
            FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (!probe) continue;
        const auto read = [&](auto& data) -> DWORD {
            DWORD bytes = 0;
            if (!DeviceIoControl(probe.value, FSCTL_GET_REPARSE_POINT, nullptr, 0, &data,
                static_cast<DWORD>(sizeof(data)), &bytes, nullptr)) {
                const auto error = GetLastError();
                return error ? error : ERROR_INVALID_REPARSE_DATA;
            }
            return MatchesAlias(data, bytes, executable) ? ERROR_SUCCESS : ERROR_INVALID_REPARSE_DATA;
        };
        DWORD status = large ? read(*large) : read(localData);
        if (!large && (status == ERROR_MORE_DATA || status == ERROR_INSUFFICIENT_BUFFER)) {
            large.reset(new AliasData);
            status = read(*large);
        }
        if (status == ERROR_SUCCESS) {
            file.Reset(std::exchange(probe.value, INVALID_HANDLE_VALUE));
            return path;
        }
    }
    return {};
}

struct StartResult {
    DWORD error;
    bool activated = false; // Windows accepted activation, possibly in an existing instance.
};

inline DWORD CheckActivation(const FILETIME& before, const FILETIME& after, const FILETIME& created,
                             PCWSTR actualId) noexcept {
    const auto fromStart = CompareFileTime(&created, &before);
    if (fromStart < 0) return ERROR_ALREADY_EXISTS;
    if (fromStart == 0 || CompareFileTime(&created, &after) > 0 ||
        wcscmp(actualId, MainApp)) return ERROR_INVALID_DATA;
    return ERROR_SUCCESS;
}

// Activation may hand us an existing PID. Only dispatch companions for a new
// main instance. Query creation time and identity on the same process handle.
inline DWORD VerifyActivation(DWORD pid, const FILETIME& before, const FILETIME& after) noexcept {
    if (!pid) return ERROR_PROCESS_ABORTED;
    automation::Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    if (!process) return GetLastError();
    FILETIME created{}, exited{}, kernel{}, user{};
    if (!GetProcessTimes(process.value, &created, &exited, &kernel, &user)) return GetLastError();
    wchar_t id[APPLICATION_USER_MODEL_ID_MAX_LENGTH + 1]{};
    UINT32 capacity = _countof(id);
    const LONG result = GetApplicationUserModelId(process.value, &capacity, id);
    if (result != ERROR_SUCCESS) return result;
    return CheckActivation(before, after, created, id);
}

// Activation accepts the raw argument tail but has no custom environment parameter.
inline StartResult Activate(PCWSTR app, PCWSTR arguments) noexcept {
    struct Apartment {
        HRESULT status = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        ~Apartment() { if (SUCCEEDED(status)) CoUninitialize(); }
    } apartment;
    HRESULT hr = apartment.status;
    Microsoft::WRL::ComPtr<IApplicationActivationManager> manager;
    if (SUCCEEDED(hr) || hr == RPC_E_CHANGED_MODE)
        hr = CoCreateInstance(CLSID_ApplicationActivationManager, nullptr,
            CLSCTX_LOCAL_SERVER | CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&manager));
    DWORD pid = 0;
    FILETIME before{}, after{};
    if (SUCCEEDED(hr)) {
        GetSystemTimePreciseAsFileTime(&before);
        hr = manager->ActivateApplication(app, arguments, AO_NOERRORUI, &pid);
        GetSystemTimePreciseAsFileTime(&after);
    }
    if (FAILED(hr)) return {HRESULT_FACILITY(hr) == FACILITY_WIN32 ? HRESULT_CODE(hr) : static_cast<DWORD>(hr)};
    return {VerifyActivation(pid, before, after), true};
}
} // namespace packaged
