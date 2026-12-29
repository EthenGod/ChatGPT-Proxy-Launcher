// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "AutomationIO.h"
#include <algorithm>
#include <array>
#include <cwchar>
#include <initializer_list>
#include <memory>
#include <emmintrin.h>
#include <intrin.h>
#include <string_view>
#include <vector>

namespace native {
// Override strings and names returned by the normalizer are borrowed for this call only.
struct EnvironmentChange {
    std::wstring_view key, value;
    bool enabled = true;
};
using EnvironmentName = std::wstring_view (*)(std::wstring_view);

// Skip exact UTF-16 prefixes a block at a time on Windows x64. Only decide
// unequal ASCII code units here. Windows resolves all other comparisons.
inline int EnvironmentKeyOrder(std::wstring_view a, std::wstring_view b) noexcept {
    const size_t count = (std::min)(a.size(), b.size());
    size_t i = 0;
    if (count && a[0] == b[0]) {
        while (count - i >= 8) {
            const auto x = _mm_loadu_si128(reinterpret_cast<const __m128i*>(a.data() + i));
            const auto y = _mm_loadu_si128(reinterpret_cast<const __m128i*>(b.data() + i));
            const auto diff = _mm_movemask_epi8(_mm_cmpeq_epi16(x, y)) ^ 0xffff;
            if (diff) {
                unsigned long first;
                _BitScanForward(&first, diff);
                i += first / 2;
                break;
            }
            i += 8;
        }
        while (i < count && a[i] == b[i]) ++i;
    }
    if (i < count && (a[i] | b[i]) < 128) {
        const auto upper = [](wchar_t c) { return c >= L'a' && c <= L'z' ? c - (L'a' - L'A') : c; };
        const auto x = upper(a[i]), y = upper(b[i]);
        if (x != y) return x < y ? CSTR_LESS_THAN : CSTR_GREATER_THAN;
    }
    return CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(), static_cast<int>(b.size()), TRUE);
}

