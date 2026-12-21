// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "CompanionManifest.h"
#include "SetupCommandLine.h"
#include "SetupProgramIcons.h"
#include <wincrypt.h>
#include <cstring>
#include <memory>

namespace setup::programs {
using automation::IoError;
using automation::Json;

inline std::wstring Sha256(std::string_view bytes) {
    BYTE digest[32];
    DWORD length = sizeof(digest);
    if (!CryptHashCertificate2(L"SHA256", 0, nullptr, reinterpret_cast<const BYTE*>(bytes.data()),
        static_cast<DWORD>(bytes.size()), digest, &length) || length != sizeof(digest)) return {};
    constexpr wchar_t digits[] = L"0123456789abcdef";
    std::wstring result;
    result.reserve(64);
    for (const auto value : digest) {
        result += digits[value >> 4];
        result += digits[value & 15];
    }
    return result;
}

// The page needs a revision, never the extension's private config or full registration.
inline std::wstring RegistrationRevision(const Json& record) {
    auto digest = Sha256(automation::WriteJson(record));
    return digest.empty() ? L"" : L"reg:" + digest;
}

template<typename File>
std::wstring FileRevision(const File& data, bool enabled) {
    const auto stamp = [](DWORD hi, DWORD lo) { return std::to_wstring((static_cast<ULONGLONG>(hi) << 32) | lo); };
    return (enabled ? L"on:" : L"off:") + stamp(data.ftCreationTime.dwHighDateTime, data.ftCreationTime.dwLowDateTime)
        + L":" + stamp(data.ftLastWriteTime.dwHighDateTime, data.ftLastWriteTime.dwLowDateTime)
        + L":" + stamp(data.nFileSizeHigh, data.nFileSizeLow);
}

inline void SetRegistration(const Paths& paths, const std::wstring& id, const std::wstring& revision,
    bool enabled, bool isolated) {
    if (!chain::ValidId(id)) throw IoError(ERROR_INVALID_PARAMETER);
    const auto file = Join(Join(paths.defaultDirectory, automation::contract::RegistryFolder), id + L".json");
    if (isolated) CheckIsolatedPath(paths, file);
    const auto bytes = automation::ReadBytes(file);
    const auto record = automation::ParseJson(bytes);
    if (RegistrationRevision(record) != revision) throw IoError(ERROR_RETRY);
    const auto& manifest = record.At(L"manifestPath").String();
    if (enabled) {
        if (ui::ClassifyProgramDrive(manifest) != ui::ProgramDrive::Local) throw IoError(ERROR_NOT_READY);
        if (isolated) CheckIsolatedPath(paths, manifest);
    }
    auto change = Json::Object();
    change[L"schemaVersion"] = Json::Number(automation::contract::SetupApi);
    change[L"id"] = Json(id);
    change[L"overrides"] = record.At(L"overrides");
    auto& overrides = change[L"overrides"];
    if ((!overrides.Has(L"enabled") || overrides.At(L"enabled").Bool()) == enabled) throw IoError(ERROR_RETRY);
    overrides[L"enabled"] = Json(enabled);
    auto warnings = Json::Array();
    bool saved = false;
    try {
        chain::RegistryCommand(L"companion-configure", paths, L"", id, change, false, saved, warnings, &bytes);
    } catch (const automation::Invalid& error) {
        if (!saved) {
            if (!strcmp(error.what(), "dependency-unavailable")) throw IoError(ERROR_DEPENDENCY_NOT_FOUND);
            if (!strcmp(error.what(), "legacy-entry-conflict")) throw IoError(ERROR_ALREADY_EXISTS);
            throw;
        }
    } catch (...) {
        // Constructing a dependency warning can fail after the atomic write.
        if (!saved) throw;
    }
}

// The launcher scans only the first level. Parking the entry keeps old launchers
// compatible, and never renames the target of a shortcut.
inline void SetFile(const Paths& paths, const std::wstring& leaf, const std::wstring& revision,
    bool enabled, bool isolated) {
    const auto kind = companions::FileKind(leaf.c_str());
    if (kind == companions::Kind::Unknown || leaf.size() > 255 || leaf.find_first_of(L"\\/:*?\"<>|") != leaf.npos)
        throw IoError(ERROR_INVALID_PARAMETER);
    const auto active = Join(paths.defaultDirectory, companions::Folder);
    const auto parked = Join(active, companions::DisabledFolder);
    const auto source = Join(enabled ? parked : active, leaf);
    const auto target = Join(enabled ? active : parked, leaf);
    if (isolated) {
        CheckIsolatedPath(paths, source);
        CheckIsolatedPath(paths, target);
    }
    automation::CheckPathUnderRoot(source, paths.defaultDirectory);
    automation::CheckPathUnderRoot(target, paths.defaultDirectory);
    Link link;
    const bool shortcut = kind == companions::Kind::Link;
    // Shell link readers need not share DELETE. Recheck the revision on the rename handle below.
    if (enabled && shortcut && !ReadLink(source, link, true)) throw IoError(ERROR_BAD_FORMAT);
    automation::Handle file(CreateFileW(source.c_str(), DELETE | FILE_READ_ATTRIBUTES, FILE_SHARE_READ, nullptr,
        OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!file) throw IoError(GetLastError());
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(file.value, &info)) throw IoError(GetLastError());
    if ((info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) ||
        FileRevision(info, !enabled) != revision) throw IoError(ERROR_RETRY);
    if (enabled) {
        const auto& program = shortcut ? link.target : target;
        if (!companions::ValidTarget(program.c_str(), link.arguments.c_str(), link.directory.c_str()))
            throw IoError(ERROR_BAD_FORMAT);
        const auto local = [](const std::wstring& path) { return ui::ClassifyProgramDrive(path) == ui::ProgramDrive::Local; };
        for (const auto& record : chain::ReadRegistry(paths.defaultDirectory, chain::RegistrationJson::Discard, local)) {
            if (record.error.empty() && record.entry.enabled && automation::SamePath(record.entry.target, program))
                throw IoError(ERROR_ALREADY_EXISTS);
        }
    } else if (!CreateDirectoryW(parked.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
        throw IoError(GetLastError());
    }
    automation::CheckPathUnderRoot(target, paths.defaultDirectory);
    const auto bytes = static_cast<DWORD>(target.size() * sizeof(wchar_t));
    const auto length = static_cast<DWORD>(sizeof(FILE_RENAME_INFO)) + bytes;
    auto storage = std::make_unique<BYTE[]>(length);
    auto* rename = reinterpret_cast<FILE_RENAME_INFO*>(storage.get());
    rename->ReplaceIfExists = FALSE;
    rename->FileNameLength = bytes;
    memcpy(rename->FileName, target.c_str(), bytes);
    if (!SetFileInformationByHandle(file.value, FileRenameInfo, rename, length)) throw IoError(GetLastError());
}

inline void SetEnabled(const Paths& paths, const Json& request, bool isolated) {
    request.Fields({L"key", L"revision", L"enabled"});
    const auto& key = request.At(L"key").String(255);
    const auto& revision = request.At(L"revision").String(80);
    const bool enabled = request.At(L"enabled").Bool();
    automation::UserLock operation;
    if (const auto error = operation.AcquireForSetup(paths, isolated)) throw IoError(error);
    if (revision.rfind(L"reg:", 0) == 0) SetRegistration(paths, key, revision, enabled, isolated);
    else SetFile(paths, key, revision, enabled, isolated);
}
} // namespace setup::programs
