// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <windows.h>
#include <string>
#include <string_view>
#include <vector>

namespace updates::repair {
constexpr size_t Limit = 1024 * 1024;
using CopyOutput = bool (*)(void*, const BYTE*, size_t) noexcept;
extern "C" bool repair_mcp_into(const wchar_t*, size_t, const char*, size_t, const char*, size_t,
    void*, CopyOutput) noexcept;

// Only a changed document crosses back from Rust. Never share ownership or
// unwind an allocation failure through the other runtime.
inline bool Copy(void* context, const BYTE* data, size_t size) noexcept {
    if (!context || !data || !size || size > Limit) return false;
    auto& output = *static_cast<std::vector<BYTE>*>(context);
    if (!output.empty()) return false;
    try {
        output.assign(data, data + size);
        return true;
    } catch (...) { return false; }
}

// An empty result on success means no write. The original remains intact for
// the final byte-for-byte check at commit.
inline bool Plan(const std::wstring& home, std::string_view input, std::string_view header,
    std::vector<BYTE>& output) noexcept {
    return output.empty() && repair_mcp_into(home.data(), home.size(), input.data(), input.size(),
        header.data(), header.size(), &output, Copy);
}
}
