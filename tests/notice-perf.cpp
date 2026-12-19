// SPDX-License-Identifier: GPL-3.0-only
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "../src/NoticeView.h"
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
}
int main() {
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
            return Decode(payload,full) && Present(full).rows.size()==view.rows.size();
        });
        Measure("copy",[&]{return view.CopyText()==copy;});
    }
}
