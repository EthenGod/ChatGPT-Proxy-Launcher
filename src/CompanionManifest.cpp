// SPDX-License-Identifier: GPL-3.0-only
#include "CompanionManifest.h"
#include "CompanionSettings.h"
#include <algorithm>
#include <array>

namespace chain {
using automation::Invalid;
namespace rules = automation::contract;
std::wstring Join(std::wstring_view directory, std::wstring_view leaf) {
    if (directory.empty()) throw Invalid("empty-directory");
    const bool separator = directory.back() != L'\\';
    std::wstring path;
    path.reserve(directory.size() + separator + leaf.size());
    path.append(directory);
    if (separator) path.push_back(L'\\');
    path.append(leaf);
    return path;
}
bool ValidId(const std::wstring& id) {
    if (id.empty() || id.size() > 128 || id[0] < L'a' || id[0] > L'z') return false;
    const auto dot = id.find(L'.');
    if (dot == id.npos) return false;
    bool separator = false;
    for (const auto c : id) {
        const bool sep = c == L'.' || c == L'-';
        if (sep && separator) return false;
        if (!sep && !(c >= L'a' && c <= L'z') && !(c >= L'0' && c <= L'9')) return false;
        separator = sep;
    }
    // The grammar leaves one lowercase ASCII filename component. Its only
    // remaining Windows path restriction is a reserved stem before the first dot.
    // Actual files still go through FullPath and the reparse-point checks.
    const auto stem = std::wstring_view(id).substr(0, dot);
    if (stem.size() == 3 && (stem == L"con" || stem == L"prn" || stem == L"aux" || stem == L"nul")) return false;
    if (stem.size() == 4 && stem[3] >= L'1' && stem[3] <= L'9' &&
        (stem.substr(0, 3) == L"com" || stem.substr(0, 3) == L"lpt")) return false;
    return !separator;
}
Policy ReadPolicy(const std::wstring& root) {
    const auto path = Join(root, rules::PolicyFile);
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        const DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return {};
        throw automation::IoError(error);
    }
    const auto json = automation::ParseJson(automation::ReadBytes(path, rules::PolicyBytes), rules::PolicyBytes);
    json.Fields({L"schemaVersion", L"budgetMs", L"feedback"});
    if (json.At(L"schemaVersion").Integer(0, MAXDWORD) != rules::PolicySchema) throw Invalid("invalid-policy-version");
    const auto budget = static_cast<DWORD>(json.At(L"budgetMs").Integer(rules::BudgetMinMs, rules::BudgetMaxMs));
    const auto feedback = json.At(L"feedback").String();
    if (feedback != L"quiet" && feedback != L"notify") throw Invalid("invalid-feedback");
    return {budget, feedback == L"notify"};
}
bool ReadRegistryOrder(const std::wstring& root, std::vector<Record>& records, std::vector<size_t>& order, RegistrationJson registration,
    ManifestPathFilter canRead, ManifestSnapshots* snapshots, DependencyPlan* plan) {
    records = ReadRegistry(root, registration, canRead, snapshots);
    return SortEntries(records, order, plan);
}
namespace {
// Only consume strings in a document owned by this parse. UI snapshots
// and the caller's manifest stay intact, including dependency fields.
std::wstring EntryText(const Json& object, Json* owned, PCWSTR key, size_t limit) {
    const auto& text = object.At(key).String(limit);
    if (owned) return std::move((*owned)[key].text);
    return text;
}
std::array<unsigned long, 3> Version(const std::wstring& value) {
    if (value.size() > 32) throw Invalid("invalid-version");
    std::array<unsigned long, 3> fields{};
    size_t pos = 0;
    for (size_t i = 0; i < fields.size(); ++i) {
        const auto begin = pos;
        unsigned long long n = 0;
        while (pos < value.size() && value[pos] != L'.') {
            const auto c = value[pos++];
            if (c < L'0' || c > L'9' || pos - begin > 10) throw Invalid("invalid-version");
            n = n * 10 + (c - L'0');
        }
        if (pos == begin || (pos - begin > 1 && value[begin] == L'0')
            || (pos == value.size()) != (i + 1 == fields.size())) throw Invalid("invalid-version");
        if (n > 2147483647) throw Invalid("version-overflow");
        fields[i] = static_cast<unsigned long>(n);
        if (pos < value.size()) ++pos;
    }
    return fields;
}
std::vector<std::wstring> Arguments(const Json& fields, Json* disposable, bool validateOnly) {
    const auto& value = fields.At(L"arguments");
    if (value.type != Json::Type::Array || value.array.size() > rules::Arguments) throw Invalid("invalid-arguments");
    std::vector<std::wstring> args;
    if (!validateOnly) args.reserve(value.array.size());
    auto* owned = disposable && !validateOnly ? &(*disposable)[L"arguments"].array : nullptr;
    for (size_t i = 0; i < value.array.size(); ++i) {
        const auto& text = value.array[i].String(rules::ArgumentChars);
        if (owned) args.push_back(std::move((*owned)[i].text));
        else if (!validateOnly) args.push_back(text);
    }
    return args;
}
std::wstring Relative(const std::wstring& base, const std::wstring& rel) {
    if (rel.empty() || rel.size() > 1024 || rel[0] == L'\\' || rel.find(L':') != rel.npos || rel.find(L'/') != rel.npos) throw Invalid("invalid-relative-path");
    for (size_t pos = 0; pos < rel.size();) {
        const auto next = rel.find(L'\\', pos);
        if (std::wstring_view(rel).substr(pos, next == rel.npos ? next : next - pos) == L"..") throw Invalid("path-escapes-package");
        if (next == rel.npos) break; pos = next + 1;
    }
    auto full = automation::FullPath(Join(base, rel));
    const int length = static_cast<int>(base.size());
    if (full.size() < base.size() || (full.size() > base.size() && base.back() != L'\\' && full[base.size()] != L'\\') ||
        CompareStringOrdinal(full.c_str(), length, base.c_str(), length, TRUE) != CSTR_EQUAL)
        throw Invalid("path-escapes-package");
    return full;
}
void ApplyOverrides(Entry& e, const Json& overrides, Json* disposable, bool validateOnly = false) {
    overrides.Fields({L"enabled", L"arguments", L"config", L"timeoutMs", L"maxAttempts", L"settings"});
    if (overrides.Has(L"settings") && (overrides.At(L"settings").type != Json::Type::Object || overrides.At(L"settings").object.size() > 32))
        throw Invalid("invalid-companion-settings");
    if (overrides.Has(L"enabled")) e.enabled = overrides.At(L"enabled").Bool();
    if (overrides.Has(L"arguments")) e.arguments = Arguments(overrides, disposable, validateOnly);
    const auto* config = overrides.Has(L"config") ? &overrides.At(L"config") : nullptr;
    if (overrides.Has(L"timeoutMs")) e.timeout = static_cast<DWORD>(overrides.At(L"timeoutMs").Integer(rules::TimeoutMinMs, rules::TimeoutMaxMs));
    if (overrides.Has(L"maxAttempts")) e.attempts = static_cast<DWORD>(overrides.At(L"maxAttempts").Integer(1, rules::AttemptsMax));
    if ((config ? *config : e.config).type != Json::Type::Object) throw Invalid("config-must-be-object");
    if (config && !validateOnly) {
        if (disposable) e.config = std::move((*disposable)[L"config"]);
        else e.config = *config;
    }
}
}
int CompareVersion(const std::wstring& left, const std::wstring& right) { const auto a = Version(left), b = Version(right); return a == b ? 0 : a < b ? -1 : 1; }
void ValidateOverrides(const Json& overrides) { Entry value; ApplyOverrides(value, overrides, nullptr, true); }
// Only the manifest and explicit host can select a drive.
static std::wstring ManifestPath(const std::wstring& path, ManifestPathFilter canRead) {
    auto full = automation::FullPath(path);
    if (canRead && !canRead(full)) throw Invalid("manifest-drive-unavailable");
    return full;
}
static Entry ParseEntry(std::wstring absoluteFile, const Json& j, const Json& overrides, ManifestPathFilter canRead,
    Json* disposableManifest, Json* disposableOverrides, bool validateOnly = false);
