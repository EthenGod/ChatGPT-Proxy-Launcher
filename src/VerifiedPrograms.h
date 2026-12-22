// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "CompanionDisplay.h"
#include "SetupProgramToggle.h"
#include "SetupChatRoute.h"
#include "FileSha256.h"
#include <algorithm>

namespace setup::programs {
// Reviewed independently of the downloaded bytes. The digest covers the commit and exact catalog.
inline constexpr wchar_t SnapshotSha256[] = L"a04010b852428d6720626d306e3d2a170316baf9ed74688546d53ffad561d62c";

inline constexpr wchar_t SourceSnapshotSha256[] = L"c994a9f6cf996779c4e569150c0ee52260d4ad333156e4566b295d8bc670fcf7";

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
inline DWORD LockForVerification(const std::wstring& file, const std::wstring& base, automation::Handle& locked) {
    automation::CheckPathUnderRoot(file, base);
    locked.Reset(CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_OPEN_NO_RECALL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    constexpr DWORD reject = FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE |
        FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS;
    if (!locked || !GetFileInformationByHandle(locked.value, &info) || (info.dwFileAttributes & reject) ||
        info.nNumberOfLinks != 1 || info.nFileSizeHigh || info.nFileSizeLow > 8 * 1024 * 1024) return 0;
    return info.nFileSizeLow;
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
    Json manifest, std::string_view display, const std::wstring& isolatedRoot,
    const std::map<std::wstring, DWORD>* sizes = nullptr, std::string_view raw = {}) {
    try {
        if (entry.kind != companions::Kind::Exe || display.empty() || entry.id != item.At(L"id").String() ||
            entry.version != item.At(L"version").String() || entry.name != item.At(L"name").String() ||
            manifest.At(L"entry").At(L"path").String() != item.At(L"entry").String()) return false;
        overrides.Fields({L"enabled"});
        if (entry.id == chatroute::Id) NormalizeRoute(manifest);
        const auto& definition = item.At(L"manifestSha256").String(64);
        const auto& labels = item.At(L"displaySha256").String(64);
        if (!Hex(definition, 64) || !Hex(labels, 64) || Sha256(display) != labels) return false;
        if (sizes) {
            if (raw.empty() || raw.size() != sizes->at(L"companion.json") ||
                display.size() != sizes->at(L"companion.ui.json") || Sha256(raw) != definition) return false;
        } else if (Sha256(automation::WriteJson(manifest)) != definition) return false;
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
