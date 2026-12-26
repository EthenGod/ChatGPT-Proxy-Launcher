// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "GitHubSources.h"
#include <set>

namespace setup::programs::github {
enum class Format { Metadata, Catalog, Manifest };
inline constexpr size_t MaxDocument = 60000, MaxMetadata = 256 * 1024;
inline Json Document(std::string_view bytes, size_t limit = MaxDocument) {
    Check(bytes.substr(0,3) != "\xef\xbb\xbf");
    return automation::ParseJson(bytes, limit);
}
inline std::wstring Hash(const Json& doc) {
    const auto hash = Sha256(automation::WriteJson(doc));
    Check(Hex(hash,64));
    return hash;
}
struct Release {
    Json source;
    SettingsGrants grants;
    Json build = Json::Object();
    Json history = Json::Object();
    std::map<std::wstring, DWORD> sizes;
    std::wstring url;
    std::wstring Proof() const { return Hash(history); }
};
inline void Repository(const Json& repo, const std::wstring& name, long long id, long long owner) {
    Check(repo.At(L"full_name").String() == name && Id(repo.At(L"id")) == id &&
        Id(repo.At(L"owner").At(L"id")) == owner && !repo.At(L"private").Bool() &&
        !repo.At(L"disabled").Bool() && !repo.At(L"archived").Bool());
}
inline std::wstring Date(const Json& value) {
    const auto& s = value.String(20);
    constexpr std::wstring_view format = L"0000-00-00T00:00:00Z";
    Check(s.size() == format.size());
    for (size_t i=0; i<s.size(); ++i)
        Check(format[i] == L'0' ? (s[i] >= L'0' && s[i] <= L'9') : s[i] == format[i]);
    return s;
}
inline Json Identify(const Json& latest, const std::wstring& base) {
    const auto& tag = latest.At(L"tag_name").String(128);
    const auto id = Id(latest.At(L"id"));
    Check(Token(tag) && tag.front() != L'.' && !latest.At(L"draft").Bool() &&
        !latest.At(L"prerelease").Bool() && latest.At(L"immutable").Bool() &&
        latest.At(L"url").String() == L"https://api.github.com" + base + L"/releases/" + std::to_wstring(id));
    auto data = Json::Object();
    data[L"release"] = Json::Number(id);
    data[L"published"] = Json(Date(latest.At(L"published_at")));
    data[L"tag"] = Json(tag);
    auto& assets = data[L"assets"] = Json::Object();
    Names names;
    std::set<long long> ids;
    const auto& list = latest.At(L"assets");
    Check(list.type == Json::Type::Array && !list.array.empty() && list.array.size() <= 128);
    for (const auto& asset : list.array) {
        const auto& name = asset.At(L"name").String(255);
        const auto assetId = Id(asset.At(L"id"));
        Check(!name.empty() && names.insert(Lower(name)).second && ids.insert(assetId).second);
        auto& item = assets[name.c_str()] = Json::Object();
        item[L"id"] = Json::Number(assetId);
        for (const auto key : {L"state", L"size", L"digest"}) item[key] = asset.At(key);
    }
    return data;
}
template<class Read>
Json TagRef(Read& metadata, const std::wstring& base, const std::wstring& tag) {
    auto ref = metadata(base + L"/git/ref/tags/" + tag);
    Check(ref.At(L"ref").String() == L"refs/tags/" + tag);
    return ref;
}
template<class Read>
std::wstring ResolveTag(Read& metadata, const std::wstring& base, Json ref) {
    for (int depth = 0; depth <= 3; ++depth) {
        const auto& object = ref.At(L"object");
        const auto sha = object.At(L"sha").String(40);
        Check(Hex(sha,40));
        const auto& type = object.At(L"type").String();
        if (type == L"commit") return sha;
        Check(depth < 3 && type == L"tag");
        ref = metadata(base + L"/git/tags/" + sha);
        Check(ref.At(L"sha").String() == sha);
    }
    throw automation::Invalid("github-tag-depth");
}
inline void ValidateBuild(Json& build, const Json& rule, const Json& identity, const std::wstring& version) {
    build.Fields({L"schemaVersion", L"repositoryId", L"tag", L"sourceCommit", L"id", L"version", L"entry",
        L"entrySha256", L"manifestSha256", L"displaySha256", L"files"});
    Check(build.At(L"schemaVersion").Integer(1,1) == 1 &&
        Id(build.At(L"repositoryId")) == Id(rule.At(L"repositoryId")) &&
        build.At(L"tag").String() == identity.At(L"tag").String() &&
        build.At(L"sourceCommit").String() == identity.At(L"commit").String() &&
        build.At(L"id").String() == rule.At(L"id").String() && build.At(L"version").String() == version &&
        build.At(L"entry").String() == rule.At(L"entry").String());
    for (auto field : {L"entrySha256",L"displaySha256",L"manifestSha256"}) Check(Hex(build.At(field).String(),64));
    const auto& files = build.At(L"files");
    const auto& dependencies = rule.At(L"dependencies").array;
    Check(files.type == Json::Type::Object && files.object.size() == dependencies.size());
    for (const auto& file : dependencies) Check(Hex(files.At(file.String().c_str()).String(),64));
    for (auto field : {L"schemaVersion",L"repositoryId",L"tag",L"sourceCommit"}) build.object.erase(field);
}
template<class Get>
Release Inspect(const Json& rule, const std::wstring& version, Get& get, bool customSettings = false) {
    Check(chain::CompareVersion(version, rule.At(L"minimumVersion").String()) >= 0);
    const auto& name = rule.At(L"repository").String();
    const auto base = L"/repos/" + name;
    auto metadata = [&](const std::wstring& path) { return Document(get(path, Format::Metadata), MaxMetadata); };
    const auto repository = [&] {
        Repository(metadata(base), name, Id(rule.At(L"repositoryId")), Id(rule.At(L"ownerId")));
    };
    const auto latest = [&] { return Identify(metadata(base + L"/releases/latest"), base); };
    const auto mappings = AssetNames(rule, version);
    repository();
    auto identity = latest();
    const auto tag = identity.At(L"tag").String();
    const auto& release = rule.At(L"release");
    const auto manifest = release.At(L"method").String() == L"manifest";
    if (!manifest) Check(Expand(release.At(L"tagTemplate").String(), version, true) == tag);
    const auto ref = TagRef(metadata, base, tag);
    const auto& target = ref.At(L"object");
    identity[L"commit"] = Json(ResolveTag(metadata, base, ref));
    Release result;
    auto& build = result.build;
    build[L"files"] = Json::Object();
    for (const auto& [path, assetName] : mappings) {
        const auto& asset = identity.At(L"assets").At(assetName.c_str());
        const auto& digest = asset.At(L"digest").String(71);
        Check(asset.At(L"state").String() == L"uploaded" && digest.substr(0,7) == L"sha256:" && Hex(digest.substr(7),64));
        const auto size = static_cast<DWORD>(asset.At(L"size").Integer(1, manifest ? MaxDocument : 8*1024*1024));
        if (manifest) {
            const auto bytes = get(base + L"/releases/assets/" + std::to_wstring(Id(asset.At(L"id"))), Format::Manifest);
            Check(bytes.size() == size && Sha256(bytes) == digest.substr(7));
            build = Document(bytes);
            ValidateBuild(build, rule, identity, version);
        } else {
            result.sizes.emplace(path, size);
            Json hash(digest.substr(7));
            if (path == rule.At(L"entry").String()) build[L"entrySha256"] = hash;
            else if (path == L"companion.json") build[L"manifestSha256"] = hash;
            else if (path == L"companion.ui.json") build[L"displaySha256"] = hash;
            else build[L"files"][path.c_str()] = hash;
        }
    }
    for (auto key : {L"entry",L"name",L"id"}) build[key] = rule.At(key);
    build[L"version"] = Json(version);

    // Only a rule already pinned in the EXE may survive a live revocation check.
    const std::wstring directory = L"EthenGod/ChatGPT-Launcher-Verified-Programs";
    const auto dirBase = L"/repos/" + directory;
    Repository(metadata(dirBase), directory, 1506028113, 168217836);
    const auto active = LoadRules(Document(get(dirBase + L"/contents/github-sources.json?ref=main", Format::Catalog)));
    const auto found = active.find(rule.At(L"id").String());
    const auto ruleHash = Hash(rule);
    Check(found != active.end() && Hash(found->second) == ruleHash);
    if (customSettings) {
        result.source = rule;
        result.grants = Grants(Document(get(dirBase + L"/contents/settings-rules.json?ref=main", Format::Catalog)));
    }
    auto again = latest();
    Check(again.At(L"tag").String() == tag);
    // Re-read the mutable reference. Its immutable target and nested objects need resolving only once.
    const auto current = TagRef(metadata, base, tag);
    const auto& now = current.At(L"object");
    Check(now.At(L"type").String() == target.At(L"type").String() &&
        now.At(L"sha").String() == target.At(L"sha").String());
    again[L"commit"] = identity.At(L"commit");
    const auto releaseHash = Hash(identity);
    Check(Hash(again) == releaseHash);
    repository();
    result.url = L"https://github.com/" + name + L"/releases/tag/" + tag;
    auto& history = result.history;
    for (auto key : {L"release", L"published", L"tag", L"commit"}) history[key] = identity.At(key);
    history[L"version"] = Json(version);
    history[L"component"] = Json(Hash(build));
    history[L"identity"] = Json(releaseHash);
    history[L"rule"] = Json(ruleHash);
    return result;
}

inline bool MatchesLocal(const Release& release, const chain::Entry& entry, const Json& overrides,
    const Json& manifest, std::string_view display, const std::wstring& isolatedRoot) {
    const auto base = automation::ParentPath(entry.manifestPath);
    if (!isolatedRoot.empty()) automation::CheckPathUnderRoot(entry.manifestPath, isolatedRoot);
    // Keep both metadata handles locked throughout the binary checks. Compare with the parsed row.
    automation::Handle definition, labels;
    const auto size = LockForVerification(entry.manifestPath,base,definition);
    if (!size || size > automation::contract::JsonBytes ||
        LockForVerification(Join(base,L"companion.ui.json"),base,labels) != display.size() || display.empty()) return false;
    automation::CheckFileContents(labels.value,display);
    std::string raw(size,'\0');
    DWORD got = 0;
    if (!ReadFile(definition.value,raw.data(),size,&got,nullptr) || got != size ||
        automation::WriteJson(automation::ParseJson(raw)) != automation::WriteJson(manifest)) return false;
    const bool custom = overrides.Has(L"settings");
    if (custom && (release.source.type != Json::Type::Object ||
        !AllowedSettings(overrides, release.source, true, release.grants))) return false;
    return MatchesBuild(release.build,entry,overrides,manifest,display,isolatedRoot,
        release.sizes.empty() ? nullptr : &release.sizes,raw,custom ? &release.source : nullptr);
}
} // namespace setup::programs::github
