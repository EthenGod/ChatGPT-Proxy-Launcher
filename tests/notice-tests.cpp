// SPDX-License-Identifier: GPL-3.0-only
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <algorithm>
#include <string>
#include <map>
#include <thread>
#include <atomic>
#include <shlobj.h>
#include <shellapi.h>
#include "MemoryFault.h"
static PCWSTR expectedPage=nullptr;
static BOOL TestProjectLink(SHELLEXECUTEINFOW* info) {
    return expectedPage && !wcscmp(info->lpFile,expectedPage) && !wcscmp(info->lpVerb,L"open") &&
        !info->lpParameters && !info->lpDirectory && info->fMask==SEE_MASK_FLAG_NO_UI;
}
#define ShellExecuteExW TestProjectLink
#include "../src/ProjectLinks.h"
#undef ShellExecuteExW
static DWORD testLogEnabled=0, logPreferenceSize=sizeof(DWORD);
static LSTATUS logPreferenceStatus=ERROR_SUCCESS;
static unsigned writes=0, redirects=0;
static std::wstring fixtureDirectory;
static HRESULT TestFolder(REFKNOWNFOLDERID id,DWORD,HANDLE,PWSTR* path) {
    ++redirects;
    if (id!=FOLDERID_LocalAppData || fixtureDirectory.empty()) return E_FAIL;
    const auto bytes=(fixtureDirectory.size()+1)*sizeof(wchar_t);
    *path=static_cast<PWSTR>(CoTaskMemAlloc(bytes));
    if (!*path) return E_OUTOFMEMORY;
    memcpy(*path,fixtureDirectory.c_str(),bytes);
    return S_OK;
}
static std::map<std::wstring,std::wstring> registration;
static bool denyRegistry = false;
static LSTATUS TestSetValue(HKEY hive, PCWSTR path, PCWSTR name, DWORD type, LPCVOID data, DWORD bytes) {
    if (type==REG_DWORD && hive==HKEY_CURRENT_USER && name && !wcscmp(name,L"NoticeFailureLog") && bytes==sizeof(DWORD)) {
        logPreferenceStatus=ERROR_SUCCESS;
        memcpy(&testLogEnabled,data,bytes);
        return ERROR_SUCCESS;
    }
    ++writes;
    if (denyRegistry || hive != HKEY_CURRENT_USER || type != REG_SZ || !path || !data) return ERROR_ACCESS_DENIED;
    const auto value = static_cast<PCWSTR>(data);
    if (bytes != (wcslen(value)+1)*sizeof(wchar_t)) return ERROR_INVALID_DATA;
    registration[std::wstring(path) + L"\\" + (name ? name : L"")] = value;
    return ERROR_SUCCESS;
}
static LSTATUS TestGetValue(HKEY,PCWSTR key,PCWSTR name,DWORD type,LPDWORD,LPVOID data,LPDWORD bytes) {
    if (type==RRF_RT_REG_DWORD && name && !wcscmp(name,L"NoticeFailureLog") && *bytes==sizeof(DWORD)) {
        if (logPreferenceStatus!=ERROR_SUCCESS) return logPreferenceStatus;
        memcpy(data,&testLogEnabled,*bytes);
        *bytes=logPreferenceSize;
        return ERROR_SUCCESS;
    }
    if (denyRegistry || type!=RRF_RT_REG_SZ) return ERROR_ACCESS_DENIED;
    // Avoid measuring string construction in the registry double.
    const auto it=std::find_if(registration.begin(),registration.end(),[&](const auto& entry) {
        const std::wstring_view path=entry.first;
        const auto slash=path.rfind(L'\\');
        return slash!=path.npos && path.substr(0,slash)==key && path.substr(slash+1)==(name ? name : L"");
    });
    if (it==registration.end()) return ERROR_FILE_NOT_FOUND;
    const DWORD size=static_cast<DWORD>(it->second.size()+1)*sizeof(wchar_t);
    if (size>*bytes) return ERROR_MORE_DATA;
    *bytes=size;
    memcpy(data,it->second.c_str(),size);
    return ERROR_SUCCESS;
}
static bool shortWrite=false, failTail=false;
static thread_local DWORD journalReadBytes=0;
static thread_local unsigned journalSeeks=0, journalCreates=0;
static BOOL WINAPI TestSeek(HANDLE file,LARGE_INTEGER position,PLARGE_INTEGER result,DWORD origin) {
    ++journalSeeks;
    return SetFilePointerEx(file,position,result,origin);
}
static BOOL WINAPI TestMakeDirectory(PCWSTR path,LPSECURITY_ATTRIBUTES security) {
    ++journalCreates;
    return CreateDirectoryW(path,security);
}
static unsigned systemCalls=0;
static bool simulateSystem=false;
static DWORD TestSystemMessage(DWORD flags,LPCVOID source,DWORD code,DWORD language,
                               PWSTR buffer,DWORD length,va_list* args) {
    if (!simulateSystem) return FormatMessageW(flags,source,code,language,buffer,length,args);
    ++systemCalls;
    if (code==ERROR_NOT_FOUND) return 0;
    return static_cast<DWORD>(swprintf_s(buffer,length,L"system-%lu",code));
}
static BOOL TestJournalWrite(HANDLE file,LPCVOID bytes,DWORD count,LPDWORD written,LPOVERLAPPED io) {
    return WriteFile(file,bytes,shortWrite ? count/2 : count,written,io);
}
static BOOL TestJournalRead(HANDLE file,LPVOID bytes,DWORD count,LPDWORD read,LPOVERLAPPED io) {
    journalReadBytes+=count;
    if (failTail && count==1) { SetLastError(ERROR_READ_FAULT); return FALSE; }
    return ReadFile(file,bytes,count,read,io);
}
#define SHGetKnownFolderPath TestFolder
#define RegGetValueW TestGetValue
#define RegSetKeyValueW TestSetValue
#define WriteFile TestJournalWrite
#define ReadFile TestJournalRead
#define SetFilePointerEx TestSeek
#define CreateDirectoryW TestMakeDirectory
#define FormatMessageW TestSystemMessage
#include "../src/Feedback.h"
#undef CreateDirectoryW
#undef SetFilePointerEx
#undef FormatMessageW
#undef ReadFile
#undef WriteFile
static bool refuseSignal=false;
static BOOL WINAPI TestSignal(HANDLE event) {
    return refuseSignal ? FALSE : SetEvent(event);
}
#define SetEvent TestSignal
#include "../src/LauncherNotice.cpp"
#undef SetEvent
#undef RegSetKeyValueW
#undef RegGetValueW
#undef SHGetKnownFolderPath
#include <cstdio>
#include "notice-catalog.h"
static bool denyPages = false;
static unsigned pageRequests = 0, pageReleases = 0;
static void* TestPages(void* address, SIZE_T bytes, DWORD type, DWORD protection) {
    ++pageRequests;
    return denyPages ? nullptr : VirtualAlloc(address,bytes,type,protection);
}
static BOOL FreePages(void* address, SIZE_T bytes, DWORD type) {
    if (!VirtualFree(address,bytes,type)) return FALSE;
    ++pageReleases;
    return TRUE;
}
#define VirtualAlloc TestPages
#define VirtualFree FreePages
#include "../src/NoticeBinary.h"
#undef VirtualAlloc
#undef VirtualFree
#include "../src/NoticeScroll.h"
#include "../src/AutomationIO.h"
#include "../src/StartupApps.h"

