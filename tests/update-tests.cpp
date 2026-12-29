// SPDX-License-Identifier: GPL-3.0-only
#include "MemoryFault.h"
#include "../src/UpdateRuntime.h"
#include "../src/UpdateRepair.h"
#include "GuardedInput.h"
#include <atomic>
#include <cstdio>
#include <chrono>
#include <thread>

#define TEST(x) do { if (!(x)) { printf("FAIL updates line %d: %s\n",__LINE__,#x); return 1; } } while (0)
namespace {
int MetadataChecks(bool benchmark) {
    using namespace updates;
    const auto rejected=[](std::string_view bytes) {
        try { UpdateMetadata(bytes); } catch (const automation::Invalid&) { return true; }
        return false;
    };
    // Unused values are untrusted, including escape sequences, nested objects
    // and names that become duplicates only after decoding.
    GuardedInput guard;
    for (bool end : {false,true}) {
        for (auto invalid : {
            R"({"id":1,"\u0069d":2})", R"({"x":"ok","\u0078":null})",
            R"({"body":[{"name":0,"name":1}]})", R"({"body":"\u0000"})",
            R"({"body":"\ud800"})", R"({"body":"\udc00"})", R"({"body":1.})",
            R"({"body":"\ud800\ud800"})", R"({"body":"\ud800\ue000"})", R"({"body":"\ud800😀"})",
            R"({"body":"bad\k"})", R"({"body":[1,]})", R"({"body":10}!)",
            "{\"body\":\"\xc0\x80\"}", "{\"body\":\"\x1e\"}", "\xef\xbb\xbf{}"
        }) TEST(rejected(guard.Place(invalid,end)));
        for (size_t n=0;n<65;++n) {
            const auto wire=R"({"id":42,"body":")"+std::string(n,'a')+R"(\r\n\"\\\/中文😀","author":{"id":99}})";
            const auto projected=UpdateMetadata(guard.Place(wire,end));
            TEST(projected.object.size()==1 && projected.At(L"id").Integer(42,42)==42);
            TEST(rejected(guard.Place(wire.substr(0,wire.find("中文")+1),end)));
        }
    }
    // Mutate and truncate a discarded subtree. The projection must reject
    // everything rejected by the full reader, including corrupt UTF-8.
    std::string nested=R"({"id":8,"body":{"x":"中文\\\/\uD83D\uDE00\n","y":[1,-2.3E+2,true,false,null,{"x":1}]}})";
    auto agrees=[&](std::string_view wire) {
        try { (void)api::Document(wire,api::MaxMetadata); }
        catch (const automation::Invalid&) { return rejected(wire); }
        return !rejected(wire);
    };
    for (size_t i=0;i<nested.size();++i) {
        TEST(agrees(guard.Place(std::string_view(nested).substr(0,i),true)));
        const auto original=nested[i];
        for (char c : {'\0','\x1f','"', '\\', '0', 'u','[','}',',',':','\x80','\xff'}) {
            nested[i]=c;
            TEST(agrees(guard.Place(nested,i%2==0)));
        }
        nested[i]=original;
    }
    // An omitted key in the parent stays live across sorting and growth in
    // the nested object. The same key in a sibling is legal.
    TEST(rejected(R"({"x":0,"body":{"z":1,"y":2,"x":3,"w":4,"v":5},"\u0078":2})"));
    TEST(UpdateMetadata(R"({"body":{"x":1},"author":{"x":2},"id":3})").object.size()==1);
    TEST(rejected("{\"body\":"+std::string(17,'[')+"0"+std::string(17,']')+"}"));
    TEST(rejected(std::string(api::MaxMetadata,' ')+"{}"));
    std::string many="["; for (int i=0;i<8191;++i) many+="0,";
    TEST(rejected(many+"0]"));
    many.back()=']';
    TEST(UpdateMetadata(many).array.size()==8191);
    std::string wide=R"({"body":{)";
    for (size_t i=0;i<8192;++i) wide+='"'+std::to_string(i)+"\":0,";
    wide.back()='}'; wide+='}';
    try { UpdateMetadata(wide); TEST(false); }
    catch (const automation::Invalid& e) { TEST(std::string_view(e.what())=="json-too-many-keys"); }
    const auto longBody=R"({"id":1,"body":")"+std::string(65536,'x')+R"(\ud83d\ude00"})";
    {
        memory_fault::Scope count;
        const auto one=UpdateMetadata(longBody);
        TEST(one.object.size()==1 && memory_fault::bytes<4096);
    }
    {
        auto release=automation::ParseJson(R"({"id":1,"name":"x","url":"y","tag_name":"v1.0.0","immutable":true,"prerelease":false,"draft":false,"published_at":"z","assets":[]})");
        const auto asset=automation::ParseJson(R"({"id":1,"name":"x","url":"y","size":9,"state":"uploaded","digest":"z","uploader":{"id":2}})");
        release[L"assets"].array.assign(128,asset);
        auto full=Json::Array(); full.array.assign(8,release);
        const auto wire=automation::WriteJson(full);
        const auto result=UpdateMetadata(wire);
        TEST(result.array.size()==8 && result.array.back().At(L"assets").array.size()==128);
    }
    // The same compact input must not expand into thousands of ignored nodes.
    const auto extra="{\"body\":"+many+",\"tag_name\":\"v1.5.3\"}";
    {
        memory_fault::Scope count;
        const auto one=UpdateMetadata(extra);
        TEST(one.object.size()==1 && memory_fault::bytes<4096);
    }
    const auto sample=R"({"id":1,"assets":[{"name":"a"}],"body":"\ud83d\ude00","uploader":{"login":"ignored"}})";
    size_t calls=0;
    { memory_fault::Scope count; (void)UpdateMetadata(sample); calls=memory_fault::calls; }
    for (size_t at=0;at<calls;++at) {
        bool failed=false;
        try { memory_fault::Scope fail(static_cast<std::ptrdiff_t>(at)); (void)UpdateMetadata(sample); }
        catch (const std::bad_alloc&) { failed=true; }
        TEST(failed);
    }
    TEST(UpdateMetadata(sample).At(L"assets").array.at(0).At(L"name").String()==L"a");
    puts("PASS update metadata: guarded input, skipped UTF-8, duplicates, depth, expansion budget and allocation failures");
    if (!benchmark) return 0;
    auto row=automation::ParseJson(R"({"tag_name":"v1.5.3","id":1,"prerelease":false,"draft":false,"immutable":true,"published_at":"2026-10-01T01:02:03Z","url":"https://api.github.com/repos/example/example/releases/1","assets":[]})");
    row[L"body"]=Json(std::wstring(8192,L'a')+L"\r\n## 修复\n");
    const auto author=automation::ParseJson(R"({"login":"fixture","id":43,"avatar_url":"https://example.invalid/avatar","type":"User","site_admin":false})");
    row[L"author"]=author;
    for (const auto name : {L"ChatGPTLauncherSetup.exe", L"ChatGPTProxyLauncher.exe", L"source.zip", L"SHA256SUMS.txt"}) {
        auto file=automation::ParseJson(R"({"id":8,"size":256,"state":"uploaded","download_count":1,"content_type":"application/octet-stream"})");
        file[L"name"]=Json(name); file[L"uploader"]=author;
        file[L"digest"]=Json(L"sha256:"+std::wstring(64,L'a'));
        row[L"assets"].array.emplace_back(std::move(file));
    }
    auto page=Json::Array(); page.array.assign(8,row);
    const auto input=automation::WriteJson(page);
    for (const bool selected : {false,true}) {
        std::array<double,31> samples{};
        size_t allocations=0, bytes=0;
        for (auto& sampleUs : samples) {
            const auto start=std::chrono::steady_clock::now();
            {
                memory_fault::Scope count;
                const auto result=selected?UpdateMetadata(input):api::Document(input,api::MaxMetadata);
                TEST(result.array.size()==8 && result.array.back().At(L"assets").array.size()==4 &&
                     result.array.back().Has(L"body")!=selected);
                allocations=memory_fault::calls; bytes=memory_fault::bytes;
            }
            sampleUs=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-start).count();
        }
        std::sort(samples.begin(),samples.end());
        printf("UPDATE metadata selected=%d input=%zu median_us=%.2f allocations=%zu requested=%zu\n",
               int(selected),input.size(),samples[samples.size()/2],allocations,bytes);
    }
    return 0;
}
int DeadlineChecks() {
    // Simulate a slow notification after the network already succeeded. A
    // delayed callback and the watchdog must not mark this channel up to date.
    using updates::CheckAttempt;
    const CheckAttempt attempt{1000};
    TEST(attempt.Remaining(1000)==5000 && attempt.Remaining(1500)==4500);
    TEST(attempt.Remaining(5999)==1 && !attempt.Remaining(6000) && !attempt.Remaining(6001));
    const updates::Schedule schedule{L"Last.Important",24,false,true};
    constexpr ULONGLONG now=200000;
    std::map<std::wstring,ULONGLONG> state;
    const auto save=[&](PCWSTR name,ULONGLONG value) { state[name]=value; };
    const auto read=[&](PCWSTR name) { return state.at(name); };
    ULONGLONG rate=0;
    auto saveRate=[&](ULONGLONG value) { rate=value; };
    const auto timeout=[&](ULONGLONG time) { CheckAttempt::Failure(time,0,0,true,save,saveRate); };
    timeout(now);
    TEST(state.size()==2 && read(L"Retry")==now+300 && read(L"Failures")==1);
    state.clear();
    attempt.Finish(schedule,6000,now,save,timeout);
    TEST(state.size()==2 && read(L"Retry")==now+300 && read(L"Failures")==1);
    state[schedule.last]=now-86400;
    state[L"Last"]=now-400;
    attempt.Finish(schedule,6100,now,save,timeout);
    TEST(read(schedule.last)==now-86400 && read(L"Last")==now-400);
    TEST(!updates::Scheduled(schedule,now+299,read) && updates::Scheduled(schedule,now+300,read));
    attempt.Finish(schedule,5999,now+300,save,timeout);
    TEST(read(schedule.last)==now+300 && read(L"Last")==now+300 && !read(L"Retry") && !read(L"Failures"));
    TEST(!updates::Scheduled(schedule,now+300,read) && updates::Scheduled(schedule,now+300+86400,read));
    TEST(!rate);
    for (const auto until : {0ULL,1ULL,now+3600,static_cast<ULONGLONG>(LLONG_MAX)}) {
        char buffer[40];
        auto value=automation::Json::Object(); value[L"until"]=automation::Json::Number(until);
        const auto encoded=automation::WriteJson(value);
        memory_fault::Scope fail(0);
        TEST(updates::RateBytes(until,buffer)==encoded && updates::DecodeRate(encoded)==until &&
            !updates::api::Transport::RetryMs() && !memory_fault::calls);
    }
    for (const auto malformed : {"","{\"until\":0x1}\n","{\"until\":01}\n","{\"until\":}\n",
            "{\"until\":-1}\n","{\"until\":9223372036854775808}\n","{\"until\":18446744073709551616}\n",
            "{\"until\":5,\"until\":50}\n","{\"until\":6}\nX","{\"until\":7}"})
        TEST(!updates::DecodeRate(malformed));
    {
        // Real mutex, private test storage. A later short limit cannot replace
        // a concurrent longer one, even under allocation failure.
        updates::RateWriter writer;
        unsigned writes=0;
        ULONGLONG limit=0;
        const auto extend=[&](ULONGLONG next) {
            return writer.Extend(now,next,[&]{return limit;},[&](ULONGLONG value) {
                limit=value; ++writes; return true;
            });
        };
        TEST(!extend(now+1) && !writes);
        writer.gate.Reset(CreateMutexW(nullptr,FALSE,nullptr));
        TEST(writer.gate);
        {
            memory_fault::Scope fail(0);
            TEST(extend(now+3600) && extend(now+60) && limit==now+3600 && writes==1);
            TEST(!extend(now) && !extend(now+86401) && writes==1 && !memory_fault::calls);
        }
        limit=now+86401; // Damaged timestamp or backward clock jump.
        TEST(extend(now+60) && limit==now+60 && writes==2);
        TEST(WaitForSingleObject(writer.gate.value,0)==WAIT_OBJECT_0);
        bool saved=false;
        std::thread busy([&]{ saved=extend(now+120); });
        busy.join();
        TEST(ReleaseMutex(writer.gate.value) && !saved && writes==2);
        std::thread abandoned([&]{ WaitForSingleObject(writer.gate.value,2000); });
        abandoned.join();
        TEST(extend(now+180) && writes==3);
        std::thread setup([&]{ extend(now+3600); });
        extend(now+300);
        setup.join();
        TEST(limit==now+3600);
    }
    // The timer, a delayed success and an exception following a rate-limited
    // peer must never cut that peer's retry window short. No real registry.
    state[schedule.last]=now-86400;
    CheckAttempt::Failure(now,0,3599001,true,save,saveRate);
    TEST(rate==now+3600 && read(L"Retry")==rate && read(L"Failures")==1);
    TEST(!updates::Scheduled(schedule,rate-1,read) && updates::Scheduled(schedule,rate,read));
    TEST(read(schedule.last)==now-86400 && read(L"Last")==now+300);
    CheckAttempt::Failure(now,4,1000,true,save,saveRate);
    TEST(rate==now+1 && read(L"Retry")==now+960 && read(L"Failures")==5);
    CheckAttempt::Failure(now,0,0,false,save,saveRate);
    TEST(read(L"Retry")==now+60 && read(L"Failures")==1);
    CheckAttempt::Failure(now,ULLONG_MAX,0,true,save,saveRate);
    TEST(read(L"Retry")==now+3840 && read(L"Failures")==7);
    CheckAttempt::Failure(now,0,ULLONG_MAX,false,save,saveRate);
    TEST(rate==now+86400 && read(L"Retry")==rate);

    // Use real timer delivery, cancellation and callback draining without
    // running the updater's process exit, network or registry code.
    struct Probe {
        automation::Handle fired{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
        automation::Handle finish{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
        std::atomic<unsigned> calls{0};
        std::atomic<bool> returned{false};
    } probe;
    TEST(probe.fired && probe.finish);
    const auto callback = [](PTP_CALLBACK_INSTANCE, void* context, PTP_TIMER) noexcept {
        auto& test = *static_cast<Probe*>(context);
        ++test.calls;
        SetEvent(test.fired.value);
        if (WaitForSingleObject(test.finish.value, 5000) == WAIT_OBJECT_0) test.returned = true;
    };
    for (int run = 0; run < 64; ++run) {
        updates::CheckDeadline cancelled(callback, &probe);
        TEST(cancelled);
        if (run%2) {
            cancelled.Stop();
            TEST(!cancelled);
            cancelled.Stop();
        }
    }
    TEST(!probe.calls && WaitForSingleObject(probe.fired.value, 0) == WAIT_TIMEOUT);
    {
        updates::CheckDeadline expires(callback, &probe, 5);
        TEST(expires && WaitForSingleObject(probe.fired.value, 5000) == WAIT_OBJECT_0);
        TEST(probe.calls == 1 && !probe.returned && SetEvent(probe.finish.value));
        expires.Stop();
        TEST(!expires && probe.returned);
    }
    TEST(probe.calls == 1 && probe.returned);
    puts("PASS one-shot check deadline: cancellation, timeout, callback drained before context release");
    return 0;
}
int ScheduleChecks() {
    using namespace updates;
    for (const auto bad : {FILE_ATTRIBUTE_OFFLINE,FILE_ATTRIBUTE_DIRECTORY,FILE_ATTRIBUTE_REPARSE_POINT,
                           FILE_ATTRIBUTE_RECALL_ON_OPEN,FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS})
        TEST(!automation::PlainFileAvailable(bad|FILE_ATTRIBUTE_READONLY));
    TEST(!automation::PlainFileAvailable(INVALID_FILE_ATTRIBUTES));
    TEST(automation::PlainFileAvailable(FILE_ATTRIBUTE_ARCHIVE|FILE_ATTRIBUTE_READONLY));
    {
        const std::wstring root=L"C:\\isolated\\配置";
        const auto expected=Directory(root)+L"\\"+CheckerFile;
        memory_fault::Scope count;
        TEST(Image(root)==expected && memory_fault::calls==1);
    }
    // Synthetic registry only. The dispatcher and helper must make identical
    // decisions even after a clock jump or a limit set by the configurator.
    constexpr ULONGLONG now=1'000'000;
    constexpr ULONGLONG times[]={0,now-1,now,now+1,now+86400,now+86401,ULLONG_MAX};
    const auto paused=[=](ULONGLONG until){ return until>now && until<=now+86400; };
    for (auto channel : {L"important",L"stable",L"preview"}) {
        for (unsigned hours : {0u,6u,12u,24u,72u,168u}) {
            auto config=Json::Object();
            config[L"channel"]=Json(channel);
            config[L"hours"]=Json(std::to_wstring(hours));
            const auto schedule=ParseSchedule(config);
            TEST(schedule.hours==hours);
            const auto boundary=now-hours*3600ULL;
            for (auto last : {0ULL,now,now+1,now-1,boundary,boundary+1,ULLONG_MAX}) {
                for (auto retry : times) for (auto rate : times) {
                    unsigned lastReads=0,retries=0,rates=0;
                    const auto clock=[&](PCWSTR key) {
                        if (!wcscmp(key,schedule.last)) { ++lastReads; return last; }
                        if (!wcscmp(key,L"Retry")) ++retries;
                        return retry;
                    };
                    const auto readRate=[&]{ ++rates; return rate; };
                    const bool interval=!hours || !last || now<last || last<=boundary;
                    const bool due=interval && !paused(retry);
                    TEST(CheckDue(schedule,now,clock,readRate)==(due && !paused(rate)));
                    TEST(lastReads==(hours?1u:0u) && retries==(interval?1u:0u) && rates==(due?1u:0u));
                    TEST(Scheduled(schedule,now,clock)==due && Due(now,last,retry,hours)==due);
                }
            }
        }
    }
    TEST(!Time(Json::Object(),L"until"));
    TEST(!Time(automation::ParseJson(R"({"other":123})"),L"until"));
    TEST(!Time(automation::ParseJson(R"({"until":"123"})"),L"until"));
    TEST(!Time(automation::ParseJson(R"({"until":-1})"),L"until"));
    TEST(!Time(automation::ParseJson(R"({"until":9223372036854775808})"),L"until"));
    TEST(Time(automation::ParseJson(R"({"until":1000010})"),L"until")==1000010);
    puts("PASS schedule: 6174 synthetic checks, time jumps, shared rate limit and lazy reads");
    return 0;
}
int RepairTrigger() {
    using namespace updates;
    unsigned desktopReads=0,retryReads=0,unexpected=0,permissions=0,roots=0,starts=0;
    ULONGLONG previous=0,retry=0;
    bool allowed=false;
    std::wstring root;
    const auto check=[&](ULONGLONG stamp) {
        BeforeLaunch([&]() -> const std::wstring& { ++roots; return root; },stamp,
            [&](PCWSTR name) {
                if (!wcscmp(name,L"Desktop")) { ++desktopReads; return previous; }
                if (!wcscmp(name,L"RepairRetry")) { ++retryReads; return retry; }
                ++unexpected;
                return ULLONG_MAX;
            },[&]{ ++permissions; return allowed; },
            [&](const std::wstring& path,ULONGLONG image) {
                if (path!=root || image!=stamp) ++unexpected;
                ++starts;
            });
    };
    check(0);
    TEST(!desktopReads && !roots);
    check(10);
    previous=10;
    check(10);
    TEST(desktopReads==2 && !retryReads && !permissions && !roots && !starts);
    retry=Now()+120;
    check(11);
    TEST(retryReads==1 && !permissions && !roots);
    retry=0;
    check(11);
    TEST(permissions==1 && !roots);
    allowed=true;
    check(11);
    TEST(roots==1 && !starts);
    root=L"fixture";
    retry=ULLONG_MAX;
    check(11);
    TEST(roots==2 && starts==1 && !unexpected);
    TEST(Backoff(1000,1300,300) && !Backoff(1000,1301,300) && !Backoff(1000,1000,300));
    const auto read = [&](PCWSTR name) { return !wcscmp(name, L"Desktop") ? previous : retry; };
    // Two launchers passed the original check. After acquiring the deployment
    // lock the second helper must respect either result from the first one.
    TEST(RepairDue(11,read));
    retry = Now() + 120;
    TEST(!RepairDue(11,read));
    retry = 0; previous = 11;
    TEST(!RepairDue(11,read) && RepairDue(12,read));
    // Simulate arbitrary taskbar time without launching a repair or sleeping.
    PendingRepair pending;
    unsigned checked = 0, clocks = 0, waits = 0;
    ULONGLONG elapsed = 0;
    DWORD delay = 0;
    const auto finish = [&] {
        pending.Finish([&] { ++checked; },
            [&] { ++clocks; return pending.started + elapsed; },
            [&](HANDLE handle, DWORD ms) {
                if (!checked || handle != pending.process.value) ++unexpected;
                delay = ms;
                ++waits;
            });
    };
    finish();
    TEST(checked == 1 && !clocks && !waits);
    pending.process.Reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    pending.started = 12345;
    TEST(pending.process);
    for (const auto cost : {0ULL, 1ULL, 249ULL, 1499ULL, 1500ULL, 1501ULL, 60000ULL}) {
        elapsed = cost;
        checked = clocks = waits = 0;
        finish();
        TEST(checked == 1 && clocks == 1 && !unexpected);
        TEST(cost < 1500 ? waits == 1 && delay == 1500 - cost : !waits);
    }
    puts("PASS startup work overlaps repair with one shared deadline and no extra wait after expiry");
    puts("PASS repair trigger: no deployment lookup until the desktop changed and repair is allowed");
    return 0;
}
// Only synthesize the backup. Never read CODEX_HOME or change a real configuration.
int RepairPlan(PCWSTR base) {
    using namespace updates::repair;
    const auto home = std::wstring(base) + L"\\repair-" + std::to_wstring(GetCurrentProcessId())
        + L"-" + std::to_wstring(GetTickCount64());
    TEST(CreateDirectoryW(home.c_str(), nullptr));
    const std::string original = "[mcp_servers.example]\ncommand='demo'\n";
    const auto managed = original + "env_vars = [\"HTTP_PROXY\", \"HTTPS_PROXY\", \"ALL_PROXY\", \"NO_PROXY\", \"NODE_USE_ENV_PROXY\"]\n";
    const auto backup = home + L"\\config.toml.launcher-" + std::wstring(32, L'a') + L".bak";
    {
        automation::Handle file(CreateFileW(backup.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
        DWORD written = 0;
        TEST(file && WriteFile(file.value, original.data(), static_cast<DWORD>(original.size()), &written, nullptr));
        TEST(written == original.size());
    }
    const auto receipt = [&](std::string_view backupBytes) {
        return "# ChatGPT Launcher MCP v1 " + std::string(32, 'a') + " "
            + automation::Utf8(setup::programs::Sha256(backupBytes)) + " " + automation::Utf8(setup::programs::Sha256(managed));
    };
    const auto header = receipt(original);
    const auto active = header + "\n" + managed;
    std::vector<BYTE> output;
    {
        memory_fault::Scope fail(0);
        TEST(Plan(home, active, header, output) && output.empty() && !memory_fault::calls);
        TEST(!Plan(home, original, header, output) && output.empty() && memory_fault::calls == 1);
    }
    TEST(!Plan(home, {}, header, output) && !Plan(home, original, {}, output));
    TEST(!Plan(home, std::string(Limit + 1, 'a'), header, output) && output.empty());
    TEST(!Plan(home, original, std::string(257, 'a'), output) && output.empty());
    const auto bad = receipt(original + "# changed");
    TEST(!Plan(home, bad + "\n" + managed, bad, output) && output.empty());
    TEST(!Plan(home, "[mcp_servers.example]\ncommand='other'\n", header, output) && output.empty());
    TEST(Plan(home, original, header, output));
    TEST(output.size() == active.size() && !memcmp(output.data(), active.data(), output.size()));
    TEST(!Plan(home, original, header, output)); // A previous plan must not be appended to or overwritten.
    TEST(output.size() == active.size() && !memcmp(output.data(), active.data(), output.size()));
    puts("PASS offline MCP repair: Rust/C++ byte match, no unchanged output, allocation failure, limits and service identity");
    return 0;
}
// Read resources by ID. A matching byte sequence elsewhere in an EXE does not count.
struct Image {
    HMODULE module;
    explicit Image(PCWSTR path):module(LoadLibraryExW(path,nullptr,
        LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE | LOAD_LIBRARY_AS_IMAGE_RESOURCE)) {}
    ~Image() { if (module) FreeLibrary(module); }
    Image(const Image&)=delete;
    Image& operator=(const Image&)=delete;
    std::string_view Asset(WORD id) const {
        return module?updates::ResourceBytes(module,id,8*1024*1024):std::string_view{};
    }
};
int Resources(PCWSTR setupPath,PCWSTR launcherPath,PCWSTR helperPath,PCWSTR policyHash,PCWSTR helperHash) {
    const Image configurator(setupPath),launcher(launcherPath),helper(helperPath);
    const auto policy=configurator.Asset(116);
    TEST(!policy.empty() && policy.size()<=2048 && policy==helper.Asset(116));
    TEST(setup::programs::Sha256(policy)==policyHash);
    const auto pin=launcher.Asset(105),embedded=configurator.Asset(113);
    TEST(pin.size()==32 && !embedded.empty() && embedded.size()<=8*1024*1024);
    TEST(setup::programs::Sha256(embedded)==helperHash);
    BYTE hash[32]; DWORD size=sizeof(hash);
    TEST(CryptStringToBinaryW(helperHash,0,CRYPT_STRING_HEXRAW,hash,&size,nullptr,nullptr) &&
        size==sizeof(hash) && !memcmp(hash,pin.data(),size));
    puts("PASS same-build update helper, launcher digest and embedded release policies");
    return 0;
}
}

int wmain(int argc,wchar_t** argv) {
    if (argc==3 && !wcscmp(argv[1],L"--repair")) return RepairPlan(argv[2]);
    if (argc==7 && !wcscmp(argv[1],L"--resources")) return Resources(argv[2],argv[3],argv[4],argv[5],argv[6]);
    const bool benchmark=argc==2 && !wcscmp(argv[1],L"--benchmark");
    TEST(benchmark || argc==1);
    TEST(MetadataChecks(benchmark)==0);
    TEST(DeadlineChecks()==0);
    TEST(ScheduleChecks()==0);
    TEST(RepairTrigger()==0);
    using namespace updates;
    using automation::ParseJson;
    using automation::WriteJson;
    const auto rejected=[](auto check) {
        try { check(); } catch (const automation::Invalid&) { return true; }
        return false;
    };
    auto config=ParseJson(R"({"channel":"important","hours":"24"})");
    const auto critical=ParseSchedule(config);
    TEST(critical.important && !critical.preview && critical.hours==24);
    config[L"channel"]=Json(L"stable");
    const auto formal=ParseSchedule(config);
    TEST(!formal.important && !formal.preview && wcscmp(formal.last,critical.last));
    config[L"channel"]=Json(L"preview");
    config[L"hours"]=Json(L"0");
    const auto preview=ParseSchedule(config);
    TEST(preview.preview && !preview.important && !preview.hours && wcscmp(formal.last,preview.last));
    config[L"hours"]=Json(L"06");
    TEST(rejected([&]{ParseSchedule(config);}));
    config[L"hours"]=Json(L"168");
    config[L"channel"]=Json(L"unknown");
    TEST(rejected([&]{ParseSchedule(config);}));
    TEST(Due(123,0,0,24) && Due(123,122,0,0) && !Due(123,120,124,0));
    TEST(!Due(86409,10,0,24) && Due(86410,10,0,24) && Due(100,200,0,24));
    TEST(Notify(true,L"v2",L"v2") && !Notify(false,L"v2",L"v2") && Notify(false,L"v3",L"v2") && !Notify(true,L"",L""));
    const auto cache=ParseJson(R"({"scope":"preview","tag":"v1.5.1","important":false,"checked":1000})");
    TEST(Reuse(cache,1599,L"preview") && !Reuse(cache,1600,L"preview") && !Reuse(cache,1000,L"stable") &&
        !Reuse(cache,900,L"preview"));
    Recommendation cached;
    TEST(CachedChoice(cache,1200,L"preview",L"1.5.0",true,cached) && cached.tag==L"v1.5.1");
    for (auto field : {L"checked",L"scope",L"tag",L"important"}) {
        auto malformed=cache;
        malformed.object.erase(field);
        TEST(!Reuse(malformed,1200,L"preview") && !CachedChoice(malformed,1200,L"preview",L"1.5.0",true,cached));
        malformed[field]=Json::Array();
        TEST(!Reuse(malformed,1200,L"preview") && !CachedChoice(malformed,1200,L"preview",L"1.5.0",true,cached));
    }
    TEST(!CachedChoice(cache,1200,L"preview",L"1.5.2",true,cached));
    auto bad=cache;
    bad[L"tag"]=Json(L"invalid");
    TEST(!CachedChoice(bad,1200,L"preview",L"1.5.0",true,cached));
    bad[L"tag"]=Json(L"v1.5.1-beta.2");
    TEST(!CachedChoice(bad,1200,L"preview",L"1.5.0",false,cached));
    bad[L"important"]=Json(true);
    TEST(!CachedChoice(bad,1200,L"preview",L"1.5.0",true,cached));
    bad[L"tag"]=Json(L"");
    TEST(!CachedChoice(bad,1200,L"preview",L"1.5.0",true,cached));
    bad[L"important"]=Json(false);
    TEST(CachedChoice(bad,1200,L"preview",L"1.5.0",true,cached) && cached.tag.empty());
    TEST(Version(L"1.5.0-beta.10").Compare(Version(L"1.5.0-beta.2"))>0);
    TEST(Version(L"1.5.0").Compare(Version(L"1.5.0-beta.12"))>0);
    TEST(Version(L"1.5.0.11").Compare(Version(L"1.5.0.2"))>0);
    TEST(Version(L"1.5.0.0").Compare(Version(L"1.5.0"))==0);
    for (auto s : {L"v1",L"v2.0",L"v1.2.3.4.5",L"v1.2.3-",L"v65536.0.1",L"v1.2.3';x",L"v1.2.3.rc",L"v2.0.0-rc..1"})
        TEST(rejected([&]{Script(s,L"");}));
    TEST(rejected([]{Script(L"v1.5.0",L"bad';id");}));
    TEST(Script(L"v1.5.0-beta.1",L"test/beta").find(L"-Channel Preview -Branch 'test/beta' -Tag 'v1.5.0-beta.1'")!=std::wstring::npos);
    std::map<std::wstring,Json> routes;
    const std::wstring tip(40,L'a');
    routes[Base]=ParseJson(R"({"full_name":"EthenGod/ChatGPT-Proxy-Launcher","id":1416917976,"owner":{"id":168217836},"archived":false,"disabled":false,"private":false})");
    const auto commit=[](int id) { auto number=std::to_wstring(id); return std::wstring(40-number.size(),L'a')+number; };
    auto release=[&](const std::wstring& tag,bool preview,int id,const wchar_t* level,const wchar_t* fix) {
        auto doc=ParseJson(R"({"draft":false,"immutable":true,"published_at":"2026-10-01T01:02:03Z","assets":[{"name":"ChatGPTLauncherSetup.exe","state":"uploaded","size":1024},{"name":"launcher.update.json","state":"uploaded"}]})");
        doc[L"tag_name"]=Json(tag); doc[L"prerelease"]=Json(preview); doc[L"id"]=Json::Number(id);
        const auto key=std::to_wstring(id);
        doc[L"url"]=Json(L"https://api.github.com"+Base+L"/releases/"+key);
        auto& asset=doc[L"assets"].array[1];
        asset[L"id"]=Json::Number(id);
        auto& body=routes[PolicyPath(commit(id))]=Json::Object();
        body[L"tag"]=Json(tag); body[L"level"]=Json(level); body[L"latestImportant"]=Json(fix);
        const auto legacy=LegacyBytes(tag,commit(id),level,fix);
        asset[L"digest"]=Json(L"sha256:"+setup::programs::Sha256(legacy));
        asset[L"size"]=Json::Number(legacy.size());
        auto& ref=routes[Base+L"/git/ref/tags/"+tag]=Json::Object();
        ref[L"ref"]=Json(L"refs/tags/"+tag);
        ref[L"object"]=Json::Object();
        ref[L"object"][L"type"]=Json(L"commit"); ref[L"object"][L"sha"]=Json(commit(id));
        return doc;
    };
    auto get=[&](const std::wstring& s,api::Format kind) {
        Require(kind!=api::Format::Manifest && (kind==api::Format::Policy)==(s.find(L"/contents/")!=s.npos));
        Require(routes.count(s)>0); return WriteJson(routes.at(s));
    };
    const auto alias=release(L"v1.5.1.0",false,3,L"normal",L"v1.5.1");
    TEST(rejected([&]{Inspect(alias,get);}));
    TEST(MatchesPreview(L"1.5.3.0-rc.1",L"1.5.3") && !MatchesPreview(L"1.5.4-rc.1",L"1.5.3"));
    TEST(!MatchesPreview(L"1.5.3-rc..1",L"1.5.3") && !MatchesPreview(L"1.5.3--rc",L"1.5.3"));
    const std::wstring installed=L"1.5.3-beta.1";
    const auto policy=R"({"tag":"v1.5.3-beta.1","level":"preview","latestImportant":"v1.5.2"})";
    const auto included=PreviewFix(installed,policy);
    TEST(included==L"v1.5.2" && PreviewFix(L"1.5.3-beta.2",policy).empty());
    TEST(PreviewFix(installed,"{}").empty() && PreviewFix(installed,"invalid").empty());
    TEST(PreviewFix(installed,R"({"tag":"v1.5.3-beta.1","level":"preview","latestImportant":"v1.5.3"})").empty());
    TEST(PreviewFix(installed,R"({"tag":"v1.5.3-beta.1","level":"preview","latestImportant":"v1.5.2-rc.1"})").empty());
    const auto stable=release(L"v1.5.3",false,1,L"normal",L"v1.5.2");
    const auto beta=release(L"v1.6.0-beta.10",true,2,L"preview",L"");
    auto& latest=routes[Base+L"/releases/latest"]=stable;
    auto& page=routes[Base+L"/releases?per_page=8&page=1"]=Json::Array();
    auto draft=beta; draft[L"draft"]=Json(true);
    page.array={draft,stable,beta};
    TEST(Check(get,installed,false,true).important);
    TEST(Check(get,installed,false,true,{},included).tag.empty());
    TEST(Check(get,installed,true,false,{},included).tag==L"v1.6.0-beta.10");
    const auto previewAsset=PolicyPath(commit(2));
    auto offline=routes.extract(previewAsset);
    const auto recommendation=Check(get,L"1.5.0",true,false);
    TEST(recommendation.tag==L"v1.5.3" && recommendation.important);
    TEST(rejected([&]{Check(get,L"1.5.2",true,false);}));
    TEST(Check(get,L"1.6.0",true,false).tag.empty());
    routes.insert(std::move(offline));
    TEST(Check(get,L"1.5.2",false,true).tag.empty());
    TEST(Check(get,L"1.5.2",false,false).tag==L"v1.5.3");
    TEST(Check(get,L"1.6.0-beta.2",true,false).tag==L"v1.6.0-beta.10");
    TEST(Check(get,L"1.6.0",true,false).tag.empty());
    auto& branch=routes[Base+L"/branches/refactor%2Fui"]=Json::Object();
    branch[L"name"]=Json(L"refactor/ui"); branch[L"commit"]=Json::Object(); branch[L"commit"][L"sha"]=Json(tip);
    routes[Base+L"/compare/v1.6.0-beta.10..."+tip+L"?per_page=1&page=2"]=ParseJson(R"({"status":"diverged"})");
    routes[Base+L"/compare/v1.5.3..."+tip+L"?per_page=1&page=2"]=ParseJson(R"({"status":"ahead"})");
    auto& comparison=routes.at(Base+L"/compare/v1.5.3..."+tip+L"?per_page=1&page=2");
    TEST(rejected([&]{Check(get,L"1.5.2",true,false,L"refactor/ui");}));
    comparison[L"base_commit"]=Json::Object();
    comparison[L"base_commit"][L"sha"]=Json(commit(1));
    comparison[L"merge_base_commit"]=comparison.At(L"base_commit");
    TEST(Check(get,L"1.5.2",true,false,L"refactor/ui").tag==L"v1.5.3");
    // One older page candidate per possible comparison. Keep the winner last in the input.
    page.array.clear();
    for (int i=1;i<=7;++i) {
        auto past=release(L"v1.4."+std::to_wstring(i),false,10+i,L"normal",L"");
        past[L"published_at"]=Json(L"2026-09-01T01:02:03Z");
        routes[Base+L"/compare/"+past.At(L"tag_name").String()+L"..."+tip+L"?per_page=1&page=2"]=ParseJson(R"({"status":"ahead"})");
        page.array.emplace_back(std::move(past));
    }
    page.array.emplace_back(stable);
    std::atomic<unsigned> requests{0};
    auto delayed=[&](const std::wstring& path,api::Format format) {
        ++requests;
        if (benchmark) Sleep(10);
        return get(path,format);
    };
    // Simulate an annotated tag. Only its immutable object and the validated policy can be reused.
    auto& currentRef=routes.at(Base+L"/git/ref/tags/v1.5.3")[L"object"];
    const auto direct=currentRef;
    const std::wstring object(40,L'b');
    currentRef[L"type"]=Json(L"tag"); currentRef[L"sha"]=Json(object);
    auto& annotated=routes[Base+L"/git/tags/"+object]=Json::Object();
    annotated[L"sha"]=Json(object); annotated[L"object"]=direct;
    PolicyCache policies;
    auto refresh=[&] { return Check(delayed,L"1.5.2",false,false,{},{},&policies); };
    const auto begin=GetTickCount64();
    TEST(refresh().tag==L"v1.5.3" && requests==5);
    const auto fetched=GetTickCount64();
    requests=0;
    TEST(refresh().tag==L"v1.5.3" && requests==3);
    if (benchmark) printf("UPDATE annotated cold=5 warm=3 cold_ms=%llu warm_ms=%llu\n",fetched-begin,GetTickCount64()-fetched);
    const Release channel{L"v1.5.3",{},false};
    const auto proof=policies.Read(channel,currentRef,GetTickCount64());
    TEST(proof.commit==commit(1) && policies.Read(channel,currentRef,proof.fetched+600000).commit.empty());
    TEST(!proof.fetched || policies.Read(channel,currentRef,proof.fetched-1).commit.empty());
    auto& ownerId=routes.at(Base)[L"owner"][L"id"];
    ownerId=Json::Number(1);
    TEST(rejected(refresh));
    ownerId=Json::Number(168217836);
    latest[L"url"]=Json(L"https://example.invalid/releases/1");
    TEST(rejected(refresh));
    latest=stable;
    auto& refName=routes.at(Base+L"/git/ref/tags/v1.5.3")[L"ref"];
    refName=Json(L"refs/tags/v1.5.2");
    TEST(rejected(refresh));
    refName=Json(L"refs/tags/v1.5.3");
    latest[L"immutable"]=Json(false);
    TEST(rejected(refresh));
    latest=stable;
    latest[L"assets"].array.back()[L"digest"]=Json(L"sha256:"+std::wstring(64,L'f'));
    TEST(rejected(refresh));
    latest=stable;
    currentRef[L"sha"]=Json(commit(3));
    TEST(rejected(refresh));
    currentRef=direct;
    requests=0;
    TEST(refresh().tag==L"v1.5.3" && requests==4);
    TEST(rejected([&]{Inspect(stable,get,commit(2),&policies);}));
    requests=0;
    if (benchmark) {
        for (const bool filter : {false,true}) {
            for (int round=0;round<5;++round) {
                requests=0;
                const auto start=std::chrono::steady_clock::now();
                const auto result=Check(delayed,L"1.5.2",false,false,filter?L"refactor/ui":L"");
                const std::chrono::duration<double,std::milli> elapsed=std::chrono::steady_clock::now()-start;
                TEST(result.tag==L"v1.5.3");
                printf("UPDATE branch=%d reads=%u ms=%.2f\n",filter,requests.load(),elapsed.count());
            }
        }
        return 0;
    }
    TEST(Check(delayed,L"1.5.2",false,false,L"refactor/ui").tag==L"v1.5.3" && requests==6);
    // An invalid branch answer or a page without a stable release cannot confirm "up to date".
    comparison[L"status"]=Json(L"identical");
    TEST(rejected([&]{Check(get,L"1.5.2",false,false,L"refactor/ui");}));
    comparison[L"status"]=Json(L"ahead");
    comparison[L"base_commit"][L"sha"]=Json(commit(2));
    TEST(rejected([&]{Check(get,L"1.5.2",false,false,L"refactor/ui");}));
    comparison[L"merge_base_commit"]=comparison.At(L"base_commit");
    TEST(rejected([&]{Check(get,L"1.5.2",false,false,L"refactor/ui");}));
    comparison[L"base_commit"][L"sha"]=Json(commit(1));
    comparison[L"merge_base_commit"]=comparison.At(L"base_commit");
    comparison[L"status"]=Json(L"unknown");
    TEST(rejected([&]{Check(get,L"1.5.2",false,false,L"refactor/ui");}));
    comparison[L"status"]=Json(L"ahead");
    page.array[7]=beta;
    for (size_t i=0;i<7;++i) page.array[i]=draft;
    auto& next=routes[Base+L"/releases?per_page=8&page=2"]=Json::Array();
    TEST(rejected([&]{Check(get,L"1.5.2",true,false);}));
    next.array={stable};
    TEST(Check(get,L"1.5.2",true,false).tag==L"v1.6.0-beta.10");
    TEST(Check(get,L"1.5.2",true,false,L"refactor/ui").tag==L"v1.5.3");
    next.array[0][L"published_at"]=Json(L"2026-11-01T01:02:03Z");
    TEST(Check(get,L"1.5.2",true,false).tag==L"v1.5.3");
    auto check=[&] { return Check(get,L"1.4.2",false,false); };
    latest[L"immutable"]=Json(false);
    TEST(rejected(check));
    latest=stable; latest[L"draft"]=Json(true);
    TEST(rejected(check));
    latest=stable; latest[L"assets"].array.pop_back();
    TEST(check().important);
    auto& pinned=routes.at(PolicyPath(commit(1)));
    const auto saved=pinned;
    pinned[L"tag"]=Json(L"v1.5.7");
    TEST(rejected(check));
    pinned=saved; pinned[L"sourceCommit"]=Json(commit(1));
    TEST(rejected(check));
    pinned=saved;
    auto snapshot=routes.extract(PolicyPath(commit(1)));
    TEST(rejected(check));
    routes.insert(std::move(snapshot));
    TEST(rejected([&]{PolicyPath(L"master");}) && rejected([&]{PolicyPath(std::wstring(40,L'0'));}));
    latest[L"tag_name"]=Json(L"v1.4.2");
    TEST(Check(get,L"1.4.1",false,false).tag==L"v1.4.2");
    latest=stable;
    routes[Base+L"/git/ref/tags/v1.5.3"][L"object"][L"sha"]=Json(std::wstring(40,L'f'));
    TEST(rejected(check));
    latest=release(L"v1.5.4",false,3,L"important",L"v1.5.2");
    TEST(rejected(check));
    latest=release(L"v1.5.4",false,3,L"important",L"v1.5.4");
    TEST(check().important);
    latest[L"assets"].array.back()[L"name"]=Json(L"Launcher.Update.json");
    TEST(rejected(check));
    latest[L"assets"].array.back()[L"name"]=Json(Attachment);
    auto& policy3=routes.at(PolicyPath(commit(3)));
    policy3[L"level"]=Json(L"normal"); policy3[L"latestImportant"]=Json(L"");
    TEST(rejected(check)); // Valid policy conflicts with the legacy digest.
    latest[L"assets"].array.pop_back();
    TEST(check().tag==L"v1.5.4" && !check().important);
    policy3[L"latestImportant"]=Json(std::wstring(2050,L'1'));
    TEST(rejected(check));
    routes.erase(Base+L"/releases/latest");
    TEST(rejected(check));
    puts("PASS offline updates: exact commit, legacy digest, four assets, stable, preview, missed fixes, branch containment, malformed tags, stale refs, digest and missing releases");
}
