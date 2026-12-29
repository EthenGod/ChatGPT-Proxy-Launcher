// SPDX-License-Identifier: GPL-3.0-only
#include "SetupBridge.h"
#include "SetupChatRoute.h"
#include "SetupProgramSettings.h"
#include "SetupCommandLine.h"
#include "SetupNative.h"
#include "Localization.h"
#include "AppVersion.h"
#include "ProjectLinks.h"
#include "Feedback.h"
#include <atomic>
#include "SetupUiServices.h"
#include "SetupProgramIcons.h"
#include "GitHubTransport.h"
#include "GitHubBatch.h"
#include "OfficialRuntime.h"
#include "UpdateRuntime.h"
#include "ProxyDetection.h"
#include "StartupApps.h"
#include "CompanionManifest.h"
#include "CompanionDisplay.h"
#include <shellapi.h>
#include <objbase.h>
#include <algorithm>
#include <atomic>
#include <future>
#include <thread>
#include <cstring>
#include <memory>
#include <new>

namespace {
using automation::Json;
constexpr size_t MaxResponseBytes = 1024 * 1024;

setup::Result ResolvePaths(const uint8_t* bytes, size_t size, setup::Paths& paths) {
    if (!bytes && !size) return setup::GetPaths(paths);
    if (!bytes || !size || size > automation::contract::JsonBytes) throw automation::Invalid("invalid-paths");
    const auto value = automation::ParseJson({reinterpret_cast<const char*>(bytes), size});
    value.Fields({L"defaultDirectory", L"startupLink", L"settingsLink", L"desktopLink", L"codexEnvFile",
        L"legacyStartupLink", L"legacyDesktopLink"});
    auto get = [&](PCWSTR key) {
        const auto& path = value.At(key).String();
        if (path.empty()) throw automation::Invalid("missing-isolated-path");
        return automation::FullPath(path);
    };
    paths = {get(L"defaultDirectory"), get(L"startupLink"), get(L"settingsLink"),
        get(L"desktopLink"), get(L"codexEnvFile"), get(L"legacyStartupLink"), get(L"legacyDesktopLink")};
    return {};
}

bool isolatedDark = true, isolatedCodexEnv = true;
bool startupReminderShown = false;

void Deliver(const Json& value, SetupBridgeBuffer& output, size_t hint = 0) {
    auto encoded = automation::WriteJsonBuffer(value, MaxResponseBytes, hint);
    if (!encoded.bytes) throw automation::Invalid("bridge-response-too-large");
    output.length = encoded.size;
    output.data = encoded.bytes.release();
}

void DeliverError(const setup::Result& result, SetupBridgeBuffer& output) {
    auto error = Json::Object();
    error[L"nativeError"] = Json::Number(result.code);
    error[L"message"] = Json(result.message);
    if (!result.conflictDirectory.empty()) error[L"conflictDirectory"] = Json(result.conflictDirectory);
    error[L"commit"] = Json(L"not-started");
    Deliver(error, output);
}

Json Options(const setup::Options& o) {
    auto j = Json::Object();
    j[L"startup"] = Json(o.startup); j[L"silent"] = Json(o.silent);
    j[L"proxy"] = Json(o.proxy); j[L"desktop"] = Json(o.desktop); j[L"codexEnv"] = Json(o.codexEnv);
    j[L"cloudCodex"] = Json(o.cloudCodex);
    j[L"fallback"] = Json(launch::Name(o.fallback));
    j[L"protocol"] = Json(o.protocol); j[L"host"] = Json(o.host); j[L"port"] = Json(o.port);
    j[L"bypass"] = Json(o.bypass); j[L"extra"] = Json(o.extra); j[L"directory"] = Json(o.directory);
    return j;
}

Json Preferences(bool isolated) {
    auto result = Json::Object();
    result[L"dark"] = Json(isolated ? isolatedDark : setup::ui::ReadDarkPreference());
    result[L"language"] = Json(l10n::FollowsSystem() ? L"auto" : l10n::Current().tag);
    result[L"resolvedLanguage"] = Json(l10n::Current().tag);
    return result;
}
Json Program(const std::wstring& path) {
    auto result = Json::Object();
    result[L"path"] = Json(path);
    result[L"name"] = Json(path.substr(path.find_last_of(L'\\') + 1));
    setup::Link link;
    if (companions::FileKind(path.c_str()) == companions::Kind::Link) setup::ReadLink(path, link);
    result[L"arguments"] = Json(link.arguments);
    return result;
}
namespace github = setup::programs::github;
namespace feed = setup::programs::feed;
namespace official = setup::programs::official;
struct ProgramList {
    Json entries = Json::Array();
    std::vector<setup::ui::ProgramIconSource> icons;
    size_t bytes = 64; // Reserve the JSON envelope and separators within the IPC limit.
    bool incomplete = false;
    void Add(const std::wstring& id, const std::wstring& name, const std::wstring& path,
        const std::wstring& arguments, PCWSTR status, setup::ui::ProgramIconSource icon = {},
        std::wstring revision = {}, const std::wstring& verification = {}, const std::wstring& candidate = {}) {
        auto row = Json::Object();
        row[L"id"] = Json(id); row[L"name"] = Json(name); row[L"path"] = Json(path);
        row[L"arguments"] = Json(arguments); row[L"status"] = Json(status);
        if (!verification.empty()) row[L"verification"] = Json(verification);
        if (!candidate.empty()) row[L"candidate"] = Json(candidate);
        if (!revision.empty()) row[L"revision"] = Json(std::move(revision));
        const auto size = automation::JsonSize(row) + 1;
        if (size > MaxResponseBytes - bytes) { incomplete = true; return; }
        bytes += size;
        entries.array.push_back(std::move(row));
        icons.push_back(std::move(icon));
    }
};
void ListRegistered(const std::wstring& root, ProgramList& list, std::vector<std::wstring>& activeTargets,
    const std::wstring& isolatedRoot, const setup::programs::Catalog& catalog = setup::programs::EmbeddedCatalog(),
    std::wstring_view selected = {}, const github::Rules& rules = github::EmbeddedRules(), github::SourceChecks* checks = nullptr,
    const github::Rules& projects = github::EmbeddedProjects(), bool preparing = false,
    const feed::Index* external = nullptr, official::Bundle* signedIndex = nullptr) {
    std::optional<official::Status> known;
    const auto wanted = [&](const std::wstring& id) {
        return checks ? checks->count(id) != 0 : selected.empty() || selected == id;
    };
    bool dispatchable = true;
    try { chain::ReadPolicy(root); }
    catch (const automation::Invalid&) { dispatchable = false; }
    catch (const automation::IoError&) { dispatchable = false; }
    std::vector<chain::Record> records;
    std::vector<size_t> order;
    const auto localDrive = [](const std::wstring& path) {
        return setup::ui::ClassifyProgramDrive(path) == setup::ui::ProgramDrive::Local;
    };
    chain::ManifestSnapshots snapshots;
    for (const auto& item : catalog.programs)
        if (wanted(item.first)) snapshots.try_emplace(item.first);
    if (!catalog.url.empty()) for (const auto& item : rules)
        if (wanted(item.first)) snapshots.try_emplace(item.first);
    chain::DependencyPlan dependencies;
    if (!chain::ReadRegistryOrder(root, records, order, chain::RegistrationJson::Keep, localDrive, &snapshots,
        checks ? nullptr : &dependencies)) dispatchable = false;
    if (!dispatchable) list.incomplete = true;
    chain::DependencyPlan::Mask available;
    if (!checks && dispatchable) for (const auto index : order) {
        // A drive intentionally skipped by the UI is unknown, not a reason
        // to mark its dependents blocked. The launcher still requires success.
        if (records[index].error == L"manifest-drive-unavailable" ||
            (dependencies.enabled[index] && dependencies.Satisfied(index, available))) available.set(index);
    }
    for (size_t position = 0; position < records.size(); ++position) {
        auto& record = records[position];
        if (!wanted(record.id)) continue;
        // Registrations are sorted by ID. On a case-sensitive volume both
        // name.json and name.JSON can exist. Never use an ambiguous ID for
        // a row key, settings, a verification snapshot or a project link.
        const bool ambiguous = (position && records[position - 1].id == record.id) ||
            (position + 1 < records.size() && records[position + 1].id == record.id);
        if (ambiguous) list.incomplete = true;
        if (!ambiguous && record.error == L"manifest-drive-unavailable") {
            list.incomplete = true;
            if (!checks) list.Add(record.id, record.id, record.json.At(L"manifestPath").String(), L"", L"unavailable");
            continue;
        }
        if (ambiguous || !record.error.empty()) {
            if (!checks) list.Add(record.path, record.id.empty() ? L".json" : record.id, record.path, L"", L"invalid");
            continue;
        }
        auto* check = checks ? &checks->at(record.id) : nullptr;
        if (check && (preparing ? check->cached : !external && !signedIndex && !check->release)) continue;
        auto& entry = record.entry;
        const auto candidate = snapshots.find(record.id);
        auto snapshot = candidate == snapshots.end() ? nullptr : &candidate->second;
        if (!entry.enabled) {
            // The dispatcher's disabled record deliberately does not open its package.
            // Only a matching, still valid manifest earns the protocol badge in the UI.
            try {
                entry = chain::ReadManifest(entry.manifestPath, record.json.At(L"overrides"), localDrive, snapshot);
            }
            catch (const automation::Invalid&) {}
            catch (const automation::IoError&) {}
            if (entry.id != record.id || entry.name.empty()) {
                if (!checks) list.Add(record.id, record.id, record.entry.manifestPath, L"", L"disabled", {},
                    setup::programs::RegistrationRevision(record.json));
                continue;
            }
        }
        setup::ui::ProgramIconSource source;
        chain::display::Snapshot labels;
        auto display = chain::display::Read(entry, isolatedRoot, source.shortcut, snapshot ? &labels : nullptr);
        source.builtin = display.Has(L"icon");
        std::wstring verification, key;
        if (snapshot && (dispatchable || !entry.enabled)) {
            const auto versions = catalog.programs.find(record.id);
            const auto rule = rules.find(record.id);
            if (versions != catalog.programs.end() && versions->second.count(entry.version)) {
                bool blockedByDirectory=false;
                if (!check && isolatedRoot.empty()) {
                    try {
                        if (!known) known=official::Known();
                        const auto& pin=versions->second.at(entry.version);
                        blockedByDirectory=known->Blocks(entry.id,entry.version,pin.At(L"manifestSha256").String(),
                            record.json.At(L"overrides").Has(L"settings"));
                    } catch (const automation::Invalid&) { blockedByDirectory=true; }
                }
                if (!check && !blockedByDirectory && setup::programs::MatchesBuild(versions->second.at(entry.version), entry,
                    record.json.At(L"overrides"), *snapshot, labels, isolatedRoot)) verification = catalog.url;
            } else if (rule != rules.end()) {
                key = github::Candidate(catalog,rule->second,entry,record.json,*snapshot,display,labels.bytes,projects);
                if (check && !key.empty() && key == check->expected) {
                    check->version = entry.version;
                    check->customSettings = record.json.At(L"overrides").Has(L"settings");
                    if (signedIndex) {
                        check->release=signedIndex->Take(entry.id,entry.version);
                    } else if (external && !check->customSettings) {
                        const auto release=external->releases.find(entry.version);
                        if (release!=external->releases.end())
                            check->release=std::make_shared<github::Release>(release->second);
                    }
                    if (!preparing && check->release && github::MatchesLocal(*check->release,entry,record.json.At(L"overrides"),
                        *snapshot,labels,isolatedRoot)) verification = check->release->url;
                }
            }
        }
        if (check) {
            // Verification never consumes the UI row, icon, quoted arguments or toggle revision.
            if (!verification.empty()) {
                auto row = Json::Object();
                row[L"id"] = Json(record.id);
                row[L"candidate"] = Json(std::move(key));
                row[L"verification"] = Json(std::move(verification));
                if (!selected.empty()) row[L"display"] = std::move(display);
                list.entries.array.push_back(std::move(row));
            }
            continue;
        }
        std::wstring arguments;
        for (const auto& argument : entry.arguments) {
            if (!arguments.empty()) arguments += L' ';
            arguments += automation::Quote(argument);
        }
        const auto status = !entry.enabled ? L"adapted-disabled" : !dispatchable ? L"invalid"
            : available[position] ? L"adapted" : L"dependency-blocked";
        const auto index = list.entries.array.size();
        list.Add(record.id, entry.name, entry.target, arguments, status, std::move(source),
            setup::programs::RegistrationRevision(record.json), verification, key);
        if (index < list.entries.array.size()) list.entries.array[index][L"display"] = std::move(display);
        if (entry.enabled && dispatchable) activeTargets.push_back(std::move(entry.target));
    }
    // An unread package can change the dependency graph. Keep ordinary entries visible in that case.
    if (list.incomplete) activeTargets.clear();
}
struct SignedReview {
    official::Cache& cache;
    official::Verified& index;
    const feed::Ticket& ticket;
};
struct OriginReview {
    github::Names withdrawn;
    const feed::Index* directory = nullptr;
    bool mismatch = false;
};
// The UI list never waits for GitHub. Read the dependency graph once per phase, not once per item.
template<class Get, class Save>
Json VerifySources(const std::wstring& root, const std::wstring& isolatedRoot, const setup::programs::Catalog& catalog,
    const github::Rules& rules, const github::Rules& projects, github::SourceChecks checks, Get& get, Save save,
    github::Recent* recent = nullptr, bool fresh = false, std::wstring_view linkId = {}, const feed::Index* external = nullptr,
    OriginReview* origin = nullptr,SignedReview* signedIndex = nullptr) {
    github::Check(!checks.empty() && checks.size() <= 128);
    for (const auto& [id,check] : checks)
        github::Check(rules.count(id) && setup::programs::Hex(check.expected,64));
    const auto since = GetTickCount64();
    const auto token = recent ? recent->Begin(checks,rules,projects,fresh,since) : 0;
    const auto read = [&](bool preparing,official::Bundle* pending=nullptr) {
        ProgramList list;
        std::vector<std::wstring> targets;
        ListRegistered(root,list,targets,isolatedRoot,catalog,linkId,rules,&checks,projects,preparing,external,pending);
        github::Check(!list.incomplete);
        return std::move(list.entries);
    };
    const bool cold = std::any_of(checks.begin(),checks.end(),[](const auto& pair) { return !pair.second.cached; });
    auto rows=Json::Array();
    bool localComplete=false;
    if (signedIndex) {
        auto& [cache,index,ticket]=*signedIndex;
        github::Check(!external && !recent && index.state.stamp.expires>feed::Now());
        // A warm pass usually needs just one scan. Never use its local verdict across an HTTP wait.
        rows=read(!index.hot,&index.bundle);
        for (auto& [id,item]:checks) {
            if (!item.release) continue;
            item.since=since;
            try { cache.Confirm(index,ticket,rules.at(id),item.release->history,get); }
            catch (const automation::Invalid&) { item.release.reset(); }
            catch (const automation::IoError&) { item.release.reset(); }
        }
        cache.Finish(index,ticket,get);
        localComplete=index.hot && !index.contacted;
    } else if (external) {
        // External directories cannot exercise project or settings grants. They only narrow
        // the already approved source rules and never replace a pinned version.
        // All versions arrived together. Select and recheck the local build in one locked pass.
        github::Check(checks.size()==1 && !recent && !checks.begin()->second.release);
        if (external->withdrawn || external->releases.empty()) return Json::Array();
        checks.begin()->second.since=since;
    } else if (cold) {
        read(true);
        github::Reads<Get> requests(get);
        for (auto& [id,item] : checks) {
            if (item.cached || item.version.empty()) continue;
            try {
                const auto& rule = rules.at(id);
                long long releaseId = 0;
                if (origin && origin->directory) {
                    const auto& entries = origin->directory->releases;
                    const auto expected = entries.find(item.version);
                    if (expected == entries.end() || item.customSettings) continue;
                    releaseId = github::Id(expected->second.history.At(L"release"));
                }
                item.release = std::make_shared<github::Release>(github::Inspect(
                    rule,item.version,requests,github::TrustedProject(projects,rule),releaseId));
                item.since = since;
            } catch (const automation::Invalid&) {} catch (const automation::IoError&) {}
        }
        requests.NextPhase();
        for (auto& [id,item] : checks) {
            if (!item.release || item.cached) continue;
            try {
                github::Confirm(*item.release,rules.at(id),requests,item.customSettings);
                // Compare the two independently checked records even if the local file no
                // longer matches GitHub. A local file change alone is not a revocation.
                if (origin && origin->directory && !feed::SameRelease(
                    origin->directory->releases.at(item.version).history,item.release->history)) {
                    origin->mismatch = true;
                    item.release.reset();
                }
            } catch (const automation::Invalid&) { item.release.reset(); }
            catch (const automation::IoError&) { item.release.reset(); }
        }
        if (recent) recent->Reconcile(token,rules,requests);
        if (origin) {
            for (const auto& [id,rule] : rules) if (requests.Withdrawn(rule)) origin->withdrawn.insert(id);
        }
        for (auto& [id,item] : checks)
            if (item.cached && !requests.StillAllowed(rules.at(id),*item.release)) item.release.reset();
    }
    if (!external && std::none_of(checks.begin(),checks.end(),[](const auto& pair) { return pair.second.release; }))
        return Json::Array();
    if (!localComplete) rows=read(false);
    if (signedIndex) signedIndex->cache.Validate(signedIndex->index,signedIndex->ticket);
    for (const auto& row : rows.array) {
        const auto& id = row.At(L"id").String();
        auto& item = checks.at(id);
        try {
            github::Check(item.release && row.At(L"candidate").String() == item.expected &&
                row.At(L"verification").String() == item.release->url);
            if (item.cached && GetTickCount64() - item.since >= github::ReuseMs) {
                item.release.reset();
                continue;
            }
            if (isolatedRoot.empty() && !signedIndex)
                official::CheckKnown(id,rules.at(id),item.release->history,item.release->project,item.customSettings);
            save(id,item.release->history);
        } catch (const automation::Invalid&) { item.release.reset(); }
        catch (const automation::IoError&) { item.release.reset(); }
    }
    // A slow history lock on a later row must not extend an earlier proof's lifetime.
    const auto now = GetTickCount64();
    github::SourceChecks verified;
    auto result = Json::Array();
    result.array.reserve(rows.array.size());
    for (auto& row : rows.array) {
        const auto& id = row.At(L"id").String();
        auto& item = checks.at(id);
        const auto elapsed = now - item.since;
        if (!item.release || elapsed >= (item.cached ? github::ReuseMs : github::DisplayMs)) continue;
        if (external && external->expires<=feed::Now()+1) continue;
        row[L"remainingMs"] = Json::Number(static_cast<long long>(github::DisplayMs - elapsed));
        if (signedIndex) row[L"signedIndex"]=Json(true);
        row[L"sourceProof"] = Json(item.release->proof);
        row[L"verificationKind"] = Json(external ? L"directory" : item.release->project ? L"project" : L"source");
        if (recent && elapsed < github::ReuseMs) verified.emplace(id,std::move(item));
        result.array.push_back(std::move(row));
    }
    if (recent && !recent->Finish(token,std::move(verified))) return Json::Array();
    return result;
}

template<class Get, class Save>
Json VerifySource(const std::wstring& root, const std::wstring& isolatedRoot, const setup::programs::Catalog& catalog,
    const github::Rules& rules, const std::wstring& id, const std::wstring& candidate, Get& get, Save save,
    const github::Rules& projects = github::EmbeddedProjects(), github::Recent* recent = nullptr) {
    github::SourceChecks checks;
    checks.try_emplace(id,candidate);
    auto rows = VerifySources(root,isolatedRoot,catalog,rules,projects,std::move(checks),get,save,recent,true,id);
    github::Check(rows.array.size() == 1);
    return std::move(rows.array.front());
}

github::Recent recentSources;
feed::Runtime directories;
official::Cache officialCache;
// The first two requests may start concurrently. Nothing opens on a fully warm pass.
class SourceTransport {
    std::once_flag opened;
    std::unique_ptr<github::Transport> session;
    const feed::Ticket& ticket;
public:
    std::atomic<bool> attempted{false}, failed{false};
    explicit SourceTransport(const feed::Ticket& t) : ticket(t) {}
    std::string operator()(const std::wstring& path, github::Format format) {
        attempted=true;
        try {
            std::call_once(opened,[this] {
                session=std::make_unique<github::Transport>(ticket.settings.seconds*1000,ticket.cancelled.get(),
                    github::Route::ProgramSource);
            });
            return (*session)(path,format);
        } catch (const automation::Invalid& ex) {
            if (std::string_view(ex.what())!="origin-missing") failed=true;
            throw;
        } catch (const automation::IoError&) { failed=true; throw; }
    }
};
Json VerificationPreferences(const Json& request,bool isolated) {
    request.Fields({L"action",L"options"});
    const auto& action=request.At(L"action").String(12);
    auto response=Json::Object();
    const auto& rules=github::EmbeddedRules();
    const auto& enrolled=official::Embedded().profiles;
    response[L"officialIndex"]=Json(!enrolled.empty());
    auto& ids=response[L"programs"]=Json::Array();
    for (const auto& [id,rule] : rules)
        if (!enrolled.count(id) && rule.At(L"release").At(L"method").String()==L"manifest") ids.array.emplace_back(id);
    const auto start=GetTickCount64();
    bool testingGitHub=false;
    try {
        feed::Settings settings;
        if (action==L"read" || action==L"clear") {
            if (!isolated) settings=directories.Start().settings;
            if (action==L"clear" && !isolated) {
                directories.Change(settings,false);
                officialCache.Clear();
                recentSources.Clear();
            }
        } else {
            github::Check(action==L"save" || action==L"test");
            settings=feed::Parse(request.At(L"options"),rules);
            if (settings.mode==L"mirror") github::Check(!enrolled.empty());
            if (!settings.Direct()) {
                github::Check(!enrolled.count(settings.id));
                feed::PublicKey validate(settings.key);
            }
            if (action==L"save") {
                if (!isolated) {
                    directories.Change(settings,true);
                    officialCache.Clear();
                    recentSources.Clear();
                }
            } else if (isolated) {
                response[L"status"]=Json(L"isolated");
            } else if (settings.Direct() && !enrolled.empty()) {
                const feed::Ticket ticket{settings,std::make_shared<std::atomic<bool>>(false),L"test"};
                SourceTransport get(ticket);
                official::Cache probe;
                testingGitHub=settings.mode==L"github" || settings.later;
                response[L"invalidated"]=Json(true);
                officialCache.Clear();
                auto sample=official::Load(probe,directories,ticket,get,true);
                probe.Finish(sample,ticket,get);
                response[L"issuedAt"]=Json::Number(sample.state.stamp.issued);
                response[L"expiresAt"]=Json::Number(sample.state.stamp.expires);
                if (sample.bundle.programs.empty()) response[L"status"]=Json(L"withdrawn");
            } else if (settings.Direct()) {
                testingGitHub=true;
                github::Transport get(settings.seconds*1000,nullptr,github::Route::ProgramSource);
                const auto base=L"/repos/EthenGod/ChatGPT-Launcher-Verified-Programs";
                github::Repository(github::Document(get(base,github::Format::Metadata),github::MaxMetadata),
                    L"EthenGod/ChatGPT-Launcher-Verified-Programs",1506028113,168217836);
                github::LoadRules(github::Document(get(github::CatalogPath(L"github-sources.json"),github::Format::Catalog)));
            } else {
                const feed::Ticket ticket{settings,std::make_shared<std::atomic<bool>>(false),{}};
                const auto body=feed::Download(directories,ticket);
                const auto index=feed::Read(body,settings,rules.at(settings.id),feed::Now());
                if (directories.ObserveTest(settings,index,body)) response[L"invalidated"]=Json(true);
                else feed::Advance(index,feed::Load(settings.Scope()),feed::Now());
                feed::CheckVeto(settings.id,rules.at(settings.id));
                response[L"issuedAt"]=Json::Number(index.issued);
                response[L"expiresAt"]=Json::Number(index.expires);
                if (index.withdrawn || index.releases.empty()) response[L"status"]=Json(L"withdrawn");
            }
        }
        response[L"options"]=settings.Encode();
        if (!response.Has(L"status")) response[L"status"]=Json(L"ok");
    } catch (const automation::Invalid& ex) {
        const std::string_view error=ex.what();
        response[L"status"]=Json(error=="stale-index"?L"stale":error=="origin-conflict"?L"conflict":
            error=="limited" || (testingGitHub && github::Transport::RetryMs(github::Route::ProgramSource)) ? L"limited":
            testingGitHub ? L"offline":L"invalid");
    } catch (const automation::IoError&) { response[L"status"]=Json(L"offline"); }
    response[L"ms"]=Json::Number(static_cast<long long>(GetTickCount64()-start));
    return response;
}
Json VerifyDirectory(const setup::Paths& paths,const feed::Ticket& ticket,github::SourceChecks checks,bool fresh,bool link,
    std::wstring_view review,Json& response) {
    const bool followup=!review.empty();
    const auto& settings=ticket.settings;
    const auto& rules=github::EmbeddedRules();
    const auto& catalog=setup::programs::EmbeddedCatalog();
    SourceTransport get(ticket);
    OriginReview origin;
    const auto revoke=[&] {
        for (const auto& id : origin.withdrawn) feed::Veto(id,rules.at(id),true);
    };
    if (settings.Direct()) {
        github::Check(!followup);
        const auto& root=official::Embedded();
        const bool mirror=settings.mode==L"mirror";
        const auto id=link ? checks.begin()->first : std::wstring{};
        github::SourceChecks enrolled;
        for (auto it=checks.begin();it!=checks.end();) {
            if (root.profiles.count(it->first)) enrolled.insert(checks.extract(it++));
            else ++it;
        }
        auto proofs=Json::Array();
        std::optional<official::Verified> verified;
        if (!enrolled.empty()) {
            // No fallback for enrolled programs. The same signed status covers the entire batch.
            verified=official::Load(officialCache,directories,ticket,get,fresh);
            auto& state=verified->state;
            SignedReview reviewIndex{officialCache,*verified,ticket};
            const auto saveSigned=[&](const auto& program,const Json& history) {
                directories.Current(ticket,{},[&] {
                    official::Observe(root,state,false);
                    feed::CheckVeto(program,rules.at(program));
                    github::Remember(program,history);
                });
            };
            proofs=VerifySources(paths.defaultDirectory,L"",catalog,rules,github::EmbeddedProjects(),
                std::move(enrolled),get,saveSigned,nullptr,true,id,nullptr,nullptr,&reviewIndex);
        }
        if (!mirror && !checks.empty()) {
            const auto save=[&](const auto& program,const Json& history) {
                directories.Current(ticket,{},[&] {
                    const auto& rule=rules.at(program);
                    if (!fresh || !get.attempted) feed::CheckVeto(program,rule);
                    github::Remember(program,history);
                    if (fresh && get.attempted) feed::Veto(program,rule,false);
                });
            };
            auto rows=VerifySources(paths.defaultDirectory,L"",catalog,rules,github::EmbeddedProjects(),
                std::move(checks),get,save,&recentSources,fresh,id,nullptr,&origin);
            directories.Current(ticket,{},revoke);
            for (auto& row:rows.array) proofs.array.push_back(std::move(row));
        }
        if (verified) officialCache.Validate(*verified,ticket);
        directories.Current(ticket,{},[&] {
            if (verified) {
                official::Observe(root,verified->state,false);
                const auto left=verified->Remaining();
                github::Check(left>0);
                for (auto& row:proofs.array) if (row.Has(L"signedIndex"))
                    row[L"remainingMs"]=Json::Number((std::min)(left,row.At(L"remainingMs").Integer(1,github::DisplayMs)));
            }
        });
        return proofs;
    }

    // The entire signed index comes from a constant URL. No program, user or file data goes out.
    if (!checks.count(settings.id) || official::Embedded().profiles.count(settings.id)) return Json::Array();
    github::SourceChecks selected;
    selected.insert(checks.extract(settings.id));
    const auto& rule=rules.at(settings.id);
    auto body=directories.Cached(ticket,fresh && !followup);
    const bool cached=!body.empty();
    if (!cached) {
        if (followup) return Json::Array();
        body=feed::Download(directories,ticket);
    }
    const auto index=feed::Read(body,settings,rule,feed::Now());
    if (followup && review!=feed::ReviewToken(ticket,index)) return Json::Array();
    directories.Accept(ticket,index,body,cached);
    if (index.withdrawn || index.releases.empty()) {
        response[L"status"]=Json(L"withdrawn");
        return Json::Array();
    }
    if (followup) {
        github::Check(settings.later && !link && !*ticket.cancelled);
        origin.directory=&index;
        const auto save=[&](const auto& id,const Json& history) {
            directories.Current(ticket,body,[&] {
                github::Check(index.expires>feed::Now());
                github::Remember(id,history);
            });
        };
        const auto matches=VerifySources(paths.defaultDirectory,L"",catalog,rules,github::EmbeddedProjects(),
            std::move(selected),get,save,nullptr,true,{},nullptr,&origin);
        directories.Current(ticket,body,[&] {
            revoke();
            if (origin.withdrawn.count(settings.id) || origin.mismatch) {
                if (origin.mismatch) feed::Veto(settings.id,rule,true);
                response[L"status"]=Json(L"conflict");
                recentSources.Clear();
            } else if (get.failed || !get.attempted) {
                response[L"status"]=Json(github::Transport::RetryMs(github::Route::ProgramSource)?L"limited":L"offline");
            } else if (!matches.array.empty() && index.expires>feed::Now()) {
                feed::CheckVeto(settings.id,rule);
                response[L"status"]=Json(L"confirmed");
            } else {
                // No positive evidence (e.g. the component changed during the query).
                // Hide this result without permanently revoking unrelated or future versions.
                response[L"status"]=Json(L"invalid");
            }
        });
        return Json::Array();
    }
    feed::CheckVeto(settings.id,rule);
    const auto save=[&](const auto& id,const Json& history) {
        directories.Current(ticket,body,[&] {
            github::Check(index.expires>feed::Now());
            feed::CheckVeto(id,rule);
            feed::CheckOfficial(id,history);
            github::Remember(L"@directory/"+settings.Scope(),history);
        });
    };
    auto rows=VerifySources(paths.defaultDirectory,L"",catalog,rules,github::EmbeddedProjects(),std::move(selected),get,save,nullptr,true,
        link ? settings.id : std::wstring_view{},&index);
    directories.Current(ticket,body,[&]{ feed::CheckVeto(settings.id,rule); });
    for (auto& row : rows.array) {
        const auto left=(index.expires-feed::Now()-1)*1000LL;
        if (left<=0) return Json::Array();
        row[L"remainingMs"]=Json::Number((std::min)(left,row.At(L"remainingMs").Integer(1,github::DisplayMs)));
        row[L"directory"]=Json(settings.catalog);
        if (settings.later && !link) row[L"review"]=Json(feed::ReviewToken(ticket,index));
    }
    return rows;
}
Json OnlineProofs(const setup::Paths& paths,const Json& request,bool isolated,Json& response) {
    request.Fields({L"candidates",L"fresh",L"review"});
    if (isolated) return Json::Array();
    const auto& group=request.At(L"candidates");
    github::Check(group.type==Json::Type::Array && !group.array.empty() && group.array.size()<=128);
    github::SourceChecks checks;
    for (const auto& item : group.array) {
        item.Fields({L"id",L"candidate"});
        github::Check(checks.try_emplace(item.At(L"id").String(128),item.At(L"candidate").String(64)).second);
    }
    const auto ticket=directories.Start();
    const auto review=request.Has(L"review") ? request.At(L"review").String(64) : std::wstring{};
    if (!review.empty() && (ticket.settings.Direct() || !ticket.settings.later || checks.size()!=1 ||
        !setup::programs::Hex(review,64))) return Json::Array();
    return VerifyDirectory(paths,ticket,std::move(checks),request.At(L"fresh").Bool(),false,review,response);
}
Json OnlineRow(const setup::Paths& paths,const Json& request,bool isolated) {
    if (isolated) return Json::Object();
    try {
        github::SourceChecks checks;
        checks.try_emplace(request.At(L"id").String(128),request.At(L"candidate").String(64));
        auto response=Json::Object();
        auto rows=VerifyDirectory(paths,directories.Start(),std::move(checks),true,true,{},response);
        if (rows.array.size()==1) return std::move(rows.array.front());
    } catch (const automation::Invalid&) {} catch (const automation::IoError&) {}
    return Json::Object();
}

// Only large groups of consecutive shortcuts use a helper. Each reader owns
// its Shell objects and buffer. List order and drive checks stay on the caller.
struct ShortcutGroup {
    static constexpr size_t Limit = 32;
    struct Row {
        std::wstring path, revision;
        setup::Link link;
        setup::LinkIcon icon;
    };
    std::vector<Row> rows;
    setup::LinkReader local, helper;
    void Read() {
        const size_t size = rows.size();
        const auto read = [&](setup::LinkReader& reader, size_t i) {
            auto& row = rows[i];
            reader.Read(row.path, row.link, true, &row.icon);
        };
        if (size < Limit || std::thread::hardware_concurrency() < 2) {
            for (size_t i = 0; i < size; ++i) read(local, i);
            return;
        }
        // Only the work index is shared. The future joins before returning or unwinding.
        std::atomic<size_t> next{0};
        const auto drain = [&](setup::LinkReader& reader) {
            for (;;) {
                const auto index = next.fetch_add(1, std::memory_order_relaxed);
                if (index >= size) return;
                read(reader, index);
            }
        };
        std::future<void> pending;
        try {
            pending = std::async(std::launch::async, [&] {
                if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return;
                struct Apartment { ~Apartment() { CoUninitialize(); } } apartment;
                drain(helper);
            });
        } catch (const std::system_error&) {} // No worker available. Finish locally.
        drain(local);
        if (pending.valid()) pending.get();
    }
};
void ListFolder(const std::wstring& folder, const std::vector<std::wstring>& activeTargets, ProgramList& list,
    bool enabled) {
    automation::CheckPlainPath(folder);
    WIN32_FIND_DATAW data{};
    const auto search = FindFirstFileExW(setup::Join(folder, L"*").c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr, 0);
    if (search == INVALID_HANDLE_VALUE) {
        const auto error = GetLastError();
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) list.incomplete = true;
        return;
    }
    struct Search { HANDLE value; ~Search() { FindClose(value); } } guard{search};
    chain::ActiveTargets active;
    if (enabled && !list.incomplete) for (const auto& target : activeTargets) active.Add(target);
    std::wstring path = folder;
    if (path.empty() || path.back() != L'\\') path += L'\\';
    const auto prefix = path.size();
    ShortcutGroup shortcuts;
    const auto flush = [&] {
        if (shortcuts.rows.empty()) return;
        shortcuts.Read();
        for (auto& row : shortcuts.rows) {
            auto& link = row.link;
            const auto& target = link.target;
            const bool valid = companions::ValidTarget(target.c_str(), link.arguments.c_str(), link.directory.c_str());
            if (enabled && valid && active.Contains(target)) continue;
            bool available = valid;
            if (valid) {
                const auto drive = setup::ui::ClassifyProgramDrive(target);
                if (drive == setup::ui::ProgramDrive::Missing) available = false;
                else if (drive == setup::ui::ProgramDrive::Local) {
                    const auto attrs = GetFileAttributesW(target.c_str());
                    available = attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY);
                }
            }
            list.Add(row.path, row.path.substr(prefix), row.path, link.arguments,
                !enabled ? L"disabled" : available ? L"ordinary" : L"unavailable",
                {available ? std::move(link.target) : std::wstring{}, std::move(row.icon)}, std::move(row.revision));
        }
        shortcuts.rows.clear();
    };
    size_t count = 0;
    do {
        const auto kind = companions::FileKind(data.cFileName);
        if (kind == companions::Kind::Unknown || (data.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) continue;
        if (++count > 256) { flush(); list.incomplete = true; return; }
        path.resize(prefix);
        path += data.cFileName;
        if (kind == companions::Kind::Link) {
            shortcuts.rows.push_back({path, setup::programs::FileRevision(data, enabled), {}, {}});
            if (shortcuts.rows.size() == ShortcutGroup::Limit) flush();
            continue;
        }
        flush();
        if (!companions::ValidTarget(path.c_str(), L"", L"") || (enabled && active.Contains(path))) continue;
        list.Add(path, data.cFileName, path, L"", enabled ? L"ordinary" : L"disabled", {}, setup::programs::FileRevision(data, enabled));
    } while (FindNextFileW(search, &data));
    const auto error = GetLastError();
    flush();
    if (error != ERROR_NO_MORE_FILES) list.incomplete = true;
}
void DeliverPrograms(const setup::Paths& paths, bool isolated, SetupBridgeBuffer& output) {
    ProgramList list;
    std::vector<std::wstring> activeTargets;
    const auto isolatedRoot = isolated ? automation::ParentPath(paths.defaultDirectory) : L"";
    try { ListRegistered(paths.defaultDirectory, list, activeTargets, isolatedRoot); }
    catch (const automation::Invalid&) { list.incomplete = true; }
    catch (const automation::IoError&) { list.incomplete = true; }
    try {
        const auto folder = setup::Join(paths.defaultDirectory, companions::Folder);
        ListFolder(folder, activeTargets, list, true);
        ListFolder(setup::Join(folder, companions::DisabledFolder), activeTargets, list, false);
    }
    catch (const automation::Invalid&) { list.incomplete = true; }
    catch (const automation::IoError&) { list.incomplete = true; }
    auto response = Json::Object();
    // Optional text and icons share the remaining space after all launch entries.
    for (auto& row : list.entries.array) {
        if (!row.Has(L"display")) continue;
        const auto bytes = automation::JsonSize(row.At(L"display")) + sizeof(",\"display\":") - 1;
        if (bytes <= MaxResponseBytes - list.bytes) list.bytes += bytes;
        else row.object.erase(L"display");
    }
    size_t remaining = MaxResponseBytes - list.bytes;
    response[L"icons"] = setup::ui::ProgramIcons(list.entries, list.icons, remaining, isolatedRoot);
    std::sort(list.entries.array.begin(), list.entries.array.end(), [](const Json& a, const Json& b) {
        const auto order = CompareStringOrdinal(a.At(L"name").text.c_str(), -1, b.At(L"name").text.c_str(), -1, TRUE);
        return order == CSTR_EQUAL ? a.At(L"id").text < b.At(L"id").text : order == CSTR_LESS_THAN;
    });
    response[L"entries"] = std::move(list.entries);
    response[L"incomplete"] = Json(list.incomplete);
    // Try the counted list budget directly. Deliver still enforces the byte limit.
    Deliver(response, output, MaxResponseBytes - remaining);
}
setup::Options ParseOptions(const Json& value) {
    value.Fields({L"startup", L"silent", L"desktop", L"proxy", L"codexEnv", L"cloudCodex", L"fallback", L"protocol", L"host", L"port", L"bypass", L"extra", L"directory", L"downgradeFrom", L"downgradeTarget"});
    setup::Options result;
    result.startup = value.At(L"startup").Bool(); result.silent = value.At(L"silent").Bool();
    result.desktop = value.At(L"desktop").Bool(); result.proxy = value.At(L"proxy").Bool(); result.codexEnv = value.At(L"codexEnv").Bool();
    if (value.Has(L"downgradeFrom")) {
        result.downgradeFrom=value.At(L"downgradeFrom").String(127);
        result.downgradeTarget=value.At(L"downgradeTarget").String(MAX_PATH);
    }
    if (value.Has(L"cloudCodex")) result.cloudCodex = value.At(L"cloudCodex").Bool();
    if (value.Has(L"fallback") && !launch::Parse(value.At(L"fallback").String(), result.fallback))
        throw automation::Invalid("invalid-launch-fallback");
    result.protocol = value.At(L"protocol").String(); result.host = value.At(L"host").String(); result.port = value.At(L"port").String();
    result.bypass = value.At(L"bypass").String(); result.extra = value.At(L"extra").String(); result.directory = value.At(L"directory").String();
    return result;
}
struct CommitInfo { uint32_t code; PCWSTR name; PCWSTR message; };
constexpr CommitInfo DescribeCommit(setup::CommitState commit) noexcept {
    switch (commit) {
    case setup::CommitState::NotStarted: return {0, L"not-started", L"ui.save.failed"};
    case setup::CommitState::Committed: return {1, L"saved", L"setup.status.nextlaunch"};
    case setup::CommitState::RolledBack: return {2, L"rolled-back", L"ui.save.rollback"};
    case setup::CommitState::Incomplete: return {3, L"rollback-incomplete", L"ui.save.incomplete"};
    }
    return {3, L"rollback-incomplete", L"ui.save.unknown"};
}
void Require(const setup::Result& result) {
    if (!result) throw result;
}
// Isolated CLI tests never inspect or change real Windows startup settings.
setup::StartupReport IsolatedStartup() { return {}; }
}

