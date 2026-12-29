// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "AutomationJson.h"
#include <algorithm>
#include <cstdint>

namespace notice {
// The toast can outlive both executables. Carry only bounded display fields,
// never the invocation, an environment block, a path to reopen or a reply.
inline constexpr size_t Limit = 1200;
// One delimiter, five nonempty fields and four semicolons per complete row.
inline constexpr size_t MinRowSize = 10;
enum class Stage : unsigned { Find, Start, Activation, Chain, Result, Options };
struct FailureView {
    std::wstring_view name, status, code;
    unsigned attempts, elapsed;
};
struct Failure {
    std::wstring name, status, code;
    unsigned attempts = 0, elapsed = 0;
    FailureView Fields() const noexcept { return {name,status,code,attempts,elapsed}; }
};
struct Report {
    Stage stage{};
    uint32_t error = 0, total = 0;
    std::vector<Failure> items;
    uint32_t resultError=0;
};
inline bool Safe(wchar_t c) noexcept {
    return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9')
        || c == L'-' || c == L'_' || c == L'.' || c == L' ' || c == L'(' || c == L')'
        || (c >= 0x3000 && c < 0xd800) || (c >= 0xf900 && c <= 0xffef);
}
inline std::wstring_view VisibleField(std::wstring_view value, size_t max) noexcept {
    if (value.substr(0, 7) == L"legacy:") value.remove_prefix(7);
    if (value.empty() || value.find_first_of(L"/\\:@") != value.npos) return L"-";
    return value.substr(0, max);
}
inline std::wstring_view Decimal(uint32_t value,wchar_t (&digits)[10]) noexcept {
    auto it=digits+10;
    do { *--it=static_cast<wchar_t>(L'0'+value%10); value/=10; } while (value);
    return {it,static_cast<size_t>(digits+10-it)};
}
inline std::wstring Encode(Stage stage, uint32_t error, const automation::Json* chain = nullptr, uint32_t resultError=0) {
    // Leave room for the variable-length header. Build complete rows only.
    constexpr size_t headroom=40;
    wchar_t text[Limit];
    size_t end=headroom;
    uint32_t total=0;
    if (chain) for (const auto& item : chain->At(L"entries").array) {
        const auto& status=item.At(L"status").String();
        if (automation::contract::ItemSucceeded(status)) continue;
        ++total;
        if (Limit-end<MinRowSize) continue;
        const auto name=VisibleField(item.At(L"id").String(),80);
        const auto state=VisibleField(status,32);
        const auto code=VisibleField(item.At(L"code").String(),64);
        const size_t fixed=name.size()+state.size()+code.size()+5;
        if (fixed+2>Limit-end) continue;
        wchar_t triesDigits[10],msDigits[10];
        const auto tries=Decimal(static_cast<uint32_t>(item.At(L"attempts").Integer(0,UINT32_MAX)),triesDigits);
        const auto ms=Decimal(static_cast<uint32_t>(item.At(L"elapsedMs").Integer(0,UINT32_MAX)),msDigits);
        if (fixed+tries.size()+ms.size()>Limit-end) continue;
        text[end++]=L'|';
        for (auto field : {name,state,code}) {
            for (auto c : field) text[end++]=Safe(c) ? c : L'_';
            text[end++]=L';';
        }
        for (auto c : tries) text[end++]=c;
        text[end++]=L';';
        for (auto c : ms) text[end++]=c;
    }
    size_t start=headroom;
    auto prepend=[&](uint32_t number) {
        do { text[--start]=static_cast<wchar_t>(L'0'+number%10); number/=10; } while (number);
        text[--start]=L'|';
    };
    prepend(total); prepend(error); prepend(static_cast<unsigned>(stage));
    // Only a second failure (writing the result) needs the extended wire format.
    if (resultError) prepend(resultError);
    text[--start]=resultError ? L'2' : L'1'; text[--start]=L'v';
    return {text+start,end-start};
}
inline bool UnsignedField(std::wstring_view s, uint32_t& out) noexcept {
    if (s.empty() || s.size() > 10) return false;
    uint64_t n = 0;
    for (wchar_t c : s) {
        if (c < L'0' || c > L'9') return false;
        n = 10 * n + (c - L'0');
    }
    if (n > UINT32_MAX) return false;
    out = static_cast<uint32_t>(n);
    return true;
}
// The synchronous sender owns the payload until delivery and logging finish.
// Index its validated rows on the stack instead of copying every private
// string into a second report. Never hand this view to a toast callback.
class PayloadRows {
    friend bool DecodeSummary(std::wstring_view,Report&,PayloadRows*);
    static_assert(Limit<=UINT16_MAX);
    struct Row {
        uint16_t start;
        uint8_t name,status,code;
        unsigned attempts,elapsed;
    } rows[Limit/MinRowSize];
    std::wstring_view source;
    size_t count=0;
public:
    PayloadRows()=default;
    PayloadRows(const PayloadRows&)=delete;
    PayloadRows& operator=(const PayloadRows&)=delete;
    size_t size() const noexcept { return count; }
    FailureView operator[](size_t i) const {
        if (i>=count) throw automation::Invalid("notice-row");
        const auto& row=rows[i];
        const size_t status=row.start+row.name+1;
        return {source.substr(row.start,row.name),source.substr(status,row.status),
                source.substr(status+row.status+1,row.code),row.attempts,row.elapsed};
    }
    std::vector<Failure> Details() const {
        std::vector<Failure> result;
        result.reserve(count);
        for (size_t i=0;i<count;++i) {
            const auto row=(*this)[i];
            result.push_back({std::wstring(row.name),std::wstring(row.status),std::wstring(row.code),
                              row.attempts,row.elapsed});
        }
        return result;
    }
};
// All modes validate every field. Publish the index only after the final row.
inline bool DecodeSummary(std::wstring_view input,Report& report,PayloadRows* index=nullptr) {
    if (index) { index->source={}; index->count=0; }
    const auto source=input;
    const bool extended=input.substr(0,3)==L"v2|";
    if (input.size()>Limit || (!extended && input.substr(0,3)!=L"v1|") || input.back()==L'|') return false;
    input.remove_prefix(3);
    auto pop = [](std::wstring_view& s, wchar_t separator) {
        const auto pos = s.find(separator);
        auto token = s.substr(0, pos);
        s.remove_prefix(pos == s.npos ? s.size() : pos + 1);
        return token;
    };
    uint32_t stage = 0;
    Report result;
    if (extended && (!UnsignedField(pop(input,L'|'),result.resultError) || !result.resultError)) return false;
    if (!UnsignedField(pop(input, L'|'), stage) || stage > static_cast<unsigned>(Stage::Options)
        || !UnsignedField(pop(input, L'|'), result.error) || !UnsignedField(pop(input, L'|'), result.total)) return false;
    result.stage = static_cast<Stage>(stage);
    if (extended && result.stage==Stage::Result) return false;
    if (result.stage==Stage::Chain) {
        if (!result.error && !result.total) return false;
    } else if (!result.error || result.total) return false;
    if (!result.total && !input.empty()) return false;
    uint32_t count=0;
    while (!input.empty()) {
        auto row=pop(input,L'|');
        if (++count>result.total) return false;
        const auto name=pop(row,L';'), status=pop(row,L';'), code=pop(row,L';');
        uint32_t rowAttempts=0,rowElapsed=0;
        if (name.empty() || name.size()>80 || status.empty() || status.size()>32 || code.empty() || code.size()>64
            || !UnsignedField(pop(row,L';'),rowAttempts) || !UnsignedField(row,rowElapsed)) return false;
        for (auto field : {name,status,code}) for (auto c : field) if (!Safe(c)) return false;
        if (index) {
            if (count>std::size(index->rows)) return false;
            index->rows[count-1]={static_cast<uint16_t>(name.data()-source.data()),
                static_cast<uint8_t>(name.size()),static_cast<uint8_t>(status.size()),
                static_cast<uint8_t>(code.size()),rowAttempts,rowElapsed};
        }
    }
    if (result.total && !count) return false;
    if (index) { index->source=source; index->count=count; }
    report=std::move(result);
    return true;
}
inline bool Decode(std::wstring_view input,Report& report) {
    Report result;
    PayloadRows rows;
    if (!DecodeSummary(input,result,&rows)) return false;
    result.items=rows.Details();
    report=std::move(result);
    return true;
}
} // namespace notice
