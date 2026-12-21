// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "CompanionDisplay.h"
#include "SetupProgramToggle.h"
#include "SetupChatRoute.h"
#include <algorithm>

namespace setup::programs {
struct Catalog {
    std::wstring url;
    std::map<std::wstring, std::map<std::wstring, Json>> programs;
};

inline bool Hex(const std::wstring& text, size_t size) {
    return text.size() == size && text.find_first_not_of(L"0123456789abcdef") == text.npos;
}

// Only the build's immutable resource can establish provenance. A missing or
// malformed catalog leaves ordinary protocol recognition fully functional.
inline Catalog LoadCatalog(const Json& snapshot) {
    Catalog result;
    const auto& commit = snapshot.At(L"commit").String(40);
    const auto& catalog = snapshot.At(L"catalog");
    const auto& items = catalog.At(L"programs");
    if (!Hex(commit, 40) || catalog.At(L"schemaVersion").Integer(1, 1) != 1 ||
        items.type != Json::Type::Array || items.array.size() > 128) return {};
    result.url = L"https://github.com/EthenGod/ChatGPT-Launcher-Verified-Programs/blob/" + commit + L"/catalog.json";
    for (const auto& item : items.array) {
        const auto& id = item.At(L"id").String(128);
        const auto& version = item.At(L"version").String(32);
        if (!chain::ValidId(id) || !result.programs[id].emplace(version, item).second) return {};
    }
    return result;
}
inline const Catalog& EmbeddedCatalog() {
    static const Catalog catalog = []() -> Catalog {
        try { return LoadCatalog(automation::ParseJson(chatroute::Asset(109, false), 65536)); }
        catch (const automation::Invalid&) { return {}; }
        catch (const IoError&) { return {}; }
    }();
    return catalog;
}

inline bool MatchesFile(const std::wstring& file, const std::wstring& base, const std::wstring& digest) {
    constexpr DWORD limit = 8 * 1024 * 1024;
    if (!Hex(digest, 64)) return false;
    automation::CheckPathUnderRoot(file, base);
    return chain::display::SmallFile(file, limit) && Sha256(automation::ReadBytes(file, limit)) == digest;
}

inline void NormalizeRoute(Json& manifest) {
    auto& config = manifest[L"config"];
    config.Fields({L"socksPort", L"rtcSocksPort", L"quicSocksPort", L"requestElevation"});
    config.At(L"socksPort").Integer(1, 65535);
    config.At(L"rtcSocksPort").Integer(0, 65535);
    config.At(L"quicSocksPort").Integer(0, 65535);
    config.At(L"requestElevation").Bool();
    config[L"socksPort"] = Json::Number(1080);
    config[L"rtcSocksPort"] = Json::Number(0);
    config[L"quicSocksPort"] = Json::Number(0);
    config[L"requestElevation"] = Json(false);
}

// Use the exact manifest and labels already parsed for this row. Never reopen
// them between parsing and verification or reuse an earlier matching result.
inline bool MatchesBuild(const Json& item, const chain::Entry& entry, const Json& overrides,
    Json manifest, std::string_view display, const std::wstring& isolatedRoot) {
    try {
        if (entry.kind != companions::Kind::Exe || display.empty() || entry.id != item.At(L"id").String() ||
            entry.version != item.At(L"version").String() || entry.name != item.At(L"name").String() ||
            manifest.At(L"entry").At(L"path").String() != item.At(L"entry").String()) return false;
        overrides.Fields({L"enabled"});
        if (entry.id == chatroute::Id) NormalizeRoute(manifest);
        const auto& definition = item.At(L"manifestSha256").String(64);
        const auto& labels = item.At(L"displaySha256").String(64);
        if (!Hex(definition, 64) || !Hex(labels, 64) || Sha256(automation::WriteJson(manifest)) != definition ||
            Sha256(display) != labels) return false;
        const auto base = automation::ParentPath(entry.manifestPath);
        if (!isolatedRoot.empty()) automation::CheckPathUnderRoot(entry.manifestPath, isolatedRoot);
        if (!MatchesFile(entry.target, base, item.At(L"entrySha256").String(64))) return false;
        const auto& files = item.At(L"files");
        if (files.type != Json::Type::Object || files.object.size() > 8) return false;
        for (const auto& [name, digest] : files.object) {
            if (name.empty() || name.size() > 256 || name.front() == L'/' || name.find(L"..") != name.npos ||
                name.find_first_of(L"\\:%") != name.npos) return false;
            auto path = name;
            std::replace(path.begin(), path.end(), L'/', L'\\');
            if (!MatchesFile(Join(base, path), base, digest.String(64))) return false;
        }
        return true;
    } catch (const automation::Invalid&) { return false; }
    catch (const IoError&) { return false; }
}
} // namespace setup::programs