extern "C" void setup_bridge_initialize() noexcept { l10n::Initialize(); }

extern "C" void setup_bridge_free(SetupBridgeBuffer* buffer) noexcept {
    if (!buffer) return;
    delete[] buffer->data;
    *buffer = {};
}

extern "C" uint32_t setup_bridge_read_state(const uint8_t* pathBytes, size_t size,
    SetupBridgeBuffer* output) noexcept {
    if (!output || output->data || output->length) return ERROR_INVALID_PARAMETER;
    try {
        setup::Paths paths;
        const auto pathsResult = ResolvePaths(pathBytes, size, paths);
        if (!pathsResult) return pathsResult.code;
        const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (FAILED(com)) return static_cast<uint32_t>(com);
        struct Apartment { ~Apartment() { CoUninitialize(); } } apartment;
        const bool isolated = pathBytes != nullptr;
        automation::UserLock operation;
        const DWORD locked = operation.AcquireForSetup(paths, isolated);
        if (locked) return locked;
        setup::Loaded loaded;
        const auto status = setup::Load(paths, loaded);
        if (!status) {
            DeliverError(status, *output);
            return status.code;
        }
        // Test paths imply deterministic preferences; production never supplies them.
        loaded.options.codexEnv = isolated ? isolatedCodexEnv : setup::ui::ReadCodexEnvPreference();
        auto state = Json::Object();
        state[L"schemaVersion"] = Json::Number(1);
        state[L"setupVersion"] = Json(L"" APP_RELEASE_VERSION);
        state[L"deployedVersion"] = Json(loaded.deployedVersion);
        state[L"pendingUpdate"] = Json(setup::PendingUpdate(paths));
        state[L"repairFailed"] = Json(!isolated && updates::ReadTime(L"RepairFailed")!=0);
        if (!loaded.deployedVersion.empty()) {
            try { state[L"versionOrder"]=Json::Number(updates::Version(loaded.deployedVersion).Compare(updates::Version(L"" APP_RELEASE_VERSION))); }
            catch (const automation::Invalid&) { /* Unknown version, do not suggest an update. */ }
        }
        state[L"deployed"] = Json(loaded.deployed);
        state[L"hasSettings"] = Json(loaded.hasSettings);
        state[L"validArguments"] = Json(loaded.validArguments);
        state[L"notice"] = Json(loaded.notice);
        state[L"options"] = Options(loaded.options);
        state[L"defaultDirectory"] = Json(paths.defaultDirectory);
        state[L"preferences"] = Preferences(isolated);
        if (setup::chatroute::Available(isolated)) {
            const auto entry = setup::chatroute::Registration(paths);
            state[L"chatRoute"] = Json(GetFileAttributesW(entry.c_str()) != INVALID_FILE_ATTRIBUTES);
        }
        state[L"payloadBytes"] = Json::Number(setup::EmbeddedPayload(GetModuleHandleW(nullptr)).size);
        Deliver(state, *output);
        return ERROR_SUCCESS;
    } catch (const std::bad_alloc&) { return ERROR_NOT_ENOUGH_MEMORY; }
    catch (const automation::IoError& error) { return error.code; }
    catch (...) { return ERROR_INVALID_DATA; }
}

