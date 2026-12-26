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
        auto duplicate = active.At(L"rules").array.front();
        active[L"rules"].array.push_back(duplicate);
        REQUIRE(rejected([&] { Grants(active); }));
    }
    const auto embedded = setup::chatroute::Asset(110,false);
    REQUIRE(Sha256(embedded) == SourceSnapshotSha256 && github::ApprovedRules(embedded+" ").empty());
    const auto approved = github::ApprovedRules(embedded);
    REQUIRE(approved.size() == ParseJson(embedded).At(L"catalog").At(L"sources").array.size());
    REQUIRE(rejected([] { github::Document("{\"id\":1,\"id\":2}"); }));
    REQUIRE(rejected([] { github::Document("\xef\xbb\xbf{}"); }));
    REQUIRE(rejected([] { github::Document(std::string(60001,' ')); }));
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
    for (auto path : {L"CON.dll", L"aux/x.dll", L"SDK/windivert.DLL",L"../test",L"file:stream",L"sdk",
        L"ChatRoute.exe", L"Companion.ui.json", L"file~1.dll", L"bad\\name"}) {
        auto bad = source;
        bad[L"dependencies"].array.emplace_back(path);
        REQUIRE(rejected([&] { github::LoadRules(directory(bad)); }));
    }
    const auto candidate = [&](const Catalog& pins, const github::Rules& sources) {
        ProgramList programs;
        std::vector<std::wstring> targets;
        ListRegistered(root,programs,targets,isolated,pins,id,sources);
        const auto& row = programs.entries.array.at(0);
        return row.Has(L"candidate") ? row.At(L"candidate").String() : std::wstring{};
    };
    auto catalog = EmbeddedCatalog();
    catalog.programs[id].erase(version);
    const auto key = candidate(catalog,rules);
    REQUIRE(Hex(key,64));
    // A revoked rule may be absent. While present, the shipped policy must accept the actual
    // installer manifest and match the publisher, asset mapping and complete dependency set.
    if (const auto it = approved.find(id); it != approved.end()) {
        const auto& pinned = it->second;
        REQUIRE(github::Id(pinned.At(L"repositoryId")) == 1416917976);
        REQUIRE(github::Id(pinned.At(L"ownerId")) == 168217836);
        REQUIRE(WriteJson(pinned.At(L"release")) == WriteJson(source.At(L"release")));
        REQUIRE(WriteJson(pinned.At(L"dependencies")) == WriteJson(source.At(L"dependencies")));
        REQUIRE(candidate(catalog,approved) == key);
    }
    REQUIRE(candidate({},rules).empty());
    auto collision = catalog;
    collision.programs[id][version] = build;
    collision.programs[id][version][L"entrySha256"] = Json(std::wstring(64,L'a'));
    REQUIRE(candidate(collision,rules).empty());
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
        auto get = [&](const std::wstring& path, github::Format format) {
            if (fault == L"timeout") throw automation::Invalid("timeout");
            if (path == base) {
                if (++repos == 2 && fault == L"transfer") repo[L"id"] = Json::Number(888);
                return WriteJson(repo);
            }
            if (path == base + L"/releases/latest") {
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
            if (path == hub) return WriteJson(official);
            if (path == hub + L"/contents/github-sources.json?ref=main" && format == github::Format::Catalog) {
                if (fault == L"revoked") return std::string(R"({"schemaVersion":1,"sources":[]})");
                if (fault == L"local") Put(package,original.substr(0,original.size()-1)+" ");
                return WriteJson(directory(rule));
            }
            throw std::runtime_error("unexpected endpoint");
        };
        const auto sources = github::LoadRules(directory(rule));
        bool saved = false;
        const auto save = [&](const auto&,const Json& value) { history = value; saved = true; };
        const auto row = VerifySource(root,isolated,catalog,sources,id,key,get,save);
        return saved && Hex(row.At(L"sourceProof").String(),64) && repos == 2 && releases == 2 &&
            refs == 2 && annotated == (assets ? 0 : 1) && downloads == (assets ? 0 : 1);
    };
    REQUIRE(test(L""));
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
