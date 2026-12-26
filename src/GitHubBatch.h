// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "GitHubRelease.h"
#include <future>
#include <mutex>

namespace setup::programs::github {
// Share reads only within one phase of one batch. A failed request is not retried for every row.
template<class Get>
class Reads {
    Get& get;
    std::map<std::pair<std::wstring, Format>, std::string> documents;
    size_t bytes = 0;
    std::map<std::wstring,std::future<std::string>> pending;
public:
    explicit Reads(Get& reader) : get(reader) {}
    // Only the coordinator touches these maps. Workers own independent HTTP request handles.
    // The futures join before this reader, the transport or any borrowed state can go away.
    void Prefetch(const std::wstring& path) {
        if (pending.size() >= 2 || pending.count(path) || documents.count({path,Format::Metadata}) ||
            documents.size() + pending.size() >= 48) return;
        try {
            pending.emplace(path,std::async(std::launch::async,[&reader=get,path] {
                return reader(path,Format::Metadata);
            }));
        } catch (const std::system_error&) {} // No worker available. Read synchronously instead.
    }
    const std::string& operator()(const std::wstring& path, Format type) {
        auto [it, first] = documents.try_emplace({path,type});
        if (first) {
            Check(documents.size() <= 48);
            auto queued = pending.extract(path);
            auto data = !queued.empty() && type == Format::Metadata ? queued.mapped().get() : get(path,type);
            Check(data.size() <= 1024 * 1024 - bytes);
            bytes += data.size();
            it->second = std::move(data);
        }
        Check(!it->second.empty());
        return it->second;
    }
    void NextPhase() { pending.clear(); documents.clear(); bytes = 0; }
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
    void Invalidate() {
        std::lock_guard guard(mutex);
        ++epoch;
        saved.clear();
    }
    unsigned long long Begin(SourceChecks& batch, const Rules& sources, const Rules& projects, bool fresh, ULONGLONG now) {
        std::lock_guard guard(mutex);
        if (!fresh) for (auto& [id,item] : batch) {
            const auto found = saved.find(id);
            if (found == saved.end()) continue;
            const auto& old = found->second;
            const auto& rule = sources.at(id);
            if (old.expected == item.expected && now - old.since < ReuseMs &&
                old.release->project == TrustedProject(projects, rule) &&
                old.release->history.At(L"rule").String() == Hash(rule)) {
                item.release = old.release;
                item.since = old.since;
                item.cached = true;
            }
        }
        saved.clear();
        return ++epoch;
    }
    bool Finish(unsigned long long token, SourceChecks&& verified) {
        std::lock_guard guard(mutex);
        if (epoch != token) return false;
        saved = std::move(verified);
        return true;
    }
};
} // namespace setup::programs::github
