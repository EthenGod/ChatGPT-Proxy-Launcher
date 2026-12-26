// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "GitHubRelease.h"
#include <future>
#include <mutex>
#include <optional>

namespace setup::programs::github {
// Share reads only within one phase of one batch. A failed request is not retried for every row.
template<class Get>
class Reads {
    Get& get;
    using Key = std::pair<std::wstring, Format>;
    std::map<Key, std::string> documents;
    std::optional<Rules> sources, projects;
    std::optional<std::shared_ptr<const SettingsGrants>> settings;
    size_t bytes = 0;
    bool parsedSources = false;
    std::map<Key, std::future<std::string>> pending;
public:
    explicit Reads(Get& reader) : get(reader) {}
    // Only the coordinator touches these maps. Workers own independent HTTP request handles.
    // The futures join before this reader, the transport or any borrowed state can go away.
    void Prefetch(const std::wstring& path, Format type = Format::Metadata) {
        const Key key{path,type};
        if (pending.size() >= 2 || pending.count(key) || documents.count(key) ||
            documents.size() + pending.size() >= 48) return;
        try {
            pending.emplace(key,std::async(std::launch::async,[&reader=get,path,type] {
                return reader(path,type);
            }));
        } catch (const std::system_error&) {} // No worker available. Read synchronously instead.
    }
    const std::string& operator()(const std::wstring& path, Format type) {
        auto [it, first] = documents.try_emplace({path,type});
        if (first) {
            Check(documents.size() <= 48);
            auto queued = pending.extract(it->first);
            auto data = !queued.empty() ? queued.mapped().get() : get(path,type);
            Check(data.size() <= 1024 * 1024 - bytes);
            bytes += data.size();
            it->second = std::move(data);
        }
        Check(!it->second.empty());
        return it->second;
    }
    // One parse per directory and phase, even if every component uses the same repository.
    const Rules& LiveRules(bool project) {
        auto& rules = project ? projects : sources;
        if (!rules) {
            rules.emplace(); // A failed parse also invalidates previous evidence.
            const auto path = CatalogPath(project ? L"trusted-projects.json" : L"github-sources.json");
            *rules = LoadRules(Document((*this)(path, Format::Catalog)));
            if (!project) parsedSources = true;
        }
        return *rules;
    }
    std::shared_ptr<const SettingsGrants> LiveSettings() {
        if (!settings) {
            settings.emplace();
            const auto& data = (*this)(CatalogPath(L"settings-rules.json"), Format::Catalog);
            *settings = std::make_shared<const SettingsGrants>(Grants(Document(data)));
        }
        Check(*settings != nullptr);
        return *settings;
    }
    // A newly observed revocation supersedes cached evidence, including other rows.
    bool StillAllowed(const Json& rule, const Release& release) const {
        return (!sources || TrustedProject(*sources,rule)) &&
            (!release.project || !projects || TrustedProject(*projects,rule)) &&
            (!release.grants || !settings || (*settings && **settings == *release.grants));
    }
    // A timeout or a malformed response cannot be treated as a confirmed withdrawal.
    bool Withdrawn(const Json& rule) const {
        return parsedSources && !TrustedProject(*sources,rule);
    }
    void NextPhase() {
        parsedSources = false;
        pending.clear();
        documents.clear();
        sources.reset();
        projects.reset();
        settings.reset();
        bytes = 0;
    }
};

inline constexpr ULONGLONG DisplayMs = 300000, ReuseMs = 60000;
struct SourceCheck {
    std::wstring expected, version;
    std::shared_ptr<Release> release;
    ULONGLONG since = 0;
    bool customSettings = false;
    bool cached = false;
    explicit SourceCheck(std::wstring candidate) : expected(std::move(candidate)) {}
};
using SourceChecks = std::map<std::wstring, SourceCheck>;

// No file verdicts or disk cache. Take entries out until the files and rollback history pass again.
// Concurrent link checks invalidate any in-flight attempt to put older evidence back.
class Recent {
    std::mutex mutex;
    SourceChecks saved;
    unsigned long long epoch = 0;
public:
    void Clear() {
        std::lock_guard guard(mutex);
        ++epoch;
        saved.clear();
    }
    unsigned long long Begin(SourceChecks& batch, const Rules& sources, const Rules& projects, bool fresh, ULONGLONG now) {
        std::lock_guard guard(mutex);
        // Batch starts can reach the mutex out of order. Expired evidence is never reused.
        for (auto it = saved.begin(); it != saved.end();) {
            if (now - it->second.since >= ReuseMs) it = saved.erase(it);
            else ++it;
        }
        // A fresh link check only replaces the clicked program. Never refresh unrelated timestamps.
        for (auto& [id,item] : batch) {
            const auto found = saved.extract(id);
            if (fresh || found.empty()) continue;
            const auto& old = found.mapped();
            const auto& rule = sources.at(id);
            if (old.expected == item.expected &&
                old.release->project == TrustedProject(projects, rule) &&
                old.release->history.At(L"rule").String() == Hash(rule)) {
                item.release = old.release;
                item.since = old.since;
                item.cached = true;
            }
        }
        return ++epoch;
    }
    template<class Get>
    void Reconcile(unsigned long long token, const Rules& rules, const Reads<Get>& batch) {
        std::lock_guard guard(mutex);
        if (epoch != token) return;
        for (auto it = saved.begin(); it != saved.end();) {
            const auto rule = rules.find(it->first);
            if (rule == rules.end() || !batch.StillAllowed(rule->second, *it->second.release)) it = saved.erase(it);
            else ++it;
        }
    }
    bool Finish(unsigned long long token, SourceChecks&& verified) {
        std::lock_guard guard(mutex);
        if (epoch != token) return false;
        saved.merge(verified);
        return true;
    }
};
} // namespace setup::programs::github
