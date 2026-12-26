// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "VerifiedPrograms.h"
#include <set>

namespace setup::programs::github {
using Rules = std::map<std::wstring, Json>;
using Names = std::set<std::wstring>;
inline void Check(bool ok) {
    if (!ok) throw automation::Invalid("github-source-mismatch");
}
inline long long Id(const Json& number) { return number.Integer(1, 9007199254740991LL); }
inline std::wstring Lower(std::wstring s) {
    for (auto& c : s) if (c >= L'A' && c <= L'Z') c += L'a' - L'A';
    return s;
}
inline bool Token(std::wstring_view text, std::wstring_view extra = L"_.-") {
    return !text.empty() && text.find(L"..") == text.npos && std::all_of(text.begin(), text.end(), [&](wchar_t c) {
        return (c >= L'0' && c <= L'9') || (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z') || extra.find(c) != extra.npos;
    });
}
inline void CheckPath(const std::wstring& path, bool executable) {
    Check(!path.empty() && path.size() <= (executable ? 128u : 256u));
    const auto lower = Lower(path);
    if (executable) {
        Check(lower.size() > 4 && lower.substr(lower.size()-4) == L".exe" && lower.front() != L' ' &&
            Token(lower.substr(0, lower.size()-4), L" _-"));
    }
    for (size_t first = 0;;) {
        const auto slash = lower.find(L'/', first);
        const auto part = lower.substr(first, slash-first);
        if (!executable) Check(Token(part, slash == lower.npos ? L"_.-" : L"_-") &&
            part.front() != L'.' && part.back() != L'.');
        const auto stem = part.substr(0, part.find_first_of(L". "));
        Check(stem != L"con" && stem != L"prn" && stem != L"aux" && stem != L"nul" &&
            !(stem.size() == 4 && (stem.substr(0,3) == L"com" || stem.substr(0,3) == L"lpt") &&
                stem[3] >= L'0' && stem[3] <= L'9'));
        if (slash == lower.npos) break;
        first = slash + 1;
    }
}
inline Names Paths(const Json& rule) {
    const auto& entry = rule.At(L"entry").String(128);
    CheckPath(entry, true);
    Names paths{entry, L"companion.json", L"companion.ui.json"};
    const auto& dependencies = rule.At(L"dependencies");
    Check(dependencies.type == Json::Type::Array && dependencies.array.size() <= 8);
    for (const auto& dependency : dependencies.array) {
        const auto& file = dependency.String(256);
        CheckPath(file, false);
        Check(paths.insert(file).second);
    }
    Names seen;
    for (const auto& path : paths) Check(seen.insert(Lower(path)).second);
    for (const auto& path : seen)
        for (auto slash = path.find(L'/'); slash != path.npos; slash = path.find(L'/', slash + 1))
            Check(!seen.count(path.substr(0, slash)));
    if (rule.At(L"id").String() == chatroute::Id) Check(paths.count(L"sdk/WinDivert.dll") != 0);
    return paths;
}
inline std::wstring Expand(std::wstring pattern, const std::wstring& version, bool tag) {
    const auto marker = pattern.find(L"{version}");
    Check(!pattern.empty() && pattern.size() <= (tag ? 96u : 160u) && (tag ? marker != pattern.npos : marker != 0));
    if (marker != pattern.npos) pattern.replace(marker, 9, version);
    Check(Token(pattern) && pattern.front() != L'.' && pattern.size() <= (tag ? 128u : 192u));
    return pattern;
}
inline std::map<std::wstring, std::wstring> AssetNames(const Json& rule, const std::wstring& version) {
    const auto& release = rule.At(L"release");
    const auto& method = release.At(L"method").String();
    const auto paths = Paths(rule);
    if (method == L"manifest") {
        release.Fields({L"method", L"asset"});
        const auto& name = release.At(L"asset").String(160);
        Check(Token(name) && name.front() != L'.' && name.size() > 5 && name.substr(name.size()-5) == L".json");
        return {{L"", name}};
    }
    Check(method == L"assets");
    release.Fields({L"method", L"tagTemplate", L"assets"});
    Expand(release.At(L"tagTemplate").String(), version, true);
    const auto& mapping = release.At(L"assets");
    Check(mapping.object.size() == paths.size());
    std::map<std::wstring, std::wstring> result;
    Names used;
    for (const auto& path : paths) {
        auto name = Expand(mapping.At(path.c_str()).String(), version, false);
        Check(used.insert(Lower(name)).second);
        result.emplace(path, std::move(name));
    }
    return result;
}
inline Rules LoadRules(const Json& doc) {
    doc.Fields({L"schemaVersion", L"sources"});
    const auto& items = doc.At(L"sources");
    Check(doc.At(L"schemaVersion").Integer(1,1) == 1 && items.type == Json::Type::Array && items.array.size() <= 128);
    Rules result;
    for (const auto& rule : items.array) {
        rule.Fields({L"type",L"id",L"name",L"developer",L"repository",L"repositoryId",L"ownerId",
            L"minimumVersion",L"entry",L"dependencies",L"launchPolicySha256",L"release"});
        const auto& id = rule.At(L"id").String(128);
        const auto& repo = rule.At(L"repository").String(140);
        const auto slash = repo.find(L'/');
        Check(slash > 0 && slash <= 39 && repo.size() - slash <= 101 && Token(repo.substr(0,slash), L"-") &&
            repo.front() != L'-' && repo[slash-1] != L'-' && Token(repo.substr(slash+1)) && repo[slash+1] != L'.');
        Id(rule.At(L"repositoryId"));
        Id(rule.At(L"ownerId"));
        const auto& minimum = rule.At(L"minimumVersion").String(32);
        chain::CompareVersion(minimum, minimum);
        Check(rule.At(L"type").String() == L"github" && chain::ValidId(id) &&
            !rule.At(L"name").String(80).empty() && !rule.At(L"developer").String(100).empty() &&
            Hex(rule.At(L"launchPolicySha256").String(),64) && result.emplace(id,rule).second);
        AssetNames(rule, minimum);
    }
    return result;
}
inline Rules ApprovedRules(std::string_view bytes, std::wstring_view pin = SourceSnapshotSha256) {
    if (bytes.size() > 65536 || Sha256(bytes) != pin) return {};
    const auto snapshot = automation::ParseJson(bytes);
    Check(Hex(snapshot.At(L"commit").String(), 40));
    return LoadRules(snapshot.At(L"catalog"));
}
inline const Rules& EmbeddedRules() {
    static const Rules rules = []() -> Rules {
        try { return ApprovedRules(chatroute::Asset(110, false)); }
        catch (const automation::Invalid&) { return {}; }
        catch (const IoError&) { return {}; }
    }();
    return rules;
}

inline const Rules& EmbeddedProjects() {
    static const Rules projects = []() -> Rules {
        try { return ApprovedRules(chatroute::Asset(117, false), ProjectSnapshotSha256); }
        catch (const automation::Invalid&) { return {}; }
        catch (const IoError&) { return {}; }
    }();
    return projects;
}
inline bool TrustedProject(const Rules& projects, const Json& source) {
    const auto match = projects.find(source.At(L"id").String());
    return match != projects.end() && automation::WriteJson(match->second) == automation::WriteJson(source);
}

// Never demote a pinned version to a less restrictive online check, even if the local digest failed.
inline std::wstring Candidate(const Catalog& fixed, const Json& rule, const chain::Entry& entry,
    const Json& record, chain::ManifestSnapshot& snapshot, const Json& display, std::string_view labels,
    const Rules& projects = EmbeddedProjects()) {
    try {
        auto& manifest = snapshot.document;
        const auto pinned = fixed.programs.find(entry.id);
        if (fixed.url.empty()) return {};
        if (pinned == fixed.programs.end() || pinned->second.empty()) {
            if (!TrustedProject(projects, rule)) return {};
        } else {
            if (pinned->second.count(entry.version)) return {};
            for (const auto& item : pinned->second) {
                if (item.second.At(L"developer").String() != rule.At(L"developer").String() ||
                    Lower(item.second.At(L"projectUrl").String()) != Lower(L"https://github.com/" + rule.At(L"repository").String()))
                    return {};
            }
        }
        const auto& minimum = rule.At(L"minimumVersion").String();
        if (!AllowedSettings(record.At(L"overrides"), rule, true, EmbeddedGrants())) return {};
        if (labels.empty() || entry.kind != companions::Kind::Exe || entry.id != rule.At(L"id").String() ||
            entry.name != rule.At(L"name").String() || chain::CompareVersion(entry.version, minimum) < 0 ||
            manifest.At(L"entry").At(L"path").String() != rule.At(L"entry").String() ||
            entry.manifestPath != Join(automation::ParentPath(entry.manifestPath), L"companion.json") ||
            display.At(L"developer").String() != rule.At(L"developer").String() ||
            display.At(L"projectUrl").String() != L"https://github.com/" + rule.At(L"repository").String()) return {};
        // The parsed tree belongs to this pass. Normalize it in place, leaving the locked bytes
        // and the actual entry untouched. The release digest still needs the real version.
        if (entry.id == chatroute::Id) NormalizeRoute(manifest);
        Json version(minimum);
        auto& actual = manifest[L"version"];
        actual.Swap(version);
        const auto policy = Sha256(automation::WriteJson(manifest));
        actual.Swap(version);
        if (policy != rule.At(L"launchPolicySha256").String()) return {};
        auto bytes = automation::WriteJson(record);
        bytes.reserve(bytes.size() + snapshot.bytes.size() + 1 + labels.size());
        bytes += snapshot.bytes;
        bytes += '\0';
        bytes += labels;
        return Sha256(bytes);
    } catch (const automation::Invalid&) { return {}; }
}
} // namespace setup::programs::github
