// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "AutomationIO.h"
#include "SetupCore.h"
#include "StartupApps.h"

namespace chain {
using automation::Json;
struct Dependency { std::wstring id, minimumVersion; };
enum class Priority { High, Normal, Low };
struct Entry {
    int schema = automation::contract::ManifestSchema;
    Priority priority = Priority::Normal;
    std::wstring id, name, version, manifestPath, target, directory, host;
    companions::Kind kind = companions::Kind::Unknown;
    std::vector<std::wstring> arguments;
    std::vector<Dependency> dependencies;
    Json config = Json::Object();
    bool enabled = true, signal = true, safe = false, hidden = false;
    DWORD timeout = automation::contract::TimeoutDefaultMs, attempts = 1, delay = automation::contract::RetryDefaultMs;
    std::vector<DWORD> exitCodes{0};
};
struct Record { std::wstring id, path, error; Entry entry; Json json; };
struct Policy {
    DWORD budget = automation::contract::BudgetDefaultMs;
    bool notify = true;
};
Policy ReadPolicy(const std::wstring& root);
using ManifestPathFilter = bool (*)(const std::wstring&);
// Optional UI snapshots. Only retain manifests requested by ID, from the same parse as the entry.
struct ManifestSnapshot {
    automation::Handle registration, file;
    std::string bytes; // Original bytes, including formatting.
    Json document;     // Private to this pass. Verification can canonicalize it after parsing the entry.
};
using ManifestSnapshots = std::map<std::wstring, ManifestSnapshot, std::less<>>;
enum class RegistrationJson { Keep, Discard };
bool ReadRegistryOrder(const std::wstring& root, std::vector<Record>& records, std::vector<size_t>& order,
    RegistrationJson registration, ManifestPathFilter canRead = nullptr, ManifestSnapshots* snapshots = nullptr);
std::wstring Join(const std::wstring& directory, const std::wstring& leaf);
bool ValidId(const std::wstring& id);
int CompareVersion(const std::wstring& left, const std::wstring& right);
Entry ReadManifest(const std::wstring& file, const Json& overrides = Json::Object(), ManifestPathFilter canRead = nullptr, ManifestSnapshot* snapshot = nullptr);
// Validate a single already-read snapshot, resolving relative entries against its absolute file path.
Entry ParseManifest(std::wstring absoluteFile, const Json& manifest, const Json& overrides, ManifestPathFilter canRead);
void ValidateOverrides(const Json& overrides);
// Disabled registrations remain manageable even when their package is unavailable.
Entry ReadRegisteredEntry(const std::wstring& id, const std::wstring& manifest, const Json& overrides, ManifestPathFilter canRead = nullptr, ManifestSnapshot* snapshot = nullptr);
std::vector<Record> ReadRegistry(const std::wstring& root, RegistrationJson registration = RegistrationJson::Keep,
    ManifestPathFilter canRead = nullptr, ManifestSnapshots* snapshots = nullptr);
// For RegistryCommand only. The replaced entry is not runnable until revalidated.
std::vector<Record> ReadRegistryForEdit(const std::wstring& root, std::wstring_view id, std::string& original);
bool SortEntries(const std::vector<Record>& records, std::vector<size_t>& order);
Json RegistryCommand(const std::wstring& operation, const setup::Paths& paths, const std::wstring& manifest,
    const std::wstring& id, const Json& request, bool replace, bool& committed, Json& warnings,
    const std::string* expectedRecord = nullptr);
}
