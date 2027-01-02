// SPDX-License-Identifier: GPL-3.0-only
#include "CompanionManifest.h"
#include "DeploymentDiscovery.h"
#include "JsonFields.h"
#include <shlobj.h>
#include <algorithm>

namespace chain {
using automation::Invalid;
namespace rules = automation::contract;
namespace {
void OwnedRecord(const Record& r) {
    try {
        r.json.Fields({L"schemaVersion", L"managedBy", L"id", L"manifestPath", L"overrides"});
        if (r.json.At(L"schemaVersion").Integer(0, MAXDWORD) != rules::RegistrySchema || r.json.At(L"managedBy").String() != rules::ManagedBy || r.json.At(L"id").String() != r.id)
            throw Invalid("foreign-registration");
    } catch (const Invalid&) { throw automation::IoError(ERROR_ALREADY_EXISTS); }
}
void AtomicRecord(const std::wstring& path, const std::string& bytes, const std::string* previous) {
    if (bytes.size() > rules::JsonBytes) throw Invalid("registration-too-large");
    automation::CheckPlainPath(path);
    const auto folder = automation::ParentPath(path);
    const int error = SHCreateDirectoryExW(nullptr, folder.c_str(), nullptr);
    if (error != ERROR_SUCCESS && error != ERROR_ALREADY_EXISTS && error != ERROR_FILE_EXISTS) throw automation::IoError(static_cast<DWORD>(error));
    automation::CheckPlainPath(path);
    GUID id{}; if (FAILED(CoCreateGuid(&id))) throw automation::IoError(ERROR_NOT_ENOUGH_MEMORY);
    wchar_t guid[40]{};
    if (!StringFromGUID2(id, guid, 40)) throw automation::IoError(ERROR_INVALID_DATA);
    const auto temp = path + L"." + guid + L".tmp";
    struct Temp { std::wstring path; bool owned = false; ~Temp() { if (owned) DeleteFileW(path.c_str()); } } cleanup{temp};
    {
        automation::Handle file(CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!file) throw automation::IoError(GetLastError()); cleanup.owned = true; automation::WriteBytes(file.value, bytes);
    }
    if (previous && automation::ReadBytes(path) != *previous) throw automation::IoError(ERROR_RETRY);
    if (!MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_WRITE_THROUGH | (previous ? MOVEFILE_REPLACE_EXISTING : 0))) throw automation::IoError(GetLastError());
    cleanup.owned = false;
}
void RemoveRecord(const std::wstring& path, const std::string& previous) {
    try { automation::RemoveUnchangedFile(path, previous); }
    catch (const automation::IoError& e) {
        if (e.code == ERROR_RETRY || e.code == ERROR_READ_FAULT) throw Invalid("registration-changed");
        throw;
    }
}
void CheckLegacy(const setup::Paths& paths, const Entry& e) {
    const auto folder = Join(paths.defaultDirectory, companions::Folder);
    WIN32_FIND_DATAW d{};
    auto file = Join(folder, L"*");
    HANDLE h = FindFirstFileExW(file.c_str(), FindExInfoBasic, &d, FindExSearchNameMatch, nullptr, 0);
    if (h == INVALID_HANDLE_VALUE) return;
    struct Find { HANDLE h; ~Find() { FindClose(h); } } find{h};
    setup::LinkReader links;
    do {
        if (d.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        file.resize(folder.size() + 1);
        file.append(d.cFileName);
        if (automation::SamePath(file, e.target)) throw Invalid("legacy-entry-conflict");
        if (companions::FileKind(file.c_str()) == companions::Kind::Link) {
            setup::Link link;
            if (links.Read(file, link, true) && automation::SamePath(link.target, e.target)) throw Invalid("legacy-entry-conflict");
        }
    } while (FindNextFileW(h, &d));
}
Json Summary(const Record& r) {
    auto j = Json::Object(); j[L"id"] = Json(r.id); j[L"valid"] = Json(r.error.empty()); j[L"code"] = Json(r.error);
    if (r.error.empty()) { j[L"enabled"] = Json(r.entry.enabled); j[L"version"] = Json(r.entry.version); j[L"manifestPath"] = Json(r.entry.manifestPath); }
    return j;
}
void Warn(Json& warnings, PCWSTR code, const std::wstring& message = L"") {
    auto warning = Json::Object(); warning[L"code"] = Json(code); warning[L"message"] = Json(message); warnings.array.push_back(std::move(warning));
}
Record ReadOwned(const std::wstring& path, const std::wstring& id, std::string& bytes) {
    Record r; r.path = path; r.id = id; bytes = automation::ReadBytes(path);
    r.json = automation::ParseJson(bytes); OwnedRecord(r); return r;
}
// Use the same sorted fields and byte limit as an ordinary JSON object.
// Borrow the validated overrides only for this synchronous write.
std::string EncodeRecord(const Entry& entry, const Json& overrides) {
    const auto schema = Json::Number(rules::RegistrySchema);
    const automation::JsonField fields[] = {
        {L"id", entry.id}, {L"managedBy", rules::ManagedBy}, {L"manifestPath", entry.manifestPath},
        {L"overrides", std::cref(overrides)}, {L"schemaVersion", std::cref(schema)}
    };
    return automation::WriteBoundedObject(fields, rules::JsonBytes, "registration-too-large");
}
}
Json RegistryCommand(const std::wstring& operation, const setup::Paths& paths, const std::wstring& manifest,
    const std::wstring& inputId, const Json& request, bool replace, bool& committed, Json& warnings,
    const std::string* expectedRecord, bool settingsInManifest) {
    auto data = Json::Object(); committed = false;
    if (operation == L"companion-list") {
        const auto records = ReadRegistry(paths.defaultDirectory, RegistrationJson::Metadata);
        auto& entries = data[L"entries"] = Json::Array();
        entries.array.reserve(records.size());
        for (const auto& record : records) entries.array.push_back(Summary(record));
        return data;
    }
    std::wstring id = inputId; Entry candidate;
    Json registered = Json::Object();
    const Json* overrides = &registered;
    if (operation == L"companion-register") { candidate = ReadManifest(manifest); id = candidate.id; }
    else if (operation == L"companion-configure") {
        request.Fields({L"schemaVersion", L"id", L"overrides"});
        if (request.At(L"schemaVersion").Integer(0, MAXDWORD) != rules::SetupApi) throw Invalid("unsupported-schema-version");
        id = request.At(L"id").String(128); overrides = &request.At(L"overrides");
        ValidateOverrides(*overrides);
    }
    if (!ValidId(id)) throw Invalid("invalid-id");
    const auto path = Join(Join(paths.defaultDirectory, rules::RegistryFolder), id + L".json");
    const bool disabling = operation == L"companion-configure" && overrides->Has(L"enabled") && !overrides->At(L"enabled").Bool();
    const bool recovery = disabling || operation == L"companion-remove";
    std::vector<Record> records;
    std::string original;
    try { records = ReadRegistryForEdit(paths.defaultDirectory, id, original); }
    catch (...) {
        if (!recovery) throw;
        // Recovery addresses exactly one owned record, without trusting the rest of the registry.
        Warn(warnings, L"registry-read-incomplete");
    }
    auto current = std::find_if(records.begin(), records.end(), [&](const Record& r) { return r.id == id; });
    bool exists = current != records.end();
    std::string previous;
    if (recovery) {
        try {
            auto owned = ReadOwned(path, id, previous);
            if (exists) *current = std::move(owned);
            else { records.push_back(std::move(owned)); current = records.end() - 1; exists = true; }
        } catch (const automation::IoError& ex) {
            if (ex.code != ERROR_FILE_NOT_FOUND && ex.code != ERROR_PATH_NOT_FOUND) throw;
            exists = false;
        }
    } else if (exists) {
        OwnedRecord(*current); previous = automation::ReadBytes(current->path);
        // Always re-read. Equal bytes already passed the parser. A formatting-only
        // edit is allowed by the protocol unless the caller pinned exact bytes.
        if (previous != original && !automation::SameJson(automation::ParseJson(previous), current->json))
            throw Invalid("registration-changed");
    }
    if (expectedRecord && (!exists || *expectedRecord != previous)) throw automation::IoError(ERROR_RETRY);
    data[L"id"] = Json(id);
    const Entry* replacement = nullptr;
    if (operation == L"companion-remove") {
        if (exists) { RemoveRecord(path, previous); committed = true; }
    } else {
        if (operation == L"companion-configure") {
            if (!exists) throw Invalid("not-registered");
            candidate = ReadRegistrationCandidate(id, current->json.At(L"manifestPath").String(), *overrides);
        } else if (exists) {
            if (!replace && !automation::SamePath(candidate.manifestPath, current->json.At(L"manifestPath").String())) throw automation::IoError(ERROR_ALREADY_EXISTS);
            if (!current->json.Has(L"overrides")) throw Invalid("missing-field");
            registered = std::move(current->json[L"overrides"]);
            // A setup upgrade has already folded the edited values into the
            // new defaults. Preserve enabled, without restoring stale values.
            if (settingsInManifest && replace && expectedRecord) registered.object.erase(L"settings");
            candidate = ReadRegistrationCandidate(id, candidate.manifestPath, registered);
        }
        if (candidate.id != id) throw Invalid("manifest-id-changed");
        if (!exists && records.size() >= rules::Entries) throw Invalid("entry-limit");
        if (candidate.enabled && candidate.schema == rules::PrioritySchema) {
            const auto deployed = automation::ReadDeploymentInfo(paths.defaultDirectory, paths.settingsLink);
            if (!deployed.Has(L"discovery")) throw Invalid("launcher-v2-required");
            const auto& capabilities = deployed.At(L"discovery").At(L"capabilities").array;
            if (std::none_of(capabilities.begin(), capabilities.end(), [](const Json& c) { return c.String() == rules::PriorityCapability; }))
                throw Invalid("launcher-v2-required");
        }
        if (candidate.enabled) CheckLegacy(paths, candidate);
        // Complete any vector growth before taking references. Only the local
        // graph changes here. The original bytes stay available for AtomicRecord.
        auto& proposed = exists ? *current : records.emplace_back();
        proposed.id = id;
        proposed.error.clear();
        proposed.entry = std::move(candidate);
        replacement = &proposed.entry;
        proposed.json = Json{};
        if (replacement->enabled) {
            std::vector<size_t> order;
            DependencyPlan plan;
            if (!SortEntries(records, order, &plan)) throw Invalid("invalid-graph");
            if (!plan.Satisfied(static_cast<size_t>(&proposed - records.data()), plan.enabled)) throw Invalid("dependency-unavailable");
        }
        const auto bytes = EncodeRecord(*replacement, *overrides);
        if (!exists || bytes != previous) { AtomicRecord(path, bytes, exists ? &previous : nullptr); committed = true; }
    }
    for (const auto& r : records) {
        if (!r.error.empty() || !r.entry.enabled || r.id == id) continue;
        for (const auto& dep : r.entry.dependencies) if (dep.id == id && (!replacement || !replacement->enabled
            || (!dep.minimumVersion.empty() && CompareVersion(replacement->version, dep.minimumVersion) < 0))) {
            Warn(warnings, L"dependency-unavailable", r.id);
        }
    }
    return data;
}
}
