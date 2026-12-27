// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "AutomationIO.h"
#include <algorithm>
#include <array>
#include <cwchar>
#include <initializer_list>
#include <memory>
#include <string_view>
#include <vector>

namespace native {
// Override strings and names returned by the normalizer are borrowed for this call only.
struct EnvironmentChange {
    std::wstring_view key, value;
    bool enabled = true;
};
using EnvironmentName = std::wstring_view (*)(std::wstring_view);
inline std::vector<wchar_t> Environment(std::initializer_list<EnvironmentChange> values,
                                        EnvironmentName normalizeName = nullptr) {
    struct Item { std::wstring_view key, value; };
    auto compare=[](std::wstring_view a, std::wstring_view b) {
        return CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(), static_cast<int>(b.size()), TRUE);
    };
    auto less=[&](const Item& a, const Item& b) { return compare(a.key, b.key) == CSTR_LESS_THAN; };
    LPWCH raw = GetEnvironmentStringsW();
    if (!raw) throw automation::IoError(GetLastError());
    struct Env { LPWCH p; ~Env() { FreeEnvironmentStringsW(p); } } env{raw};

    // One slot per inherited string plus at most one per override. Use a fixed
    // scratch array for ordinary blocks, without imposing a variable-count limit.
    size_t capacity = values.size();
    for (PCWSTR p = raw; *p; p += wcslen(p) + 1) ++capacity;
    std::array<Item, 96> local;
    std::unique_ptr<Item[]> extra;
    if (capacity > local.size()) extra = std::make_unique<Item[]>(capacity);
    auto* const first = extra ? extra.get() : local.data();
    auto* last = first;
    bool ordered = true;
    for (PCWSTR p = raw; *p;) {
        const std::wstring_view item(p);
        p += item.size() + 1;
        const auto sep = item.find(L'=', 1); // Keep per-drive entries such as =C:=C:\dir.
        if (sep == item.npos) continue;
        const auto key = item.substr(0, sep);
        Item entry{normalizeName ? normalizeName(key) : key, item.substr(sep + 1)};
        if (ordered && last != first && !less(last[-1], entry)) ordered = false;
        *last++ = entry;
    }
    // Nonstandard blocks retain the first spelling and the last value.
    if (!ordered) {
        std::stable_sort(first, last, less);
        auto* next = first;
        for (auto* it = first; it != last; ++it) {
            if (next != first && compare(next[-1].key, it->key) == CSTR_EQUAL) next[-1].value = it->value;
            else *next++ = *it;
        }
        last = next;
    }
    for (const auto& v : values) {
        if (!v.enabled) continue;
        const Item change{v.key, v.value};
        auto pos = std::lower_bound(first, last, change, less);
        if (pos != last && compare(pos->key, change.key) == CSTR_EQUAL) pos->value = change.value;
        else {
            std::move_backward(pos, last, last + 1);
            *pos = change;
            ++last;
        }
    }
    size_t size = 1;
    for (auto it = first; it != last; ++it) size += it->key.size() + it->value.size() + 2;
    // The zero-filled terminator also covers an empty environment.
    std::vector<wchar_t> out(std::max(size, size_t{2}));
    auto dest = out.begin();
    for (auto it = first; it != last; ++it) {
        dest = std::copy(it->key.begin(), it->key.end(), dest);
        *dest++ = L'=';
        dest = std::copy(it->value.begin(), it->value.end(), dest);
        ++dest;
    }
    return out;
}
} // namespace native
