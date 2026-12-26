// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "CompanionManifest.h"

// Presentation is deliberately outside the launch manifest. No metadata I/O,
// URL handling or artwork decoding on the launcher's dispatch path.
namespace chain::display {
using automation::Json;
inline constexpr size_t MaxBytes = 8192;
inline constexpr size_t MaxUrl = 1024;

inline bool WebLink(std::wstring_view value) {
    constexpr std::wstring_view scheme = L"https://";
    if (value.size() > MaxUrl || value.substr(0, scheme.size()) != scheme) return false;
    value.remove_prefix(scheme.size());
    const auto domain = value.substr(0, value.find_first_of(L"/?#"));
    if (domain.empty() || domain.size() > 253 || domain.find(L'.') == domain.npos) return false;
    size_t start = 0;
    while (start < domain.size()) {
        const auto end = domain.find(L'.', start);
        const auto part = domain.substr(start, end - start);
        if (part.empty() || part.size() > 63 || part.front() == L'-' || part.back() == L'-') return false;
        for (const auto ch : part) {
            if ((ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z')) continue;
            if (end == domain.npos || (ch != L'-' && (ch < L'0' || ch > L'9'))) return false;
        }
        if (end == domain.npos) break;
        start = end + 1;
    }
    if (domain.back() == L'.') return false;
    for (const auto ch : value.substr(domain.size())) {
        if (ch <= 32 || ch >= 127 || std::wstring_view(L"\\\"<>^{}|").find(ch) != value.npos) return false;
    }
    return true;
}

inline void CopyText(const Json& input, Json& out, PCWSTR key, size_t limit) {
    if (!input.Has(key)) return;
    const auto& field = input.At(key);
    if (field.type != Json::Type::String || field.text.size() > limit ||
        field.text.find_first_not_of(L" \u3000") == std::wstring::npos) return;
    for (const auto ch : field.text) {
        if (ch < 32 || (ch >= 0x7f && ch <= 0x9f) || (ch >= 0x2028 && ch <= 0x202e) ||
            (ch >= 0x2066 && ch <= 0x2069)) return;
    }
    out[key] = field;
}
inline void Labels(const Json& source, Json& out) {
    CopyText(source, out, L"displayName", 80);
    CopyText(source, out, L"description", 512);
}
inline bool SmallFile(const std::wstring& path, DWORD maximum) {
    WIN32_FILE_ATTRIBUTE_DATA info{};
    return GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info) &&
        !(info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_OFFLINE)) &&
        !info.nFileSizeHigh && info.nFileSizeLow && info.nFileSizeLow <= maximum;
}
inline std::wstring IconPath(const std::wstring& base, const std::wstring& name) {
    if (name.size() <= 4 || name.size() > 128 || _wcsicmp(name.c_str() + name.size() - 4, L".ico") ||
        name.find_first_of(L"\\/:%") != name.npos || base.find(L'%') != base.npos) return {};
    const auto file = Join(base, name);
    automation::CheckPathUnderRoot(file, base);
    return SmallFile(file, 256 * 1024) ? file : L"";
}

struct Snapshot {
    automation::Handle file;
    std::string bytes;
};

// Only return bounded presentation fields. Never pass the raw document to a view.
inline Json Read(const Entry& entry, const std::wstring& isolatedRoot, setup::LinkIcon& icon,
    Snapshot* snapshot = nullptr) {
    auto out = Json::Object();
    out[L"version"] = Json(entry.version);
    try {
        const auto& manifest = entry.manifestPath;
        const auto dot = manifest.find_last_of(L'.');
        const auto base = automation::ParentPath(manifest);
        const auto file = manifest.substr(0, dot > base.size() ? dot : manifest.npos) + L".ui.json";
        if (!isolatedRoot.empty()) automation::CheckPathUnderRoot(file, isolatedRoot);
        if (!SmallFile(file, MaxBytes)) return out;
        auto bytes = snapshot ? automation::ReadLockedBytes(file, snapshot->file, MaxBytes)
                              : automation::ReadBytes(file, MaxBytes);
        const auto source = automation::ParseJson(bytes, MaxBytes);
        if (source.At(L"schemaVersion").Integer(1, 1) != 1 || source.At(L"id").String(128) != entry.id) return out;
        Labels(source, out);
        CopyText(source, out, L"developer", 100);
        for (auto key : {L"projectUrl", L"issuesUrl"}) {
            if (!source.Has(key)) continue;
            const auto& url = source.At(key);
            if (url.type == Json::Type::String && WebLink(url.text)) out[key] = url;
        }
        if (source.Has(L"translations")) {
            const auto& translations = source.At(L"translations");
            auto labels = Json::Object();
            for (auto language : {L"zh-CN", L"en-US", L"ja-JP"}) {
                if (!translations.Has(language)) continue;
                auto text = Json::Object();
                Labels(translations.At(language), text);
                if (!text.object.empty()) labels[language] = std::move(text);
            }
            if (!labels.object.empty()) out[L"translations"] = std::move(labels);
        }
        if (source.Has(L"icon")) {
            const auto& name = source.At(L"icon").String(128);
            if (name == L"builtin:network" || name == L"builtin:terminal" || name == L"builtin:app")
                out[L"icon"] = Json(name);
            else icon.path = IconPath(base, name);
        }
        if (snapshot && icon.path.empty()) snapshot->bytes = std::move(bytes);
    } catch (const automation::Invalid&) {
        // Malformed, mismatched or unreadable artwork must not disable a program.
    } catch (const automation::IoError&) {}
    return out;
}
} // namespace chain::display
