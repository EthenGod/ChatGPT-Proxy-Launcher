// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <windows.h>
#include <shellapi.h>

namespace project {
inline constexpr wchar_t Home[] = L"https://github.com/EthenGod/ChatGPT-Proxy-Launcher";
inline constexpr wchar_t Report[] = L"https://github.com/EthenGod/ChatGPT-Proxy-Launcher/issues/new?template=bug.yml";

// Only fixed destinations. Never include a diagnostic, user path or URL supplied by the webview.
enum class Page { Home, Report };
inline bool Open(HWND owner, Page page) noexcept {
    SHELLEXECUTEINFOW info{sizeof(info)};
    info.fMask = SEE_MASK_FLAG_NO_UI;
    info.hwnd = owner;
    info.lpVerb = L"open";
    info.lpFile = page == Page::Home ? Home : Report;
    info.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&info) != FALSE;
}
}
