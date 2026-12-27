// SPDX-License-Identifier: GPL-3.0-only
#include "MemoryFault.h"
#include "../src/UpdateRuntime.h"
#include "../src/UpdateRepair.h"
#include <cstdio>
#include <chrono>

#define TEST(x) do { if (!(x)) { printf("FAIL updates line %d: %s\n",__LINE__,#x); return 1; } } while (0)
namespace {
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
