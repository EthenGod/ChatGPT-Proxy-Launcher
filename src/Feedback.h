// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "AppVersion.h"
#include "AutomationJson.h"
#include "NoticeLog.h"
#include <algorithm>

// Public diagnostics are rebuilt from catalog identifiers and numbers. The
// private details, error strings, raw journal and local paths never cross over.
namespace diagnostics {
inline std::wstring Header(const wchar_t* surface,size_t capacity=96) {
    std::wstring text;
    text.reserve(capacity);
    text=L"ChatGPT Launcher " APP_RELEASE_VERSION " | Windows x64\n";
    text+=surface;
    text+=L" | diagnostics/1";
    return text;
}
inline void AppendNumber(std::wstring& text,const wchar_t* key,uint32_t value) {
    text+=key;
    text+=std::to_wstring(value);
}
// The journal identifiers are fixed ASCII literals. Compare the entire field,
// including its length, without allocating an encoding conversion per rule.
inline bool Matches(std::wstring_view field,std::string_view id) {
    return std::equal(field.begin(),field.end(),id.begin(),id.end());
}
inline void AppendItem(std::wstring& text,const notice::View::Detail& info) {
    text+=L"\n  ";
    for (const char* p=info.rule->topic; *p; ++p) text+=static_cast<wchar_t>(*p);
    text+=L'/';
    text.append(info.rule->code);
    if (info.win32) AppendNumber(text,L" win32=",*info.win32);
    if (info.exit) AppendNumber(text,L" exit=",*info.exit);
    AppendNumber(text,L" attempts=",info.attempts);
    AppendNumber(text,L" ms=",info.elapsed);
}
inline std::wstring Current(const notice::View& view) {
    const auto stage=static_cast<unsigned>(view.stage);
    auto text=Header(L"notice",view.details[0].rule ? 320 : 144);
    if (stage>=std::size(notice::journal::Stages)) return text;
    text+=L'\n';
    text+=automation::FromUtf8(notice::journal::Stages[stage]);
    AppendNumber(text,L" error=",view.error);
    AppendNumber(text,L" resultError=",view.resultError);
    AppendNumber(text,L" total=",view.total);
    for (const auto& detail : view.details) if (detail.rule) AppendItem(text,detail);
    return text;
}
inline uint32_t Field(const automation::Json& json,const wchar_t* key) {
    return static_cast<uint32_t>(json.At(key).Integer(0,MAXDWORD));
}
template<size_t N> inline size_t Label(const std::wstring& input,const char* const (&labels)[N]) {
    for (size_t i=0;i<N;++i) if (Matches(input,labels[i])) return i;
    throw automation::Invalid("feedback-label");
}
// The writer uses the numeric build, never an arbitrary release suffix.
inline bool ValidBuild(std::wstring_view value) {
    for (unsigned i=0;i<3;++i) {
        const auto dot=value.find(L'.');
        const auto field=value.substr(0,dot);
        uint32_t number=0;
        if (!notice::UnsignedField(field,number) || number>65535 || (field.size()>1 && field.front()==L'0')) return false;
        if (dot==value.npos) return i==2;
        value.remove_prefix(dot+1);
    }
    return false;
}
inline std::wstring Summary(std::string_view line) {
    using namespace notice::journal;
    const auto json=automation::ParseJson(line,MaxRecord);
    json.Fields({L"v",L"build",L"utc",L"stage",L"error",L"event",L"eventError",L"resultError",L"total",L"omitted",L"items"});
    const bool versioned=json.At(L"v").Integer(2,3)==3;
    if (json.Has(L"build")!=versioned || (versioned && !ValidBuild(json.At(L"build").String(17))))
        throw automation::Invalid("feedback-build");
    const auto& utc=json.At(L"utc").String(24);
    constexpr std::wstring_view pattern=L"0000-00-00T00:00:00.000Z";
    if (utc.size()!=pattern.size()) throw automation::Invalid("feedback-time");
    for (size_t i=0;i<utc.size();++i) {
        if (pattern[i]==L'0' ? (utc[i]<L'0'||utc[i]>L'9') : utc[i]!=pattern[i])
            throw automation::Invalid("feedback-time");
    }
    const auto digits=[&](size_t at,size_t count=2) {
        WORD value=0;
        while (count--) value=static_cast<WORD>(value*10+utc[at++]-L'0');
        return value;
    };
    const SYSTEMTIME time{digits(0,4),digits(5),0,digits(8),digits(11),digits(14),digits(17),digits(20,3)};
    FILETIME checked{};
    if (!SystemTimeToFileTime(&time,&checked)) throw automation::Invalid("feedback-time");
    const auto& stage=json.At(L"stage").String(16);
    const auto& eventName=json.At(L"event").String(32);
    const auto event=Label(eventName,Events);
    if (Delivery{static_cast<Event>(event)}.Diagnostic()) {
        if (stage!=L"notice") throw automation::Invalid("feedback-stage");
    } else Label(stage,Stages);
    const auto total=Field(json,L"total"), omitted=Field(json,L"omitted");
    const auto& items=json.At(L"items");
    if (items.type!=automation::Json::Type::Array || omitted>total || items.array.size()!=total-omitted ||
        items.array.size()>notice::Limit/notice::MinRowSize) throw automation::Invalid("feedback-count");
    std::wstring text;
    text.reserve(items.array.empty() ? 160 : 304);
    text.append(utc,0,16);
    text+=L"Z ";
    if (versioned) {
        text+=L'v';
        text+=json.At(L"build").String();
        text+=L' ';
    }
    text+=stage;
    AppendNumber(text,L" error=",Field(json,L"error"));
    text+=L' ';
    text+=eventName;
    AppendNumber(text,L" eventError=",Field(json,L"eventError"));
    AppendNumber(text,L" resultError=",Field(json,L"resultError"));
    AppendNumber(text,L" total=",total);
    unsigned shown=0;
    for (const auto& item : items.array) {
        item.Fields({L"reason",L"code",L"attempts",L"elapsedMs",L"win32",L"exitCode"});
        const auto& code=item.At(L"code").String(80);
        const auto& reason=item.At(L"reason").String(48);
        notice::View::Detail detail;
        if (code==notice::RegistryFailure.code && Matches(reason,notice::RegistryFailure.topic)) detail.rule=&notice::RegistryFailure;
        for (const auto& rule : notice::ItemErrors) {
            if (code==rule.code && Matches(reason,rule.topic)) { detail.rule=&rule; break; }
        }
        if (!detail.rule || (item.Has(L"win32") && item.Has(L"exitCode"))) throw automation::Invalid("feedback-item");
        detail.attempts=Field(item,L"attempts");
        detail.elapsed=Field(item,L"elapsedMs");
        if (item.Has(L"win32")) detail.win32=Field(item,L"win32");
        if (item.Has(L"exitCode")) detail.exit=Field(item,L"exitCode");
        if (++shown<=2) AppendItem(text,detail);
    }
    return text;
}

struct History {
    std::wstring text;
    const wchar_t* status=L"empty";
};
inline constexpr unsigned ScanLimit=8;
// Grow backwards only as far as the missing lines. One extra delimiter
// establishes that the oldest candidate was not cut off at the read boundary.
inline bool Snapshot(const notice::journal::Slot& slot,std::string& data,unsigned& remaining) {
    constexpr DWORD header=static_cast<DWORD>(notice::journal::HeaderSize);
    if (slot.size<=header) return true;
    const DWORD size=slot.size-header;
    DWORD tail=0;
    unsigned lines=0;
    while (tail<size && lines<=remaining) {
        const DWORD count=(std::min)(size-tail,tail ? tail : 4096UL);
        data.insert(0,count,'\0');
        tail+=count;
        DWORD got=0;
        if (!slot.Seek(slot.size-tail) || !ReadFile(slot.file.value,data.data(),count,&got,nullptr) || got!=count)
            return false;
        lines+=static_cast<unsigned>(std::count(data.begin(),data.begin()+count,'\n'));
    }
    if (tail<size) data.erase(0,data.find('\n')+1);
    remaining-=(std::min)(remaining,lines);
    return true;
}
inline History RecentAt(const std::wstring& local) {
    using namespace notice::journal;
    const History failed{{},L"unavailable"};
    if (local.size()<3 || local[1]!=L':' || local[2]!=L'\\') return failed;
    const auto dir=local+L"\\ChatGPTLauncher.Notice";
    automation::Handle folder(CreateFileW(dir.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,
        nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if (!folder) return GetLastError()==ERROR_FILE_NOT_FOUND ? History{} : failed;
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(folder.value,&info) || !(info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY) ||
        info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT) return failed;
    Slot slots[2];
    bool skipped=false;
    for (int i=0;i<2;++i) {
        const auto path=dir+(i ? L"\\failures-1.jsonl" : L"\\failures-0.jsonl");
        auto& slot=slots[i];
        slot.file.Reset(CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
            FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if (!slot.file) {
            if (GetLastError()!=ERROR_FILE_NOT_FOUND) skipped=true;
        } else if (!slot.Inspect()) { slot.size=0; skipped=true; }
    }
    // Never create a slot or wait for a writer. Bound both reads and parse attempts.
    History result;
    unsigned accepted=0, examined=0;
    const int newer=slots[0].generation>=slots[1].generation ? 0 : 1;
    std::string snapshots[2];
    unsigned remaining=ScanLimit;
    for (int i : {newer,1-newer}) {
        auto& data=snapshots[i];
        if (!Snapshot(slots[i],data,remaining)) { data.clear(); skipped=true; }
        if (!remaining) break;
    }
    // Release both read handles before JSON parsing to avoid delaying a writer.
    for (auto& slot : slots) slot.file.Reset();
    folder.Reset();
    for (int i : {newer,1-newer}) {
        std::string_view tail(snapshots[i]);
        while (!tail.empty() && accepted<3 && examined<ScanLimit) {
            ++examined;
            const bool complete=tail.back()=='\n';
            if (complete) tail.remove_suffix(1);
            const auto start=tail.rfind('\n')+1;
            const auto line=tail.substr(start);
            tail=tail.substr(0,start);
            if (!complete || line.empty() || line.size()>MaxRecord) { skipped=true; continue; }
            try {
                const auto summary=Summary(line);
                if (accepted++) result.text+=L"\n";
                result.text+=summary;
            } catch (const automation::Invalid&) { skipped=true; }
        }
    }
    if (skipped) result.status=accepted ? L"partial" : L"unavailable";
    else if (accepted) result.status=L"ok";
    return result;
}
inline History Recent() noexcept try {
    const auto enabled=notice::journal::ReadEnabled();
    if (!enabled) return {{},L"unknown"};
    if (!*enabled) return {{},L"off"};
    PWSTR raw=nullptr;
    const auto hr=SHGetKnownFolderPath(FOLDERID_LocalAppData,KF_FLAG_DONT_VERIFY,nullptr,&raw);
    native::TaskPtr<wchar_t> local(raw);
    if (SUCCEEDED(hr) && local) return RecentAt(local.get());
    return {{},L"unavailable"};
} catch (...) { return {{},L"unavailable"}; }
} // namespace diagnostics
