// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "AutomationIO.h"
#include "SetupCore.h"
#include "StartupApps.h"
#include <algorithm>
#include <array>
#include <bitset>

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
    std::vector<DWORD> exitCodes; // Populated only for validated exit-code tasks.
};
// Once validation is complete and no launch or retry can use the inputs,
// keep dependency and conflict metadata without retaining private payloads.
inline void ReleaseInput(Entry& e) {
    // Clear in place: even constructing an empty replacement can allocate
    // an iterator proxy in the debug runtime.
    e.config.object.clear();
    if (e.arguments.capacity()) {
        e.arguments.clear();
        e.arguments.shrink_to_fit();
    }
}
struct Record { std::wstring id, path, error; Entry entry; Json json; };
// Borrow the validated paths for one directory scan. Ordinal case folding
// preserves the UTF-16 length. A bit can reject a miss, never establish a hit.
class ActiveTargets {
    struct Path { PCWSTR text; int size; };
    std::array<Path, automation::contract::Entries> targets;
    size_t count = 0;
    unsigned long long lengths = 0;
    bool sorted = false;
    size_t firstProbe = 0;
    static unsigned long long Bit(size_t size) { return 1ull << (size % 64); }
    static int Compare(Path a, Path b) {
        if (a.size != b.size) return a.size < b.size ? -1 : 1;
        return CompareStringOrdinal(a.text, a.size, b.text, b.size, TRUE) - CSTR_EQUAL;
    }
    static bool Less(Path a, Path b) { return Compare(a, b) < 0; }
public:
    ActiveTargets() = default;
    ActiveTargets(const ActiveTargets&) = delete;
    ActiveTargets& operator=(const ActiveTargets&) = delete;
    void Add(const std::wstring& target) {
        if (count == targets.size()) throw automation::Invalid("entry-limit");
        targets[count++] = {target.c_str(), static_cast<int>(target.size())};
        lengths |= Bit(target.size());
        sorted = false;
        firstProbe = count / 2;
    }
    void Add(std::wstring&&) = delete;
    bool Contains(std::wstring_view target) {
        if (!(lengths & Bit(target.size()))) return false;
        const auto end = targets.begin() + count;
        if (!sorted && count > 1) {
            if (!std::is_sorted(targets.begin(), end, Less)) std::sort(targets.begin(), end, Less);
            sorted = true;
        }
        const Path key{target.data(), static_cast<int>(target.size())};
        size_t lo = 0, hi = count;
        // Consecutive misses often lie on the same side of the sorted paths.
        // The hint changes the first probe only. Every search covers the full range.
        size_t mid = firstProbe;
        while (lo < hi) {
            const int order = Compare(targets[mid], key);
            if (!order) {
                firstProbe = count / 2;
                return true;
            }
            if (order < 0) lo = mid + 1;
            else hi = mid;
            mid = (lo + hi) / 2;
        }
        firstProbe = !lo ? 0 : lo == count ? count - 1 : count / 2;
        return false;
    }
};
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
// Discard still returns all effective inputs. Dispatch also drops data the
// launcher cannot use, including the private configuration of disabled rows.
// Metadata is for summaries and dependency edits only, never for execution.
enum class RegistrationJson { Keep, Discard, Dispatch, Metadata };
struct DependencyPlan;
bool ReadRegistryOrder(const std::wstring& root, std::vector<Record>& records, std::vector<size_t>& order,
    RegistrationJson registration, ManifestPathFilter canRead = nullptr, ManifestSnapshots* snapshots = nullptr,
    DependencyPlan* plan = nullptr);
std::wstring Join(std::wstring_view directory, std::wstring_view leaf);
bool ValidId(const std::wstring& id);
int CompareVersion(const std::wstring& left, const std::wstring& right);
Entry ReadManifest(const std::wstring& file, const Json& overrides = Json::Object(), ManifestPathFilter canRead = nullptr, ManifestSnapshot* snapshot = nullptr);
// Validate a single already-read snapshot, resolving relative entries against its absolute file path.
Entry ParseManifest(std::wstring absoluteFile, const Json& manifest, const Json& overrides, ManifestPathFilter canRead);
void ValidateOverrides(const Json& overrides);
// Disabled registrations remain manageable even when their package is unavailable.
Entry ReadRegisteredEntry(const std::wstring& id, const std::wstring& manifest, const Json& overrides, ManifestPathFilter canRead = nullptr, ManifestSnapshot* snapshot = nullptr);
// Only for RegistryCommand's dependency and conflict checks. Validates the
// overrides without copying their config/arguments into a runnable entry.
Entry ReadRegistrationCandidate(const std::wstring& id, const std::wstring& manifest, const Json& overrides);
std::vector<Record> ReadRegistry(const std::wstring& root, RegistrationJson registration = RegistrationJson::Keep,
    ManifestPathFilter canRead = nullptr, ManifestSnapshots* snapshots = nullptr);
// For RegistryCommand only. Retain the original JSON for the edited row
// and only validated metadata for the rest. None of these rows is runnable.
std::vector<Record> ReadRegistryForEdit(const std::wstring& root, std::wstring_view id, std::string& original);
// Masks refer only to the positions in this registry snapshot. The graph
// owns no strings and stays valid after releasing the dependency lists.
struct DependencyPlan {
    using Mask = std::bitset<automation::contract::Entries>;
    std::array<Mask, automation::contract::Entries> needs{};
    Mask unresolved, enabled, referenced;
    // A filtered drive is unknown in the UI, never available to the dispatcher.
    bool Satisfied(size_t i, Mask candidates) const noexcept {
        return !unresolved[i] && (needs[i] & candidates) == needs[i];
    }
    bool Ready(size_t i, Mask successful) const noexcept {
        return Satisfied(i, enabled & successful);
    }
};
bool SortEntries(const std::vector<Record>& records, std::vector<size_t>& order, DependencyPlan* plan = nullptr);
Json RegistryCommand(const std::wstring& operation, const setup::Paths& paths, const std::wstring& manifest,
    const std::wstring& id, const Json& request, bool replace, bool& committed, Json& warnings,
    const std::string* expectedRecord = nullptr, bool settingsInManifest = false);
}
