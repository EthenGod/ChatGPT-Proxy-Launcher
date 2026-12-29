// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "ReleaseVersion.h"
#include "GitHubTransport.h"
#include <future>
#include <mutex>

namespace updates {
namespace api=setup::programs::github;
using automation::Json;
inline constexpr wchar_t Repository[]=L"EthenGod/ChatGPT-Proxy-Launcher";
inline const std::wstring Base=std::wstring(L"/repos/")+Repository;
inline constexpr wchar_t Attachment[]=L"launcher.update.json";
// Project only public GitHub metadata. The release policy and legacy digest
// remain exact. Eight releases with 128 assets of six fields fit in 8192
// values. Also bound the expanded size of unexpected, deeply nested arrays.
inline Json UpdateMetadata(std::string_view bytes) {
    Require(bytes.substr(0,3)!="\xef\xbb\xbf");
    return automation::ParseSelectedJson(bytes, api::MaxMetadata, {
        L"id", L"full_name", L"owner", L"private", L"disabled", L"archived",
        L"url", L"tag_name", L"prerelease", L"draft", L"immutable", L"published_at",
        L"assets", L"name", L"state", L"size", L"digest",
        L"ref", L"object", L"type", L"sha", L"commit", L"status", L"base_commit", L"merge_base_commit"
    }, 8192);
}
struct Release {
    std::wstring tag, important;
    bool preview=false;
};
struct Recommendation {
    std::wstring tag;
    bool important=false;
};
inline Recommendation StableChoice(const std::wstring& installed, const Release& stable,
                                   bool onlyImportant, const std::wstring& installedFix={}) {
    const Version current(installed);
    const auto regular=FromTag(stable.tag);
    Require(!stable.preview && regular.Stable());
    if (!stable.important.empty()) {
        const auto fix=FromTag(stable.important);
        Require(fix.Stable() && fix.Compare(regular)<=0);
        const bool covered=current.Stable() ? current.Compare(fix)>=0 :
            (!installedFix.empty() && FromTag(installedFix).Compare(fix)>=0);
        if (!covered && regular.Compare(current)>0) return {stable.tag,true};
    }
    return !onlyImportant && regular.Compare(current)>0 ? Recommendation{stable.tag,false} : Recommendation{};
}
inline std::wstring Escape(const std::wstring& branch) {
    Require(Branch(branch));
    constexpr wchar_t hex[]=L"0123456789ABCDEF";
    std::wstring path;
    for (unsigned char c : automation::Utf8(branch)) {
        if (Digit(c) || (c>='a' && c<='z') || (c>='A' && c<='Z') || c=='-' || c=='_' || c=='.') path+=c;
        else { path+=L'%'; path+=hex[c>>4]; path+=hex[c&15]; }
    }
    return path;
}
inline std::wstring PolicyPath(const std::wstring& commit) {
    Require(setup::programs::Hex(commit,40) && commit.find_first_not_of(L'0')!=commit.npos);
    return Base+L"/contents/tools/release-level.json?ref="+commit;
}
// release.ps1 v1 writes these five constrained ASCII fields in this exact order, without BOM or LF.
// Compare the uploaded digest without following the legacy attachment redirect.
inline std::string LegacyBytes(const std::wstring& tag,const std::wstring& commit,
                               const std::wstring& level,const std::wstring& fix) {
    return automation::Utf8(LR"({"schemaVersion":1,"tag":")"+tag+LR"(","sourceCommit":")"+commit+
        LR"(","level":")"+level+LR"(","latestImportant":")"+fix+L"\"}");
}
inline void Labels(Release& r,const Json& manifest) {
    manifest.Fields({L"tag",L"level",L"latestImportant"});
    const auto& level=manifest.At(L"level").String();
    Require(manifest.At(L"tag").String()==r.tag &&
        ((level==L"preview" && r.preview) || (!r.preview && (level==L"normal" || level==L"important"))));
    r.important=manifest.At(L"latestImportant").String(128);
    Require((level==L"important")==(!r.important.empty() && r.important==r.tag));
    if (!r.important.empty()) {
        const auto fix=FromTag(r.important);
        Require(fix.Stable() && (r.important==r.tag || fix.Compare(FromTag(r.tag))<0));
    }
}
// Keep only immutable objects for the current setup process, one per channel.
// Every refresh still fetches the repository, release and tag reference. Never
// hold the lock over I/O, and never let a cache hit extend its own lifetime.
class PolicyCache {
public:
    struct Evidence {
        std::wstring tag, type, object, commit;
        std::string policy;
        ULONGLONG fetched=0;
    };
private:
    std::mutex lock;
    Evidence slots[2];
public:
    Evidence Read(const Release& release, const Json& target, ULONGLONG now) {
        std::lock_guard guard(lock);
        const auto& e=slots[release.preview];
        if (e.tag==release.tag && e.type==target.At(L"type").String(16) &&
            e.object==target.At(L"sha").String(40) && now>=e.fetched && now-e.fetched<600000)
            return e;
        return {};
    }
    void Store(bool preview,Evidence e) {
        std::lock_guard guard(lock);
        if (slots[preview].fetched<=e.fetched) slots[preview]=std::move(e);
    }
};
template<class Get>
Release Inspect(const Json& data, Get& get, std::wstring_view compared={}, PolicyCache* cache=nullptr) {
    Release r{data.At(L"tag_name").String(128),{},data.At(L"prerelease").Bool()};
    const auto version=FromTag(r.tag);
    Require(r.preview!=version.Stable() && !data.At(L"draft").Bool() &&
        data.At(L"url").String()==L"https://api.github.com"+Base+L"/releases/"+std::to_wstring(api::Id(data.At(L"id"))));
    api::Date(data.At(L"published_at"));
    const auto& assets=data.At(L"assets");
    Require(assets.type==Json::Type::Array && assets.array.size()<=128);
    const Json* item=nullptr;
    bool setup=false;
    for (const auto& asset : assets.array) {
        const auto& name=asset.At(L"name").String(255);
        const auto lower=api::Lower(name);
        if (lower==Attachment) { Require(name==Attachment && !item); item=&asset; }
        if (lower==L"chatgptlaunchersetup.exe") Require(name==L"ChatGPTLauncherSetup.exe");
        if (name==L"ChatGPTLauncherSetup.exe") {
            Require(!setup && asset.At(L"state").String()==L"uploaded" && asset.At(L"size").Integer(1,256*1024*1024));
            setup=true;
        }
    }
    Require(setup);
    const bool historical=!item && version.Compare(Version(L"1.4.2"))<=0;
    if (historical && compared.empty()) return r;
    if (!historical) Require(data.At(L"immutable").Bool());
    auto metadata=[&](const std::wstring& url){return UpdateMetadata(get(url,api::Format::Metadata));};
    auto ref=api::TagRef(metadata,Base,r.tag);
    const auto& target=ref.At(L"object");
    const auto now=GetTickCount64();
    auto proof=cache && !historical ? cache->Read(r,target,now) : PolicyCache::Evidence{};
    const bool cached=!proof.commit.empty();
    if (!cached) {
        if (cache && !historical) {
            proof.tag=r.tag;
            proof.type=target.At(L"type").String(16);
            proof.object=target.At(L"sha").String(40);
            proof.fetched=now;
        }
        proof.commit=api::ResolveTag(metadata,Base,std::move(ref));
    }
    const auto& commit=proof.commit;
    Require(compared.empty() || compared==commit);
    if (historical) return r;
    if (!cached) proof.policy=get(PolicyPath(commit),api::Format::Policy);
    const auto policy=api::Document(proof.policy,2048);
    Labels(r,policy);
    if (item) {
        const auto legacy=LegacyBytes(r.tag,commit,policy.At(L"level").String(),r.important);
        Require(api::Id(item->At(L"id")) && static_cast<size_t>(item->At(L"size").Integer(1,2048))==legacy.size() &&
            api::Digest(*item)==setup::programs::Sha256(legacy));
    }
    if (cache && !cached) cache->Store(r.preview,std::move(proof));
    return r;
}
template<class Get>
Recommendation Check(Get& get,const std::wstring& installed,bool preview,bool onlyImportant,
                     const std::wstring& branch={},const std::wstring& installedFix={},PolicyCache* cache=nullptr) {
    Require(Branch(branch));
    auto metadata=[&](const std::wstring& path){return UpdateMetadata(get(Base+path,api::Format::Metadata));};
    preview=preview && !onlyImportant;
    const bool list=preview || !branch.empty();
    // The worker only reads a public path in our fixed repository. Its future joins before
    // this scope can release the transport. Inspect no release until the owner is checked.
    auto first=std::async([&]{return metadata(list?L"/releases?per_page=8&page=1":L"/releases/latest");});
    std::future<Json> branchTip;
    if (!branch.empty()) branchTip=std::async([&]{return metadata(L"/branches/"+Escape(branch));});
    api::Repository(metadata(L""),Repository,1416917976,168217836);
    Json stable, recent;
    std::wstring stableCommit,previewCommit;
    if (!list) stable=first.get();
    else {
        std::wstring head;
        if (!branch.empty()) {
            const auto ref=branchTip.get();
            head=ref.At(L"commit").At(L"sha").String(40);
            Require(ref.At(L"name").String()==branch && setup::programs::Hex(head,40) &&
                head.find_first_not_of(L'0')!=head.npos);
        }
        using Rank=std::pair<std::wstring,long long>;
        Rank newestPreview;
        struct Candidate { Rank rank; Json* row; };
        for (int page=1;page<=4;++page) {
            auto rows=page==1?first.get():metadata(L"/releases?per_page=8&page="+std::to_wstring(page));
            Require(rows.type==Json::Type::Array && rows.array.size()<=8);
            std::array<Candidate,8> order{};
            size_t count=0;
            for (auto& row : rows.array) {
                if (row.At(L"draft").Bool()) continue;
                const bool beta=row.At(L"prerelease").Bool();
                if (beta && !preview) continue;
                const auto& tag=row.At(L"tag_name").String(128);
                try { if (FromTag(tag).Stable()==beta) continue; }
                catch (const automation::Invalid&) { continue; }
                order[count++]={{api::Date(row.At(L"published_at")),api::Id(row.At(L"id"))},&row};
            }
            // Sort references, never full release records. Only compare tags that can still win.
            std::sort(order.begin(),order.begin()+count,[](const auto& a,const auto& b){return a.rank>b.rank;});
            for (size_t i=0;i<count;++i) {
                auto& row=*order[i].row;
                const bool beta=row.At(L"prerelease").Bool();
                if (beta && order[i].rank<=newestPreview) continue;
                if (!head.empty()) {
                    // Page one includes every changed file, which can exceed the metadata budget.
                    const auto& tag=row.At(L"tag_name").String();
                    const auto result=metadata(L"/compare/"+tag+L"..."+head+L"?per_page=1&page=2");
                    const auto& status=result.At(L"status").String();
                    if (status==L"behind" || status==L"diverged") continue;
                    Require(status==L"ahead" || status==L"identical");
                    // A branch and a tag can share a name. Bind the compared base to the resolved tag.
                    const auto& base=result.At(L"base_commit").At(L"sha").String(40);
                    Require(setup::programs::Hex(base,40) && base==result.At(L"merge_base_commit").At(L"sha").String(40) &&
                        (status==L"identical")==(base==head));
                    (beta?previewCommit:stableCommit)=base;
                }
                if (!beta) {
                    if (newestPreview<=order[i].rank) recent=Json{};
                    stable=std::move(row);
                    break;
                }
                newestPreview=order[i].rank;
                recent=std::move(row);
            }
            if (stable.Has(L"id") || rows.array.size()<8) break;
        }
    }
    Require(!stable.At(L"prerelease").Bool());
    const auto regular=Inspect(stable,get,stableCommit,cache);
    // A verified, missed stable fix takes precedence. An unavailable preview
    // must not hide it, and older previews need no additional asset requests.
    const auto fallback=StableChoice(installed,regular,onlyImportant,installedFix);
    if (fallback.important || onlyImportant || !preview || !recent.Has(L"id")) return fallback;
    const auto candidate=FromTag(recent.At(L"tag_name").String(128));
    if (candidate.Compare(FromTag(regular.tag))<=0 || candidate.Compare(Version(installed))<=0) return fallback;
    return {Inspect(recent,get,previewCommit,cache).tag,false};
}
}
