// SPDX-License-Identifier: GPL-3.0-only
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "../src/Feedback.h"
#include "../src/AutomationIO.h"
#include "../src/FileSha256.h"
#include "MemoryFault.h"
#include <algorithm>
#include <chrono>
#include <cstdio>

namespace {
template<class Test> void Measure(const char* name,Test test) {
    using Clock=std::chrono::steady_clock;
    constexpr size_t iterations=2000;
    for (int i=0;i<60;++i) if (!test()) std::abort();
    double runs[9]{};
    for (auto& us : runs) {
        memory_fault::Scope scope;
        const auto start=Clock::now();
        for (size_t i=0;i<iterations;++i) if (!test()) std::abort();
        us=std::chrono::duration<double,std::micro>(Clock::now()-start).count()/iterations;
    }
    std::sort(std::begin(runs),std::end(runs));
    printf("%s: %.3f us, %zu allocations, %zu bytes\n",name,runs[4],
        memory_fault::calls/iterations,memory_fault::bytes/iterations);
}
// Measure I/O and the complete digest, including the last partial block. Only
// this process opens the test file, and only a newly created file is temporary.
bool MeasureHash(const wchar_t* work) {
    constexpr DWORD maximum = 8 * 1024 * 1024;
    std::vector<BYTE> input(maximum);
    unsigned seed = 0x9e3779b9;
    for (auto& b : input) {
        seed = (seed ^ (seed >> 15)) * 123456789u;
        b = static_cast<BYTE>(seed >> 8);
    }
    const auto path = std::wstring(work) + L"\\notice-hash-" + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    automation::Handle file(CreateFileW(path.c_str(),GENERIC_READ|GENERIC_WRITE,0,nullptr,CREATE_NEW,
        FILE_ATTRIBUTE_TEMPORARY|FILE_FLAG_DELETE_ON_CLOSE,nullptr));
    DWORD written=0;
    if (!file || !WriteFile(file.value,input.data(),maximum,&written,nullptr) || written!=maximum) return false;
    using Clock=std::chrono::steady_clock;
    for (DWORD length : {4096ul,65536ul,582656ul,1536000ul,maximum}) {
        BYTE expected[32]{};
        if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,input.data(),length,expected,32)<0) return false;
        double times[11]{};
        const DWORD iterations=2*maximum/length;
        for (size_t i=0;i<=std::size(times);++i) {
            const auto start=Clock::now();
            for (DWORD n=i ? iterations : 1;n;--n) {
                if (!SetFilePointerEx(file.value,{},nullptr,FILE_BEGIN) ||
                    !integrity::MatchesSha256(file.value,length,expected)) return false;
            }
            if (i) times[i-1]=std::chrono::duration<double,std::micro>(Clock::now()-start).count()/iterations;
        }
        std::sort(std::begin(times),std::end(times));
        printf("file hash %lu bytes: %.2f us\n",length,times[std::size(times)/2]);
    }
    return true;
}
}
int wmain(int argc, wchar_t** argv) {
    if (argc!=1 && (argc!=3 || wcscmp(argv[2],L"--benchmark") || !MeasureHash(argv[1]))) return 2;
    using namespace notice;
    l10n::Select(L"zh-CN");
    auto chain=automation::Json::Object();
    chain[L"entries"]=automation::Json::Array();
    const auto item=automation::ParseJson(R"({"id":"Workspace Sync","status":"timeout-running","code":"ready-timeout","attempts":2,"elapsedMs":15000})");
    for (unsigned n : {1u, 3u, 32u}) {
        chain[L"entries"].array.assign(n,item);
        const auto payload=Encode(Stage::Chain,0,&chain);
        Report report;
        if (!Decode(payload,report) || report.total!=n) return 1;
        const auto title=Title(report);
        const auto view=Present(report);
        const auto copy=view.CopyText();
        printf("items=%u payload=%zu\n",n,payload.size());
        Measure("encode",[&]{return Encode(Stage::Chain,0,&chain)==payload;});
        Measure("validate+title",[&]{
            Report summary;
            return DecodeSummary(payload,summary) && Title(summary)==title;
        });
        Measure("details",[&]{
            Report full;
            return Decode(payload,full) && Present(std::move(full)).rows.size()==view.rows.size();
        });
        Measure("copy",[&]{return view.CopyText()==copy;});
        const auto preview=diagnostics::Current(view);
        Measure("public preview",[&]{return diagnostics::Current(view)==preview;});
        const auto record=journal::Line(report);
        Measure("summary+redacted line",[&]{
            Report header;
            PayloadRows index;
            return DecodeSummary(payload,header,&index) &&
                journal::Line(header,{},&index).size()==record.size();
        });
        const auto summary=diagnostics::Summary(record);
        Measure("public log row",[&]{return diagnostics::Summary(record)==summary;});
    }
    const auto denied=automation::ParseJson(R"({"id":"Workspace Sync","status":"failed","code":"create-process-5","attempts":1,"elapsedMs":18})");
    chain[L"entries"].array.assign(32,denied);
    const auto mixed=Encode(Stage::Chain,0,&chain,ERROR_DISK_FULL);
    Report report;
    if (!Decode(mixed,report) || report.total!=32 || report.items.empty()) return 1;
    printf("repeated win32 rows=%zu + result failure\n",report.items.size());
    Measure("details",[&]{
        Report full;
        return Decode(mixed,full) && Present(std::move(full)).rows.size()==report.items.size()+1;
    });
    Measure("redacted line",[&]{
        return !journal::Line(report).empty();
    });
    std::wstring malformed=L"v1|3|0|4294967295|";
    malformed.resize(Limit-1,L'|');
    malformed+=L'x';
    Measure("invalid separators",[&]{
        Report full;
        return !Decode(malformed,full);
    });
    return 0;
}