extern "C" uint32_t setup_bridge_action(uint32_t action, const uint8_t* requestBytes, size_t requestLength,
    const uint8_t* pathBytes, size_t pathsLength, uintptr_t owner,
    SetupBridgeBuffer* output, uint32_t* commit) noexcept {
    if (!output || output->data || output->length || !commit) return ERROR_INVALID_PARAMETER;
    *commit = 0;
    try {
        if (!requestBytes || !requestLength || requestLength > automation::contract::JsonBytes) return ERROR_INVALID_PARAMETER;
        const auto request = automation::ParseJson({reinterpret_cast<const char*>(requestBytes), requestLength});
        setup::Paths paths;
        // A preview only checks the supplied text. Still validate any explicit harness paths.
        const bool fixedPage = action == SETUP_OPEN_LOCATION && request.Has(L"location") &&
            (request.At(L"location").text == L"project" || request.At(L"location").text == L"report");
        if (pathBytes || pathsLength || (action != SETUP_VALIDATE && action != SETUP_FEEDBACK && !fixedPage))
            Require(ResolvePaths(pathBytes, pathsLength, paths));
        if (action == SETUP_VALIDATE) {
            const auto options = ParseOptions(request);
            std::wstring arguments, directory;
            auto result = setup::BuildArguments(options, arguments);
            if (result) result = setup::NormalizeDirectory(options.directory, directory);
            auto response = Json::Object();
            response[L"valid"] = Json(static_cast<bool>(result));
            response[L"arguments"] = Json(std::move(arguments));
            response[L"errors"] = Json::Object();
            response[L"detail"] = Json(std::move(result.message));
            response[L"nativeError"] = Json::Number(result.code);
            Deliver(response, *output);
            return ERROR_SUCCESS;
        }
        const bool isolated = pathBytes != nullptr;
        const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (FAILED(com)) return static_cast<uint32_t>(com);
        struct Apartment { ~Apartment() { CoUninitialize(); } } apartment;
        auto response = Json::Object();
        if (action == SETUP_DETECT) {
            request.Fields({L"protocol", L"host"});
            const auto& protocol = request.At(L"protocol").String(16);
            const auto& host = request.At(L"host").String(1024);
            // Isolated sessions never inspect the user's proxy applications/configuration.
            setup::ProxyDetection found;
            if (!isolated) found = setup::DetectProxyPort(protocol, host);
            else if (host != L"127.0.0.1" && host != L"localhost") found.message = l10n::Text("proxy.localonly");
            else if (protocol != L"http" && protocol != L"socks5") found.message = l10n::Text("proxy.httpsmanual");
            else found = {L"7897", l10n::Format("proxy.detected", {{"source", l10n::Text("ui.detect.fixture")}}), l10n::Text("ui.detect.fixture")};
            response[L"port"] = Json(found.port); response[L"message"] = Json(found.message); response[L"source"] = Json(found.source);
        } else if (action == SETUP_SAVE) {
            auto options = ParseOptions(request);
            if (isolated) setup::CheckIsolatedPath(paths, setup::Join(options.directory, setup::LauncherName));
            automation::UserLock operation;
            const DWORD locked = operation.AcquireForSetup(paths, isolated);
            if (locked) throw setup::Result{locked, l10n::Text("error.busy")};
            setup::Loaded previous;
            Require(setup::Load(paths, previous));
            const HMODULE module = GetModuleHandleW(nullptr);
            const auto payload = setup::EmbeddedPayload(module);
            if (!payload.data) throw automation::IoError(ERROR_RESOURCE_DATA_NOT_FOUND);
            // Normalize before writes; the UI receives the exact deployed value.
            std::wstring normalized;
            Require(setup::NormalizeDirectory(options.directory, normalized));
            options.directory.swap(normalized);
            std::wstring target;
            const auto result = setup::Apply(paths, options, payload, target, isolated);
            const auto outcome = DescribeCommit(result.commit);
            *commit = outcome.code; // No allocation between Apply and publishing its outcome.
            auto tasks = Json::Array();
            auto warnings = Json::Array();
            std::wstring detail = result.message;
            PCWSTR message = outcome.message;
            if (result.commit == setup::CommitState::Committed) {
                if (!isolated && !setup::ProvisionUpdate(paths,&options)) warnings.array.emplace_back(L"ui.update.pending");
                const bool wroteEnv = options.proxy && options.codexEnv;
                const bool startup = options.startup && !startupReminderShown;
                setup::StartupReport report;
                auto closed = setup::ChatGPTCloseResult::NeedsManualExit;
                if (!isolated) setup::ui::CompleteSave(startup, wroteEnv, report, closed);
                // In test sessions the actions remain explicit follow-ups, never real OS changes.
                if (isolated) isolatedCodexEnv = options.codexEnv;
                else if (!setup::ui::SaveCodexEnvPreference(options.codexEnv)) warnings.array.emplace_back(L"setup.status.envunsaved");
                if (wroteEnv) {
                    message = closed == setup::ChatGPTCloseResult::Closed ? L"setup.quit.closed"
                        : closed == setup::ChatGPTCloseResult::NotRunning ? L"setup.quit.absent" : L"setup.quit.manual";
                    if (closed == setup::ChatGPTCloseResult::NeedsManualExit) tasks.array.emplace_back(L"restart");
                } else if (!previous.managedTarget.empty() && !automation::SamePath(previous.managedTarget, target)) message = L"setup.status.keptold";
                if (startup) {
                    startupReminderShown = true;
                    tasks.array.emplace_back(L"startup");
                    if (!isolated) detail = report.Message();
                }
            }
            response[L"commit"] = Json(outcome.name);
            response[L"message"] = Json(message); response[L"detail"] = Json(detail);
            response[L"tasks"] = std::move(tasks); response[L"warnings"] = std::move(warnings);
            response[L"conflictDirectory"] = Json(result.conflictDirectory);
            response[L"nativeError"] = Json::Number(result.code);
            response[L"options"] = Options(options);
        } else if (action == SETUP_CHATROUTE) {
            Deliver(response, *output);
            try { setup::chatroute::Configure(paths, request, isolated, *commit); }
            catch (...) { setup_bridge_free(output); throw; }
            return ERROR_SUCCESS;
        } else if (action == SETUP_QUERY_UPDATE) {
            if (isolated) throw automation::IoError(ERROR_ACCESS_DENIED);
            response=updates::Query(request);
        } else if (action == SETUP_LOCAL_UPDATE) {
            request.Fields({L"directory",L"from",L"tag",L"retry"});
            if (request.Has(L"retry")) {
                request.Fields({L"retry"});
                if (!request.At(L"retry").Bool() || !setup::PendingUpdate(paths) || !setup::ProvisionUpdate(paths,nullptr,isolated))
                    throw automation::IoError(ERROR_RETRY);
                *commit=1;
            } else if (request.Has(L"tag")) {
                const auto url=updates::Link(request.At(L"tag").String(128));
                if (isolated || reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr,L"open",url.c_str(),nullptr,nullptr,SW_SHOWNORMAL))<=32)
                    throw automation::IoError(ERROR_ACCESS_DENIED);
            } else {
                const auto& directory=request.At(L"directory").String(MAX_PATH);
                if (isolated) setup::CheckIsolatedPath(paths,setup::Join(directory,setup::LauncherName));
                const auto outcome=setup::UpdateInstalled(paths,setup::EmbeddedPayload(GetModuleHandleW(nullptr)),
                    directory,request.At(L"from").String(127),isolated);
                *commit=DescribeCommit(outcome.commit).code;
                Require(outcome);
                // A failed registration need not have created a retryable record.
                const bool failed = !isolated && !setup::ProvisionUpdate(paths,nullptr);
                response[L"checkerFailed"] = Json(failed);
                response[L"pendingUpdate"] = Json((failed || isolated) && setup::PendingUpdate(paths));
                response[L"version"]=Json(L"" APP_RELEASE_VERSION);
            }
        } else if (action == SETUP_PROGRAM_SETTINGS) {
            response = setup::programs::ProgramSettings(paths,request,isolated,*commit);
        } else if (action == SETUP_SETTING_FILE) {
            request.Fields({});
            std::wstring path;
            if (!isolated) Require(setup::ui::ChoosePath(reinterpret_cast<HWND>(owner), true, L"", path, true));
            response[L"path"] = Json(path);
        } else if (action == SETUP_SET_PROGRAM_ENABLED) {
            Deliver(response, *output);
            try { setup::programs::SetEnabled(paths, request, isolated); }
            catch (...) { setup_bridge_free(output); throw; }
            *commit = 1;
            return ERROR_SUCCESS;
        } else if (action == SETUP_OPEN_PROGRAM_LINK) {
            request.Fields({L"id", L"field", L"url", L"requireVerified", L"candidate", L"sourceProof"});
            const auto& id = request.At(L"id").String(128);
            const auto& field = request.At(L"field").String(16);
            const auto& url = request.At(L"url").String(chain::display::MaxUrl);
            const bool verification = field == L"verification";
            const bool requireVerified = verification || (request.Has(L"requireVerified") && request.At(L"requireVerified").Bool());
            if (!chain::ValidId(id) || (!verification && field != L"projectUrl" && field != L"issuesUrl") ||
                !chain::display::WebLink(url)) return ERROR_INVALID_PARAMETER;
            // Never use a free-form browser command. Recheck the exact URL the user saw.
            ProgramList list;
            if (request.Has(L"candidate") || request.Has(L"sourceProof")) {
                auto row = OnlineRow(paths, request, isolated);
                if (!requireVerified || !row.Has(L"sourceProof") || !request.Has(L"sourceProof") ||
                    row.At(L"sourceProof").String() != request.At(L"sourceProof").String(64)) return ERROR_RETRY;
                list.entries.array.push_back(std::move(row));
            } else {
                if (verification && url != setup::programs::EmbeddedCatalog().url) return ERROR_RETRY;
                const setup::programs::Catalog emptyCatalog;
                std::vector<std::wstring> targets;
                ListRegistered(paths.defaultDirectory, list, targets, isolated ? automation::ParentPath(paths.defaultDirectory) : L"",
                    requireVerified ? setup::programs::EmbeddedCatalog() : emptyCatalog, id);
            }
            const auto match = std::find_if(list.entries.array.begin(), list.entries.array.end(), [&](const Json& row) {
                if (row.At(L"id").String() != id || (requireVerified && !row.Has(L"verification"))) return false;
                if (verification) return row.At(L"verification").String() == url;
                return row.Has(L"display") && row.At(L"display").Has(field.c_str()) &&
                    row.At(L"display").At(field.c_str()).String() == url;
            });
            if (match == list.entries.array.end()) return ERROR_RETRY;
            if (!isolated && reinterpret_cast<INT_PTR>(ShellExecuteW(reinterpret_cast<HWND>(owner), L"open", url.c_str(),
                nullptr, nullptr, SW_SHOWNORMAL)) <= 32) return ERROR_OPEN_FAILED;
        } else if (action == SETUP_FEEDBACK) {
            request.Fields({L"operation"});
            const auto& mode = request.At(L"operation").String(16);
            static std::atomic_bool testRecording{notice::journal::DefaultEnabled};
            if (mode == L"enable" || mode == L"disable") {
                if (isolated) testRecording = mode == L"enable";
                else if (!notice::journal::Configure(mode == L"enable")) return ERROR_WRITE_FAULT;
            } else if (mode != L"status" && mode != L"history") throw automation::Invalid("feedback-operation");
            diagnostics::History recent;
            if (mode == L"history" && !isolated) {
                recent = diagnostics::Recent();
            } else {
                const auto enabled = isolated ? std::optional<bool>{testRecording.load()} : notice::journal::ReadEnabled();
                if (!enabled) recent.status = L"unknown";
                else if (!*enabled) recent.status = L"off";
                else if (mode == L"history") recent = diagnostics::RecentAt(paths.defaultDirectory);
            }
            const std::wstring_view status(recent.status);
            response[L"recording"] = Json(status != L"off" && status != L"unknown");
            response[L"status"] = Json(recent.status);
            response[L"history"] = Json(std::move(recent.text));
        } else if (action == SETUP_VERIFICATION) {
            response=VerificationPreferences(request,isolated);
        } else if (action == SETUP_LIST_PROGRAMS) {
            if (request.Has(L"candidates")) {
                response[L"proofs"] = OnlineProofs(paths,request,isolated,response);
            } else {
                request.Fields({});
                DeliverPrograms(paths, isolated, *output);
                return ERROR_SUCCESS;
            }
        } else if (action == SETUP_DIRECTORY || action == SETUP_ADD_PROGRAM) {
            const bool program = action == SETUP_ADD_PROGRAM;
            request.Fields({L"initial", L"testSelection"});
            std::wstring selected;
            const auto initial = request.Has(L"initial") ? request.At(L"initial").String() : paths.defaultDirectory;
            if (request.Has(L"testSelection")) {
                if (!isolated) throw automation::Invalid("test-selection-disabled");
                selected = request.At(L"testSelection").String();
            } else Require(setup::ui::ChoosePath(reinterpret_cast<HWND>(owner), program, initial, selected));
            if (isolated && !selected.empty()) {
                setup::CheckIsolatedPath(paths, program ? selected : setup::Join(selected, setup::LauncherName));
            }
            if (program && !selected.empty()) {
                response[L"entry"] = Program(selected);
                response[L"path"] = Json(selected);
                automation::UserLock operation;
                const DWORD locked = operation.AcquireForSetup(paths, isolated);
                if (locked) throw setup::Result{locked, l10n::Text("error.busy")};
                if (isolated) {
                    const auto folder = setup::Join(paths.defaultDirectory, companions::Folder);
                    setup::CheckIsolatedPath(paths, setup::CompanionShortcutPath(folder, selected));
                }
                // Complete the reply allocation before the immediately effective write.
                Deliver(response, *output);
                try { Require(setup::AddCompanionProgram(paths, selected)); }
                catch (...) { setup_bridge_free(output); throw; }
                *commit = 1;
                return ERROR_SUCCESS;
            } else response[L"entry"] = Json{};
            response[L"path"] = Json(selected);
        } else if (action == SETUP_OPEN_LOCATION) {
            request.Fields({L"location"});
            const auto& location = request.At(L"location").String(32);
            const bool programConflict = location == L"program-conflict";
            if (fixedPage) {
                const auto page = location == L"project" ? project::Page::Home : project::Page::Report;
                if (!isolated && !project::Open(reinterpret_cast<HWND>(owner), page)) return ERROR_OPEN_FAILED;
            } else if (location == L"windows") {
                if (!isolated) Require(setup::OpenStartupSettings(reinterpret_cast<HWND>(owner)));
            } else if (location != L"startup" && location != L"deployment" && location != L"conflict" && !programConflict) {
                throw automation::Invalid("unknown-location");
            } else if (!isolated || location == L"conflict" || programConflict) {
                automation::UserLock operation;
                const DWORD locked = operation.AcquireForSetup(paths, isolated);
                if (locked) throw setup::Result{locked, l10n::Text("error.busy")};
                std::wstring folder;
                if (programConflict) {
                    folder = setup::Join(paths.defaultDirectory, companions::Folder);
                    automation::CheckPlainPath(folder);
                    const auto attributes = GetFileAttributesW(folder.c_str());
                    if (attributes == INVALID_FILE_ATTRIBUTES) throw automation::IoError(GetLastError());
                    if (!(attributes & FILE_ATTRIBUTE_DIRECTORY)) throw automation::IoError(ERROR_DIRECTORY);
                } else if (location == L"startup") Require(setup::EnsureCompanionFolder(paths, folder));
                else {
                    setup::Loaded loaded;
                    const auto status = setup::Load(paths, loaded);
                    if (location == L"conflict") {
                        if (status) throw automation::IoError(ERROR_NOT_FOUND);
                        if (status.conflictDirectory.empty()) throw status;
                        folder = status.conflictDirectory;
                    } else { Require(status); folder = loaded.options.directory; }
                }
                if (!isolated) {
                    SHELLEXECUTEINFOW info{sizeof(info)};
                    info.fMask = SEE_MASK_FLAG_NO_UI; info.hwnd = reinterpret_cast<HWND>(owner);
                    info.lpVerb = L"open"; info.lpFile = folder.c_str(); info.nShow = SW_SHOWNORMAL;
                    if (!ShellExecuteExW(&info)) throw automation::IoError(GetLastError());
                }
            }
        } else if (action == SETUP_PREFERENCES) {
            request.Fields({L"dark", L"language"});
            // Validate the whole request before changing either preference.
            const bool dark = request.At(L"dark").Bool();
            const auto& language = request.At(L"language").String(LOCALE_NAME_MAX_LENGTH - 1);
            if (language == L"auto") l10n::UseSystem();
            else if (!l10n::Select(language)) throw automation::Invalid("unknown-language");
            auto warnings = Json::Array();
            if (isolated) isolatedDark = dark;
            else {
                if (!setup::ui::SaveDarkPreference(dark)) warnings.array.emplace_back(L"setup.status.themeunsaved");
                if (!setup::ui::SaveLanguagePreference()) warnings.array.emplace_back(L"setup.language.unsaved");
            }
            response[L"preferences"] = Preferences(isolated);
            response[L"warnings"] = std::move(warnings);
        } else throw automation::Invalid("unknown-ui-command");
        Deliver(response, *output);
        return ERROR_SUCCESS;
    } catch (const setup::Result& result) {
        try { DeliverError(result, *output); } catch (...) {}
        return result.code;
    } catch (const std::bad_alloc&) { return ERROR_NOT_ENOUGH_MEMORY; }
    catch (const automation::IoError& error) { return error.code; }
    catch (const automation::Invalid& error) {
        if ((action==SETUP_PROGRAM_SETTINGS || action==SETUP_SET_PROGRAM_ENABLED) && !strcmp(error.what(),"launcher-v2-required"))
            return ERROR_REVISION_MISMATCH;
        return ERROR_INVALID_DATA;
    }
    catch (...) { return ERROR_INVALID_DATA; }
}

