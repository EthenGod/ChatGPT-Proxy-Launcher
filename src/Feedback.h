// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "AppVersion.h"
#include "AutomationJson.h"
#include "NoticeLog.h"

// Public diagnostics are rebuilt from catalog identifiers and numbers. The
// private details, error strings, raw journal and local paths never cross over.
namespace diagnostics {
inline std::wstring Header(const wchar_t* surface) {
    return std::wstring(L"ChatGPT Launcher " APP_RELEASE_VERSION " | Windows x64\n")+surface+L" | diagnostics/1";
}
inline std::wstring Number(const wchar_t* key, uint32_t value) {
    return std::wstring(key)+std::to_wstring(value);
}
inline std::wstring Item(const notice::View::Detail& info) {
    auto text=std::wstring(L"\n  ")+automation::FromUtf8(info.rule->topic)+L"/";
    text.append(info.rule->code);
    if (info.win32) text+=Number(L" win32=",*info.win32);
    if (info.exit) text+=Number(L" exit=",*info.exit);
    return text+Number(L" attempts=",info.attempts)+Number(L" ms=",info.elapsed);
}
inline std::wstring Current(const notice::View& view) {
    const auto stage=static_cast<unsigned>(view.stage);
    auto text=Header(L"notice");
    if (stage>=std::size(notice::journal::Stages)) return text;
    text+=L"\n"+automation::FromUtf8(notice::journal::Stages[stage])+Number(L" error=",view.error)+
        Number(L" resultError=",view.resultError)+Number(L" total=",view.total);
    for (const auto& detail : view.details) if (detail.rule) text+=Item(detail);
    return text;
}
inline uint32_t Field(const automation::Json& json,const wchar_t* key) {
    return static_cast<uint32_t>(json.At(key).Integer(0,MAXDWORD));
}
template<size_t N> inline size_t Label(const std::wstring& input,const char* const (&labels)[N]) {
    for (size_t i=0;i<N;++i) if (input==automation::FromUtf8(labels[i])) return i;
    throw automation::Invalid("feedback-label");
}
inline std::wstring Summary(std::string_view line) {
    using namespace notice::journal;
    const auto json=automation::ParseJson(line,MaxRecord);
    json.Fields({L"v",L"utc",L"stage",L"error",L"event",L"eventError",L"resultError",L"total",L"omitted",L"items"});
    json.At(L"v").Integer(2,2);
    const auto& utc=json.At(L"utc").String(24);
    constexpr std::wstring_view pattern=L"0000-00-00T00:00:00.000Z";
    if (utc.size()!=pattern.size()) throw automation::Invalid("feedback-time");
    for (size_t i=0;i<utc.size();++i) {
        if (pattern[i]==L'0' ? (utc[i]<L'0'||utc[i]>L'9') : utc[i]!=pattern[i])
            throw automation::Invalid("feedback-time");
    }
    const auto& stage=json.At(L"stage").String(16);
    const auto event=Label(json.At(L"event").String(32),Events);
    if (Delivery{static_cast<Event>(event)}.Diagnostic()) {
        if (stage!=L"notice") throw automation::Invalid("feedback-stage");
    } else Label(stage,Stages);
    const auto total=Field(json,L"total"), omitted=Field(json,L"omitted");
    const auto& items=json.At(L"items");
    if (items.type!=automation::Json::Type::Array || omitted>total || items.array.size()!=total-omitted ||
        items.array.size()>notice::Limit/notice::MinRowSize) throw automation::Invalid("feedback-count");
    auto text=utc.substr(0,16)+L"Z "+stage+Number(L" error=",Field(json,L"error"))+L" "+
        automation::FromUtf8(Events[event])+Number(L" eventError=",Field(json,L"eventError"))+
        Number(L" resultError=",Field(json,L"resultError"))+Number(L" total=",total);
    unsigned shown=0;
    for (const auto& item : items.array) {
        item.Fields({L"reason",L"code",L"attempts",L"elapsedMs",L"win32",L"exitCode"});
        const auto& code=item.At(L"code").String(80);
        const auto reason=automation::Utf8(item.At(L"reason").String(48));
        notice::View::Detail detail;
        if (code==notice::RegistryFailure.code && reason==notice::RegistryFailure.topic) detail.rule=&notice::RegistryFailure;
        for (const auto& rule : notice::ItemErrors) {
            if (code==rule.code && reason==rule.topic) { detail.rule=&rule; break; }
        }
        if (!detail.rule || (item.Has(L"win32") && item.Has(L"exitCode"))) throw automation::Invalid("feedback-item");
        detail.attempts=Field(item,L"attempts");
        detail.elapsed=Field(item,L"elapsedMs");
        if (item.Has(L"win32")) detail.win32=Field(item,L"win32");
        if (item.Has(L"exitCode")) detail.exit=Field(item,L"exitCode");
        if (++shown<=2) text+=Item(detail);
    }
    return text;
}

struct History {
    std::wstring text;
    const wchar_t* status=L"empty";
};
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
    for (int i : {newer,1-newer}) {
        const auto& slot=slots[i];
        if (slot.size<=HeaderSize || accepted>=3 || examined>=8) continue;
        std::string data(slot.size-HeaderSize,'\0');
        DWORD read=0;
        if (!ReadFile(slot.file.value,data.data(),static_cast<DWORD>(data.size()),&read,nullptr) ||
            read!=data.size()) { skipped=true; continue; }
        std::string_view tail(data);
        while (!tail.empty() && accepted<3 && examined++<8) {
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
    if (!notice::journal::Enabled()) return {{},L"off"};
    PWSTR raw=nullptr;
    const auto hr=SHGetKnownFolderPath(FOLDERID_LocalAppData,KF_FLAG_DONT_VERIFY,nullptr,&raw);
    native::TaskPtr<wchar_t> local(raw);
    if (SUCCEEDED(hr) && local) return RecentAt(local.get());
    return {{},L"unavailable"};
} catch (...) { return {{},L"unavailable"}; }
} // namespace diagnostics
