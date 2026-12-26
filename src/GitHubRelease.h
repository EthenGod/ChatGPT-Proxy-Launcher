// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "GitHubSources.h"
#include <set>

namespace setup::programs::github {
enum class Format { Metadata, Catalog, Manifest, Policy };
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
    std::shared_ptr<const SettingsGrants> grants;
    Json build = Json::Object();
    Json history = Json::Object();
    std::map<std::wstring, DWORD> sizes;
    std::wstring url;
    std::wstring reference;
    bool project = false;
    std::wstring proof;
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
        Check(Hex(sha,40) && sha.find_first_not_of(L'0') != sha.npos);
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
    // Direct assets bind the raw JSON bytes. The normalized policy is checked by Candidate.
    if (rule.At(L"release").At(L"method").String()==L"manifest" && version==rule.At(L"minimumVersion").String())
        Check(build.At(L"manifestSha256").String()==rule.At(L"launchPolicySha256").String());
    const auto& files = build.At(L"files");
    const auto& dependencies = rule.At(L"dependencies").array;
    Check(files.type == Json::Type::Object && files.object.size() == dependencies.size());
    for (const auto& file : dependencies) Check(Hex(files.At(file.String().c_str()).String(),64));
    for (auto field : {L"schemaVersion",L"repositoryId",L"tag",L"sourceCommit"}) build.object.erase(field);
}
// The release tag may name a suite. Only a digest-checked manifest identifies its component.
inline std::wstring Digest(const Json& asset) {
    const auto& digest = asset.At(L"digest").String(71);
    Check(asset.At(L"state").String() == L"uploaded" && digest.substr(0,7) == L"sha256:" && Hex(digest.substr(7),64));
    return digest.substr(7);
}
template<class Read, class Get>
Json FindManifest(Read& metadata, Get& get, const std::wstring& base, const Json& rule,
    const std::wstring& version, Json& build, const std::wstring& first, long long releaseId) {
    const auto& name = rule.At(L"release").At(L"asset").String();
    std::set<long long> checked;
    size_t downloads = 0;
    auto inspect = [&](const Json& release) -> Json {
        if (release.At(L"draft").Bool() || release.At(L"prerelease").Bool() || !release.At(L"immutable").Bool() ||
            !checked.insert(Id(release.At(L"id"))).second) return {};
        const auto& assets = release.At(L"assets");
        Check(assets.type == Json::Type::Array && assets.array.size() <= 128);
        if (assets.array.empty()) return {};
        auto identity = Identify(release, base);
        if (!identity.At(L"assets").Has(name.c_str())) return {};
        const auto& asset = identity.At(L"assets").At(name.c_str());
        const auto digest = Digest(asset);
        const auto size = static_cast<size_t>(asset.At(L"size").Integer(1, MaxDocument));
        Check(++downloads <= 6);
        const auto& bytes = get(base + L"/releases/assets/" + std::to_wstring(Id(asset.At(L"id"))), Format::Manifest);
        Check(bytes.size() == size && Sha256(bytes) == digest);
        auto candidate = Document(bytes);
        Check(Id(candidate.At(L"repositoryId")) == Id(rule.At(L"repositoryId")) &&
            candidate.At(L"tag").String() == identity.At(L"tag").String() &&
            candidate.At(L"id").String() == rule.At(L"id").String());
        const auto& actual = candidate.At(L"version").String(32);
        if (chain::CompareVersion(actual,version) != 0) return {};
        build = std::move(candidate);
        return identity;
    };
    auto match = inspect(metadata(first));
    if (releaseId) {
        // A signed directory names one immutable release. Repackaging the same component
        // under a newer suite tag must not substitute a different release for this one.
        Check(match.type == Json::Type::Object && Id(match.At(L"release")) == releaseId);
        return match;
    }
    if (match.type == Json::Type::Object) return match;
    for (int page = 1; page <= 2; ++page) {
        const auto releases = metadata(base + L"/releases?per_page=6&page=" + std::to_wstring(page));
        Check(releases.type == Json::Type::Array && releases.array.size() <= 6);
        for (const auto& item : releases.array) {
            auto found = inspect(item);
            if (found.type == Json::Type::Object) return found;
        }
        if (releases.array.size() < 6) break;
    }
    throw automation::Invalid("github-no-release");
}

