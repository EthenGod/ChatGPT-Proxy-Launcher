// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <string_view>

namespace launch {
enum class Fallback { Stop, AppId, Direct };
inline constexpr Fallback DefaultFallback = Fallback::Stop;
inline constexpr std::wstring_view Prefix = L"--launcher-fallback=";
inline constexpr const wchar_t* Name(Fallback mode) noexcept {
    return mode == Fallback::Direct ? L"direct" : mode == Fallback::Stop ? L"stop" : L"app-id";
}
inline bool Parse(std::wstring_view value, Fallback& mode) noexcept {
    if (value == L"app-id") mode = Fallback::AppId;
    else if (value == L"direct") mode = Fallback::Direct;
    else if (value == L"stop") mode = Fallback::Stop;
    else return false;
    return true;
}
inline bool IsOption(std::wstring_view token) noexcept {
    return token.substr(0, Prefix.size()) == Prefix || token == L"--launcher-fallback";
}
}
