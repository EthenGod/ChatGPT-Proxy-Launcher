// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// This harness injects both transport and persistent storage. No real requests, programs or HKCU writes.
static int CheckSources(const std::wstring& root, const std::wstring& isolated, const std::wstring& package,
    const Json& build, const std::string& fixture) {
    using namespace setup::programs;
    using automation::ParseJson;
    using automation::WriteJson;
    const auto rejected = [](auto fn) {
        try { fn(); } catch (const automation::Invalid&) { return true; }
        return false;
    };
    {
        const auto bytes = setup::chatroute::Asset(111,false);
        REQUIRE(Sha256(bytes) == SettingsSnapshotSha256);
        const auto doc=ParseJson(setup::chatroute::Asset(112,false));
        const auto grants = Grants(doc);
        auto pin = ParseJson(R"({"id":"org.example.utility","version":"1.0.0"})");
        pin[L"manifestSha256"]=Json(std::wstring(64,L'a'));
        const auto permitted=ParseJson(R"({"settings":{"mode":"a"}})");
        REQUIRE(AllowedSettings(permitted,pin,false,grants));
        REQUIRE(!AllowedSettings(permitted,pin,false,{}));
        REQUIRE(!AllowedSettings(ParseJson(R"({"settings":{"other":true}})"),pin,false,grants));
        REQUIRE(rejected([&] { AllowedSettings(ParseJson(R"({"arguments":["fake"]})"),pin,false,grants); }));
        pin[L"manifestSha256"]=Json(std::wstring(64,L'b'));
        REQUIRE(!AllowedSettings(permitted,pin,false,grants));
        auto active=doc;
        active[L"rules"].array[0][L"scope"]=Json(L"github");
        pin[L"launchPolicySha256"]=Json(std::wstring(64,L'a'));
        pin[L"minimumVersion"]=Json(L"1.0.0");
        REQUIRE(AllowedSettings(permitted,pin,true,Grants(active)) && !AllowedSettings(permitted,pin,true,grants));
        int reads = 0;
        auto directory = [&](const std::wstring& path, github::Format type) {
            github::Check(type == github::Format::Catalog && path == github::CatalogPath(L"settings-rules.json"));
            ++reads;
            return WriteJson(active);
        };
        github::Reads<decltype(directory)> batch(directory);
        github::Release previous;
        previous.grants = batch.LiveSettings();
        REQUIRE(batch.LiveSettings() == previous.grants && reads == 1 && batch.StillAllowed(pin,previous));
        auto duplicate = active.At(L"rules").array.front();
        active[L"rules"].array.push_back(duplicate);
        REQUIRE(rejected([&] { Grants(active); }));
        batch.NextPhase();
        REQUIRE(rejected([&] { batch.LiveSettings(); }) && !batch.StillAllowed(pin,previous));
        REQUIRE(rejected([&] { batch.LiveSettings(); }) && reads == 2);
    }
    const auto embedded = setup::chatroute::Asset(110,false);
    REQUIRE(Sha256(embedded) == SourceSnapshotSha256 && github::ApprovedRules(embedded+" ").empty());
    const auto approved = github::ApprovedRules(embedded);
    REQUIRE(approved.size() == ParseJson(embedded).At(L"catalog").At(L"sources").array.size());
    REQUIRE(rejected([] { github::Document("{\"id\":1,\"id\":2}"); }));
    REQUIRE(rejected([] { github::Document("\xef\xbb\xbf{}"); }));
    REQUIRE(rejected([] { github::Document(std::string(60001,' ')); }));
    REQUIRE(github::LoopbackProxy(L"http://127.0.0.1:8080",false) == L"127.0.0.1:8080");
    REQUIRE(github::LoopbackProxy(L"http://[::1]:65535/",false) == L"[::1]:65535");
    REQUIRE(github::LoopbackProxy(L"http://127.0.0.1:8080",true).empty());
    for (auto proxy : {L"", L"https://127.0.0.1:8080", L"socks5://127.0.0.1:80", L"http://user@127.0.0.1:80",
        L"http://127.0.0.1:80@other", L"http://127.0.0.1:0", L"http://127.0.0.1:65536", L"http://[::1]:+1",
        L"http://127.0.0.1:80/a", L"http://127.0.0.1:80;other:443", L"http://127.0.0.1.example:8080",
        L"http://192.0.2.1:8080", L"http://localhost:80", L"http://127.0.0.1:01", L"http://[::1]:80?x=1"})
        REQUIRE(github::LoopbackProxy(proxy,false).empty());
    REQUIRE(github::RedirectPath(L"https://release-assets.githubusercontent.com/file?a=1") == L"/file?a=1");
    for (auto redirect : {L"http://release-assets.githubusercontent.com/x",L"https://evil.com/x",
        L"https://release-assets.githubusercontent.com.evil.com/x", L"https://release-assets.githubusercontent.com@evil.com/x",
        L"https://release-assets.githubusercontent.com//evil.com", L"https://release-assets.githubusercontent.com/\\evil.com"})
        REQUIRE(rejected([&] { github::RedirectPath(redirect); }));

    const auto& id = build.At(L"id").String();
    const auto& version = build.At(L"version").String();
    auto source = ParseJson(R"({"type":"github","repository":"EthenGod/ChatGPT-Proxy-Launcher","repositoryId":42,
        "ownerId":123,"developer":"EthenGod","dependencies":["sdk/WinDivert.dll"],
        "release":{"method":"manifest","asset":"chatroute.build.json"}})");
    for (auto key : {L"id",L"name",L"entry"}) source[key] = build.At(key);
    source[L"minimumVersion"] = Json(version);
    source[L"launchPolicySha256"] = build.At(L"manifestSha256");
    const auto directory = [](const Json& rule) {
        auto doc = ParseJson(R"({"schemaVersion":1,"sources":[]})");
        doc[L"sources"].array.push_back(rule);
        return doc;
    };
    const auto rules = github::LoadRules(directory(source));
    const auto projectBytes = setup::chatroute::Asset(117,false);
    REQUIRE(Sha256(projectBytes) == ProjectSnapshotSha256);
    REQUIRE(github::ApprovedRules(projectBytes, ProjectSnapshotSha256).size() == github::EmbeddedProjects().size());
    REQUIRE(github::ApprovedRules(embedded, ProjectSnapshotSha256).empty());
    for (auto path : {L"CON.dll", L"aux/x.dll", L"SDK/windivert.DLL",L"../test",L"file:stream",L"sdk",
        L"ChatRoute.exe", L"Companion.ui.json", L"file~1.dll", L"bad\\name"}) {
        auto bad = source;
        bad[L"dependencies"].array.emplace_back(path);
        REQUIRE(rejected([&] { github::LoadRules(directory(bad)); }));
    }
    const auto candidate = [&](const Catalog& pins, const github::Rules& sources, const github::Rules& projects = {}) {
        ProgramList programs;
        std::vector<std::wstring> targets;
        ListRegistered(root,programs,targets,isolated,pins,id,sources,nullptr,projects);
        const auto& row = programs.entries.array.at(0);
        return row.Has(L"candidate") ? row.At(L"candidate").String() : std::wstring{};
    };
    auto catalog = EmbeddedCatalog();
    catalog.programs[id].erase(version);
    const auto key = candidate(catalog,rules);
    REQUIRE(Hex(key,64));
    // The reviewed 0.4.0 policy must not authorize the v2 manifest.
    if (const auto it = approved.find(id); it != approved.end()) {
        const auto& pinned = it->second;
        REQUIRE(github::Id(pinned.At(L"repositoryId")) == 1416917976);
        REQUIRE(github::Id(pinned.At(L"ownerId")) == 168217836);
        REQUIRE(WriteJson(pinned.At(L"release")) == WriteJson(source.At(L"release")));
        REQUIRE(WriteJson(pinned.At(L"dependencies")) == WriteJson(source.At(L"dependencies")));
        if (pinned.At(L"minimumVersion").String()==L"0.4.0") REQUIRE(candidate(catalog,approved).empty());
        else REQUIRE(candidate(catalog,approved)==key);
    }
    REQUIRE(candidate({},rules).empty());
    auto unpinned = catalog;
    unpinned.programs.clear();
    REQUIRE(candidate(unpinned,rules).empty());
    REQUIRE(candidate(unpinned,rules,rules) == key);
    auto different = source;
    different[L"id"] = Json(L"org.example.other");
    REQUIRE(!github::TrustedProject(rules,different));
    different = source;
    different[L"ownerId"] = Json::Number(321);
    REQUIRE(candidate(unpinned,rules,github::LoadRules(directory(different))).empty());
    auto collision = catalog;
    collision.programs[id][version] = build;
    collision.programs[id][version][L"entrySha256"] = Json(std::wstring(64,L'a'));
    REQUIRE(candidate(collision,rules).empty() && candidate(collision,rules,rules).empty());
    for (auto field : {L"developer",L"repository",L"minimumVersion",L"launchPolicySha256"}) {
        auto bad = source;
        bad[field] = Json(field == std::wstring_view(L"minimumVersion") ? L"99.0.0" :
            field == std::wstring_view(L"repository") ? L"Example/Test" : std::wstring(64,L'a'));
        REQUIRE(candidate(catalog,github::LoadRules(directory(bad))).empty());
    }

    const std::wstring base = L"/repos/EthenGod/ChatGPT-Proxy-Launcher", hub = L"/repos/EthenGod/ChatGPT-Launcher-Verified-Programs";
    const auto repository = ParseJson(R"({"full_name":"EthenGod/ChatGPT-Proxy-Launcher","id":42,"owner":{"id":123},
        "private":false,"disabled":false,"archived":false})");
    auto official = repository;
    official[L"full_name"] = Json(hub.substr(7));
    official[L"id"] = Json::Number(1506028113);
    official[L"owner"][L"id"] = Json::Number(168217836);
    const auto sha = std::wstring(40,L'c');
    auto attachment = build;
    attachment.object.erase(L"name");
    attachment[L"schemaVersion"] = Json::Number(1);
    attachment[L"repositoryId"] = Json::Number(42);
    attachment[L"sourceCommit"] = Json(sha);
    attachment[L"tag"] = Json(L"suite-v5");
    const auto latest = ParseJson(R"({"id":7,"tag_name":"suite-v5","draft":false,"prerelease":false,"immutable":true,
        "url":"https://api.github.com/repos/EthenGod/ChatGPT-Proxy-Launcher/releases/7",
        "published_at":"2026-01-01T00:00:00Z","assets":[]})");
    const auto asset = [](const std::wstring& name, int index, const std::string& bytes) {
        auto info = Json::Object();
        info[L"name"] = Json(name);
        info[L"state"] = Json(L"uploaded");
        info[L"id"] = Json::Number(index);
        info[L"size"] = Json::Number(static_cast<long long>(bytes.size()));
        info[L"digest"] = Json(L"sha256:" + Sha256(bytes));
        return info;
    };
    Json history;
    const auto original = automation::ReadBytes(package);
    auto test = [&](std::wstring_view fault, bool assets = false) {
        auto repo = repository, release = latest, data = attachment, rule = source;
        if (fault == L"upgrade") {
            auto minimum = ParseJson(original);
            NormalizeRoute(minimum);
            rule[L"minimumVersion"] = minimum[L"version"] = Json(L"0.0.1");
            rule[L"launchPolicySha256"] = Json(Sha256(WriteJson(minimum)));
        }
        auto& list = release[L"assets"].array;
        auto tag = L"v" + version;
        if (assets) {
            rule[L"release"] = ParseJson(R"({"method":"assets","tagTemplate":"v{version}","assets":{
                "ChatRoute.exe":"ChatRoute-{version}.exe","companion.json":"companion.json",
                "companion.ui.json":"companion.ui.json","sdk/WinDivert.dll":"WinDivert.dll"}})");
            release[L"tag_name"] = Json(tag);
            list.push_back(asset(L"ChatRoute-"+version+L".exe",8,fixture));
            list.push_back(asset(L"companion.json",9,original));
            list.push_back(asset(L"companion.ui.json",10,setup::chatroute::Asset(108,true)));
            list.push_back(asset(L"WinDivert.dll",11,fixture));
            if (fault == L"template") rule[L"release"][L"assets"][L"sdk/WinDivert.dll"] = Json(L"CHATROUTE-{version}.exe");
            if (fault == L"raw") list[1] = asset(L"companion.json",9,original+" ");
        } else {
            tag = L"suite-v5";
            if (fault == L"commit") data[L"sourceCommit"] = Json(std::wstring(40,L'd'));
            if (fault == L"tag") data[L"tag"] = Json(L"other");
            if (fault == L"dependency") data[L"files"] = Json::Object();
            if (fault == L"bytes") data[L"entrySha256"] = Json(std::wstring(64,L'a'));
            if (fault == L"version") data[L"version"] = Json(L"1.2.3");
            list.push_back(asset(L"chatroute.build.json",8,WriteJson(data)));
        }
        if (fault == L"owner") repo[L"owner"][L"id"] = Json::Number(1);
        if (fault == L"private") repo[L"private"] = Json(true);
        if (fault == L"mutable") release[L"immutable"] = Json(false);
        if (fault == L"draft") release[L"draft"] = Json(true);
        if (fault == L"pre") release[L"prerelease"] = Json(true);
        if (fault == L"digest") list.front()[L"digest"] = Json(L"sha256:abc");
        if (fault == L"size") list.front()[L"size"] = Json::Number(1);
        if (fault == L"state") list.front()[L"state"] = Json(L"starter");
        if (fault == L"duplicate") list.push_back(list.front());
        int repos = 0, releases = 0, downloads = 0, refs = 0, annotated = 0;
        std::atomic<int> requests{0};
        auto newer = latest, nextBuild = attachment;
        newer[L"id"] = Json::Number(10);
        newer[L"url"] = Json(L"https://api.github.com" + base + L"/releases/10");
        newer[L"tag_name"] = nextBuild[L"tag"] = Json(L"suite-v6");
        nextBuild[L"version"] = Json(L"2.0.1");
        newer[L"assets"].array.push_back(asset(L"chatroute.build.json",18,WriteJson(nextBuild)));
        bool revoke = false;
        const bool project = fault == L"project" || fault == L"project-revoked";
        const bool prior = fault == L"prior";
        const bool shared = fault == L"shared";
        auto companion = rule, otherBuild = data;
        const std::wstring otherId = L"org.example.other";
        const auto registry = setup::Join(root,automation::contract::RegistryFolder);
        const auto otherPath = setup::Join(registry,otherId+L".json");
        auto live = directory(rule);
        std::string registration;
        if (shared) {
            const auto folder = setup::Join(isolated,L"second-component");
            github::Check(CreateDirectoryW(folder.c_str(),nullptr) != FALSE);
            auto definition = ParseJson(original);
            auto display = ParseJson(setup::chatroute::Asset(108,true));
            auto record = ParseJson(automation::ReadBytes(setup::Join(registry,id+L".json")));
            companion[L"id"] = otherBuild[L"id"] = definition[L"id"] = display[L"id"] = record[L"id"] = Json(otherId);
            companion[L"release"][L"asset"] = Json(L"other.build.json");
            companion[L"dependencies"] = Json::Array();
            otherBuild[L"files"] = Json::Object();
            companion[L"launchPolicySha256"] = otherBuild[L"manifestSha256"] = Json(Sha256(WriteJson(definition)));
            otherBuild[L"displaySha256"] = Json(Sha256(WriteJson(display)));
            Put(setup::Join(folder,L"companion.json"),WriteJson(definition));
            Put(setup::Join(folder,L"companion.ui.json"),WriteJson(display));
            Put(setup::Join(folder,L"ChatRoute.exe"),fixture);
            record[L"manifestPath"] = Json(setup::Join(folder,L"companion.json"));
            registration = WriteJson(record);
            Put(otherPath,registration);
            list.push_back(asset(L"other.build.json",19,WriteJson(otherBuild)));
            live[L"sources"].array.push_back(companion);
        }
        auto get = [&](const std::wstring& path, github::Format format) {
            ++requests;
            if (fault == L"bench") std::this_thread::sleep_for(std::chrono::milliseconds(10));
            if (fault == L"timeout") throw automation::Invalid("timeout");
            if (path == base) {
                if (++repos == 2 && fault == L"transfer") repo[L"id"] = Json::Number(888);
                return WriteJson(repo);
            }
            if (path == base + L"/releases?per_page=6&page=1") {
                auto page = Json::Array();
                if (prior) page.array = {newer,release};
                return WriteJson(page);
            }
            if (prior && path == base + L"/releases/latest") { ++releases; return WriteJson(newer); }
            if (prior && path == base + L"/releases/assets/18") return WriteJson(nextBuild);
            if (path == base + L"/releases/7" ||
                path == base + (assets ? L"/releases/tags/" + tag : L"/releases/latest")) {
                if (++releases == 2 && fault == L"race") list.front()[L"id"] = Json::Number(999);
                return WriteJson(release);
            }
            if (path == base + L"/git/ref/tags/" + tag || path == base + L"/git/tags/" + sha) {
                const bool nested = path == base + L"/git/tags/" + sha;
                auto ref = Json::Object();
                ref[L"ref"] = Json(L"refs/tags/"+tag);
                ref[L"sha"] = Json(sha);
                ref[L"object"] = Json::Object();
                if (nested) ++annotated;
                else ++refs;
                ref[L"object"][L"type"] = Json(assets || (nested && fault != L"cycle") ? L"commit" : L"tag");
                ref[L"object"][L"sha"] = Json(refs == 2 && fault == L"retag" ? std::wstring(40,L'e') : sha);
                return WriteJson(ref);
            }
            if (path == base + L"/releases/assets/8" && format == github::Format::Manifest) {
                ++downloads;
                return WriteJson(data) + (fault == L"body" ? " " : "");
            }
            if (shared && path == base + L"/releases/assets/19") return WriteJson(otherBuild);
            if (path == hub) return WriteJson(official);
            if (path == hub + L"/contents/trusted-projects.json?ref=main" && format == github::Format::Catalog) {
                if (fault == L"project-revoked") return std::string(R"({"schemaVersion":1,"sources":[]})");
                return WriteJson(directory(shared ? companion : rule));
            }
            if (path == hub + L"/contents/github-sources.json?ref=main" && format == github::Format::Catalog) {
                if (revoke || fault == L"revoked") return std::string(R"({"schemaVersion":1,"sources":[]})");
                if (fault == L"local") Put(package,original.substr(0,original.size()-1)+" ");
                return WriteJson(live);
            }
            throw std::runtime_error("unexpected endpoint");
        };
        const auto sources = github::LoadRules(directory(rule));
        bool saved = false;
        const auto save = [&](const auto&,const Json& value) { history = value; saved = true; };
        if (fault == L"bench" || fault == L"warm") {
            github::Recent cache;
            auto run = [&](bool fresh = false) {
                github::SourceChecks items;
                items.try_emplace(id,key);
                saved = false;
                return VerifySources(root,isolated,catalog,sources,{},std::move(items),get,save,&cache,fresh);
            };
            for (int i = 0; i < 6; ++i) {
                requests = 0;
                const auto start = std::chrono::steady_clock::now();
                auto rows = run();
                if (fault == L"bench") printf("TRUST %d calls=%d %.2f ms\n",i,requests.load(),
                    std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count());
                if (!saved || rows.array.size() != 1 || requests != (i ? 0 : 10) ||
                    rows.array.front().At(L"verificationKind").String() != L"source") return false;
            }
            if (fault == L"bench") return true;
            const auto exe = setup::Join(automation::ParentPath(package),build.At(L"entry").String());
            auto changed = fixture;
            changed.back() ^= 1;
            Put(exe,changed);
            const auto stale = run();
            Put(exe,fixture);
            if (!stale.array.empty() || saved || requests || run().array.empty() || !requests) return false;
            revoke = true;
            if (!run(true).array.empty() || saved || !run().array.empty()) return false;
            return true;
        }
        if (shared) {
            const auto both = github::LoadRules(live);
            const auto trusted = github::LoadRules(directory(companion));
            ProgramList programs;
            std::vector<std::wstring> targets;
            ListRegistered(root,programs,targets,isolated,catalog,{},both,nullptr,trusted);
            github::SourceChecks group;
            for (const auto& item : programs.entries.array)
                group.try_emplace(item.At(L"id").String(),item.At(L"candidate").String());
            github::Recent cache;
            const auto rows = VerifySources(root,isolated,catalog,both,trusted,group,get,save,&cache);
            if (rows.array.size() != 2 || requests != 12 || repos != 2 || refs != 2) return false;
            for (const auto& item : rows.array) {
                const bool isOther = item.At(L"id").String() == otherId;
                if (item.At(L"verificationKind").String() != (isOther ? L"project" : L"source") ||
                    item.object.size() != 6 || item.Has(L"display")) return false;
            }
            printf("TRUST same repo, 2 components, distinct grants: %d calls\n",requests.load());
            // A link always goes online. Returning from the browser must not cost a third batch.
            requests = 0;
            const auto link = VerifySource(root,isolated,catalog,both,id,key,get,save,trusted,&cache);
            if (requests != 10 || !link.At(L"display").Has(L"projectUrl")) return false;
            requests = 0;
            auto again = VerifySources(root,isolated,catalog,both,trusted,group,get,save,&cache);
            if (requests || again.array.size() != 2) return false;
            revoke = true;
            if (!rejected([&]{ VerifySource(root,isolated,catalog,both,id,key,get,save,trusted,&cache); })) return false;
            if (!requests) return false;
            requests = 0;
            if (!VerifySources(root,isolated,catalog,both,trusted,group,get,save,&cache).array.empty()) return false;
            automation::RemoveUnchangedFile(otherPath,registration);
            return requests > 0;
        }
        const auto row = VerifySource(root,isolated,project ? unpinned : catalog,sources,id,key,get,save,
            project ? sources : github::Rules{});
        if (row.At(L"verificationKind").String() != (project ? L"project" : L"source")) return false;
        if (project && row.At(L"sourceProof").String() == github::Hash(history)) return false;
        return saved && Hex(row.At(L"sourceProof").String(),64) && repos == 2 && releases == 2 &&
            refs == 2 && annotated == (assets ? 0 : 1) && downloads == (assets ? 0 : 1);
    };
    REQUIRE(test(L"bench") && test(L"warm") && test(L"shared"));
    REQUIRE(test(L"prior") && test(L"upgrade"));
    REQUIRE(test(L""));
    const auto previous = history;
    REQUIRE(test(L"project") && github::Advances(previous,history));
    {
        github::Recent cache;
        const auto group = [&] {
            github::SourceChecks items;
            items.try_emplace(id,key);
            return items;
        };
        auto warm = group();
        auto& match = warm.at(id);
        match.since = 20;
        match.release = std::make_shared<github::Release>();
        match.release->history = previous;
        auto empty = group();
        auto token = cache.Begin(empty,rules,{},false,20);
        REQUIRE(cache.Finish(token,github::SourceChecks(warm)));
        auto hit = group();
        token = cache.Begin(hit,rules,{},false,20+github::ReuseMs-1);
        REQUIRE(hit.at(id).cached && cache.Finish(token,std::move(hit)));
        auto expired = group();
        token = cache.Begin(expired,rules,{},false,20+github::ReuseMs);
        REQUIRE(!expired.at(id).cached && cache.Finish(token,github::SourceChecks(warm)));
        auto revised = group();
        token = cache.Begin(revised,rules,rules,false,30);
        REQUIRE(!revised.at(id).cached);
        auto link = group();
        cache.Begin(link,rules,{},true,31);
        REQUIRE(!cache.Finish(token,std::move(warm)));
    }
    REQUIRE(rejected([&] { test(L"project-revoked"); }));
    REQUIRE(github::Advances(history,history));
    auto next = history;
    next[L"release"] = Json::Number(9);
    next[L"tag"] = Json(L"suite-v6");
    next[L"published"] = Json(L"2026-02-01T00:00:00Z");
    REQUIRE(github::Advances(history,next) && !github::Advances(next,history));
    next[L"rule"] = Json(std::wstring(64,L'2'));
    REQUIRE(!github::Advances(history,next));
    next[L"version"] = Json(L"98.1.2");
    REQUIRE(github::Advances(history,next));
    next[L"version"] = history.At(L"version");
    next[L"rule"] = history.At(L"rule");
    next[L"component"] = Json(std::wstring(64,L'1'));
    REQUIRE(!github::Advances(history,next));
    next[L"version"] = Json(L"0.0.1");
    REQUIRE(!github::Advances(history,next));
    for (auto fault : {L"owner",L"private",L"mutable",L"draft",L"pre",L"commit",L"tag",L"cycle",L"dependency",
        L"bytes",L"version",L"body",L"digest",L"size",L"state",L"duplicate",L"revoked",L"timeout",L"race",L"retag",L"transfer"})
        REQUIRE(rejected([&] { test(fault); }));
    REQUIRE(test(L"",true));
    for (auto fault : {L"raw",L"template",L"size",L"state",L"digest",L"local",L"retag"})
        REQUIRE(rejected([&] { test(fault,true); }));
    Put(package,original);
    puts("PASS pinned GitHub rules, immutable manifest and assets, rollback, revocation, local and upstream changes (offline)");
    return 0;
}