// Only transfer values from documents that the scanner is about to discard.
// Keep the original bytes and parsed document intact for verification snapshots.
static Entry LoadEntry(const std::wstring* id, const std::wstring& file, const Json& overrides,
    ManifestPathFilter canRead, ManifestSnapshot* snapshot, Json* disposableOverrides, RegistrationJson use = RegistrationJson::Keep) {
    if (id && overrides.Has(L"enabled") && !overrides.At(L"enabled").Bool()) {
        Entry e;
        e.manifestPath = automation::FullPath(file);
        e.id = *id;
        // Validate all fields. Do not retain a disabled program's private
        // payload while other programs start or wait for readiness.
        ApplyOverrides(e, overrides, disposableOverrides, use == RegistrationJson::Metadata || use == RegistrationJson::Dispatch);
        return e;
    }
    auto path = ManifestPath(file, canRead);
    if (snapshot) snapshot->bytes = automation::ReadLockedBytes(path, snapshot->file);
    auto manifest = snapshot ? automation::ParseJson(snapshot->bytes) : automation::ParseJson(automation::ReadBytes(path));
    auto entry = ParseEntry(std::move(path), manifest, overrides, canRead, snapshot ? nullptr : &manifest, disposableOverrides,
                            use == RegistrationJson::Metadata);
    if (snapshot) snapshot->document = std::move(manifest);
    if (id && entry.id != *id) throw Invalid("manifest-id-changed");
    return entry;
}
Entry ReadRegisteredEntry(const std::wstring& id, const std::wstring& manifest, const Json& overrides, ManifestPathFilter canRead, ManifestSnapshot* snapshot) {
    return LoadEntry(&id, manifest, overrides, canRead, snapshot, nullptr);
}
Entry ReadRegistrationCandidate(const std::wstring& id, const std::wstring& manifest, const Json& overrides) {
    return LoadEntry(&id, manifest, overrides, nullptr, nullptr, nullptr, RegistrationJson::Metadata);
}
Entry ReadManifest(const std::wstring& file, const Json& overrides, ManifestPathFilter canRead, ManifestSnapshot* snapshot) {
    return LoadEntry(nullptr, file, overrides, canRead, snapshot, nullptr);
}
Entry ParseManifest(std::wstring absoluteFile, const Json& j, const Json& overrides, ManifestPathFilter canRead) {
    return ParseEntry(std::move(absoluteFile), j, overrides, canRead, nullptr, nullptr);
}
static Entry ParseEntry(std::wstring absoluteFile, const Json& j, const Json& overrides, ManifestPathFilter canRead,
    Json* disposableManifest, Json* disposableOverrides, bool validateOnly) {
    Entry e; e.manifestPath = std::move(absoluteFile);
    j.Fields({L"schemaVersion", L"priority", L"settings", L"id", L"name", L"version", L"requires", L"entry", L"dependsOn", L"readiness", L"retry", L"config"});
    const auto schema = j.At(L"schemaVersion").Integer(0, MAXDWORD);
    if (schema == rules::PrioritySchema) {
        e.schema = rules::PrioritySchema;
        if (!j.Has(L"priority")) throw Invalid("missing-priority");
        const auto& field = j.At(L"priority");
        if (field.type != Json::Type::String) throw Invalid("invalid-priority");
        if (field.text == L"high") e.priority = Priority::High;
        else if (field.text == L"low") e.priority = Priority::Low;
        else if (field.text != L"normal") throw Invalid("invalid-priority");
    } else if (schema != rules::ManifestSchema) throw Invalid("unsupported-schema-version");
    else if (j.Has(L"priority")) throw Invalid("unexpected-priority");
    e.id = EntryText(j, disposableManifest, L"id", 128); if (!ValidId(e.id)) throw Invalid("invalid-id");
    e.name = EntryText(j, disposableManifest, L"name", 80); if (e.name.empty()) throw Invalid("empty-name");
    e.version = EntryText(j, disposableManifest, L"version", 32); Version(e.version);
    const auto& requirements = j.At(L"requires");
    if (requirements.type != Json::Type::Array || requirements.array.size() > rules::Capabilities) throw Invalid("invalid-capabilities");
    std::array<std::wstring_view, rules::Capabilities> capabilities;
    auto end = capabilities.begin();
    const auto supports = [&](std::wstring_view key) { return std::find(capabilities.begin(), end, key) != end; };
    for (const auto& item : requirements.array) {
        const auto& value = item.String(64);
        if (!rules::SupportsManifestCapability(value)) throw Invalid("unsupported-capability");
        if (supports(value)) throw Invalid("duplicate-capability");
        *end++ = value;
    }
    const auto& entry = j.At(L"entry"); entry.Fields({L"runtime", L"path", L"workingDirectory", L"arguments", L"hostPath", L"window"});
    const auto& runtime = entry.At(L"runtime").String(16);
    if (runtime == L"exe") e.kind = companions::Kind::Exe;
    else if (runtime == L"powershell") e.kind = companions::Kind::PowerShell;
    else if (runtime == L"wscript") e.kind = companions::Kind::Wsh;
    else if (runtime == L"python") e.kind = companions::Kind::Python;
    else if (runtime == L"pythonw") e.kind = companions::Kind::PythonWindow;
    else if (runtime == L"node") e.kind = companions::Kind::Node;
    else if (runtime == L"java") e.kind = companions::Kind::Jar;
    else if (runtime == L"batch") e.kind = companions::Kind::Batch;
    else throw Invalid("unknown-runtime");
    auto base = automation::ParentPath(e.manifestPath);
    e.target = Relative(base, entry.At(L"path").String(1024));
    const auto* directory = entry.Has(L"workingDirectory") ? &entry.At(L"workingDirectory").String(1024) : nullptr;
    e.directory = !directory || *directory == L"." ? std::move(base) : Relative(base, *directory);
    automation::CheckEntryPaths(e.target, e.directory);
    auto kind = companions::TargetKind(e.target.c_str(), L"", e.directory.c_str());
    if (e.kind == companions::Kind::Node && kind == companions::Kind::Wsh) {
        const auto dot = wcsrchr(e.target.c_str(), L'.');
        if (dot && !_wcsicmp(dot, L".js")) kind = companions::Kind::Node;
    }
    if (kind != e.kind) throw Invalid("runtime-file-mismatch");
    // Declared settings may need both author defaults even for a summary.
    const bool needDefaults = !validateOnly || j.Has(L"settings");
    if (entry.Has(L"arguments")) {
        // Invalid defaults still fail even when there is an explicit replacement.
        auto* owned = disposableManifest ? &(*disposableManifest)[L"entry"] : nullptr;
        e.arguments = Arguments(entry, owned, !needDefaults || overrides.Has(L"arguments"));
    }
    if (entry.Has(L"window")) {
        const auto& window = entry.At(L"window").String();
        if (window != L"normal" && window != L"hidden") throw Invalid("invalid-window-mode");
        e.hidden = window == L"hidden";
    }
    if (entry.Has(L"hostPath")) {
        if (e.kind == companions::Kind::Exe || e.kind == companions::Kind::Batch) throw Invalid("unexpected-host-path");
        e.host = ManifestPath(entry.At(L"hostPath").String(), canRead); automation::CheckPlainPath(e.host);
        if (companions::FileKind(e.host.c_str()) != companions::Kind::Exe || !companions::HostFile(e.host)) throw Invalid("runtime-missing");
    }
    if (j.Has(L"dependsOn")) {
        const auto& deps = j.At(L"dependsOn"); if (deps.type != Json::Type::Array || deps.array.size() >= rules::Entries) throw Invalid("invalid-dependencies");
        e.dependencies.reserve(deps.array.size());
        auto* owned = disposableManifest ? &(*disposableManifest)[L"dependsOn"].array : nullptr;
        for (size_t i = 0; i < deps.array.size(); ++i) {
            const auto& dep = deps.array[i];
            auto* source = owned ? &(*owned)[i] : nullptr;
            dep.Fields({L"id", L"minimumVersion"}); Dependency d; d.id = EntryText(dep, source, L"id", 128);
            if (!ValidId(d.id) || d.id == e.id || std::any_of(e.dependencies.begin(), e.dependencies.end(),
                [&](const Dependency& prior) { return prior.id == d.id; })) throw Invalid("invalid-dependency-id");
            if (dep.Has(L"minimumVersion")) { d.minimumVersion = EntryText(dep, source, L"minimumVersion", 32); Version(d.minimumVersion); }
            e.dependencies.push_back(std::move(d));
        }
    }
    const auto& readiness = j.At(L"readiness"); const auto& mode = readiness.At(L"mode").String();
    e.signal = mode == L"signal"; if (!e.signal && mode != L"exit-code") throw Invalid("invalid-readiness");
    if (e.signal) { readiness.Fields({L"mode", L"timeoutMs"}); if (!supports(rules::ReadyCapability)) throw Invalid("missing-ready-capability"); }
    else readiness.Fields({L"mode", L"timeoutMs", L"successExitCodes"});
    if (readiness.Has(L"timeoutMs")) e.timeout = static_cast<DWORD>(readiness.At(L"timeoutMs").Integer(rules::TimeoutMinMs, rules::TimeoutMaxMs));
    if (readiness.Has(L"successExitCodes")) {
        const auto& codes = readiness.At(L"successExitCodes");
        if (codes.type != Json::Type::Array || codes.array.empty() || codes.array.size() > 16) throw Invalid("invalid-exit-codes");
        e.exitCodes.reserve(codes.array.size());
        for (const auto& code : codes.array) {
            const auto n = static_cast<DWORD>(code.Integer(0, MAXDWORD));
            if (std::find(e.exitCodes.begin(), e.exitCodes.end(), n) != e.exitCodes.end()) throw Invalid("duplicate-exit-code");
            e.exitCodes.push_back(n);
        }
    } else if (!e.signal) e.exitCodes.push_back(0);
    if (j.Has(L"retry")) {
        const auto& retry = j.At(L"retry"); retry.Fields({L"safe", L"maxAttempts", L"delayMs"});
        if (retry.Has(L"safe")) e.safe = retry.At(L"safe").Bool();
        if (retry.Has(L"maxAttempts")) e.attempts = static_cast<DWORD>(retry.At(L"maxAttempts").Integer(1, rules::AttemptsMax));
        if (retry.Has(L"delayMs")) e.delay = static_cast<DWORD>(retry.At(L"delayMs").Integer(rules::RetryMinMs, rules::RetryMaxMs));
    }
    if (j.Has(L"config")) {
        // A replacement cannot conceal an invalid author default.
        const auto& config = j.At(L"config");
        if (config.type != Json::Type::Object) throw Invalid("config-must-be-object");
        if (needDefaults && !overrides.Has(L"config")) {
            if (disposableManifest) e.config = std::move((*disposableManifest)[L"config"]);
            else e.config = config;
        }
    }
    // Settings resolve against the author's defaults and forbid explicit
    // config/argument overrides. They still run in full during a registry edit.
    ApplyOverrides(e, overrides, disposableOverrides, validateOnly);
    settings::Resolve(e,j,overrides);
    if ((e.attempts > 1 && !e.safe) || (e.safe && !supports(rules::RetryCapability))) throw Invalid("unsafe-retry");
    if (validateOnly) ReleaseInput(e);
    return e;
}
static std::vector<Record> ScanRegistry(const std::wstring& root, RegistrationJson registration,
    ManifestPathFilter canRead, ManifestSnapshots* snapshots, std::wstring_view replaced, std::string* original) {
    const auto folder = Join(root, rules::RegistryFolder);
    if (automation::CheckPlainPath(folder) == INVALID_FILE_ATTRIBUTES) return {};
    std::vector<Record> records;
    WIN32_FIND_DATAW data{};
    auto path = Join(folder, L"*.json");
    HANDLE raw = FindFirstFileExW(path.c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr, 0);
    if (raw == INVALID_HANDLE_VALUE) {
        if (GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND) return records;
        throw automation::IoError(GetLastError());
    }
    struct Find { HANDLE value; ~Find() { FindClose(value); } } find{raw};
    const bool dispatch = registration == RegistrationJson::Dispatch;
    do {
        if (records.size() == rules::Entries) throw Invalid("entry-limit");
        Record r;
        if (dispatch) {
            path.resize(folder.size() + 1);
            path.append(data.cFileName);
        } else r.path = Join(folder, data.cFileName);
        const std::wstring_view name(data.cFileName);
        if (name.size() > 5 && !_wcsicmp(data.cFileName + name.size() - 5, L".json"))
            r.id = name.substr(0, name.size() - 5);
        const bool replacing = original && replaced == r.id;
        const bool discard = registration != RegistrationJson::Keep && !replacing;
        try {
            if (!ValidId(r.id) || (data.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) throw Invalid("invalid-registration-file");
            ManifestSnapshot* snapshot = nullptr;
            if (snapshots) {
                const auto it = snapshots->find(r.id);
                if (it != snapshots->end()) snapshot = &it->second;
            }
            {
                const auto& file = dispatch ? path : r.path;
                auto bytes = snapshot ? automation::ReadLockedBytes(file, snapshot->registration) : automation::ReadBytes(file);
                r.json = automation::ParseJson(bytes);
                if (replacing) *original = std::move(bytes);
            }
            r.json.Fields({L"schemaVersion", L"managedBy", L"id", L"manifestPath", L"overrides"});
            if (r.json.At(L"schemaVersion").Integer(0, MAXDWORD) != rules::RegistrySchema) throw Invalid("unsupported-schema-version");
            if (r.json.At(L"managedBy").String() != rules::ManagedBy || r.json.At(L"id").String() != r.id) throw Invalid("foreign-registration");
            if (replacing) r.error = L"registration-pending";
            else {
                const auto& overrides = r.json.At(L"overrides");
                auto* owned = discard ? &r.json[L"overrides"] : nullptr;
                r.entry = LoadEntry(&r.id, r.json.At(L"manifestPath").String(), overrides, canRead, snapshot, owned, registration);
            }
        } catch (const Invalid& ex) { r.error = automation::FromUtf8(ex.what()); }
        catch (const automation::IoError&) { r.error = L"read-failed"; }
        // Editing needs the old JSON for one entry. The rest of the graph
        // only needs the validated entries, not a second copy of their overrides.
        if (discard) r.json = Json{};
        if (dispatch) {
            r.entry.manifestPath.clear(); r.entry.manifestPath.shrink_to_fit();
            r.entry.name.clear(); r.entry.name.shrink_to_fit();
        }
        // Grow only on demand and stop at the 32-entry protocol limit.
        if (records.size() == records.capacity() && records.size() >= 2)
            records.reserve(std::min(rules::Entries, records.size() * 2));
        records.push_back(std::move(r));
    } while (FindNextFileW(raw, &data));
    if (GetLastError() != ERROR_NO_MORE_FILES) throw automation::IoError(GetLastError());
    const auto less = [](const Record& a, const Record& b) { return a.id < b.id; };
    if (!std::is_sorted(records.begin(), records.end(), less)) std::sort(records.begin(), records.end(), less);
    return records;
}
std::vector<Record> ReadRegistry(const std::wstring& root, RegistrationJson registration, ManifestPathFilter canRead,
    ManifestSnapshots* snapshots) {
    return ScanRegistry(root, registration, canRead, snapshots, {}, nullptr);
}
std::vector<Record> ReadRegistryForEdit(const std::wstring& root, std::wstring_view id, std::string& original) {
    original.clear();
    return ScanRegistry(root, RegistrationJson::Metadata, nullptr, nullptr, id, &original);
}
bool SortEntries(const std::vector<Record>& records, std::vector<size_t>& order, DependencyPlan* plan) {
    order.clear();
    if (plan) *plan = {};
    if (records.size() > rules::Entries) return false;
    if (records.empty()) return true;
    // Scans are sorted. Edits can append a new record. Sort small indices
    // only, preserving the original first match for non-runnable records.
    std::array<size_t, rules::Entries> byId;
    auto last = byId.begin();
    for (size_t i = 0; i < records.size(); ++i) *last++ = i;
    const auto less = [&](size_t a, size_t b) {
        const int cmp = records[a].id.compare(records[b].id);
        return cmp < 0 || (!cmp && a < b);
    };
    if (!std::is_sorted(byId.begin(), last, less)) std::sort(byId.begin(), last, less);
    // A case-sensitive directory can contain both id.json and id.JSON.
    // Two active owners would make dependencies and checker tracking ambiguous.
    const Record* previous = nullptr;
    for (auto it = byId.begin(); it != last; ++it) {
        const auto& r = records[*it];
        if (!r.error.empty() || !r.entry.enabled) continue;
        if (previous && previous->id == r.id) return false;
        previous = &r;
    }
    // An unavailable prerequisite is still an ordering edge when present.
    // Only a missing ID has no node. Check versions only for valid, enabled rows.
    DependencyPlan graph;
    DependencyPlan::Mask pending;
    for (size_t i = 0; i < records.size(); ++i) {
        pending.set(i);
        if (!records[i].error.empty() || !records[i].entry.enabled) continue;
        graph.enabled.set(i);
        for (const auto& dependency : records[i].entry.dependencies) {
            const auto dep = std::lower_bound(byId.begin(), last, dependency.id,
                [&](size_t j, const std::wstring& id) { return records[j].id < id; });
            if (dep == last || records[*dep].id != dependency.id) {
                graph.unresolved.set(i);
                continue;
            }
            const auto& prerequisite = records[*dep];
            graph.needs[i].set(*dep);
            if (plan && !dependency.minimumVersion.empty() && prerequisite.error.empty() && prerequisite.entry.enabled &&
                CompareVersion(prerequisite.entry.version, dependency.minimumVersion) < 0)
                graph.unresolved.set(i);
        }
        graph.referenced |= graph.needs[i];
    }
    order.reserve(records.size());
    while (pending.any()) {
        auto best = records.size();
        for (auto it = byId.begin(); it != last; ++it) {
            const auto i = *it;
            if (!pending[i] || (graph.needs[i] & pending).any()) continue;
            // Sorted IDs already break ties. Nothing can outrank the first high entry.
            if (best == records.size() || records[i].entry.priority < records[best].entry.priority) best = i;
            if (records[best].entry.priority == Priority::High) break;
        }
        if (best == records.size()) { order.clear(); return false; }
        pending.reset(best);
        order.push_back(best);
    }
    if (plan) *plan = graph;
    return true;
}
}