extern "C" uint32_t setup_bridge_commit_mcp(const uint16_t* path, const uint16_t* backupId,
    const uint8_t* before, size_t beforeLength, const uint8_t* after, size_t afterLength,
    const uint8_t* rebased, size_t rebasedLength, uint32_t* commit) noexcept {
    if (!commit || !path || !backupId || !before || !after || beforeLength > 1024 * 1024 || afterLength > 1024 * 1024
        || rebasedLength > 1024 * 1024 || (!rebased && rebasedLength) || (rebased && !*backupId))
        return ERROR_INVALID_PARAMETER;
    *commit = 0;
    try {
        automation::UserLock owner;
        if (auto error=owner.Acquire(reinterpret_cast<const wchar_t*>(path),250)) return error;
        const auto view = [](const uint8_t* data, size_t length) {
            return std::string_view(length ? reinterpret_cast<const char*>(data) : "", length);
        };
        const auto base = rebased ? std::optional{view(rebased, rebasedLength)} : std::nullopt;
        const auto result = setup::ReplaceCodexConfig(reinterpret_cast<const wchar_t*>(path),
            view(before, beforeLength), view(after, afterLength),
            reinterpret_cast<const wchar_t*>(backupId), base, true);
        *commit = DescribeCommit(result.commit).code;
        return result.code;
    } catch (const automation::IoError& error) { return error.code; }
    catch (...) { *commit = 3; return ERROR_GEN_FAILURE; }
}
extern "C" int32_t setup_bridge_headless(const uint16_t* tail, size_t tailLength,
    const uint8_t* pathBytes, size_t pathsLength) noexcept {
    static_assert(sizeof(wchar_t) == sizeof(uint16_t), "Windows UTF-16 ABI required");
    if (!tail || !tailLength || tailLength > 32766) return 20;
    try {
        const std::wstring arguments(reinterpret_cast<const wchar_t*>(tail), tailLength);
        if (arguments.find(L'\0') != arguments.npos) return 20;
        setup::Paths paths;
        if (pathBytes || pathsLength) {
            if (!ResolvePaths(pathBytes, pathsLength, paths)) return 50;
            return setup::RunSetupCommandLine(GetModuleHandleW(nullptr), arguments, &paths, IsolatedStartup);
        }
        return setup::RunSetupCommandLine(GetModuleHandleW(nullptr), arguments);
    } catch (...) { return 50; }
}

