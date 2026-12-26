// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "OfficialIndex.h"
#include "VerificationNetwork.h"

namespace setup::programs::official {
inline constexpr wchar_t MarkName[]=L"official-status-v1";
// A signed revocation takes effect even if the corresponding bundle is unavailable.
// Re-read the high water mark at commit time, including across open configurators.
inline void Observe(const Root& root,const Status& state,bool commit) {
    automation::UserLock lock;
    Check(lock.Acquire(L"VerificationCatalogue",500)==ERROR_SUCCESS);
    const auto prior=feed::Load(MarkName);
    const auto now=feed::Now();
    auto next=NextMark(root,state,prior,now);
    if (!commit) {
        Check(prior.type!=Json::Type::Null && prior.At(L"digest").String()==state.stamp.digest);
        return;
    }
    if (prior.type==Json::Type::Null || Id(prior.At(L"seen"))!=now ||
        prior.At(L"digest").String()!=state.stamp.digest) feed::Store(MarkName,next);
}
inline Status Known() {
    Status status;
    const auto mark=feed::Load(MarkName);
    if (mark.type!=Json::Type::Null) status.denied=Denials(mark.At(L"denied"));
    return status;
}
inline void CheckKnown(const std::wstring& id,const Json& rule,const Json& history,bool project,bool settings) {
    const auto state=Known();
    Check(!state.Blocks(id,history.At(L"version").String(),github::Hash(rule),settings) &&
          (!project || !state.denied.count(L"project:"+id)));
}
struct Verified {
    Status state;
    Bundle bundle;
};
// Cache signed bytes only. No filesystem verdict, no persistent approval, no mutable URL as authority.
class Cache {
    std::mutex mutex;
    std::string pointer, records;
    std::wstring stamp, digest;
    long long expires=0;
    ULONGLONG fetched=0, generation=0;
public:
    void Clear() {
        std::lock_guard lock(mutex);
        ++generation;
        pointer.clear(); records.clear(); stamp.clear(); digest.clear();
    }
    template<class Fetch,class Record>
    Verified Read(const Root& root,const feed::Ticket& ticket,const github::Rules& rules,const Catalog& fixed,
                  Fetch fetch,Record observe,bool fresh) {
        std::string head,body;
        ULONGLONG token;
        {
            std::lock_guard lock(mutex);
            Check(!*ticket.cancelled);
            token=++generation;
            // A failed explicit refresh must not resurrect the previous status on focus.
            if (fresh) pointer.clear();
            if (!fresh && expires>feed::Now()+1 && ticket.stamp==stamp && GetTickCount64()-fetched<github::ReuseMs) head=pointer;
        }
        const auto current=[&] { Check(!*ticket.cancelled && generation==token); };
        const auto start=GetTickCount64();
        const bool cached=!head.empty();
        if (!cached) head=fetch(false);
        auto state=ReadStatus(root,head,feed::Now());
        {
            std::lock_guard lock(mutex);
            current();
            observe(root,state,true);
            if (ticket.stamp==stamp && digest==state.bundle) body=records;
            if (!cached) { pointer.clear(); fetched=start; }
        }
        Check(!*ticket.cancelled);
        if (body.empty()) body=fetch(true);
        auto bundle=ReadBundle(root,state,body,rules,fixed,feed::Now());
        {
            std::lock_guard lock(mutex);
            current();
            observe(root,state,false);
            stamp=ticket.stamp; expires=state.stamp.expires;
            pointer=std::move(head); records=std::move(body); digest=state.bundle;
        }
        return {std::move(state),std::move(bundle)};
    }
};
template<class Get>
Verified Load(Cache& cache,feed::Runtime& runtime,const feed::Ticket& ticket,Get& get,bool fresh) {
    const auto& root=Embedded();
    Check(!root.profiles.empty() && ticket.settings.Direct());
    const auto fetch=[&](bool records) {
        const auto file=records?L"records.json":L"status.json";
        if (ticket.settings.mode==L"mirror") {
            auto request=ticket;
            request.settings.mode=L"custom";
            request.settings.url+=L"/"+std::wstring(file);
            return feed::Download(runtime,request);
        }
        const std::wstring path=L"release-index/"+std::wstring(file);
        return get(github::CatalogPath(path.c_str()),github::Format::Catalog);
    };
    return cache.Read(root,ticket,github::EmbeddedRules(),EmbeddedCatalog(),fetch,Observe,fresh);
}
} // namespace setup::programs::official
