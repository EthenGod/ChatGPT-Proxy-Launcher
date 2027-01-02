// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "CompanionDisplay.h"
#include "CompanionSettings.h"
#include "SetupProgramToggle.h"
#include "SetupChatRoute.h"
#include "FileSha256.h"
#include <algorithm>
#include <set>

namespace setup::programs {
// Reviewed independently of the downloaded bytes. The digest covers the commit and exact catalog.
inline constexpr wchar_t SnapshotSha256[] = L"a04010b852428d6720626d306e3d2a170316baf9ed74688546d53ffad561d62c";

inline constexpr wchar_t SourceSnapshotSha256[] = L"177e3e87c78b26cf2f2831b8724f3cdf565992d110977448728c3a523c2f8693";

inline constexpr wchar_t ProjectSnapshotSha256[] = L"7a694f4de890e1c08ce0e86fe4ccc3558f9847805b84e4b6573c227b12f5ac27";

inline constexpr wchar_t SettingsSnapshotSha256[] = L"74f80242b4275606689c4779f7ec8728dc79ffd8eaa46781e2ea334c507cdba6";

struct Catalog {
    std::wstring url;
    std::map<std::wstring, std::map<std::wstring, Json>> programs;
};

inline bool Hex(const std::wstring& text, size_t size) {
    return text.size() == size && text.find_first_not_of(L"0123456789abcdef") == text.npos;
}

using SettingsGrants = std::map<std::wstring, std::set<std::wstring>>;
inline SettingsGrants Grants(const Json& catalog) {
    catalog.Fields({L"schemaVersion",L"rules"});
    catalog.At(L"schemaVersion").Integer(1,1);
    const auto& rules = catalog.At(L"rules");
    if (rules.type != Json::Type::Array || rules.array.size() > 128) throw automation::Invalid("invalid-settings-directory");
    SettingsGrants result;
    std::set<std::wstring> ids;
    for (const auto& rule : rules.array) {
        rule.Fields({L"scope",L"id",L"version",L"policySha256",L"keys"});
        const auto& scope = rule.At(L"scope").String();
        const auto& id = rule.At(L"id").String();
        const auto& version = rule.At(L"version").String();
        const auto& policy = rule.At(L"policySha256").String();
        const auto& keys = rule.At(L"keys").array;
        const auto binding = scope + L"/" + id + L"@" + version;
        if ((scope != L"fixed" && scope != L"github") || !chain::ValidId(id) || !Hex(policy,64) || keys.empty() ||
            keys.size() > 32 || !ids.insert(binding).second) throw automation::Invalid("invalid-settings-binding");
        chain::CompareVersion(version,version);
        auto& allowed = result[binding + L":" + policy];
        for (const auto& key : keys)
            if (!chain::settings::Key(key.String()) || !allowed.insert(key.String()).second) throw automation::Invalid("invalid-settings-key");
    }
    return result;
}
inline const SettingsGrants& EmbeddedGrants() {
    static const SettingsGrants grants = []() -> SettingsGrants {
        try {
            const auto data = chatroute::Asset(111,false);
            if (data.size() > 65536 || Sha256(data) != SettingsSnapshotSha256) return {};
            const auto json = automation::ParseJson(data);
            if (!Hex(json.At(L"commit").String(),40)) return {};
            return Grants(json.At(L"catalog"));
        } catch (const automation::Invalid&) { return {}; }
        catch (const IoError&) { return {}; }
    }();
    return grants;
}
// The manifest parser validates every value and binds the destination. A grant only narrows the keys.
inline bool AllowedSettings(const Json& overrides, const Json& rule, bool source, const SettingsGrants& grants) {
    overrides.Fields({L"enabled",L"settings"});
    if (!overrides.Has(L"settings")) return true;
    const auto& values = overrides.At(L"settings");
    if (values.type != Json::Type::Object) return false;
    const auto& version = rule.At(source ? L"minimumVersion" : L"version").String();
    const auto& policy = rule.At(source ? L"launchPolicySha256" : L"manifestSha256").String();
    const auto match = grants.find((source ? L"github/" : L"fixed/") + rule.At(L"id").String() + L"@" + version + L":" + policy);
    if (match == grants.end()) return false;
    for (const auto& pair : values.object) if (!match->second.count(pair.first)) return false;
    return true;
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
inline Catalog ApprovedCatalog(std::string_view bytes) {
    if (bytes.empty() || bytes.size() > 65536 || Sha256(bytes) != SnapshotSha256) return {};
    return LoadCatalog(automation::ParseJson(bytes));
}

inline const Catalog& EmbeddedCatalog() {
    static const Catalog catalog = []() -> Catalog {
        try { return ApprovedCatalog(chatroute::Asset(109, false)); }
        catch (const automation::Invalid&) { return {}; }
        catch (const IoError&) { return {}; }
    }();
    return catalog;
}

// Keep every matched file open until the last digest has been checked.
// A locked file or offline placeholder must not turn verification into a download.
inline DWORD VerificationSize(const automation::Handle& locked) {
    BY_HANDLE_FILE_INFORMATION info{};
    if (!locked || !GetFileInformationByHandle(locked.value, &info) || !automation::PlainFileAvailable(info.dwFileAttributes) ||
        info.nNumberOfLinks != 1 || info.nFileSizeHigh || info.nFileSizeLow > 8 * 1024 * 1024) return 0;
    return info.nFileSizeLow;
}
inline DWORD LockForVerification(const std::wstring& file, const std::wstring& base, automation::Handle& locked) {
    if (!automation::PlainFileAvailable(automation::CheckPathUnderRoot(file, base))) {
        locked.Reset();
        return 0;
    }
    locked.Reset(CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_OPEN_NO_RECALL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    return VerificationSize(locked);
}
inline bool MatchesFile(const std::wstring& file, const std::wstring& base,
    const std::wstring& digest, automation::Handle& locked, DWORD expectedSize = 0) {
    if (!Hex(digest, 64)) return false;
    const auto size = LockForVerification(file, base, locked);
    if (!size || (expectedSize && size != expectedSize)) return false;
    const auto nibble = [](wchar_t digit) { return digit <= L'9' ? digit - L'0' : digit - L'a' + 10; };
    BYTE expected[32];
    for (size_t i = 0; i < sizeof(expected); ++i)
        expected[i] = static_cast<BYTE>((nibble(digest[2*i]) << 4) | nibble(digest[2*i+1]));
    return integrity::MatchesSha256(locked.value, size, expected);
}

inline void NormalizeRoute(Json& manifest) {
    auto& config = manifest[L"config"];
    if (manifest.Has(L"settings")) {
        config.Fields({L"requestElevation"});
        config.At(L"requestElevation").Bool();
        auto& settings = manifest[L"settings"].array;
        if ((settings.size() != 3 && settings.size() != 4) || settings[0].At(L"key").String() != L"socksPort" ||
            settings[1].At(L"key").String() != L"rtc" || settings[2].At(L"key").String() != L"quic")
            throw automation::Invalid("invalid-route-settings");
        settings[0].At(L"default").Integer(1,65535);
        settings[1].At(L"default").Bool();
        settings[2].At(L"default").Bool();
        if (settings.size() == 4) {
            if (settings[3].At(L"key").String() != L"udpRoute" ||
                !route::ValidUdpPolicy(settings[3].At(L"default").String(69)))
                throw automation::Invalid("invalid-route-policy");
            settings[3][L"default"] = Json(manifest.At(L"version").String()==L"0.6.0" ? L"" : L"uot1");
        }
        settings[0][L"default"] = Json::Number(1080);
        settings[1][L"default"] = Json(false);
        settings[2][L"default"] = Json(false);
        config[L"requestElevation"] = Json(false);
        return;
    }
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

// Fixed builds and manifest releases use canonical JSON. Individual assets must match byte for byte.
inline bool MatchesBuild(const Json& item, const chain::Entry& entry, const Json& overrides,
    chain::ManifestSnapshot& snapshot, const chain::display::Snapshot& labelsFile, const std::wstring& isolatedRoot,
    const std::map<std::wstring, DWORD>* sizes = nullptr,
    const Json* liveSource = nullptr, const SettingsGrants& grants = EmbeddedGrants()) {
    try {
        auto& manifest = snapshot.document;
        const auto& raw = snapshot.bytes;
        const auto& display = labelsFile.bytes;
        // The exact handles used for parsing remain locked until all package digests match.
        if (raw.empty() || display.empty() || VerificationSize(snapshot.file) != raw.size() ||
            VerificationSize(labelsFile.file) != display.size() ||
            (snapshot.registration && !VerificationSize(snapshot.registration))) return false;
        if (entry.kind != companions::Kind::Exe || entry.id != item.At(L"id").String() ||
            entry.version != item.At(L"version").String() || entry.name != item.At(L"name").String() ||
            manifest.At(L"entry").At(L"path").String() != item.At(L"entry").String()) return false;
        if (!AllowedSettings(overrides, liveSource ? *liveSource : item, liveSource != nullptr, grants)) return false;
        const auto& definition = item.At(L"manifestSha256").String(64);
        const auto& labels = item.At(L"displaySha256").String(64);
        if (!Hex(definition, 64) || !Hex(labels, 64) || Sha256(display) != labels) return false;
        if (sizes) {
            if (raw.size() != sizes->at(L"companion.json") ||
                display.size() != sizes->at(L"companion.ui.json") || Sha256(raw) != definition) return false;
        } else {
            if (entry.id == chatroute::Id) NormalizeRoute(manifest);
            if (Sha256(automation::WriteJson(manifest)) != definition) return false;
        }
        const auto base = automation::ParentPath(entry.manifestPath);
        if (!isolatedRoot.empty()) automation::CheckPathUnderRoot(entry.manifestPath, isolatedRoot);
        const auto& files = item.At(L"files");
        if (files.type != Json::Type::Object || files.object.size() > 8 ||
            (entry.id == chatroute::Id && !files.Has(L"sdk/WinDivert.dll"))) return false;
        automation::Handle locks[9];
        const auto size = [&](const std::wstring& name) -> DWORD { return sizes ? sizes->at(name) : 0; };
        if (!MatchesFile(entry.target, base, item.At(L"entrySha256").String(64), locks[0],
            size(item.At(L"entry").String()))) return false;
        size_t next = 1;
        for (const auto& [name, digest] : files.object) {
            if (name.empty() || name.size() > 256 || name.front() == L'/' || name.find(L"..") != name.npos ||
                name.find_first_of(L"\\:%") != name.npos) return false;
            auto path = name;
            std::replace(path.begin(), path.end(), L'/', L'\\');
            if (!MatchesFile(Join(base, path), base, digest.String(64), locks[next++], size(name))) return false;
        }
        return true;
    } catch (const automation::Invalid&) { return false; }
    catch (const IoError&) { return false; }
}
} // namespace setup::programs
