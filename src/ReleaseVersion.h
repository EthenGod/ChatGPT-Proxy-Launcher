// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "AutomationJson.h"
#include <algorithm>
#include <array>

namespace updates {
inline void Require(bool valid) {
    if (!valid) throw automation::Invalid("invalid-update");
}
inline bool Digit(wchar_t c) { return c>=L'0' && c<=L'9'; }
struct Version {
    std::array<unsigned,4> numbers{};
    std::wstring suffix;
    explicit Version(std::wstring_view value) {
        Require(!value.empty() && value.size()<=127);
        size_t at=0, part=0;
        for (;;) {
            Require(at<value.size() && Digit(value[at]) && part<numbers.size());
            auto& number=numbers[part++];
            while (at<value.size() && Digit(value[at])) {
                number=number*10+static_cast<unsigned>(value[at++]-L'0');
                Require(number<=65535);
            }
            if (at==value.size() || value[at]==L'-') break;
            Require(value[at++]==L'.');
        }
        Require(part>=3);
        if (at==value.size()) return;
        suffix=value.substr(at+1);
        bool separator=true;
        for (const auto c : suffix) {
            if (c==L'.' || c==L'-') { Require(!separator); separator=true; }
            else { Require(Digit(c) || (c>=L'a' && c<=L'z') || (c>=L'A' && c<=L'Z')); separator=false; }
        }
        Require(!separator);
    }
    bool Stable() const { return suffix.empty(); }
    int Compare(const Version& b) const {
        if (numbers!=b.numbers) return numbers<b.numbers ? -1 : 1;
        if (Stable()!=b.Stable()) return Stable()?1:-1;
        std::wstring_view aText=suffix,bText=b.suffix;
        const auto integer=[](std::wstring_view& input) {
            const auto end=input.find_first_not_of(L"0123456789");
            const auto value=input.substr(0,end);
            input.remove_prefix(value.size());
            const auto first=value.find_first_not_of(L'0');
            return value.substr(first==value.npos ? value.size() : first);
        };
        while (!aText.empty() && !bText.empty()) {
            if (Digit(aText.front()) && Digit(bText.front())) {
                const auto x=integer(aText), y=integer(bText);
                if (x.size()!=y.size()) return x.size()<y.size()?-1:1;
                if (x!=y) return x<y?-1:1;
            } else {
                if (aText.front()!=bText.front()) return aText.front()<bText.front()?-1:1;
                aText.remove_prefix(1); bText.remove_prefix(1);
            }
        }
        return aText.empty() ? (bText.empty()?0:-1) : 1;
    }
};
// Accept only well-formed preview labels for the numeric PE version we read.
inline bool MatchesPreview(std::wstring_view label,std::wstring_view numeric) try {
    if (label.find(L'-')==label.npos) return false;
    return Version(label).numbers==Version(numeric).numbers;
} catch (const automation::Invalid&) { return false; }
inline Version FromTag(const std::wstring& tag) {
    Require(tag.size()>1 && tag[0]==L'v');
    return Version(std::wstring_view(tag).substr(1));
}
inline bool Branch(const std::wstring& s) {
    if (s.empty()) return true;
    if (s.size()>255 || s.front()==L'-' || s.front()==L'/' || s.back()==L'.' || s.back()==L'/' ||
        s.find(L"..")!=s.npos || s.find(L"//")!=s.npos || s.find(L"/.")!=s.npos || s.front()==L'.' ||
        s.find(L"@{")!=s.npos || s==L"@" || (s+L"/").find(L".lock/")!=s.npos) return false;
    // The branch is used inside a quoted PowerShell literal and an escaped URL segment.
    for (auto c : s) if (c<=32 || (c>=127 && c<=159) ||
        std::wstring_view(L"~^:?*[\\'\"\u2018\u2019\u201a\u201b\u2028\u2029").find(c)!=s.npos) return false;
    return true;
}
inline std::wstring Script(const std::wstring& tag, const std::wstring& branch) {
    const auto target=FromTag(tag);
    Require(Branch(branch));
    return std::wstring(L"& ([scriptblock]::Create((irm https://raw.githubusercontent.com/EthenGod/ChatGPT-Proxy-Launcher/master/setup.ps1)))")+
        (target.Stable()?L"":L" -Channel Preview")+(branch.empty()?L"":L" -Branch '"+branch+L"'")+L" -Tag '"+tag+L"'";
}
inline std::wstring Link(const std::wstring& tag) {
    FromTag(tag);
    return L"https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/tag/"+tag;
}
}