extern "C" uint32_t setup_bridge_acquire_gui(const uint16_t* windowClass, void** session, void** user) noexcept {
    if (!windowClass || !*windowClass || !session || !user || session == user) return ERROR_INVALID_PARAMETER;
    return setup::AcquireGuiInstance(reinterpret_cast<PCWSTR>(windowClass), *session, *user);
}

extern "C" int32_t setup_bridge_compatibility(const uint8_t* pathBytes, size_t size, const uint16_t* windowClass) noexcept {
    if (!windowClass || !*windowClass) return ERROR_INVALID_PARAMETER;
    try {
        setup::Paths paths;
        if (pathBytes || size) {
            const auto status = ResolvePaths(pathBytes, size, paths);
            if (!status) return static_cast<int32_t>(status.code);
        }
        return setup::RunNativeSetup(GetModuleHandleW(nullptr), SW_SHOWNORMAL, true, reinterpret_cast<PCWSTR>(windowClass),
            pathBytes ? &paths : nullptr);
    } catch (const std::bad_alloc&) { return ERROR_NOT_ENOUGH_MEMORY; }
    catch (...) { return ERROR_INVALID_DATA; }
}

extern "C" void setup_bridge_show_bootstrap_error(uint32_t compatibilityFailed) noexcept {
    MessageBoxW(nullptr, l10n::Text(compatibilityFailed ? "setup.error.compatibility" : "setup.error.webviewstart"),
        l10n::Text("setup.error.open"), MB_OK | MB_ICONERROR);
}
