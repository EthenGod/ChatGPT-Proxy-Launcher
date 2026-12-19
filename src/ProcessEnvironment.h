// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "AutomationIO.h"
#include <algorithm>
#include <cwchar>
#include <map>
#include <string_view>
#include <vector>

namespace native {
// Returned name characters must remain valid and unchanged until Environment returns.
using EnvironmentName = std::wstring_view (*)(std::wstring_view);
inline std::vector<wchar_t> Environment(const std::map<std::wstring, std::wstring>& values,
                                        EnvironmentName normalizeName = nullptr) {
    struct Item { std::wstring_view key, value; };
    auto compare=[](std::wstring_view a,std::wstring_view b) {
        return CompareStringOrdinal(a.data(),static_cast<int>(a.size()),b.data(),static_cast<int>(b.size()),TRUE);
    };
    auto less=[&](const Item& a,const Item& b) { return compare(a.key,b.key)==CSTR_LESS_THAN; };
    LPWCH raw = GetEnvironmentStringsW();
    if (!raw) throw automation::IoError(GetLastError());
    struct Env { LPWCH p; ~Env() { FreeEnvironmentStringsW(p); } } env{raw};
    // The environment snapshot and caller's overrides outlive these views.
    size_t count=values.size();
    for (PCWSTR p=raw; *p; p+=wcslen(p)+1) ++count;
    std::vector<Item> items;
    items.reserve(count);
    bool ordered=true;
    for (PCWSTR p = raw; *p;) {
        const std::wstring_view item(p);
        p += item.size() + 1;
        const auto sep = item.find(L'=', 1); // Keep per-drive entries such as =C:=C:\dir.
        if (sep == item.npos) continue;
        const auto key = item.substr(0, sep);
        Item entry{normalizeName ? normalizeName(key) : key,item.substr(sep+1)};
        if (ordered && !items.empty() && !less(items.back(),entry)) ordered=false;
        items.push_back(entry);
    }
    // A normal block is already ordered and unique. For nonstandard blocks
    // retain the original spelling of the first key and the last value.
    if (!ordered) {
        std::stable_sort(items.begin(),items.end(),less);
        size_t used=0;
        for (const auto& entry : items) {
            if (used && compare(items[used-1].key,entry.key)==CSTR_EQUAL) items[used-1].value=entry.value;
            else items[used++]=entry;
        }
        items.resize(used);
    }
    for (const auto& v : values) {
        const Item change{v.first,v.second};
        auto pos=std::lower_bound(items.begin(),items.end(),change,less);
        if (pos!=items.end() && compare(pos->key,change.key)==CSTR_EQUAL) pos->value=change.value;
        else items.insert(pos,change);
    }
    size_t size = 1;
    for (const auto& item : items) size += item.key.size() + item.value.size() + 2;
    std::vector<wchar_t> out;
    out.reserve(std::max(size, size_t{2}));
    for (const auto& item : items) {
        out.insert(out.end(), item.key.begin(), item.key.end());
        out.push_back(L'=');
        out.insert(out.end(), item.value.begin(), item.value.end());
        out.push_back(0);
    }
    if (out.empty()) out.push_back(0);
    out.push_back(0);
    return out;
}
} // namespace native