static std::wstring expectedArgument;
static std::wstring moduleName, expectedNotice;
static unsigned moduleReads=0;
static unsigned launches = 0;
static DWORD openFlags=0,extraAttributes=0;
static HANDLE TestOpenNotice(PCWSTR path,DWORD access,DWORD share,LPSECURITY_ATTRIBUTES security,
                             DWORD disposition,DWORD flags,HANDLE model) {
    openFlags=flags;
    return CreateFileW(path,access,share,security,disposition,flags,model);
}
static BOOL TestNoticeInfo(HANDLE file,BY_HANDLE_FILE_INFORMATION* info) {
    if (!GetFileInformationByHandle(file,info)) return FALSE;
    info->dwFileAttributes|=extraAttributes;
    return TRUE;
}
static DWORD TestModule(HMODULE, PWSTR buffer, DWORD capacity) {
    ++moduleReads;
    if (moduleName.size()>=capacity) return capacity;
    CopyMemory(buffer,moduleName.c_str(),(moduleName.size()+1)*sizeof(wchar_t));
    return static_cast<DWORD>(moduleName.size());
}
static BOOL TestCreate(PCWSTR exe, PWSTR cmd, LPSECURITY_ATTRIBUTES, LPSECURITY_ATTRIBUTES,
                       BOOL inherit, DWORD, LPVOID, PCWSTR directory, LPSTARTUPINFOW, LPPROCESS_INFORMATION process) {
    ++launches;
    int count = 0;
    native::LocalPtr<LPWSTR> argv(CommandLineToArgvW(cmd,&count));
    if (!argv || count != 3 || fixtureDirectory != directory || inherit || expectedNotice != exe
        || wcscmp(argv.get()[0],exe) || wcscmp(argv.get()[1],L"--notify") || expectedArgument != argv.get()[2]) return FALSE;
    // The verified executable must still be protected against replacement at launch.
    automation::Handle edit(CreateFileW(exe,GENERIC_WRITE|DELETE,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr));
    if (edit || GetLastError()!=ERROR_SHARING_VIOLATION) return FALSE;
    process->hThread = CreateEventW(nullptr,TRUE,FALSE,nullptr);
    process->hProcess = CreateEventW(nullptr,TRUE,FALSE,nullptr);
    return TRUE;
}
#define CreateProcessW TestCreate
#define GetModuleFileNameW TestModule
#define CreateFileW TestOpenNotice
#define GetFileInformationByHandle TestNoticeInfo
#include "../src/NoticeClient.h"
#undef GetFileInformationByHandle
#undef CreateFileW
#undef GetModuleFileNameW
#undef CreateProcessW

// Exercise the exact COM callback and XML builder, never register a real AUMID or send a toast.
int notice::ShowDetails(const View&, bool, bool) { return 1; }
#define REQUIRE(x) do { if (!(x)) { printf("FAIL notice line %d: %s\n", __LINE__, #x); return 20; } } while (0)

static unsigned runtimeStarts=0, runtimeStops=0, deliveries=0, receives=0;
struct TestRuntime {
    TestRuntime() { ++runtimeStarts; }
    ~TestRuntime() { ++runtimeStops; }
};
static int RuntimeChecks() {
    using namespace notice;
    const auto send=[](std::wstring_view,const View&) noexcept -> journal::Delivery {
        ++deliveries; return {journal::Event::Accepted};
    };
    const auto receive=[](Report&,bool& summary) -> HRESULT { ++receives; summary=true; return S_OK; };
    const auto run=[&](PCWSTR mode,PCWSTR argument=nullptr) {
        PWSTR args[]={nullptr,const_cast<PWSTR>(mode),const_cast<PWSTR>(argument)};
        return RunWith<TestRuntime>(argument ? 3 : 2,args,send,receive);
    };
    REQUIRE(run(L"--invalid")==20 && run(L"--notify")==20 && run(L"--notify",L"broken")==20);
    REQUIRE(run(L"--preview-launch",L"--unknown")==20 && run(L"--activate",L"unknown")==20);
    REQUIRE(run(L"--record",L"v1|1|5|0")==50 && !runtimeStarts && !runtimeStops && !deliveries && !receives);
    REQUIRE(run(L"--notify",L"v1|1|5|0")==0 && deliveries==1 && runtimeStarts==1 && runtimeStops==1);
    REQUIRE(run(L"--activate",L"-Embedding")==0 && receives==1 && runtimeStarts==2 && runtimeStops==2);
    REQUIRE(run(L"--preview-launch")==1 && runtimeStarts==3 && runtimeStops==3);
    REQUIRE(!redirects && !writes);
    return 0;
}