template<class Get>
Release Inspect(const Json& rule, const std::wstring& version, Get& get, bool project, long long releaseId = 0) {
    Check(chain::CompareVersion(version, rule.At(L"minimumVersion").String()) >= 0);
    const auto& name = rule.At(L"repository").String();
    const auto base = L"/repos/" + name;
    auto metadata = [&](const std::wstring& path) { return Document(get(path, Format::Metadata), MaxMetadata); };
    const auto& release = rule.At(L"release");
    const bool manifest = release.At(L"method").String() == L"manifest";
    // Only prefetch public metadata for the reviewed repository. No asset until its identity matches.
    Check(!releaseId || manifest);
    std::wstring first;
    if (manifest) {
        first = base + L"/releases/" + (releaseId ? std::to_wstring(releaseId) : L"latest");
        get.Prefetch(first);
    }
    Repository(metadata(base), name, Id(rule.At(L"repositoryId")), Id(rule.At(L"ownerId")));
    Release result;
    result.project = project;
    auto& build = result.build;
    Json identity;
    if (manifest) {
        identity = FindManifest(metadata, get, base, rule, version, build, first, releaseId);
    } else {
        const auto expected = Expand(release.At(L"tagTemplate").String(), version, true);
        get.Prefetch(base + L"/git/ref/tags/" + expected);
        identity = Identify(metadata(base + L"/releases/tags/" + expected), base);
        Check(identity.At(L"tag").String() == expected);
        build[L"files"] = Json::Object();
        for (const auto& [path, assetName] : AssetNames(rule, version)) {
            const auto& asset = identity.At(L"assets").At(assetName.c_str());
            result.sizes.emplace(path, static_cast<DWORD>(asset.At(L"size").Integer(1, 8*1024*1024)));
            const Json hash(Digest(asset));
            if (path == rule.At(L"entry").String()) build[L"entrySha256"] = hash;
            else if (path == L"companion.json") build[L"manifestSha256"] = hash;
            else if (path == L"companion.ui.json") build[L"displaySha256"] = hash;
            else build[L"files"][path.c_str()] = hash;
        }
    }
    const auto tag = identity.At(L"tag").String();
    const auto ref = TagRef(metadata, base, tag);
    result.reference = Hash(ref.At(L"object"));
    identity[L"commit"] = Json(ResolveTag(metadata, base, ref));
    if (manifest) ValidateBuild(build, rule, identity, version);
    for (auto key : {L"entry",L"name",L"id"}) build[key] = rule.At(key);
    build[L"version"] = Json(version);
    result.url = L"https://github.com/" + name + L"/releases/tag/" + tag;
    auto& history = result.history;
    for (auto key : {L"release", L"published", L"tag", L"commit"}) history[key] = identity.At(key);
    history[L"version"] = Json(version);
    history[L"component"] = Json(Hash(build));
    history[L"identity"] = Json(Hash(identity));
    history[L"rule"] = Json(Hash(rule));
    // A classification change invalidates links but must not reset the rollback history.
    result.proof = project ? Sha256("project:" + automation::WriteJson(history)) : Hash(history);
    Check(Hex(result.proof,64));
    return result;
}

inline std::wstring CatalogPath(const wchar_t* file) {
    return std::wstring(L"/repos/EthenGod/ChatGPT-Launcher-Verified-Programs/contents/") + file + L"?ref=main";
}
// A separate read phase prevents same-batch reuse from satisfying both sides of a race check.
template<class Get>
void Confirm(Release& result, const Json& rule, Get& get, bool customSettings) {
    auto metadata = [&](const std::wstring& path) { return Document(get(path, Format::Metadata), MaxMetadata); };
    const auto& name = rule.At(L"repository").String();
    const auto base = L"/repos/" + name;
    const auto& history = result.history;
    const auto endpoint = base + L"/releases/" + std::to_wstring(Id(history.At(L"release")));
    get.Prefetch(endpoint);
    get.Prefetch(base + L"/git/ref/tags/" + history.At(L"tag").String());
    const std::wstring directory = L"EthenGod/ChatGPT-Launcher-Verified-Programs";
    const auto dirBase = L"/repos/" + directory;
    Repository(metadata(dirBase), directory, 1506028113, 168217836);
    auto again = Identify(metadata(endpoint), base);
    again[L"commit"] = history.At(L"commit");
    Check(Hash(again) == history.At(L"identity").String());
    const auto current = TagRef(metadata, base, history.At(L"tag").String());
    Check(Hash(current.At(L"object")) == result.reference);
    // Recheck ownership and the live directory in parallel, after inspecting the pinned release.
    get.Prefetch(base);
    if (result.project) get.Prefetch(CatalogPath(L"trusted-projects.json"), Format::Catalog);
    else if (customSettings) get.Prefetch(CatalogPath(L"settings-rules.json"), Format::Catalog);
    Check(TrustedProject(get.LiveRules(false),rule));
    if (result.project) Check(TrustedProject(get.LiveRules(true),rule));
    if (customSettings) {
        result.source = rule;
        result.grants = get.LiveSettings();
    }
    Repository(metadata(base), name, Id(rule.At(L"repositoryId")), Id(rule.At(L"ownerId")));
}

inline bool MatchesLocal(const Release& release, const chain::Entry& entry, const Json& overrides,
    chain::ManifestSnapshot& manifest, const chain::display::Snapshot& display, const std::wstring& isolatedRoot) {
    const bool custom = overrides.Has(L"settings");
    if (custom && (release.source.type != Json::Type::Object ||
        !release.grants || !AllowedSettings(overrides, release.source, true, *release.grants))) return false;
    return MatchesBuild(release.build,entry,overrides,manifest,display,isolatedRoot,
        release.sizes.empty() ? nullptr : &release.sizes,custom ? &release.source : nullptr);
}
} // namespace setup::programs::github
