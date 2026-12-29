// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "AppVersion.h"
#include "AutomationIO.h"
#include <optional>
#include "NativeMemory.h"
#include "NoticeView.h"
#include <shlobj.h>
#include <charconv>
#include <cstdio>
#include <string_view>

namespace notice::journal {
// Only a validated, finite set of fields leaves the process. Never serialize the
// original payload, user-provided names, arbitrary codes, paths or command lines.
inline constexpr wchar_t Preference[]=L"NoticeFailureLog";
inline constexpr DWORD Budget=128*1024;
inline constexpr char Prefix[]="{\"format\":\"ChatGPTLauncherNotice/1\",\"generation\":";
inline constexpr size_t HeaderSize=sizeof(Prefix)-1+10+3;
inline constexpr size_t MaxRecord=16384;

// All labels are fixed identifiers. The only variable data are numbers.
// "accepted" means Show returned successfully, not that a banner was observed.
enum class Event { Manual, Accepted, RegistrationFailed, Disabled, SendFailed,
                   ActivationFailed, DetailsFailed, SummaryFailed, InvalidPayload, InitializationFailed };
inline constexpr const char* Events[]={"record","toast-accepted","registration-failed","disabled","send-failed",
    "activation-failed","details-failed","summary-failed","invalid-payload","initialization-failed"};
static_assert(std::size(Events)==static_cast<unsigned>(Event::InitializationFailed)+1);
struct Delivery {
    Event event=Event::Manual;
    DWORD error=0;
    bool Sent() const noexcept { return event==Event::Accepted; }
    bool Diagnostic() const noexcept { return event>=Event::ActivationFailed; }
};

inline constexpr bool DefaultEnabled=true;
// A missing value is the default. A broken preference must never undo an opt-out.
inline std::optional<bool> ReadEnabled() noexcept {
    DWORD value=0, bytes=sizeof(value);
    const auto status=RegGetValueW(HKEY_CURRENT_USER,l10n::PreferenceKey,Preference,RRF_RT_REG_DWORD,
        nullptr,&value,&bytes);
    if (status==ERROR_FILE_NOT_FOUND) return DefaultEnabled;
    if (status!=ERROR_SUCCESS || bytes!=sizeof(value) || value>1) return std::nullopt;
    return value==1;
}
inline bool Enabled() noexcept { return ReadEnabled().value_or(false); }
inline bool Configure(bool enabled) noexcept {
    const DWORD value=enabled ? 1 : 0;
    return RegSetKeyValueW(HKEY_CURRENT_USER,l10n::PreferenceKey,Preference,REG_DWORD,&value,sizeof(value))==ERROR_SUCCESS;
}
inline constexpr const char* Stages[]={"find","start","activation","chain","result","options"};
inline std::string Line(const Report& report,Delivery delivery={},const PayloadRows* index=nullptr) {
    const auto stage=static_cast<unsigned>(report.stage);
    const auto event=static_cast<unsigned>(delivery.event);
    const auto count=index ? index->size() : report.items.size();
    if (event>=std::size(Events) || stage>=std::size(Stages) || count>Limit/MinRowSize ||
        count>report.total || (index && !report.items.empty())) return {};
    SYSTEMTIME time{};
    GetSystemTime(&time);
    char buf[384];
    const auto length=sprintf_s(buf,
        "{\"v\":3,\"build\":\"" APP_VERSION_TEXT "\",\"utc\":\"%04u-%02u-%02uT%02u:%02u:%02u.%03uZ\",\"stage\":\"%s\",\"error\":%u,"
        "\"event\":\"%s\",\"eventError\":%lu,\"resultError\":%u,\"total\":%u,\"omitted\":%u,\"items\":[",
        time.wYear,time.wMonth,time.wDay,time.wHour,time.wMinute,time.wSecond,time.wMilliseconds,
        delivery.Diagnostic() ? "notice" : Stages[stage],report.error,Events[event],delivery.error,
        report.resultError,report.total,report.total-static_cast<unsigned>(count));
    if (length<=0) return {};
    std::string line;
    line.reserve(length+count*112+4);
    line.append(buf,length);
    auto appendNumber=[&](uint32_t value) {
        const auto digits=std::to_chars(buf,buf+sizeof(buf),value);
        line.append(buf,digits.ptr);
    };
    for (size_t i=0;i<count;++i) {
        const auto item=index ? (*index)[i] : report.items[i].Fields();
        const auto& rule=MatchFailure(item);
        // Only the ASCII identifiers from the catalog can enter the journal.
        if (i) line+=',';
        line.append("{\"reason\":\"").append(rule.topic).append("\",\"code\":\"");
        for (auto c : rule.code) {
            if (c>127) return {};
            line+=static_cast<char>(c);
        }
        line.append("\",\"attempts\":");
        appendNumber(item.attempts);
        line.append(",\"elapsedMs\":");
        appendNumber(item.elapsed);
        if (const auto number=NumericSuffix(item.code,L"create-process-")) {
            line.append(",\"win32\":");
            appendNumber(*number);
        } else if (const auto exit=NumericSuffix(item.code,L"exit-code-")) {
            line.append(",\"exitCode\":");
            appendNumber(*exit);
        }
        line+='}';
    }
    line+="]}\r\n";
    return line;
}

struct Slot {
    automation::Handle file;
    DWORD size=0, generation=0;
    bool Open(const std::wstring& path) {
        // Both writers take the same two slots in the same order. No lock file,
        // background thread, cleanup pass or unbounded wait on a busy writer.
        for (int retry=0;;++retry) {
            file.Reset(CreateFileW(path.c_str(),GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ,nullptr,
                OPEN_ALWAYS,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
            if (file) break;
            if (GetLastError()!=ERROR_SHARING_VIOLATION || retry>=4) return false;
            Sleep(1);
        }
        return Inspect();
    }
    bool Inspect() {
        BY_HANDLE_FILE_INFORMATION info{};
        if (GetFileType(file.value)!=FILE_TYPE_DISK || !GetFileInformationByHandle(file.value,&info) ||
            info.dwFileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY) ||
            info.nNumberOfLinks!=1 || info.nFileSizeHigh || info.nFileSizeLow>Budget) return false;
        size=info.nFileSizeLow;
        if (!size) return true;
        char header[HeaderSize];
        DWORD read=0;
        if (!ReadFile(file.value,header,sizeof(header),&read,nullptr) || read!=sizeof(header) ||
            memcmp(header,Prefix,sizeof(Prefix)-1) || memcmp(header+HeaderSize-3,"}\r\n",3)) return false;
        uint64_t value=0;
        for (size_t i=sizeof(Prefix)-1;i<HeaderSize-3;++i) {
            if (header[i]<'0' || header[i]>'9') return false;
            value=value*10+header[i]-'0';
        }
        if (value<1000000000 || value>MAXDWORD) return false;
        generation=static_cast<DWORD>(value);
        return true;
    }
    bool Seek(DWORD at) const {
        LARGE_INTEGER pos{}; pos.QuadPart=at;
        return SetFilePointerEx(file.value,pos,nullptr,FILE_BEGIN)!=FALSE;
    }
    bool CheckTail(bool& complete) const {
        if (!size || !Seek(size-1)) return false;
        DWORD read=0; char c=0;
        if (!ReadFile(file.value,&c,1,&read,nullptr) || read!=1) return false;
        complete=c=='\n';
        return true;
    }
    // The private synchronous handle is already at the end of the validated
    // tail, or at the start of a new/just-truncated slot. Only seek on rollback.
    bool WriteHere(std::string_view bytes,DWORD at) const {
        if (bytes.empty() || at>Budget || bytes.size()>Budget-at) return false;
        DWORD written=0;
        if (WriteFile(file.value,bytes.data(),static_cast<DWORD>(bytes.size()),&written,nullptr) &&
            written==bytes.size()) return true;
        if (Seek(at)) SetEndOfFile(file.value);
        return false;
    }
};
inline bool Append(std::wstring_view local,const Report& report,Delivery delivery={},const PayloadRows* index=nullptr) noexcept try {
    const auto line=Line(report,delivery,index);
    if (line.empty() || line.size()>MaxRecord || local.size()<3 || local[1]!=L':' || local[2]!=L'\\') return false;
    constexpr std::wstring_view directory=L"\\ChatGPTLauncher.Notice";
    constexpr std::wstring_view first=L"\\failures-0.jsonl", second=L"\\failures-1.jsonl";
    std::wstring path;
    path.reserve(local.size()+directory.size()+(std::max)(first.size(),second.size()));
    path.append(local).append(directory);
    const auto openFolder=[&] {
        return CreateFileW(path.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,
            nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    };
    automation::Handle folder(openFolder());
    if (!folder) {
        const auto error=GetLastError();
        if (error!=ERROR_FILE_NOT_FOUND && error!=ERROR_PATH_NOT_FOUND) return false;
        if (!CreateDirectoryW(path.c_str(),nullptr) && GetLastError()!=ERROR_ALREADY_EXISTS) return false;
        folder.Reset(openFolder());
    }
    BY_HANDLE_FILE_INFORMATION info{};
    if (!folder || !GetFileInformationByHandle(folder.value,&info) ||
        !(info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY) || info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT) return false;
    Slot a,b;
    const auto root=path.size();
    if (!a.Open(path.append(first))) return false;
    path.resize(root);
    if (!b.Open(path.append(second))) return false;
    auto& current=a.generation>b.generation ? a : b;
    if (current.size) {
        // Read failure is not evidence of a torn tail. Never rotate on an I/O error.
        bool complete=false;
        if (!current.CheckTail(complete)) return false;
        if (complete && current.size+line.size()<=Budget) return current.WriteHere(line,current.size);
    }
    if (current.generation==MAXDWORD) return false;
    auto& other=a.generation>b.generation ? b : a;
    // Rotate only a recognized slot. A torn final line seals the old generation.
    char header[HeaderSize+1];
    const DWORD next=current.generation ? current.generation+1 : 1000000000;
    if (sprintf_s(header,"%s%lu}\r\n",Prefix,next)!=static_cast<int>(HeaderSize)) return false;
    if (other.size && (!other.Seek(0) || !SetEndOfFile(other.file.value))) return false;
    return other.WriteHere(header,0) && other.WriteHere(line,static_cast<DWORD>(HeaderSize));
} catch (...) { return false; }

// All writes remain behind the preference check, including indexed summaries.
inline bool Record(const Report& report,Delivery delivery={},const PayloadRows* index=nullptr) noexcept try {
    if (!Enabled()) return false;
    if (report.total && report.items.empty() && (!index || !index->size())) return false;
    PWSTR raw=nullptr;
    const auto hr=SHGetKnownFolderPath(FOLDERID_LocalAppData,KF_FLAG_DONT_VERIFY,nullptr,&raw);
    native::TaskPtr<wchar_t> local(raw);
    return SUCCEEDED(hr) && local && Append(local.get(),report,delivery,index);
} catch (...) { return false; }
inline void Diagnostic(Event event,DWORD error) noexcept {
    Record(Report{},{event,error});
}
} // namespace notice::journal