inline std::vector<wchar_t> Environment(std::initializer_list<EnvironmentChange> values,
                                        EnvironmentName normalizeName = nullptr, size_t spareChars = 0) {
    struct Item { std::wstring_view key, value; };
    auto less = [](const Item& a, const Item& b) { return EnvironmentKeyOrder(a.key, b.key) == CSTR_LESS_THAN; };
    LPWCH raw = GetEnvironmentStringsW();
    if (!raw) throw automation::IoError(GetLastError());
    struct Env { LPWCH p; ~Env() { FreeEnvironmentStringsW(p); } } env{raw};

    // Keep the ordinary case on the stack, without a separate counting pass.
    static constexpr size_t Slots = 96;
    std::array<Item, Slots> local;
    auto* const end = local.data() + local.size();
    std::unique_ptr<Item[]> extra;
    auto* first = local.data();
    auto* last = first;
    size_t rows = 0; // Number of logical entries, including those inside merged slices.
    Item* packed = nullptr; // Earlier ranges are final. Only the tail can still grow.
    std::array<bool, Slots + 1> boundary{}; // Do not fold this entry into the preceding value.
    // Only compress an ordered workspace when short on slots. Keep every insertion
    // point and replacement isolated so lower_bound works on the remaining keys.
    auto compact = [&] {
        auto* dest = packed ? packed : first;
        for (const auto& change : values) {
            if (!change.enabled) continue;
            if (change.key.empty()) return;
            const Item value{change.key, {}};
            if (less(value, *dest) || less(last[-1], value)) continue;
            const auto pos = std::lower_bound(dest, last, value, less);
            if (pos != last) boundary[pos - first] = boundary[pos - first + 1] = true;
        }
        for (auto* it = dest + 1; it != last; ++it) {
            // Merge only adjacent slices of the original block, including
            // intervening nulls. Changed names and malformed rows stay apart.
            if (!boundary[it - first]
                && dest->value.data() + dest->value.size() + 1 == it->key.data()) {
                const auto start = dest->value.data();
                dest->value = {start, static_cast<size_t>(it->value.data() + it->value.size() - start)};
            } else *++dest = *it;
        }
        packed = dest;
        last = dest + 1;
    };

    // Allocate once for uncompactable input. Once overrides begin, their
    // borrowed values need not be null-terminated, so never rescan them.
    auto grow = [&](PCWSTR remaining, size_t pending) {
        const bool expand = remaining && packed;
        size_t capacity = pending + (expand ? rows : static_cast<size_t>(last - first));
        for (PCWSTR p = remaining; p && *p; p += wcslen(p) + 1) ++capacity;
        extra = std::make_unique<Item[]>(capacity);
        auto* dest = extra.get();
        if (expand) {
            // Late disorder requires individual rows. Recover the original
            // views without invoking the name normalizer a second time.
            for (auto* it = first; it != last; ++it) {
                auto* p = it->value.data();
                const auto* bound = p + it->value.size();
                const std::wstring_view value(p);
                *dest++ = {it->key, value};
                for (p += value.size() + 1; p < bound;) {
                    const std::wstring_view item(p);
                    const auto sep = item.find(L'=', 1);
                    *dest++ = {item.substr(0, sep), item.substr(sep + 1)};
                    p += item.size() + 1;
                }
            }
            packed = nullptr;
        } else dest = std::copy(first, last, dest);
        first = extra.get();
        last = dest;
    };

    bool ordered = true;
    for (PCWSTR p = raw; *p;) {
        const std::wstring_view item(p);
        p += item.size() + 1;
        const auto sep = item.find(L'=', 1); // Keep per-drive entries such as =C:=C:\dir.
        if (sep == item.npos) continue;
        const auto key = item.substr(0, sep);
        Item entry{normalizeName ? normalizeName(key) : key, item.substr(sep + 1)};
        // Compare before compaction. The tail is still a single entry, so
        // adjacent duplicates only need a new value, preserving first spelling.
        if (ordered && last != first) {
            const auto order = EnvironmentKeyOrder(last[-1].key, entry.key);
            if (order == CSTR_EQUAL) {
                if (!extra) boundary[last - first - 1] = true;
                last[-1].value = entry.value;
                continue;
            }
            ordered = order == CSTR_LESS_THAN;
            if (!ordered && packed) grow(item.data(), values.size());
        }
        if (!extra && last == end) {
            if (ordered) compact();
            // Spill once if compaction cannot recover a quarter of the slots.
            if (last - first > Slots * 3 / 4) grow(item.data(), values.size());
        }
        if (!extra) boundary[last - first] = entry.key.data() != key.data() || entry.key.size() != key.size();
        *last++ = entry;
        ++rows;
    }
    // Nonstandard blocks retain the first spelling and the last value.
    if (!ordered) {
        std::stable_sort(first, last, less);
        auto* next = first;
        for (auto* it = first; it != last; ++it) {
            if (next != first && EnvironmentKeyOrder(next[-1].key, it->key) == CSTR_EQUAL) next[-1].value = it->value;
            else *next++ = *it;
        }
        last = next;
    }
    if (ordered && !extra && last - first > 1 && values.size() > static_cast<size_t>(end - last))
        compact();
    for (const auto& v : values) {
        if (!v.enabled) continue;
        const Item change{v.key, v.value};
        auto pos = std::lower_bound(first, last, change, less);
        if (pos != last && EnvironmentKeyOrder(pos->key, change.key) == CSTR_EQUAL) pos->value = change.value;
        else {
            if (!extra && last == end) {
                const auto at = pos - first;
                grow(nullptr, values.end() - &v);
                pos = first + at;
            }
            std::move_backward(pos, last, last + 1);
            *pos = change;
            ++last;
        }
    }
    size_t size = 1;
    for (auto it = first; it != last; ++it) size += it->key.size() + it->value.size() + 2;
    // The zero-filled terminator also covers an empty environment.
    const size_t length = std::max(size, size_t{2});
    if (spareChars > SIZE_MAX - length) throw std::bad_alloc();
    std::vector<wchar_t> out(length + spareChars);
    if (spareChars) out.resize(length); // Spare capacity is never part of the child block.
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