static int HashChecks() {
    std::vector<BYTE> input(2*65536+5);
    for (size_t i=0;i<input.size();++i) input[i]=static_cast<BYTE>(i^(i>>9)^(i>>16));
    for (DWORD length : {1u,8192u,8193u,65535u,65536u,65537u,131077u}) {
        BYTE expected[32]{}, sum[32]{};
        REQUIRE(BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,
            input.data(),length,expected,32)==0);
        for (bool deny : {false,true}) {
            denyPages=deny;
            DWORD pos=0,reads=0;
            auto next=[&](BYTE* buffer,DWORD requested,DWORD* count) {
                if (pos>length || requested>length-pos) return false;
                memcpy(buffer,input.data()+pos,requested);
                pos+=requested;
                *count=requested;
                ++reads;
                return true;
            };
            pageRequests=pageReleases=0;
            REQUIRE(integrity::HashContents(length,sum,next) && pos==length && !memcmp(sum,expected,32));
            const bool large=length>=65536;
            const DWORD block=large && !deny ? 65536 : 8192;
            REQUIRE(reads==(length+block-1)/block && pageRequests==unsigned(large));
            REQUIRE(pageReleases==unsigned(large && !deny));
            pos=0;
            REQUIRE(!integrity::HashContents(length,sum,[&](BYTE* data,DWORD n,DWORD* got) {
                if (!next(data,n,got)) return false;
                if (pos==length) --*got;
                return true;
            }));
            REQUIRE(pageReleases==2*unsigned(large && !deny));
        }
    }
    denyPages=false;
    puts("PASS file digest: partial final blocks, short reads, allocation failure, page release");
    return 0;
}
int wmain(int argc, wchar_t** argv) {
    REQUIRE(!project::Open(nullptr,project::Page::Report));
    expectedPage=L"https://github.com/EthenGod/ChatGPT-Proxy-Launcher/issues/new?template=bug.yml";
    REQUIRE(project::Open(nullptr,project::Page::Report));
    expectedPage=L"https://github.com/EthenGod/ChatGPT-Proxy-Launcher";
    REQUIRE(project::Open(nullptr,project::Page::Home));
    REQUIRE(!HashChecks());
    using namespace notice;
    using automation::Json;
    REQUIRE(l10n::Select(L"zh-CN"));
    const auto markdown=catalog::Markdown();
    REQUIRE(argc==2);
    if (!wcscmp(argv[1],L"--print-catalog")) {
        DWORD bytes=0;
        return WriteFile(GetStdHandle(STD_OUTPUT_HANDLE),markdown.data(),static_cast<DWORD>(markdown.size()),
                         &bytes,nullptr) && bytes==markdown.size() ? 0 : 70;
    }
    auto savedCatalog=automation::ReadBytes(std::wstring(argv[1])+L"\\docs\\notice-errors.md",256*1024);
    savedCatalog.erase(std::remove(savedCatalog.begin(),savedCatalog.end(),'\r'),savedCatalog.end());
    REQUIRE(savedCatalog==markdown);
    for (const auto* name : journal::Events)
        REQUIRE(markdown.find(std::string(" | `")+name+"` | ")!=markdown.npos);
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    struct Apartment { ~Apartment() { winrt::uninit_apartment(); } } apartment;
    {
        using namespace std::chrono_literals;
        ThumbTransition motion;
        const ThumbTransition::Clock::time_point start{};
        const ThumbBounds first{20,100}, last{320,60};
        motion.Retarget(first,last,start,true);
        const auto middle=motion.Sample(start+75ms);
        REQUIRE(motion.moving && middle.top>first.top && middle.top<last.top);
        REQUIRE(middle.height<first.height && middle.height>last.height);
        motion.Retarget(middle,first,start+75ms,true);
        REQUIRE(motion.Sample(start+75ms).top==middle.top);
        REQUIRE(motion.Sample(start+225ms).height==first.height && !motion.moving);
        motion.Retarget(first,last,start,false);
        REQUIRE(!motion.moving && motion.Sample(start).top==last.top);
        const auto smaller=last.Resize(400,200).Fit(200);
        REQUIRE(smaller.top+smaller.height<=190 && smaller.height>=32 && smaller.top>140);
        REQUIRE(last.Fit(10).height==0);
        auto current=first;
        for (unsigned i=0;i<30;++i) {
            const auto time=start+i*10ms;
            motion.Retarget(current,{100+i*5.0,90-i*1.0},time,true);
            const auto next=motion.Sample(time+10ms);
            REQUIRE(next.top>current.top && next.height<current.height);
            current=next;
        }
        REQUIRE(motion.Sample(start+500ms).top==245 && !motion.moving);
    }
    Report report;
    for (PCWSTR bad : {L"",L"v2|0|5|0",L"v2|0|1|5|0",L"v2|5|4|5|0",L"v1|3|0|0",L"v1|1|0|0",L"v1|0|0|0",L"v1|1|4294967296|0",L"v1|9|5|0",
                       L"v1|0|2|1",L"v1|3|0|1",L"v1|3|0|1|a;bad;code;1;-1",
                       L"v1|3|0|1|a;bad;code;1;0|b;bad;code;1;0",L"v1|3|0|1|a;bad;code;1;0|",
                       L"v1|3|0|1|a;bad;code;1;0;",L"v1|3|0|1|<X>;bad;code;1;0"})
        REQUIRE(!Decode(bad,report) && !DecodeSummary(bad,report));
    REQUIRE(!Decode(std::wstring(Limit+1,L'0'),report));
    {
        std::wstring malformed=L"v1|3|0|4294967295|";
        malformed.resize(Limit-1,L'|');
        malformed+=L'x';
        REQUIRE(Decode(L"v1|3|0|4294967295|a;b;c;0;0",report));
        {
            memory_fault::Scope fail(0);
            REQUIRE(!Decode(malformed,report) && !DecodeSummary(malformed,report));
            REQUIRE(!memory_fault::calls && report.total==UINT32_MAX && report.items.size()==1);
        }
        std::wstring shortest=L"v1|3|0|119";
        for (unsigned i=0;i<119;++i) shortest+=L"|a;b;c;0;0";
        REQUIRE(shortest.size()==Limit && Decode(shortest,report) && report.items.size()==119);
        REQUIRE(DecodeSummary(shortest,report) && report.total==119);
    }
    for (PCWSTR language : {L"zh-CN",L"en-US",L"ja-JP"}) {
        REQUIRE(l10n::Select(language));
        REQUIRE(catalog::CheckRules());
        {
            Report repeated;
            REQUIRE(Decode(L"v2|112|3|0|6|a;failed;create-process-5;2;33|b;failed;create-process-5;2;33"
                           L"|c;failed;create-process-2;3;33|d;failed;create-process-1168;0;0"
                           L"|e;failed;create-process-1168;3;11|-;skipped-dependency;-;3;11",repeated));
            simulateSystem=true;
            systemCalls=0;
            auto copy=repeated;
            const auto all=Present(std::move(copy));
            REQUIRE(all.rows.size()==7 && all.resultError==112 && systemCalls==5);
            REQUIRE(all.rows[0].meaning==L"system-5" && all.rows[2].meaning==L"system-2");
            REQUIRE(all.rows[5].name==l10n::Text("notice.config") && all.rows[5].code==L"skipped-dependency");
            REQUIRE(all.rows.back().meaning==L"system-112");
            for (size_t i=0;i<repeated.items.size();++i) {
                const auto single=Present({Stage::Chain,0,1,{repeated.items[i]}});
                const auto& a=all.rows[i];
                const auto& b=single.rows[0];
                REQUIRE(a.name==b.name && a.code==b.code && a.meaning==b.meaning && a.problem==b.problem);
                REQUIRE(a.attempts==b.attempts && a.elapsed==b.elapsed && a.cause==b.cause && a.fix==b.fix);
            }
            simulateSystem=false;
        }
        for (auto stage : {Stage::Find,Stage::Start,Stage::Activation,Stage::Result,Stage::Options,Stage::Chain}) {
            REQUIRE(Decode(Encode(stage,ERROR_ACCESS_DENIED),report));
            const auto v = Present(report);
            REQUIRE(!v.title.empty() && v.rows.size() == 1 && v.title == Title(report));
            REQUIRE(!v.rows[0].cause.empty() && !v.rows[0].fix.empty() && !v.rows[0].meaning.empty());
            const auto text = v.CopyText();
            REQUIRE(text.find(L"[missing translation]") == text.npos && text.find(L'·') == text.npos);
            REQUIRE(text.find(v.rows[0].cause) < text.find(v.rows[0].fix));
            REQUIRE(text.find(v.rows[0].fix) < text.find(l10n::Text("notice.code")));
            const std::wstring separator = !wcscmp(language,L"en-US") ? L": " : L"：";
            REQUIRE(text.find(v.rows[0].code + separator + v.rows[0].meaning) != text.npos);
        }
        for (PCWSTR example : {L"v1|0|1168|0",L"v1|1|206|0",L"v1|1|1168|0",L"v1|2|183|0",L"v1|3|170|0",
            L"v1|3|0|1|工具;skipped-dependency;dependency-unavailable;0;0",
            L"v1|3|0|1|Tool;failed;runtime-missing;1;20",
            L"v1|3|0|1|Tool;failed;create-process-5;1;4"}) {
            REQUIRE(Decode(example,report));
            const auto v = Present(report);
            REQUIRE(v.title == Title(report) && v.rows.size()==1 && !v.rows[0].code.empty());
            REQUIRE(v.CopyText().find(L"[missing translation]") == std::wstring::npos);
            if (!report.items.empty() && !report.items[0].attempts)
                REQUIRE(v.rows[0].attempts.empty() && v.rows[0].elapsed.empty());
        }
    }
    REQUIRE(l10n::Select(L"zh-CN"));
    auto chain = Json::Object(); chain[L"entries"] = Json::Array();
    auto& entries = chain[L"entries"].array;
    auto item = automation::ParseJson(R"({"id":"legacy:中文 Tool.cmd","status":"timeout-running","code":"ready-timeout","attempts":2,"elapsedMs":400,"args":"secret","env":"private"})");
    entries.push_back(item);
    item[L"id"] = Json(L"C:\\private-folder\\task.exe");
    entries.push_back(item);
    item[L"status"] = Json(L"completed"); item[L"id"] = Json(L"finished");
    entries.push_back(item);
    item[L"status"] = Json(L"failed"); item[L"id"] = Json(std::wstring(80,L'测'));
    for (int i = 0; i < 100; ++i) entries.push_back(item);
    const auto payload = Encode(Stage::Chain,0,&chain);
    REQUIRE(payload.size() <= Limit && Decode(payload,report) && report.total == 102);
    REQUIRE(report.items.size() >= 2 && report.items.size() < report.total);
    REQUIRE(report.items[0].name == L"中文 Tool.cmd" && report.items[1].name == L"-");
    for (PCWSTR hidden : {L"secret",L"private",L"finished",L"legacy:",L"\"",L"\r",L"\n"})
        REQUIRE(payload.find(hidden) == std::wstring::npos);
    const auto view = Present(report);
    REQUIRE(view.title == Title(report) && view.rows[0].problem == L"等待程序就绪超时");
    REQUIRE(view.rows[0].attempts == L"尝试 2 次" && view.rows[0].elapsed == L"耗时 400 毫秒");
    REQUIRE(view.CopyText().find(L'·') == std::wstring::npos);
    REQUIRE(!view.more.empty() && view.CopyText().find(L"ready-timeout") != std::wstring::npos);
    Report checked;
    {
        const auto mixed=Encode(Stage::Chain,0,&chain,ERROR_DISK_FULL);
        REQUIRE(mixed.size()<=Limit && DecodeSummary(mixed,checked) && checked.resultError==ERROR_DISK_FULL);
        REQUIRE(Decode(mixed,checked) && checked.total==102 && checked.resultError==ERROR_DISK_FULL);
        const auto combined=Present(checked);
        REQUIRE(combined.rows.size()==checked.items.size()+1 && combined.rows.back().code==L"112");
        REQUIRE(combined.rows.front().code==L"ready-timeout" && !combined.more.empty());
        const auto line=automation::ParseJson(journal::Line(checked,{journal::Event::Disabled,2}));
        REQUIRE(line.At(L"event").String()==L"disabled" && line.At(L"eventError").Integer(0,10)==2);
        REQUIRE(line.At(L"omitted").Integer(0,102)==102-static_cast<int>(checked.items.size()));
        REQUIRE(line.At(L"resultError").Integer(0,200)==112);
        REQUIRE(Decode(L"v1|3|0|2|x;failed;create-process-5;1;0|y;failed;exit-code-12;1;0",checked));
        const auto numeric=automation::ParseJson(journal::Line(checked));
        REQUIRE(numeric.At(L"items").array[0].At(L"win32").Integer(0,10)==5);
        REQUIRE(numeric.At(L"items").array[1].At(L"exitCode").Integer(0,20)==12);
        REQUIRE(Decode(L"v1|3|0|2|a;failed;create-process-4294967295;4294967295;4294967295"
                       L"|b;failed;exit-code-0;0;0",checked));
        const auto limits=automation::ParseJson(journal::Line(checked));
        const auto& rows=limits.At(L"items").array;
        REQUIRE(rows[0].At(L"code").String()==L"create-process-N" && rows[1].At(L"code").String()==L"exit-code-N");
        for (PCWSTR key : {L"attempts",L"elapsedMs",L"win32"})
            REQUIRE(rows[0].At(key).Integer(0,UINT32_MAX)==UINT32_MAX);
        REQUIRE(rows[1].At(L"exitCode").Integer(0,UINT32_MAX)==0);
    }
    {
        memory_fault::Scope fail(0);
        REQUIRE(DecodeSummary(payload,checked) && checked.items.empty() && checked.total==102);
    }
    {
        // Indexed delivery and owned details must redact exactly the same rows.
        const auto compare=[](std::wstring_view input) {
            Report full,header;
            PayloadRows index;
            if (!Decode(input,full)) return false;
            {
                memory_fault::Scope fail(0);
                if (!DecodeSummary(input,header,&index) || memory_fault::calls ||
                    !header.items.empty() || index.size()!=full.items.size()) return false;
            }
            const auto details=index.Details();
            if (details.size()!=full.items.size()) return false;
            for (size_t i=0;i<details.size();++i) {
                const auto& x=details[i];
                const auto& y=full.items[i];
                if (x.name!=y.name || x.status!=y.status || x.code!=y.code ||
                    x.attempts!=y.attempts || x.elapsed!=y.elapsed) return false;
            }
            const auto a=journal::Line(full), b=journal::Line(header,{},&index);
            const auto afterTime=a.find("\",\"stage\":");
            return afterTime!=a.npos && b.find("\",\"stage\":")==afterTime &&
                a.compare(afterTime,a.npos,b,afterTime,b.npos)==0;
        };
        REQUIRE(compare(payload) && compare(L"v1|0|1168|0"));
        REQUIRE(compare(L"v2|112|3|0|12|registry;failed;unknown;0;0|private;failed;create-process-5;1;4294967295"
                      L"|中文;failed;exit-code-4294967295;0;0|x;skipped-dependency;hidden;0;0"));
        std::wstring shortest=L"v1|3|0|119";
        for (int i=0;i<119;++i) shortest+=L"|a;b;c;1;0";
        REQUIRE(compare(shortest));
    }
    bool completed=false;
    for (std::ptrdiff_t after=0;after<200;++after) {
        Report dest;
        dest.error=91;
        try {
            memory_fault::Scope fail(after);
            REQUIRE(Decode(payload,dest));
            REQUIRE(dest.total==102);
            completed=true;
            break;
        } catch (const std::bad_alloc&) { REQUIRE(dest.error==91 && dest.items.empty()); }
    }
    REQUIRE(completed);
    auto limits=automation::ParseJson(R"({"entries":[{"id":"a","status":"failed","code":"b","attempts":4294967295,"elapsedMs":4294967295}]})");
    REQUIRE(Encode(Stage::Chain,0,&limits)==L"v1|3|0|1|a;failed;b;4294967295;4294967295");
    REQUIRE(Encode(Stage::Start,UINT32_MAX)==L"v1|1|4294967295|0");
    REQUIRE(!RuntimeChecks());
    REQUIRE(RegisterToast() && registration.size() == 3 && writes==3);
    {
        memory_fault::Scope fail(0);
        REQUIRE(RegisterToast() && writes==3 && !memory_fault::calls);
    }
    const auto appKey = std::wstring(L"Software\\Classes\\AppUserModelId\\") + AppId;
    const auto comKey = std::wstring(L"Software\\Classes\\CLSID\\") + ClassId + L"\\LocalServer32\\";
    REQUIRE(registration[appKey + L"\\CustomActivator"] == ClassId);
    REQUIRE(registration[appKey + L"\\DisplayName"] == l10n::Text("common.launcher"));
    wchar_t module[MAX_PATH]{};
    REQUIRE(GetModuleFileNameW(nullptr,module,MAX_PATH));
    REQUIRE(registration[comKey] == std::wstring(L"\"") + module + L"\" --activate");
    registration[comKey]=L"stale";
    REQUIRE(RegisterToast() && writes==4);
    denyRegistry = true;
    const auto refused=SendToast(payload,view);
    REQUIRE(!refused.Sent() && refused.event==journal::Event::RegistrationFailed && refused.error==ERROR_ACCESS_DENIED);
    auto xml = ToastXml(payload,view);
    REQUIRE(xml.DocumentElement().GetAttribute(L"launch") == payload);
    REQUIRE(xml.GetElementsByTagName(L"text").Length() == 2);
    REQUIRE(xml.GetElementsByTagName(L"text").Item(0).InnerText() == view.title);
    const auto summary = ToastXml(SummaryOnly,view);
    REQUIRE(summary.DocumentElement().GetAttribute(L"launch") == SummaryOnly);
    const std::wstring body(summary.GetElementsByTagName(L"text").Item(1).InnerText());
    REQUIRE(body.find(view.rows[0].cause) != body.npos && body.find(view.rows[0].fix) != body.npos);
    REQUIRE(body.find(view.rows[0].CodeLine()) != body.npos && body.find(l10n::Text("notice.open")) == body.npos);
    REQUIRE(view.CopyText().find(L"错误码 ready-timeout：" + view.rows[0].meaning) != std::wstring::npos);
    auto fallback = Microsoft::WRL::Make<Click>();
    REQUIRE(fallback && fallback->ready);
    REQUIRE(FAILED(fallback->Activate(L"other",SummaryOnly,nullptr,0)));
    REQUIRE(FAILED(fallback->Activate(AppId,SummaryOnly,nullptr,1)));
    REQUIRE(SUCCEEDED(fallback->Activate(AppId,SummaryOnly,nullptr,0)));
    REQUIRE(fallback->summaryOnly && WaitForSingleObject(fallback->ready,0)==WAIT_OBJECT_0);
    REQUIRE(FAILED(fallback->Activate(AppId,SummaryOnly,nullptr,0)));
    auto factory = Microsoft::WRL::Make<Factory>();
    Microsoft::WRL::ComPtr<INotificationActivationCallback> callback;
    REQUIRE(factory && factory->click && factory->click->ready);
    REQUIRE(SUCCEEDED(factory->CreateInstance(nullptr,IID_PPV_ARGS(&callback))));
    REQUIRE(FAILED(callback->Activate(L"other",payload.c_str(),nullptr,0)));
    REQUIRE(FAILED(callback->Activate(AppId,L"bogus",nullptr,0)));
    {
        memory_fault::Scope fail(0);
        REQUIRE(callback->Activate(AppId,payload.c_str(),nullptr,0)==E_OUTOFMEMORY);
    }
    REQUIRE(WaitForSingleObject(factory->click->ready,0) == WAIT_TIMEOUT);
    refuseSignal=true;
    REQUIRE(callback->Activate(AppId,payload.c_str(),nullptr,0)==E_FAIL);
    REQUIRE(!factory->click->delivered && factory->click->result.items.empty());
    REQUIRE(!factory->click->Take(checked,fallback->summaryOnly));
    REQUIRE(WaitForSingleObject(factory->click->ready,0)==WAIT_TIMEOUT);
    refuseSignal=false;
    REQUIRE(SUCCEEDED(callback->Activate(AppId,payload.c_str(),nullptr,0)));
    REQUIRE(WaitForSingleObject(factory->click->ready,0) == WAIT_OBJECT_0);
    REQUIRE(!factory->click->summaryOnly && Present(factory->click->result).CopyText() == view.CopyText());
    REQUIRE(FAILED(callback->Activate(AppId,payload.c_str(),nullptr,0)));
    REQUIRE(factory->click->Take(checked,fallback->summaryOnly));
    {
        memory_fault::Scope fail(0);
        for (unsigned i=0;i<64;++i)
            REQUIRE(callback->Activate(AppId,payload.c_str(),nullptr,0)==E_INVALIDARG);
        REQUIRE(!memory_fault::calls);
    }
    REQUIRE(!factory->click->Take(checked,fallback->summaryOnly));
    for (unsigned round=0;round<12;++round) {
        auto click=Microsoft::WRL::Make<Click>();
        REQUIRE(click && click->ready);
        std::atomic<unsigned> winners{0};
        std::atomic<bool> go{false};
        std::thread callers[8];
        for (auto& thread : callers) thread=std::thread([&]{
            while (!go.load()) std::this_thread::yield();
            if (SUCCEEDED(click->Activate(AppId,payload.c_str(),nullptr,0))) ++winners;
        });
        go.store(true);
        const auto wait=WaitForSingleObject(click->ready,5000);
        bool summaryOnly=true;
        const bool taken=click->Take(checked,summaryOnly);
        for (auto& thread : callers) thread.join();
        REQUIRE(wait==WAIT_OBJECT_0 && taken && !summaryOnly && winners==1);
        REQUIRE(checked.total==102 && checked.items.size()==report.items.size());
        REQUIRE(!click->Take(checked,summaryOnly));
    }
    REQUIRE(MatchFailure(Failure{L"tool",L"tracking-unknown",L"exit-query-failed"}).meaning!=nullptr);
    REQUIRE(!NumericSuffix(L"exit-code-4294967296",L"exit-code-"));
    REQUIRE(!NumericSuffix(L"exit-code-notnumeric",L"exit-code-"));
    REQUIRE(NumericSuffix(L"exit-code-0",L"exit-code-")==0);
    REQUIRE(std::string_view(Problem(Failure{L"task",L"timeout-running",L"task-left-children"}))=="children");
    REQUIRE(std::string_view(Problem(Failure{L"task",L"failed",L"exit-code-12"}))=="exitcode");
    REQUIRE(std::string_view(Problem(Failure{L"task",L"failed",L"exit-code-x"}))=="config");
    printf("PASS notice catalog: %zu stage and %zu item rules, three languages, matching reference\n",
        std::size(StageErrors),std::size(ItemErrors));
    fixtureDirectory = std::wstring(argv[1]) + L"\\work\\notice 中文 " + std::to_wstring(GetTickCount64());
    REQUIRE(CreateDirectoryW(fixtureDirectory.c_str(),nullptr));
    const auto log=fixtureDirectory+L"\\ChatGPTLauncher.Notice";
    const auto first=log+L"\\failures-0.jsonl", second=log+L"\\failures-1.jsonl";
    auto run=[](PCWSTR mode,PCWSTR arg=nullptr) {
        PWSTR args[]={nullptr,const_cast<PWSTR>(mode),const_cast<PWSTR>(arg)};
        return notice::Run(arg ? 3 : 2,args);
    };
    const wchar_t* event=L"v1|3|0|3|private;unknown;secret;1;77|Tool;failed;runtime-missing;2;13";
    REQUIRE(run(L"--record",event)==50 && !redirects);
    REQUIRE(diagnostics::Recent().text.empty() && !redirects);
    REQUIRE(diagnostics::RecentAt(fixtureDirectory).text.empty());
    Report publicInput;
    REQUIRE(Decode(event,publicInput));
    const auto diagnostic=diagnostics::Current(Present(publicInput));
    REQUIRE(diagnostic.find(L"runtime/runtime-missing attempts=2 ms=13")!=diagnostic.npos);
    for (const auto* hidden : {L"private",L"unknown",L"secret",L"Tool",L"v1|"})
        REQUIRE(diagnostic.find(hidden)==diagnostic.npos);
    REQUIRE(run(L"--log-on",event)==20 && !testLogEnabled);
    logPreferenceStatus=ERROR_ACCESS_DENIED;
    REQUIRE(!journal::ReadEnabled() && run(L"--record",event)==50 && !redirects);
    REQUIRE(std::wstring_view(diagnostics::Recent().status)==L"unknown" && !redirects);
    logPreferenceStatus=ERROR_SUCCESS;
    testLogEnabled=2;
    REQUIRE(!journal::ReadEnabled() && run(L"--record",event)==50 && !redirects);
    logPreferenceSize=1;
    testLogEnabled=1;
    REQUIRE(!journal::Enabled() && run(L"--record",event)==50 && !redirects);
    logPreferenceSize=sizeof(DWORD);
    testLogEnabled=0;
    logPreferenceStatus=ERROR_FILE_NOT_FOUND;
    REQUIRE(journal::Enabled() && !testLogEnabled);
    REQUIRE(run(L"--record",L"invalid")==20 && !redirects);
    REQUIRE(run(L"--preview-chain")==1 && !redirects);
    REQUIRE(GetFileAttributesW(log.c_str())==INVALID_FILE_ATTRIBUTES);
    journalCreates=journalSeeks=0;
    REQUIRE(run(L"--notify",event)==1 && redirects==2);
    REQUIRE(journalCreates==1 && journalSeeks==1);
    REQUIRE(run(L"--notify",L"invalid")==20 && redirects==3);
    {
        memory_fault::Scope count;
        REQUIRE(run(L"--record",event)==0 && redirects==4);
        REQUIRE(memory_fault::calls<=2 && journalCreates==1 && journalSeeks==3);
    }
    REQUIRE(logPreferenceStatus==ERROR_FILE_NOT_FOUND && !testLogEnabled);
    REQUIRE(run(L"--log-on")==0 && testLogEnabled);
    auto data=automation::ReadBytes(first,journal::Budget);
    REQUIRE(std::count(data.begin(),data.end(),'\n')==5);
    for (const char* eventName : {"registration-failed","details-failed","invalid-payload","\"stage\":\"notice\""})
        REQUIRE(data.find(eventName)!=data.npos);
    for (const char* hidden : {"private","Tool","secret","unknown","v1|"})
        REQUIRE(data.find(hidden)==data.npos);
    auto logged=automation::ParseJson(data.substr(data.rfind('\n',data.size()-2)+1));
    REQUIRE(logged.At(L"v").Integer(0,3)==3 && logged.At(L"build").String()==L"" APP_VERSION_TEXT && logged.At(L"event").String()==L"record");
    REQUIRE(logged.At(L"omitted").Integer(0,3)==1 && logged.At(L"items").array[0].At(L"code").String()==L"*");
    REQUIRE(logged.At(L"total").Integer(0,10)==3 && logged.At(L"items").array.size()==2);
    REQUIRE(logged.At(L"items").array[1].At(L"reason").String()==L"runtime");
    const auto recent=diagnostics::Recent();
    REQUIRE(recent.status==std::wstring_view(L"ok") && recent.text.find(L"invalid-payload")!=recent.text.npos);
    REQUIRE(recent.text.find(L"registration-failed")==recent.text.npos && redirects==5);
    REQUIRE(recent.text.find(L"private")==recent.text.npos && recent.text.find(L"runtime-missing")!=recent.text.npos);
    REQUIRE(recent.text.find(L"v" APP_VERSION_TEXT)!=recent.text.npos);
    const auto invalidLine=[](const Json& entry) {
        try { diagnostics::Summary(automation::WriteJson(entry)); }
        catch (const automation::Invalid&) { return true; }
        return false;
    };
    Json legacy=logged;
    legacy[L"v"]=Json::Number(2);
    REQUIRE(invalidLine(legacy));
    legacy.object.erase(L"build");
    REQUIRE(diagnostics::Summary(automation::WriteJson(legacy)).find(L"runtime-missing")!=std::wstring::npos);
    for (auto* value : {L"runtim",L"runtimeX",L"runtim\uFF45"}) {
        Json bad=logged;
        bad[L"items"].array[1][L"reason"]=Json(value);
        REQUIRE(invalidLine(bad));
    }
    legacy[L"v"]=Json::Number(3);
    REQUIRE(invalidLine(legacy));
    for (const auto* version : {L"00.1.0",L"1.2.",L"1.2.3.4",L"0.65536.1",L"1.2.3-private"}) {
        legacy[L"build"]=Json(version);
        REQUIRE(invalidLine(legacy));
    }
    legacy=logged;
    legacy[L"utc"]=Json(L"2026-02-30T00:00:00.000Z");
    REQUIRE(invalidLine(legacy));
    for (const auto* field : {L"stage",L"event",L"utc",L"build",L"extra",L"code",L"reason",L"attempts",L"v",L"total"}) {
        Json bad=logged;
        if (std::wstring_view(field)==L"reason" || std::wstring_view(field)==L"code" || std::wstring_view(field)==L"attempts")
            bad[L"items"].array[1][field]=Json(L"secret");
        else bad[field]=Json(L"secret");
        REQUIRE(invalidLine(bad));
    }
    REQUIRE(run(L"--log-off")==0 && !testLogEnabled && run(L"--record",event)==50);
    REQUIRE(diagnostics::Recent().text.empty() && redirects==5);
    REQUIRE(run(L"--notify",event)==1 && redirects==5 && automation::ReadBytes(first,journal::Budget)==data);
    REQUIRE(Decode(event,checked));
    {
        automation::Handle locked(CreateFileW(first.c_str(),GENERIC_READ,0,nullptr,OPEN_EXISTING,0,nullptr));
        REQUIRE(locked && !journal::Append(fixtureDirectory,checked));
        REQUIRE(diagnostics::RecentAt(fixtureDirectory).text.empty());
    }
    REQUIRE(automation::ReadBytes(first,journal::Budget)==data);
    shortWrite=true;
    REQUIRE(!journal::Append(fixtureDirectory,checked));
    shortWrite=false;
    failTail=true;
    REQUIRE(!journal::Append(fixtureDirectory,checked));
    failTail=false;
    REQUIRE(automation::ReadBytes(first,journal::Budget)==data && automation::ReadBytes(second,journal::Budget).empty());
    std::atomic<unsigned> saved{0};
    std::thread writers[4];
    for (auto& writer : writers) writer=std::thread([&]{
        for (unsigned i=0;i<12;++i) if (journal::Append(fixtureDirectory,checked)) ++saved;
    });
    for (auto& writer : writers) writer.join();
    data=automation::ReadBytes(first,journal::Budget);
    REQUIRE(saved>0 && std::count(data.begin(),data.end(),'\n')==5+saved.load());
    for (size_t pos=0;pos<data.size();) {
        const auto end=data.find('\n',pos);
        REQUIRE(end!=data.npos && automation::ParseJson(data.substr(pos,end-pos)).type==Json::Type::Object);
        pos=end+1;
    }
    Report journalSummary;
    PayloadRows index;
    REQUIRE(DecodeSummary(event,journalSummary,&index) && index.size()==2);
    testLogEnabled=1;
    {
        memory_fault::Scope fail(0);
        REQUIRE(!journal::Append(fixtureDirectory,checked));
        REQUIRE(!journal::Record(journalSummary,{},&index));
    }
    REQUIRE(!DecodeSummary(L"v1|3|0|2|x;y;z;0;0|invalid",journalSummary,&index) && !index.size());
    try { (void)index[0]; REQUIRE(false); }
    catch (const automation::Invalid&) {}
    REQUIRE(!journal::Record(journalSummary,{},&index));
    testLogEnabled=0;
    {
        automation::Handle torn(CreateFileW(first.c_str(),FILE_APPEND_DATA,0,nullptr,OPEN_EXISTING,0,nullptr));
        DWORD count=0;
        REQUIRE(torn && WriteFile(torn.value,"{",1,&count,nullptr) && count==1);
    }
    REQUIRE(journal::Append(fixtureDirectory,checked) && automation::ReadBytes(first,journal::Budget)==data+"{");
    REQUIRE(automation::ReadBytes(second,journal::Budget).back()=='\n');
    const auto partial=diagnostics::RecentAt(fixtureDirectory);
    REQUIRE(partial.status==std::wstring_view(L"partial") && !partial.text.empty());
    REQUIRE(std::count(partial.text.begin(),partial.text.end(),L'Z')==3);
    REQUIRE(CreateHardLinkW((log+L"\\alias").c_str(),second.c_str(),nullptr));
    REQUIRE(!journal::Append(fixtureDirectory,checked));
    REQUIRE(DeleteFileW((log+L"\\alias").c_str()));
    for (unsigned i=0;i<400;++i) REQUIRE(journal::Append(fixtureDirectory,report));
    const auto rotated=diagnostics::RecentAt(fixtureDirectory);
    REQUIRE(std::wstring_view(rotated.status)==L"ok" && std::count(rotated.text.begin(),rotated.text.end(),L'Z')==3);
    for (const auto& path : {first,second}) {
        const auto bytes=automation::ReadBytes(path,journal::Budget);
        REQUIRE(!bytes.empty() && bytes.size()<=journal::Budget && bytes.back()=='\n');
        const auto header=automation::ParseJson(bytes.substr(0,bytes.find('\n')));
        REQUIRE(header.At(L"generation").Integer(0,MAXDWORD)>=1000000000);
    }
    {
        automation::Handle corrupt(CreateFileW(second.c_str(),GENERIC_WRITE,0,nullptr,OPEN_EXISTING,0,nullptr));
        DWORD n=0;
        REQUIRE(corrupt && WriteFile(corrupt.value,"!",1,&n,nullptr) && n==1);
    }
    const auto damaged=automation::ReadBytes(second,journal::Budget);
    REQUIRE(!journal::Append(fixtureDirectory,checked) && automation::ReadBytes(second,journal::Budget)==damaged);
    printf("PASS notice journal: %u/48 concurrent writes, redaction, rotation, denial and malformed file\n",saved.load());
    {
        // A failed click records only diagnostic rows. No repeated report or real toast.
        fixtureDirectory+=L" delivery";
        REQUIRE(CreateDirectoryW(fixtureDirectory.c_str(),nullptr));
        REQUIRE(run(L"--log-on")==0);
        auto accept=[](std::wstring_view,const View&) noexcept -> journal::Delivery { return {journal::Event::Accepted}; };
        auto blocked=[](std::wstring_view,const View&) noexcept -> journal::Delivery { return {journal::Event::Disabled,2}; };
        auto reject=[](std::wstring_view,const View&) noexcept -> journal::Delivery { return {journal::Event::SendFailed,5}; };
        auto click=[](Report& dest,bool& summaryOnly)->HRESULT {
            summaryOnly=false;
            return Decode(L"v1|1|5|0",dest) ? S_OK : E_FAIL;
        };
        auto timedOut=[](Report&,bool&)->HRESULT { return E_ABORT; };
        wchar_t notify[]=L"--notify",activate[]=L"--activate";
        PWSTR args[]={nullptr,notify,const_cast<PWSTR>(event)};
        shortWrite=true;
        REQUIRE(RunWith(3,args,accept,click)==0);
        shortWrite=false;
        size_t deliveryAllocations=0;
        {
            memory_fault::Scope count;
            REQUIRE(RunWith(3,args,accept,click)==0);
            deliveryAllocations=memory_fault::calls;
        }
        // Allow the same delivery and log work, then deny the extra allocations
        // required for the fallback window. The original event must still exist.
        bool deniedDetails=false;
        try {
            memory_fault::Scope deny(static_cast<std::ptrdiff_t>(deliveryAllocations));
            RunWith(3,args,blocked,click);
        } catch (const std::bad_alloc&) { deniedDetails=true; }
        REQUIRE(deniedDetails);
        REQUIRE(RunWith(3,args,blocked,click)==1);
        REQUIRE(RunWith(3,args,reject,click)==1);
        args[1]=activate;
        REQUIRE(RunWith(2,args,reject,click)==1);
        REQUIRE(RunWith(2,args,accept,timedOut)==50);
        const auto journalData=automation::ReadBytes(fixtureDirectory+L"\\ChatGPTLauncher.Notice\\failures-0.jsonl",journal::Budget);
        REQUIRE(std::count(journalData.begin(),journalData.end(),'\n')==10);
        REQUIRE(journalData.find("disabled")!=journalData.rfind("disabled"));
        REQUIRE(journalData.find("private")==journalData.npos && journalData.find("secret")==journalData.npos);
        for (const char* marker : {"toast-accepted","disabled","send-failed","details-failed","summary-failed","activation-failed"})
            REQUIRE(journalData.find(marker)!=journalData.npos);
        Report start;
        REQUIRE(Decode(L"v1|1|5|0",start));
        for (unsigned i=0;i<400;++i) REQUIRE(journal::Append(fixtureDirectory,start));
        const auto path=fixtureDirectory+L"\\ChatGPTLauncher.Notice\\failures-0.jsonl";
        const auto length=automation::ReadBytes(path,journal::Budget).size();
        journalReadBytes=0;
        const auto tail=diagnostics::Recent();
        REQUIRE(std::wstring_view(tail.status)==L"ok" && std::count(tail.text.begin(),tail.text.end(),L'Z')==3);
        REQUIRE(length>65536 && journalReadBytes==journal::HeaderSize+4096);
        printf("PASS notice history: read %lu of %zu bytes for three recent records\n",journalReadBytes,length);
        // A complete record can also cross the initial read boundary.
        {
            automation::Handle file(CreateFileW(path.c_str(),FILE_APPEND_DATA,0,nullptr,OPEN_EXISTING,0,nullptr));
            start.error=12345;
            auto line=journal::Line(start);
            line.insert(line.size()-2,4096,' ');
            DWORD n=0;
            REQUIRE(file && WriteFile(file.value,line.data(),static_cast<DWORD>(line.size()),&n,nullptr) && n==line.size());
        }
        journalReadBytes=0;
        const auto wide=diagnostics::Recent();
        REQUIRE(std::wstring_view(wide.status)==L"ok" && wide.text.find(L"start error=12345")!=wide.text.npos);
        REQUIRE(std::count(wide.text.begin(),wide.text.end(),L'Z')==3);
        REQUIRE(journalReadBytes==journal::HeaderSize+8192);
        printf("PASS notice history across boundary: read %lu bytes\n",journalReadBytes);
        // A valid maximum-sized row, then a malformed row spanning several
        // chunks. Do not expose the latter or skip the intact older records.
        {
            automation::Handle file(CreateFileW(path.c_str(),FILE_APPEND_DATA,0,nullptr,OPEN_EXISTING,0,nullptr));
            start.error=54321;
            auto line=journal::Line(start);
            line.insert(line.size()-2,journal::MaxRecord-line.size(),' ');
            line+=std::string(journal::MaxRecord+1,'x')+"\n";
            DWORD n=0;
            REQUIRE(file && WriteFile(file.value,line.data(),static_cast<DWORD>(line.size()),&n,nullptr) && n==line.size());
        }
        const auto large=diagnostics::Recent();
        REQUIRE(std::wstring_view(large.status)==L"partial" && std::count(large.text.begin(),large.text.end(),L'Z')==3);
        REQUIRE(large.text.find(L"start error=54321")<large.text.find(L"start error=12345"));
        REQUIRE(large.text.find(L"start error=12345")!=large.text.npos && large.text.find(L"xxx")==large.text.npos);
        REQUIRE(run(L"--log-off")==0);
    }
    expectedArgument = payload;
    moduleName=fixtureDirectory+L"\\ChatGPTProxyLauncher.exe";
    expectedNotice=fixtureDirectory+L"\\"+Program;
    REQUIRE(!StartNotice(payload) && !launches);
    const auto target = fixtureDirectory + L"\\" + Program;
    REQUIRE(CopyFileW((std::wstring(argv[1]) + L"\\outputs\\" + Program).c_str(),target.c_str(),TRUE));
    REQUIRE(!StartNotice(L"") && !StartNotice(L"\"") && !StartNotice(L"\\") && !launches);
    REQUIRE(!StartNotice(std::wstring(L"x\0y",3)) && !StartNotice(std::wstring(Limit+1,L'x')) && !launches);
    for (auto attr : {FILE_ATTRIBUTE_REPARSE_POINT, FILE_ATTRIBUTE_DIRECTORY, FILE_ATTRIBUTE_OFFLINE,
                      FILE_ATTRIBUTE_RECALL_ON_OPEN, FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS}) {
        extraAttributes=attr;
        REQUIRE(!StartNotice(payload) && !launches);
        REQUIRE((openFlags&FILE_FLAG_OPEN_NO_RECALL) && (openFlags&FILE_FLAG_OPEN_REPARSE_POINT));
    }
    extraAttributes=0;
    {
        memory_fault::Scope fail(0);
        REQUIRE(!StartNotice(payload) && !launches);
    }
    moduleReads=0;
    {
        memory_fault::Scope count;
        REQUIRE(StartNotice(payload) && launches == 1 && moduleReads==1);
        REQUIRE(memory_fault::calls==1);
    }
    automation::Handle file(CreateFileW(target.c_str(),GENERIC_WRITE,0,nullptr,OPEN_EXISTING,0,nullptr));
    REQUIRE(file && !StartNotice(payload) && launches==1);
    file.Reset();
    file.Reset(CreateFileW(target.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr));
    REQUIRE(file && !MatchesFile(file.value,0) && !MatchesFile(file.value,MaxProgramBytes+1));
    REQUIRE(!MatchesFile(file.value,GetFileSize(file.value,nullptr)+1));
    file.Reset();
    // Simulate a long launcher name without creating or probing a real long
    // directory. The locked companion and its working directory stay identical.
    moduleName=fixtureDirectory+L"\\"+std::wstring(MAX_PATH,L'x')+L".exe";
    moduleReads=0;
    expectedArgument=std::wstring(Limit,L'中');
    REQUIRE(StartNotice(expectedArgument) && launches==2 && moduleReads==2);
    for (std::ptrdiff_t skip : {0,1}) {
        memory_fault::Scope fail(skip);
        REQUIRE(!StartNotice(expectedArgument) && launches==2);
    }
    expectedArgument=payload;
    moduleName=fixtureDirectory+L"\\ChatGPTProxyLauncher.exe";
    file.Reset(CreateFileW(target.c_str(),GENERIC_WRITE,0,nullptr,OPEN_EXISTING,0,nullptr));
    REQUIRE(file);
    DWORD written = 0;
    REQUIRE(WriteFile(file.value,"!",1,&written,nullptr) && written == 1);
    file.Reset();
    REQUIRE(!StartNotice(payload) && launches == 2);
    puts("PASS notice: bounded fields, three languages, simulated registration and denial, toast XML, single-use COM activation, digest and arguments");
    return 0;
}
