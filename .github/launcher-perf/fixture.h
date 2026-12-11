// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <string>

inline constexpr wchar_t FixtureArgs[] = L"--fixture-window \"中文 空格\" \"\" \"&|%PATH%\"";
inline constexpr wchar_t LocalPackage[] = L"OpenAI.Codex_2.0.0.0_x64__2p2nqsd0c76g0";
inline constexpr wchar_t StalePackage[] = L"OpenAI.Codex_1.0.0.0_x64__2p2nqsd0c76g0";
inline constexpr wchar_t LinkArguments[] = L"--existing-option=\"保留 参数\" \"\" %TEMP%";
inline constexpr wchar_t ApplicationId[] = L"com.openai.codex";

inline std::wstring EnvironmentValue(PCWSTR name) {
    wchar_t text[MAX_PATH]{};
    const DWORD length = GetEnvironmentVariableW(name, text, MAX_PATH);
    return length && length < MAX_PATH ? std::wstring(text, length) : std::wstring{};
}
inline std::wstring TrialDirectory() {
    const auto path = EnvironmentValue(L"CGL_PERF_TRIAL");
    if (path.size() < 5 || path[1] != L':' || path[2] != L'\\'
        || GetFileAttributesW((path + L"\\launcher-perf-fixture").c_str()) == INVALID_FILE_ATTRIBUTES)
        return {};
    return path;
}
inline LONGLONG Ticks() {
    LARGE_INTEGER t{};
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}
inline bool Publish(const std::wstring& file, const void* data, DWORD size) {
    const auto temp = file + L".tmp";
    const HANDLE handle = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool saved = WriteFile(handle, data, size, &written, nullptr) && written == size;
    CloseHandle(handle);
    return saved && MoveFileExW(temp.c_str(), file.c_str(), 0);
}
