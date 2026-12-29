// SPDX-License-Identifier: GPL-3.0-only
#include "../src/SetupCommandLine.h"
#include "../src/DeploymentDiscovery.h"
#include "../src/CompanionManifest.h"
#include <objbase.h>
#include <stdio.h>
#include <thread>
#include <atomic>
#include <climits>
#define REQUIRE(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); return 20; } } while (0)
using namespace automation;
using namespace setup;
static unsigned startupCalls = 0;
static StartupReport Disable() { ++startupCalls; StartupReport r; r.packagedTask = true; r.packagedTasks = 1; r.packagedDisabled = 1; return r; }
static StartupReport DisableThrows() { throw Invalid("simulated-post-action-error"); }
static bool Rejected(const std::string& text) { try { ParseJson(text); return false; } catch (const Invalid&) { return true; } }
static void Write(const std::wstring& path, const std::string& bytes, bool replace = false) {
    Handle f(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, replace ? CREATE_ALWAYS : CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!f) throw IoError(GetLastError()); WriteBytes(f.value, bytes);
}
static int ManifestInputs(const std::wstring& root) {
    const std::wstring directory(L"C:\\d\0e",6), leaf(L"a\0b",3);
    REQUIRE(chain::Join(directory,leaf)==directory+L"\\"+leaf);
    REQUIRE(chain::Join(std::wstring_view(L"C:\\extra",3),std::wstring_view(L"abc.txt",3))==L"C:\\abc");
    REQUIRE(chain::Join(L"C:\\base",L"")==L"C:\\base\\");
    try { (void)chain::Join(L"",leaf); REQUIRE(false); } catch (const Invalid&) {}
    const auto registry=Join(root,contract::RegistryFolder), manifest=Join(root,L"addon.json");
    REQUIRE(CreateDirectoryW(root.c_str(),nullptr) && CreateDirectoryW(registry.c_str(),nullptr));
    Write(Join(root,L"Addon.exe"),"fixture");
    auto doc=ParseJson(R"({"schemaVersion":1,"id":"org.example.input","name":"Test","version":"1.0.0",
        "entry":{"runtime":"exe","path":"Addon.exe","arguments":["default argument"]},
        "requires":["ready-file-v1"],"readiness":{"mode":"signal"},"config":{"original":true}})");
    const auto id=doc.At(L"id").String(), path=Join(registry,id+L".json");
    auto record=ParseJson(R"({"schemaVersion":1,"managedBy":"ChatGPTProxyLauncher",
        "overrides":{"arguments":["","中文 \"引号\""],"config":{"nested":{"items":[null,2,true]}}}})");
    record[L"id"]=Json(id);
    record[L"manifestPath"]=Json(manifest);
    auto& overrides=record[L"overrides"];
    overrides[L"arguments"].array.emplace_back(std::wstring(contract::ArgumentChars,L'x'));
    overrides[L"config"][L"padding"]=Json(std::wstring(24000,L'p'));
    const auto source=WriteJson(doc), registration=WriteJson(record);
    Write(manifest,source);
    Write(path,registration);
    const auto matches=[&](const chain::Entry& entry) {
        return SameJson(entry.config,overrides.At(L"config")) && entry.arguments.size()==3 &&
            entry.arguments[0].empty() && entry.arguments[1]==L"中文 \"引号\"" &&
            entry.arguments[2]==overrides.At(L"arguments").array[2].String();
    };
    chain::ValidateOverrides(overrides);
    REQUIRE(matches(chain::ParseManifest(manifest,doc,overrides,nullptr)));
    REQUIRE(matches(chain::ReadRegisteredEntry(id,manifest,overrides)));
    REQUIRE(WriteJson(doc)==source && WriteJson(record)==registration);
    auto checkFailure=[&](const wchar_t* key, const char* raw, const char* code) {
        auto invalid=doc;
        invalid[key]=ParseJson(raw);
        try { (void)chain::ParseManifest(manifest,invalid,overrides,nullptr); }
        catch (const Invalid& ex) { return std::string_view(ex.what())==code; }
        return false;
    };
    REQUIRE(checkFailure(L"requires",R"(["ready-file-v1","ready-file-v1"])","duplicate-capability"));
    REQUIRE(checkFailure(L"requires","[]","missing-ready-capability"));
    REQUIRE(checkFailure(L"dependsOn",R"([{"id":"org.example.dep"},{"id":"org.example.dep"}])","invalid-dependency-id"));
    REQUIRE(checkFailure(L"readiness",R"({"mode":"exit-code","successExitCodes":[1,0,1]})","duplicate-exit-code"));
    auto form=doc;
    form[L"schemaVersion"]=Json::Number(2);
    form[L"priority"]=Json(L"normal");
    form[L"settings"]=ParseJson(R"([
        {"key":"mode","type":"select","label":"Mode","apply":"next","default":"off",
         "choices":[{"value":"off","label":"Off"},{"value":"on","label":"On"}]},
        {"key":"value","type":"text","label":"Value","apply":"next","default":"default argument",
         "argument":0,"when":{"key":"mode","equals":"on"}}
    ])");
    auto selected=ParseJson(R"({"settings":{"mode":"on","value":"new argument"}})");
    auto read=[&] { return chain::ParseManifest(manifest,form,selected,nullptr); };
    auto rejected=[&] { try { read(); } catch (const Invalid&) { return true; } return false; };
    REQUIRE(read().arguments.at(0)==L"new argument");
    selected[L"settings"][L"mode"]=Json(L"off");
    REQUIRE(read().arguments.at(0)==L"default argument");
    selected[L"settings"][L"value"]=Json(L"--unsafe");
    REQUIRE(rejected()); // Hidden values still undergo argument validation.
    selected[L"settings"].object.erase(L"value");
    selected[L"settings"][L"mode"]=Json(L"unknown");
    REQUIRE(rejected());
    selected=Json::Object();
    form[L"settings"].array[1][L"when"][L"equals"]=Json(L"unknown");
    REQUIRE(rejected());
    form[L"settings"].array[1][L"when"][L"equals"]=Json(L"off");
    form[L"settings"].array[0][L"choices"].array[1][L"value"]=Json(L"off");
    REQUIRE(rejected());
    for (auto mode : {chain::RegistrationJson::Keep,chain::RegistrationJson::Discard}) {
        chain::ManifestSnapshots snapshots;
        auto& snapshot=snapshots[id];
        auto rows=chain::ReadRegistry(root,mode,nullptr,&snapshots);
        REQUIRE(rows.size()==1 && rows[0].error.empty() && matches(rows[0].entry));
        rows[0].entry.config[L"padding"]=Json(L"edited");
        rows[0].entry.arguments.clear();
        REQUIRE(snapshot.bytes==source && SameJson(snapshot.document,doc));
        REQUIRE(mode==chain::RegistrationJson::Keep ? SameJson(rows[0].json,record) : rows[0].json.type==Json::Type::Null);
    }
    std::string original;
    auto rows=chain::ReadRegistryForEdit(root,L"org.example.other",original);
    // Other entries are validated for dependency and path conflicts. Only
    // dispatch, verification and editing the entry itself need its payload.
    REQUIRE(original.empty() && rows.size()==1 && rows[0].error.empty() && rows[0].json.type==Json::Type::Null);
    const auto metadata=[&](const chain::Entry& e) {
        return e.enabled && e.id==id && e.version==L"1.0.0" && SamePath(e.manifestPath,manifest) &&
            SamePath(e.target,Join(root,L"Addon.exe")) && e.arguments.empty() && e.config.object.empty();
    };
    REQUIRE(metadata(rows[0].entry));
    rows=chain::ReadRegistryForEdit(root,id,original);
    REQUIRE(original==registration && rows.size()==1 && SameJson(rows[0].json,record));
    REQUIRE(metadata(chain::ReadRegistrationCandidate(id,manifest,rows[0].json.At(L"overrides"))));
    REQUIRE(matches(chain::ReadRegisteredEntry(id,manifest,rows[0].json.At(L"overrides"))));
    REQUIRE(SameJson(rows[0].json,record));
    // A malformed default must still fail even if all arguments would be replaced.
    doc[L"entry"][L"arguments"].array.emplace_back(false);
    Write(manifest,WriteJson(doc),true);
    rows=chain::ReadRegistry(root,chain::RegistrationJson::Discard);
    REQUIRE(rows.size()==1 && rows[0].error==L"invalid-string");
    rows=chain::ReadRegistryForEdit(root,L"org.example.other",original);
    REQUIRE(original.empty() && rows.size()==1 && rows[0].error==L"invalid-string");
    overrides[L"enabled"]=Json(false);
    Write(path,WriteJson(record),true);
    rows=chain::ReadRegistry(root,chain::RegistrationJson::Discard);
    REQUIRE(rows.size()==1 && rows[0].error.empty() && !rows[0].entry.enabled && matches(rows[0].entry));
    puts("PASS manifest overrides, retained registration, locked snapshots, edit ownership and disabled entries");
    return 0;
}
int wmain(int argc, wchar_t** argv) {
    if (argc != 4) return 2;
    REQUIRE(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)));
    try {
        REQUIRE(Rejected("{\"x\":1,\"x\":2}"));
        REQUIRE(Rejected("{\"x\":1,\"\\u0078\":2}"));
        REQUIRE(Rejected("{\"x\":\"\\uD800\"}"));
        REQUIRE(Rejected("{\"x\":\"\\u0000\"}"));
        REQUIRE(Rejected("\"prefix\\uD800suffix\"") && Rejected("\"中文\\uDC00\""));
        REQUIRE(Rejected("\"text\tend\"") && Rejected("\"unfinished") && Rejected("\"tail\\"));
        REQUIRE(Rejected("{\"x\":1,}")); REQUIRE(Rejected("[1,]")); REQUIRE(Rejected("01")); REQUIRE(Rejected("1e"));
        REQUIRE(Rejected(std::string("\xff\xff", 2)));
        REQUIRE(Rejected(std::string(30, '[') + "0" + std::string(30, ']')));
        REQUIRE(WriteJson(ParseJson("{\"z\":[true,null,\"\\u4e2d\\u6587\",\"\\ud83d\\ude00\"]}")) == "{\"z\":[true,null,\"中文\",\"😀\"]}\n");
        const std::string framed = R"(prefix["a\"b\\c\/d","\b\f\n\r\t","😀\u4e2d"]suffix)";
        const auto slice = std::string_view(framed).substr(6, framed.size() - 12);
        const std::string expected = R"(["a\"b\\c/d","\u0008\u000c\u000a\u000d\u0009","😀中"])" "\n";
        REQUIRE(WriteJson(ParseJson(slice, slice.size())) == expected);
        REQUIRE(ParseJson("-0").Integer(0, 0) == 0);
        REQUIRE(ParseJson("9223372036854775807").Integer(0, LLONG_MAX) == LLONG_MAX);
        REQUIRE(ParseJson("-9223372036854775808").Integer(LLONG_MIN, -1) == LLONG_MIN);
        REQUIRE(ParseJson("-9.223372036854775808e18").Integer(LLONG_MIN, LLONG_MIN) == LLONG_MIN);
        const auto outOfRange=[](const char* input, long long lo, long long hi) {
            try { ParseJson(input).Integer(lo, hi); } catch (const Invalid&) { return true; }
            return false;
        };
        for (const auto* input : {"9223372036854775808","-9223372036854775809","9999999999999999999",
                                  "18446744073709551616","1e19","-9223372036854775809.0"})
            REQUIRE(outOfRange(input, LLONG_MIN, LLONG_MAX));
        REQUIRE(outOfRange("-1",0,1) && outOfRange("0",1,2) && outOfRange("-0",-2,-1));
        REQUIRE(ParseJson("1.0").Integer(1, 1) == 1);
        REQUIRE(ParseJson("1.23e2").Integer(0, 255) == 123);
        bool fractionalRejected = false;
        try { ParseJson("1.00000000000000001").Integer(1, 1); } catch (const Invalid&) { fractionalRejected = true; }
        REQUIRE(fractionalRejected);
        for (const auto path : {L"C:\\COM\u00b9.json", L"C:\\safe\\LPT\u00b2.env", L"C:\\COM\u00b3"}) {
            bool rejected = false; try { FullPath(path); } catch (const Invalid&) { rejected = true; } REQUIRE(rejected);
        }
        REQUIRE(FullPath(L"C:\\COM10.json") == L"C:\\COM10.json");
        const auto root = Join(argv[1], L"automation-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
        REQUIRE(CreateDirectoryW(root.c_str(), nullptr));
        REQUIRE(ManifestInputs(Join(root,L"manifest-inputs"))==0);
        Paths p{Join(root, L"state"), Join(root, L"Startup.lnk"), Join(Join(root, L"state"), L"settings.lnk"), Join(root, L"Desktop.lnk"), Join(root, L".env")};
        const auto bytes = ReadBytes(argv[2], 16 * 1024 * 1024);
        const Payload payload{reinterpret_cast<const BYTE*>(bytes.data()), bytes.size()};
        unsigned resultNumber = 0;
        auto Command = [&](const std::wstring& operation, Json request) {
            AutomationCommand c; c.operation = operation; c.request = request;
            c.resultPath = Join(root, L"result-" + std::to_wstring(++resultNumber) + L".json"); return c;
        };
        // The documented minimum onboarding must preserve defaults and avoid system actions.
        Paths onboarding{Join(root, L"onboarding"), Join(root, L"onboarding-startup.lnk"),
            Join(root, L"onboarding\\settings.lnk"), Join(root, L"onboarding-desktop.lnk"), Join(root, L"onboarding.env")};
        onboarding.legacyStartupLink = Join(root, L"legacy-startup.lnk");
        onboarding.legacyDesktopLink = Join(root, L"legacy-desktop.lnk");
        const auto minimal = ParseJson(ReadBytes(Join(ParentPath(argv[1]), L"docs\\examples\\deploy-minimal-v1.json")));
        auto before = RunAutomation(Command(L"info", Json::Object()), onboarding, payload, Disable, true);
        REQUIRE(before.At(L"exitCode").Integer(0, 255) == 0 && before.At(L"data").At(L"state").String() == L"not-deployed");
        auto preview = RunAutomation(Command(L"plan", minimal), onboarding, payload, Disable, true);
        REQUIRE(preview.At(L"exitCode").Integer(0, 255) == 0 && !preview.At(L"committed").Bool());
        unsigned legacyRemovals = 0;
        for (const auto& change : preview.At(L"data").At(L"changes").array)
            if (change.At(L"path").String() == onboarding.legacyStartupLink || change.At(L"path").String() == onboarding.legacyDesktopLink) {
                REQUIRE(change.At(L"action").String() == L"remove-if-managed"); ++legacyRemovals;
            }
        REQUIRE(legacyRemovals == 2);
        REQUIRE(GetFileAttributesW(onboarding.defaultDirectory.c_str()) == INVALID_FILE_ATTRIBUTES);
        auto installed = RunAutomation(Command(L"deploy", minimal), onboarding, payload, Disable, true);
        REQUIRE(installed.At(L"exitCode").Integer(0, 255) == 0 && installed.At(L"committed").Bool());
        auto confirmed = RunAutomation(Command(L"info", Json::Object()), onboarding, payload, Disable, true);
        REQUIRE(confirmed.At(L"data").At(L"state").String() == L"managed");
        const auto& discovered = confirmed.At(L"data").At(L"discovery");
        REQUIRE(discovered.At(L"setupApiVersions").array[0].Integer(1, MAXDWORD) == 1
            && discovered.At(L"chainProtocolVersions").array[0].Integer(1, MAXDWORD) == 1);
        REQUIRE(GetFileAttributesW(onboarding.startupLink.c_str()) == INVALID_FILE_ATTRIBUTES
            && GetFileAttributesW(onboarding.desktopLink.c_str()) == INVALID_FILE_ATTRIBUTES
            && GetFileAttributesW(onboarding.codexEnvFile.c_str()) == INVALID_FILE_ATTRIBUTES && startupCalls == 0);
        {
            auto v2 = ParseJson(ReadBytes(Join(ParentPath(argv[1]), L"docs\\examples\\companion-v2.json")));
            REQUIRE(CopyFileW(argv[2], Join(root, L"Addon.exe").c_str(), TRUE));
            auto registration = Command(L"companion-register", Json::Object());
            registration.manifestPath = Join(root,L"addon.json");
            Write(registration.manifestPath, WriteJson(v2));
            REQUIRE(RunAutomation(registration, onboarding, payload, Disable, true).At(L"committed").Bool());
            auto oldDiscovery = discovered;
            oldDiscovery[L"capabilities"] = Json::Array();
            Write(Join(onboarding.defaultDirectory, contract::DiscoveryFile), WriteJson(oldDiscovery), true);
            registration.resultPath = Command(L"info",Json::Object()).resultPath;
            REQUIRE(RunAutomation(registration, onboarding, payload, Disable, true).At(L"code").String()==L"launcher-v2-required");
        }
        puts("PASS documented onboarding: not-deployed, read-only plan, minimal deploy, managed discovery and no startup/env changes");
        auto request = ParseJson("{\"schemaVersion\":1,\"settings\":{\"extraArguments\":[\"\",\"中文 a\",\"quote\\\"end\",\"& % !\"]}}");
        auto plan = Command(L"plan", request); auto result = RunAutomation(plan, p, payload, Disable, true);
        REQUIRE(result.At(L"exitCode").Integer(0, 255) == 0);
        REQUIRE(GetFileAttributesW(p.defaultDirectory.c_str()) == INVALID_FILE_ATTRIBUTES);
        REQUIRE(!result.At(L"data").At(L"startup").Bool() && !result.At(L"data").At(L"writesCodexEnv").Bool());
        REQUIRE(startupCalls == 0);
        auto deploy = Command(L"deploy", request); result = RunAutomation(deploy, p, payload, Disable, true);
        REQUIRE(result.At(L"exitCode").Integer(0, 255) == 0 && result.At(L"committed").Bool());
        Loaded loaded; REQUIRE(Load(p, loaded) && loaded.deployed && !loaded.options.startup && !loaded.options.silent);
        Link link; REQUIRE(ReadLink(p.settingsLink, link));
        REQUIRE(link.arguments == ParseJson(ReadBytes(plan.resultPath)).At(L"data").At(L"arguments").String());
        auto info = Command(L"info", Json::Object()); result = RunAutomation(info, p, payload, Disable, true);
        REQUIRE(result.At(L"data").At(L"state").String() == L"managed");
        const auto discoveryPath = Join(p.defaultDirectory, contract::DiscoveryFile);
        const auto validDiscovery = ReadBytes(discoveryPath);
        auto limit = ParseJson(validDiscovery);
        auto& versions = limit[L"chainProtocolVersions"].array;
        auto& names = limit[L"capabilities"].array;
        versions.clear(); names.clear();
        for (unsigned i = 0; i < contract::Capabilities; ++i) {
            versions.emplace_back(Json::Number(MAXDWORD - i));
            names.emplace_back(L"fixture-capability-" + std::to_wstring(i));
        }
        Write(discoveryPath, WriteJson(limit), true);
        REQUIRE(ReadDeploymentInfo(p.defaultDirectory, p.settingsLink).At(L"state").String() == L"managed");
        for (unsigned test = 0; test < 8; ++test) {
            auto bad = ParseJson(validDiscovery);
            if (test == 0) bad[L"capabilities"] = Json(L"not-an-array");
            if (test == 1) bad[L"setupApiVersions"].array.push_back(Json::Number(1));
            if (test == 2) bad[L"launcherVersion"] = Json(L"");
            if (test == 3) bad[L"unexpected"] = Json(true);
            if (test >= 4) {
                bad = limit;
                if (test == 4) bad[L"capabilities"].array.back() = names.front();
                if (test == 5) bad[L"chainProtocolVersions"].array.back() = versions.front();
                if (test == 6) bad[L"capabilities"].array.emplace_back(L"one-too-many");
                if (test == 7) bad[L"chainProtocolVersions"].array.emplace_back(Json::Number(1));
            }
            Write(discoveryPath, WriteJson(bad), true);
            const auto queried = RunAutomation(Command(L"info", Json::Object()), p, payload, Disable, true);
            REQUIRE(queried.At(L"data").At(L"state").String() == L"invalid");
            REQUIRE(WriteJson(queried.At(L"data")) == WriteJson(ReadDeploymentInfo(p.defaultDirectory, p.settingsLink)));
        }
        Write(discoveryPath, validDiscovery, true);
        {
            Handle locked(CreateFileW(discoveryPath.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
            REQUIRE(locked);
            REQUIRE(ReadDeploymentInfo(p.defaultDirectory, p.settingsLink).At(L"state").String() == L"unknown");
        }
        {
            Handle locked(CreateFileW(p.settingsLink.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
            REQUIRE(locked);
            REQUIRE(ReadDeploymentInfo(p.defaultDirectory, p.settingsLink).At(L"state").String() == L"unknown");
        }
        // Discovery must not parse private launch arguments or unrelated startup files.
        Write(p.startupLink, "unrelated startup file");
        REQUIRE(RunAutomation(Command(L"info", Json::Object()), p, payload, Disable, true).At(L"data").At(L"state").String() == L"managed");
        REQUIRE(DeleteFileW(p.startupLink.c_str()));
        const auto fakeExe = Join(p.defaultDirectory, LauncherName); Write(fakeExe, "not a versioned application", true);
        Write(discoveryPath, WriteJson(MakeDiscoveryRecord(fakeExe, L"")), true);
        REQUIRE(ReadDeploymentInfo(p.defaultDirectory, p.settingsLink).At(L"state").String() == L"invalid");
        REQUIRE(DeleteFileW(fakeExe.c_str()));
        REQUIRE(ReadDeploymentInfo(p.defaultDirectory, p.settingsLink).At(L"state").String() == L"missing");
        Write(fakeExe, bytes); Write(discoveryPath, validDiscovery, true);
        const auto previous = ReadBytes(deploy.resultPath);
        result = RunAutomation(deploy, p, payload, Disable, true);
        REQUIRE(result.At(L"exitCode").Integer(0, 255) == 70 && ReadBytes(deploy.resultPath) == previous);
        Write(p.codexEnvFile, "KEEP=value\nALL_PROXY=http://old:1\n");
        request = ParseJson("{\"schemaVersion\":1,\"settings\":{\"proxy\":{\"enabled\":true,\"protocol\":\"socks5\",\"host\":\"::1\",\"port\":12345}},\"actions\":{\"codexEnv\":\"update\",\"officialStartup\":\"disable\"}}");
        auto env = Command(L"deploy", request); result = RunAutomation(env, p, payload, Disable, true);
        REQUIRE(result.At(L"exitCode").Integer(0, 255) == 10 && result.At(L"committed").Bool());
        REQUIRE(startupCalls == 1);
        const auto envBytes = ReadBytes(p.codexEnvFile);
        REQUIRE(envBytes.find("KEEP=value\n") != envBytes.npos && envBytes.find("socks5://[::1]:12345") != envBytes.npos);
        result = RunAutomation(Command(L"deploy", request), p, payload, DisableThrows, true);
        REQUIRE(result.At(L"exitCode").Integer(0, 255) == 10 && result.At(L"committed").Bool());
        auto leave = ParseJson("{\"schemaVersion\":1}");
        result = RunAutomation(Command(L"deploy", leave), p, payload, Disable, true);
        REQUIRE(result.At(L"exitCode").Integer(0, 255) == 0 && ReadBytes(p.codexEnvFile) == envBytes && startupCalls == 1);
        request[L"settings"][L"proxy"][L"port"] = Json::Number(0);
        result = RunAutomation(Command(L"deploy", request), p, payload, Disable, true);
        REQUIRE(result.At(L"exitCode").Integer(0, 255) == 20 && ReadBytes(p.codexEnvFile) == envBytes);
        request = ParseJson("{\"schemaVersion\":2}"); result = RunAutomation(Command(L"plan", request), p, payload, Disable, true);
        REQUIRE(result.At(L"exitCode").Integer(0, 255) == 21);
        request = ParseJson("{\"schemaVersion\":1,\"settings\":{\"proxy\":{\"enabled\":false}},\"actions\":{\"codexEnv\":\"update\"}}");
        result = RunAutomation(Command(L"deploy", request), p, payload, Disable, true); REQUIRE(result.At(L"exitCode").Integer(0, 255) == 20);
        auto foreign = Join(root, L"foreign"); REQUIRE(CreateDirectoryW(foreign.c_str(), nullptr)); Write(Join(foreign, LauncherName), "foreign");
        request = ParseJson("{\"schemaVersion\":1,\"settings\":{}}"); request[L"settings"][L"directory"] = Json(foreign);
        result = RunAutomation(Command(L"plan", request), p, payload, Disable, true);
        REQUIRE(result.At(L"exitCode").Integer(0, 255) == 30 && ReadBytes(Join(foreign, LauncherName)) == "foreign");
        auto protectedResult = Command(L"deploy", leave); protectedResult.resultPath = Join(p.defaultDirectory, L"discovery.json");
        const auto discovery = ReadBytes(protectedResult.resultPath);
        result = RunAutomation(protectedResult, p, payload, Disable, true);
        REQUIRE(result.At(L"exitCode").Integer(0, 255) == 70 && ReadBytes(protectedResult.resultPath) == discovery);
        protectedResult.resultPath = Join(p.defaultDirectory, L"companion-policy.json");
        result = RunAutomation(protectedResult, p, payload, Disable, true);
        REQUIRE(result.At(L"exitCode").Integer(0, 255) == 70 && GetFileAttributesW(protectedResult.resultPath.c_str()) == INVALID_FILE_ATTRIBUTES);
        for (const auto* name:{L"update-install.json",L"LauncherUpdate\\companion.ui.json"}) {
            protectedResult.resultPath=Join(p.defaultDirectory,name);
            result=RunAutomation(protectedResult,p,payload,Disable,true);
            REQUIRE(result.At(L"exitCode").Integer(0,255)==70 && GetFileAttributesW(protectedResult.resultPath.c_str())==INVALID_FILE_ATTRIBUTES);
        }
        AutomationCommand parsed;
        ParseAutomationCommand(L"--headless plan --result " + QuoteArgument(Join(root, L"flags.json")) + L" --proxy http://127.0.0.1:7897 --extra-arg \"\" --extra-arg --test", parsed);
        REQUIRE(parsed.request.At(L"settings").At(L"extraArguments").array[0].String().empty());
        REQUIRE(parsed.request.At(L"settings").At(L"extraArguments").array[1].String() == L"--test");
        auto badFlags = [&](const wchar_t* tail) { try { ParseAutomationCommand(tail, parsed); return false; } catch (const Invalid&) { return true; } };
        REQUIRE(badFlags(L"--headless plan --result C:\\test.json --startup on --startup off"));
        REQUIRE(badFlags(L"--headless plan --result C:\\test.json --request C:\\in.json --base defaults"));
        REQUIRE(badFlags(L"--headless plan --result C:\\test.json --clear-extra --extra-arg x"));
        REQUIRE(badFlags(L"--headless plan --result C:\\test.json --extra-arg"));
        {
            // A production setup operation must still contend with an older binary's settings lock.
            UserLock lock; REQUIRE(lock.Acquire(p.settingsLink) == 0);
            DWORD childResult = 0;
            std::thread other([&] { UserLock second; childResult = second.AcquireForSetup(p, false, 25); });
            other.join();
            REQUIRE(childResult == ERROR_BUSY);
        }
        // Real EXE error path: it must exit without creating a GUI or running a deployment.
        const auto childResultPath = Join(root, L"native-error.json");
        std::wstring cmd = QuoteArgument(argv[3]) + L" --headless plan --result " + QuoteArgument(childResultPath) + L" --request " + QuoteArgument(Join(root, L"missing.json"));
        STARTUPINFOW si{sizeof(si)}; PROCESS_INFORMATION pi{};
        REQUIRE(CreateProcessW(argv[3], cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, root.c_str(), &si, &pi));
        Handle process(pi.hProcess), thread(pi.hThread);
        const auto waited = WaitForSingleObject(process.value, 5000);
        if (waited != WAIT_OBJECT_0) TerminateProcess(process.value, 99); // Only this isolated test child.
        REQUIRE(waited == WAIT_OBJECT_0); DWORD exitCode = 0; REQUIRE(GetExitCodeProcess(process.value, &exitCode) && exitCode != 0);
        REQUIRE(ParseJson(ReadBytes(childResultPath)).At(L"committed").Bool() == false);
        puts("PASS automation JSON, planning, isolated deployment, discovery, env merge, conflicts, argument boundaries, locking and native error exit");
    } catch (const std::exception& e) { printf("FAIL exception: %s\n", e.what()); return 20; }
    catch (const IoError& e) { printf("FAIL I/O: %lu\n", e.code); return 20; }
    CoUninitialize(); return 0;
}
