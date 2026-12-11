// SPDX-License-Identifier: GPL-3.0-only
#include "fixture.h"
#include <shellapi.h>
#include <shlobj.h>
#include <propkey.h>
#include <wrl/client.h>
#include <cwchar>

using Microsoft::WRL::ComPtr;

static std::wstring Parent(const std::wstring& path) {
    return path.substr(0, path.find_last_of(L'\\'));
}
static int Link(const std::wstring& path, PCWSTR target, bool verify) {
    const auto directory = Parent(target);
    const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(init)) return 10;
    struct Apartment { ~Apartment() { CoUninitialize(); } } apartment;
    ComPtr<IShellLinkW> link;
    ComPtr<IPropertyStore> properties;
    ComPtr<IPersistFile> file;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))
        || FAILED(link->QueryInterface(IID_PPV_ARGS(&properties)))
        || FAILED(link->QueryInterface(IID_PPV_ARGS(&file)))) return 11;
    if (verify) {
        if (FAILED(file->Load(path.c_str(), STGM_READ))) return 12;
        wchar_t text[MAX_PATH]{};
        int icon = -1;
        if (link->GetPath(text, MAX_PATH, nullptr, SLGP_RAWPATH) != S_OK || _wcsicmp(text, target)
            || FAILED(link->GetIconLocation(text, MAX_PATH, &icon)) || _wcsicmp(text, target) || icon != 0
            || FAILED(link->GetWorkingDirectory(text, MAX_PATH)) || _wcsicmp(text, directory.c_str())
            || FAILED(link->GetArguments(text, MAX_PATH)) || wcscmp(text, LinkArguments)) return 13;
        PROPVARIANT value{};
        const bool ok = SUCCEEDED(properties->GetValue(PKEY_AppUserModel_ID, &value)) && value.vt == VT_LPWSTR
            && value.pwszVal && !wcscmp(value.pwszVal, ApplicationId);
        PropVariantClear(&value);
        return ok ? 0 : 14;
    }
    if (FAILED(link->SetPath(target)) || FAILED(link->SetIconLocation(target, 0))
        || FAILED(link->SetArguments(LinkArguments)) || FAILED(link->SetWorkingDirectory(directory.c_str()))) return 15;
    PROPVARIANT value{};
    value.vt = VT_LPWSTR;
    value.pwszVal = const_cast<PWSTR>(ApplicationId);
    return FAILED(properties->SetValue(PKEY_AppUserModel_ID, value)) || FAILED(properties->Commit())
        || FAILED(file->Save(path.c_str(), TRUE)) ? 16 : 0;
}

static int Probe(int argc, wchar_t** argv) {
    const auto entered = Ticks();
    const auto trial = TrialDirectory();
    if (trial.empty()) return 2;
    if (argc == 3 && !wcscmp(argv[1], L"--make-link")) return Link(trial + L"\\programs\\ChatGPT.lnk", argv[2], false);
    if (argc == 3 && !wcscmp(argv[1], L"--verify-link")) return Link(trial + L"\\programs\\ChatGPT.lnk", argv[2], true);
    if (argc == 3 && !wcscmp(argv[1], L"--make-duplicate"))
        return Link(trial + L"\\local\\ChatGPTProxyLauncher\\StartupApps\\duplicate.lnk", argv[2], false);
    const wchar_t* base = wcsrchr(argv[0], L'\\');
    if (argc == 1 && base && !_wcsicmp(base + 1, L"legacy-probe.exe"))
        return EnvironmentValue(L"CHATGPT_PROXY_LAUNCHER_COMPANION") == L"1"
            && Publish(trial + L"\\legacy.bin", &entered, sizeof(entered)) ? 0 : 9;
    if ((argc == 3 || argc == 4) && !wcscmp(argv[1], L"--fixture-addon")) {
        if (wcslen(argv[2]) != 1 || *argv[2] < L'0' || *argv[2] > L'2'
            || EnvironmentValue(L"CGL_CHAIN_PROTOCOL") != L"1"
            || EnvironmentValue(L"CHATGPT_PROXY_LAUNCHER_COMPANION") != L"1") return 3;
        if (argc == 4 && wcscmp(argv[3], L"--linger")) return 3;
        Sleep(argc == 4 ? 1400 : 120);
        const LONGLONG stamps[]{entered, Ticks()};
        return Publish(trial + L"\\addon-" + argv[2] + L".bin", stamps, sizeof(stamps)) ? 0 : 4;
    }
    if (argc != 5 || wcscmp(argv[1], L"--fixture-window") || wcscmp(argv[2], L"中文 空格")
        || *argv[3] || wcscmp(argv[4], L"&|%PATH%")) return 5;
    wchar_t cwd[MAX_PATH]{};
    if (!GetCurrentDirectoryW(MAX_PATH, cwd) || _wcsicmp(Parent(argv[0]).c_str(), cwd)) return 6;
    const HWND window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"Launcher window fixture", WS_POPUP,
        -32700, -32700, 32, 32, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!window) return 7;
    ShowWindow(window, SW_SHOWNOACTIVATE);
    UpdateWindow(window);
    const bool visible = IsWindowVisible(window) != FALSE;
    const LONGLONG stamps[]{entered, Ticks()};
    DestroyWindow(window);
    return visible && Publish(trial + L"\\window.bin", stamps, sizeof(stamps)) ? 0 : 8;
}

int WINAPI wWinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int) {
    int argc = 0;
    auto* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return 17;
    const int result = argc ? Probe(argc, argv) : 17;
    LocalFree(argv);
    return result;
}
