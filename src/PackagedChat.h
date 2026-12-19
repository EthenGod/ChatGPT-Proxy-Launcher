// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "AutomationIO.h"
#include "NativeMemory.h"
#include "StartupApps.h"
#include <shlobj.h>
#include <winioctl.h>
#include <wrl/client.h>
#include <cstddef>
#include <string_view>

namespace packaged {
inline constexpr wchar_t Family[] = L"OpenAI.Codex_2p2nqsd0c76g0";
inline constexpr wchar_t MainApp[] = L"OpenAI.Codex_2p2nqsd0c76g0!App";

// AppExecLink reparse data begins with a DWORD followed by NUL-terminated
// strings. Only use a link if its family, application and target all agree.
struct AliasData {
    DWORD tag;
    WORD length, reserved;
    DWORD version;
    wchar_t fields[(MAXIMUM_REPARSE_DATA_BUFFER_SIZE - 12) / sizeof(wchar_t)];
};
static_assert(sizeof(AliasData) == MAXIMUM_REPARSE_DATA_BUFFER_SIZE);

inline bool MatchesAlias(const AliasData& data, DWORD bytes, PCWSTR executable) noexcept {
    constexpr size_t header = offsetof(AliasData, fields);
    if (bytes < header || bytes > sizeof(data) || data.tag != IO_REPARSE_TAG_APPEXECLINK ||
        data.length != bytes - offsetof(AliasData, version) || (bytes - header) % sizeof(wchar_t)) return false;
    std::wstring_view fields(data.fields, (bytes - header) / sizeof(wchar_t));
    for (PCWSTR expected : {Family, MainApp, executable}) {
        const auto end = fields.find(L'\0');
        if (!end || end == fields.npos ||
            CompareStringOrdinal(fields.data(), static_cast<int>(end), expected, -1, TRUE) != CSTR_EQUAL) return false;
        fields.remove_prefix(end + 1);
    }
    return true;
}

// Keep the checked file open without write/delete sharing until CreateProcessW returns.
inline std::wstring OpenAlias(PCWSTR executable, automation::Handle& file) {
    PWSTR raw = nullptr;
    const HRESULT hr = SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DONT_VERIFY, nullptr, &raw);
    native::TaskPtr<wchar_t> folder(raw);
    if (FAILED(hr) || !raw || !companions::LocalPath(raw)) return {};
    const auto root = std::wstring(raw) + L"\\Microsoft\\WindowsApps\\";
    const auto data = std::make_unique<AliasData>();
    for (const auto& directory : {root + Family + L"\\", root}) {
        auto path = directory + L"chatgpt-desktop.exe";
        file.Reset(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
            FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (!file) continue;
        DWORD bytes = 0;
        if (DeviceIoControl(file.value, FSCTL_GET_REPARSE_POINT, nullptr, 0, data.get(),
            static_cast<DWORD>(sizeof(AliasData)), &bytes, nullptr) && MatchesAlias(*data, bytes, executable)) return path;
        file.Reset();
    }
    return {};
}

// Activation accepts the raw argument tail but has no custom environment parameter.
inline DWORD Activate(PCWSTR app, PCWSTR arguments) noexcept {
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
    if (SUCCEEDED(hr)) hr = manager->ActivateApplication(app, arguments, AO_NONE, &pid);
    if (FAILED(hr)) return HRESULT_FACILITY(hr) == FACILITY_WIN32 ? HRESULT_CODE(hr) : static_cast<DWORD>(hr);
    return pid ? ERROR_SUCCESS : ERROR_PROCESS_ABORTED;
}
} // namespace packaged
