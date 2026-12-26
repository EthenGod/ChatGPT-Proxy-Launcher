// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "ReleaseVersion.h"
#include "GitHubTransport.h"

namespace updates {
namespace api=setup::programs::github;
using automation::Json;
inline constexpr wchar_t Repository[]=L"EthenGod/ChatGPT-Proxy-Launcher";
inline const std::wstring Base=std::wstring(L"/repos/")+Repository;
inline constexpr wchar_t Attachment[]=L"launcher.update.json";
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
inline void Labels(Release& r,const Json& manifest,const std::wstring& commit) {
    manifest.Fields({L"schemaVersion",L"tag",L"sourceCommit",L"level",L"latestImportant"});
    const auto& level=manifest.At(L"level").String();
    Require(manifest.At(L"schemaVersion").Integer(1,1)==1 && manifest.At(L"tag").String()==r.tag &&
        manifest.At(L"sourceCommit").String()==commit && commit!=std::wstring(40,L'0') &&
        ((level==L"preview" && r.preview) || (!r.preview && (level==L"normal" || level==L"important"))));
    r.important=manifest.At(L"latestImportant").String(128);
    Require((level==L"important")==(!r.important.empty() && r.important==r.tag));
    if (!r.important.empty()) {
        const auto fix=FromTag(r.important);
        Require(fix.Stable() && (r.important==r.tag || fix.Compare(FromTag(r.tag))<0));
    }
}
template<class Get>
Release Inspect(const Json& data, Get& get) {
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
        if (name==Attachment) { Require(!item); item=&asset; }
        if (name==L"ChatGPTLauncherSetup.exe") {
            Require(!setup && asset.At(L"state").String()==L"uploaded" && asset.At(L"size").Integer(1,256*1024*1024));
            setup=true;
        }
    }
    Require(setup);
    if (!item) {
        Require(version.Compare(Version(L"1.4.2"))<=0);
        return r;
    }
    Require(data.At(L"immutable").Bool() && item->At(L"state").String()==L"uploaded");
    const auto size=static_cast<size_t>(item->At(L"size").Integer(1,2048));
    const auto path=Base+L"/releases/assets/"+std::to_wstring(api::Id(item->At(L"id")));
    const auto bytes=get(path,api::Format::Manifest);
    const auto hash=setup::programs::Sha256(bytes);
    Require(bytes.size()==size && hash.size()==64 && item->At(L"digest").String()==L"sha256:"+hash);
    auto metadata=[&](const std::wstring& url){return api::Document(get(url,api::Format::Metadata),api::MaxMetadata);};
    Labels(r,api::Document(bytes),api::ResolveTag(metadata,Base,api::TagRef(metadata,Base,r.tag)));
    return r;
}
template<class Get>
Recommendation Check(Get& get,const std::wstring& installed,bool preview,bool onlyImportant,
                     const std::wstring& branch={},const std::wstring& installedFix={}) {
    Require(Branch(branch));
    auto metadata=[&](const std::wstring& path){return api::Document(get(Base+path,api::Format::Metadata),api::MaxMetadata);};
    api::Repository(metadata(L""),Repository,1416917976,168217836);
    std::wstring head;
    if (!branch.empty()) {
        auto ref=metadata(L"/branches/"+Escape(branch));
        head=ref.At(L"commit").At(L"sha").String(40);
        Require(ref.At(L"name").String()==branch && setup::programs::Hex(head,40));
    }
    Json stable, recent;
    if (!preview && head.empty()) stable=metadata(L"/releases/latest");
    else {
        // Limit page size and attempts. An incomplete search cannot certify "up to date".
        std::vector<Json> releases;
        for (int page=1;page<=4;++page) {
            auto rows=metadata(L"/releases?per_page=8&page="+std::to_wstring(page));
            Require(rows.type==Json::Type::Array && rows.array.size()<=8);
            bool foundStable=false;
            for (auto& row : rows.array) {
                if (row.At(L"draft").Bool()) continue;
                const auto tag=row.At(L"tag_name").String(128);
                try { if (FromTag(tag).Stable()==row.At(L"prerelease").Bool()) continue; }
                catch (const automation::Invalid&) { continue; }
                if (!preview && row.At(L"prerelease").Bool()) continue;
                if (!head.empty()) {
                    const auto result=metadata(L"/compare/"+tag+L"..."+head+L"?per_page=1");
                    const auto status=result.At(L"status").String();
                    if (status==L"behind" || status==L"diverged") continue;
                    Require(status==L"ahead" || status==L"identical");
                }
                if (!row.At(L"prerelease").Bool()) foundStable=true;
                releases.emplace_back(std::move(row));
            }
            if (foundStable || rows.array.size()<8) break;
        }
        std::sort(releases.begin(),releases.end(),[](const Json& a,const Json& b) {
            const auto x=api::Date(a.At(L"published_at")), y=api::Date(b.At(L"published_at"));
            return x==y ? api::Id(a.At(L"id"))>api::Id(b.At(L"id")) : x>y;
        });
        for (const auto& row : releases) {
            if (!row.At(L"prerelease").Bool()) { stable=row; break; }
            if (!recent.Has(L"id")) recent=row;
        }
    }
    Require(!stable.At(L"prerelease").Bool());
    const auto regular=Inspect(stable,get);
    // A verified, missed stable fix takes precedence. An unavailable preview
    // must not hide it, and older previews need no additional asset requests.
    const auto fallback=StableChoice(installed,regular,onlyImportant,installedFix);
    if (fallback.important || onlyImportant || !preview || !recent.Has(L"id")) return fallback;
    const auto candidate=FromTag(recent.At(L"tag_name").String(128));
    if (candidate.Compare(FromTag(regular.tag))<=0 || candidate.Compare(Version(installed))<=0) return fallback;
    return {Inspect(recent,get).tag,false};
}
}
