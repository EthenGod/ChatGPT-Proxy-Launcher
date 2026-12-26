// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "OfficialIndex.h"
#include "VerificationNetwork.h"
#include <future>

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
inline const std::wstring CatalogBase=std::wstring(L"/repos/")+CatalogName;
template<class Get>
std::wstring Head(Get& get) {
    const auto ref=github::Document(get(CatalogBase+L"/git/ref/heads/main",github::Format::Metadata),github::MaxMetadata);
    const auto& obj=ref.At(L"object");
    const auto sha=obj.At(L"sha").String(40);
    Check(ref.At(L"ref").String()==L"refs/heads/main" && obj.At(L"type").String()==L"commit" &&
        Hex(sha,40) && sha.find_first_not_of(L'0')!=sha.npos);
    return sha;
}
template<class Get>
std::wstring CurrentCommit(Get& get) {
    auto ref=std::async([&]{ return Head(get); });
    const auto repo=github::Document(get(CatalogBase,github::Format::Metadata),github::MaxMetadata);
    github::Repository(repo,CatalogName,1506028113,168217836);
    Check(repo.At(L"default_branch").String()==L"main");
    return ref.get();
}
inline std::wstring At(const std::wstring& sha,PCWSTR path) {
    return CatalogBase+L"/contents/"+path+L"?ref="+sha;
}
struct Verified {
    Status state;
    Bundle bundle;
    std::wstring commit;
    std::string head;
    ULONGLONG generation=0, fetched=0;
    bool hot=false, contacted=false;
    github::Names checked, repositories;
    long long Remaining() const {
        const auto elapsed=GetTickCount64()-fetched;
        if (elapsed>=github::DisplayMs) return 0;
        return (std::min)((state.stamp.expires-feed::Now()-1)*1000LL,
                          static_cast<long long>(github::DisplayMs-elapsed));
    }
};
// Trust the observed default branch only for this short in-process window. The signed bytes
// themselves can be reused across observations, never a local verdict or an unsigned high water mark.
class Cache {
    std::mutex mutex;
    std::string pointer;
    std::shared_ptr<const std::string> records;
    std::wstring stamp, digest, commit;
    github::Names checked;
    bool reusable=false;
    long long observed=0;
    ULONGLONG fetched=0, generation=0;
    void Current(const Verified& v,const feed::Ticket& ticket) const {
        Check(!*ticket.cancelled && generation==v.generation && v.Remaining()>0);
    }
public:
    void Clear() {
        std::lock_guard lock(mutex);
        ++generation;
        reusable=false;
        pointer.clear(); records.reset(); stamp.clear(); digest.clear(); checked.clear();
    }
    template<class Get,class Mirror,class Record>
    Verified Read(const Root& root,const feed::Ticket& ticket,const github::Rules& rules,const Catalog& fixed,
                  Get& get,Mirror mirror,Record observe,bool fresh) {
        const bool mirrored=ticket.settings.mode==L"mirror";
        if (!ticket.settings.Direct() || (mirrored && !ticket.settings.later))
            throw automation::Invalid("stale-index");
        Verified result;
        std::string head;
        std::shared_ptr<const std::string> body;
        auto now=feed::Now();
        result.fetched=GetTickCount64();
        {
            std::lock_guard lock(mutex);
            Check(!*ticket.cancelled);
            result.generation=++generation;
            if (!fresh && reusable && stamp==ticket.stamp && !pointer.empty() && now>=observed &&
                now-observed<static_cast<long long>(github::ReuseMs/1000) &&
                result.fetched-fetched<github::ReuseMs) {
                head=std::move(pointer); result.commit=commit;
                result.checked=std::move(checked); result.fetched=fetched; now=observed;
                result.hot=true;
            }
            reusable=false;
        }
        if (!result.hot) {
            result.commit=CurrentCommit(get);
            std::lock_guard lock(mutex);
            Check(!*ticket.cancelled && generation==result.generation);
            // A fresh ref lookup can reuse already checked immutable bytes for this exact commit.
            if (ticket.stamp==stamp && result.commit==commit) head=pointer;
        }
        const bool changed=head.empty();
        std::future<std::string> withdrawals,authority;
        if (changed) {
            withdrawals=std::async([&]{ return get(At(result.commit,L"release-withdrawals.json"),github::Format::Catalog); });
            authority=std::async([&]{ return get(At(result.commit,L"release-root.json"),github::Format::Catalog); });
            head=get(At(result.commit,L"release-index/status.json"),github::Format::Catalog);
        }
        auto& state=result.state;
        state=ReadStatus(root,head,now);
        {
            std::lock_guard lock(mutex);
            Current(result,ticket);
            observe(root,state,true);
            if (ticket.stamp==stamp && digest==state.bundle) body=records;
        }
        if (changed) {
            Check(github::Hash(github::Document(authority.get()))==root.hash);
            // A withdrawal committed to main is a veto even while the signing job is pending.
            const auto pending=github::Document(withdrawals.get());
            pending.Fields({L"schemaVersion",L"denied"});
            Check(pending.At(L"schemaVersion").Integer(1,1) && Denials(pending.At(L"denied"))==state.denied);
        }
        Check(!*ticket.cancelled);
        if (!body) body=std::make_shared<const std::string>(mirrored?mirror():
            get(At(result.commit,L"release-index/records.json"),github::Format::Catalog));
        result.bundle=ReadBundle(root,state,*body,rules,fixed,feed::Now());
        {
            std::lock_guard lock(mutex);
            Current(result,ticket);
            observe(root,state,false);
            // Do not publish a warm observation until Finish sees the same current head.
            if (!result.hot) {
                pointer.clear(); stamp=ticket.stamp; observed=now; fetched=result.fetched; commit=result.commit;
                records=std::move(body); digest=state.bundle; checked.clear();
            }
        }
        result.head=std::move(head);
        return result;
    }
    template<class Get>
    void Confirm(Verified& v,const feed::Ticket& ticket,const Json& rule,const Json& history,Get& get) {
        const auto& repo=rule.At(L"repository").String();
        const auto key=repo+L"/"+std::to_wstring(Id(rule.At(L"repositoryId")))+L"/"+
            std::to_wstring(Id(rule.At(L"ownerId")))+L"/"+history.At(L"identity").String(64);
        {
            std::lock_guard lock(mutex);
            Current(v,ticket);
            if (v.checked.count(key)) return;
        }
        v.contacted=true;
        const auto base=L"/repos/"+repo;
        const auto read=[&](const std::wstring& path) {
            return github::Document(get(path,github::Format::Metadata),github::MaxMetadata);
        };
        auto release=std::async([&]{return read(base+L"/releases/"+std::to_wstring(Id(history.At(L"release"))));});
        // The signed record already binds the tag. Recheck all three public endpoints together.
        auto target=std::async([&] {
            return github::ResolveTag(read,base,github::TagRef(read,base,history.At(L"tag").String()));
        });
        const auto scope=key.substr(0,key.size()-64);
        if (!v.repositories.count(scope)) {
            github::Repository(read(base),repo,Id(rule.At(L"repositoryId")),Id(rule.At(L"ownerId")));
            v.repositories.insert(scope);
        }
        auto live=github::Identify(release.get(),base);
        Check(live.At(L"tag").String()==history.At(L"tag").String());
        live[L"commit"]=Json(target.get());
        Check(github::Hash(live)==history.At(L"identity").String());
        v.checked.insert(key);
    }
    template<class Get>
    void Finish(Verified& v,const feed::Ticket& ticket,Get& get) {
        if (!v.hot || v.contacted) {
            {
                std::lock_guard lock(mutex);
                Current(v,ticket);
            }
            Check(Head(get)==v.commit);
        }
        std::lock_guard lock(mutex);
        Current(v,ticket);
        pointer=std::move(v.head);
        checked=std::move(v.checked);
        reusable=true;
    }
    void Validate(const Verified& v,const feed::Ticket& ticket) {
        std::lock_guard lock(mutex);
        Current(v,ticket);
    }
};
template<class Get>
Verified Load(Cache& cache,feed::Runtime& runtime,const feed::Ticket& ticket,Get& get,bool fresh) {
    const auto& root=Embedded();
    Check(!root.profiles.empty());
    const auto mirror=[&] {
        auto request=ticket;
        request.settings.mode=L"custom";
        request.settings.url+=L"/records.json";
        return feed::Download(runtime,request);
    };
    return cache.Read(root,ticket,github::EmbeddedRules(),EmbeddedCatalog(),get,mirror,Observe,fresh);
}
} // namespace setup::programs::official
