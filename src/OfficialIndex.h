// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "VerificationFeed.h"

// Independent of the transport, including GitHub. This reviewed root is compiled into Setup only.
// No production signing keys or programs have been enrolled. Never learn keys from a server.
namespace setup::programs::official {
using github::Check;
using github::Id;
inline constexpr char PinnedRoot[]=R"root({"schemaVersion":1,"catalog":"EthenGod/ChatGPT-Launcher-Verified-Programs","catalogId":1506028113,"catalogOwnerId":168217836,"epoch":1,"keys":[],"programs":[]})root";
inline constexpr wchar_t CatalogName[]=L"EthenGod/ChatGPT-Launcher-Verified-Programs";
struct Root {
    std::map<std::wstring,std::wstring> statusKeys, recordKeys;
    std::map<std::wstring,Json> profiles;
    long long epoch=0;
    std::wstring hash;
};
inline void Identity(const Json& doc) {
    Check(doc.At(L"catalog").String()==CatalogName && Id(doc.At(L"catalogId"))==1506028113 &&
        Id(doc.At(L"catalogOwnerId"))==168217836);
}
inline Root ParseRoot(const Json& doc,const github::Rules& rules,const github::Rules& projects,
                      const SettingsGrants& grants) {
    doc.Fields({L"schemaVersion",L"catalog",L"catalogId",L"catalogOwnerId",L"epoch",L"keys",L"programs"});
    Identity(doc);
    Root root;
    root.epoch=Id(doc.At(L"epoch"));
    root.hash=github::Hash(doc);
    const auto& keys=doc.At(L"keys");
    const auto& programs=doc.At(L"programs");
    Check(doc.At(L"schemaVersion").Integer(1,1) && keys.type==Json::Type::Array && keys.array.size()<=16 &&
        programs.type==Json::Type::Array && programs.array.size()<=128);
    for (const auto& key:keys.array) {
        key.Fields({L"role",L"publicKey"});
        const auto& role=key.At(L"role").String();
        const auto& point=key.At(L"publicKey").String(128);
        feed::PublicKey validate(point);
        const auto kid=Sha256(automation::Utf8(point));
        Check(Hex(kid,64) && (role==L"status" || role==L"record") &&
            !root.statusKeys.count(kid) && !root.recordKeys.count(kid));
        (role==L"status"?root.statusKeys:root.recordKeys).emplace(kid,point);
    }
    if (!programs.array.empty()) Check(!root.statusKeys.empty() && !root.recordKeys.empty());
    for (const auto& profile:programs.array) {
        profile.Fields({L"id",L"ruleSha256",L"project",L"settings",L"layout"});
        const auto& id=profile.At(L"id").String(128);
        Check(rules.count(id) && root.profiles.emplace(id,profile).second);
        const auto& rule=rules.at(id);
        Check(github::Hash(rule)==profile.At(L"ruleSha256").String() &&
            profile.At(L"project").Bool()==github::TrustedProject(projects,rule));
        const auto& settings=profile.At(L"settings");
        Check(settings.type==Json::Type::Array && settings.array.size()<=32);
        auto overrides=Json::Object();
        auto& fields=overrides[L"settings"]=Json::Object();
        for (const auto& key:settings.array) {
            const auto& name=key.String(64);
            Check(!fields.Has(name.c_str()));
            fields[name.c_str()]=Json(true);
        }
        Check(settings.array.empty() || AllowedSettings(overrides,rule,true,grants));
        const auto& layout=profile.At(L"layout");
        if (rule.At(L"release").At(L"method").String()==L"assets") {
            layout.Fields({L"type"});
            Check(layout.At(L"type").String()==L"assets");
        } else {
            layout.Fields({L"type",L"asset",L"resources"});
            const auto& file=layout.At(L"asset").String(160);
            Check(layout.At(L"type").String()==L"rcdata" && github::Token(file) && file.front()!=L'.' &&
                file!=rule.At(L"release").At(L"asset").String());
            const auto& ids=layout.At(L"resources");
            const auto paths=github::Paths(rule);
            Check(ids.type==Json::Type::Object && ids.object.size()==paths.size());
            std::set<long long> distinct;
            for (const auto& path:paths) Check(distinct.insert(ids.At(path.c_str()).Integer(1,65535)).second);
        }
    }
    return root;
}
inline const Root& Embedded() {
    static const auto root=ParseRoot(github::Document(PinnedRoot),github::EmbeddedRules(),
                                    github::EmbeddedProjects(),EmbeddedGrants());
    return root;
}
struct Status {
    feed::Index stamp;
    std::wstring bundle, signer;
    github::Names denied;
    bool Blocks(const std::wstring& id,const std::wstring& version,const std::wstring& rule,bool settings) const {
        return denied.count(L"id:"+id) || denied.count(L"build:"+id+L"@"+version) ||
            denied.count(L"rule:"+rule) || (settings && denied.count(L"settings:"+id));
    }
};
inline Json Open(const Json& envelope,const std::map<std::wstring,std::wstring>& keys,
                 const std::wstring& purpose,const github::Names& denied={}) {
    envelope.Fields({L"keyId",L"document",L"signature"});
    const auto& kid=envelope.At(L"keyId").String(64);
    Check(keys.count(kid) && !denied.count(L"key:"+kid));
    const auto bytes=automation::Utf8(envelope.At(L"document").String(24000));
    feed::PublicKey(keys.at(kid)).Verify(bytes,envelope.At(L"signature").String(128));
    auto doc=github::Document(bytes,24000);
    Identity(doc);
    Check(doc.At(L"purpose").String()==purpose);
    return doc;
}
inline github::Names Denials(const Json& values) {
    github::Names denied;
    Check(values.type==Json::Type::Array && values.array.size()<=32 && automation::WriteJson(values).size()<=3000);
    for (const auto& v:values.array) {
        const auto& s=v.String(170);
        const auto sep=s.find(L':');
        Check(sep!=s.npos && denied.insert(s).second);
        const auto kind=s.substr(0,sep), token=s.substr(sep+1);
        if (kind==L"key" || kind==L"rule") Check(Hex(token,64));
        else if (kind==L"build") {
            const auto at=token.find(L'@');
            Check(at!=token.npos && chain::ValidId(token.substr(0,at)));
            const auto version=token.substr(at+1);
            chain::CompareVersion(version,version);
        } else Check((kind==L"id" || kind==L"project" || kind==L"settings") && chain::ValidId(token));
    }
    return denied;
}
inline Status ReadStatus(const Root& root,const std::string& bytes,long long now) {
    const auto envelope=github::Document(bytes,12000);
    const auto doc=Open(envelope,root.statusKeys,L"launcher-status-v2");
    doc.Fields({L"purpose",L"catalog",L"catalogId",L"catalogOwnerId",L"rootSha256",L"sequence",
                L"issuedAt",L"bundleSha256",L"denied"});
    Status result;
    result.denied=Denials(doc.At(L"denied"));
    result.signer=envelope.At(L"keyId").String();
    result.bundle=doc.At(L"bundleSha256").String(64);
    Check(doc.At(L"rootSha256").String()==root.hash && Hex(result.bundle,64) &&
        !result.denied.count(L"key:"+result.signer));
    auto& s=result.stamp;
    s.digest=Sha256(automation::Utf8(result.signer+L":"+envelope.At(L"document").String(24000)));
    Check(Hex(s.digest,64));
    s.sequence=Id(doc.At(L"sequence"));
    s.issued=Id(doc.At(L"issuedAt"));
    // The event may be years old. Only the authenticated observation has a short lifetime.
    if (s.issued>now) throw automation::Invalid("stale-index");
    s.expires=now+github::DisplayMs/1000;
    return result;
}
inline Json NextMark(const Root& root,const Status& status,const Json& prior,long long now) {
    auto next=feed::Advance(status.stamp,prior,now);
    if (prior.type!=Json::Type::Null) {
        const auto epoch=Id(prior.At(L"epoch"));
        Check(root.epoch>epoch || (root.epoch==epoch && root.hash==prior.At(L"root").String()));
        for (const auto& old:Denials(prior.At(L"denied"))) Check(status.denied.count(old));
    }
    next[L"epoch"]=Json::Number(root.epoch); next[L"root"]=Json(root.hash);
    auto& list=next[L"denied"]=Json::Array();
    for (const auto& token:status.denied) list.array.emplace_back(token);
    return next;
}

using Versions=std::map<std::wstring,github::Release>;
struct Bundle {
    std::map<std::wstring,Versions> programs;
    // Each ID appears at most once per batch. Transfer its parsed record to the verifier.
    std::shared_ptr<github::Release> Take(const std::wstring& id,const std::wstring& version) {
        const auto it=programs.find(id);
        if (it==programs.end()) return {};
        auto row=it->second.extract(version);
        return row.empty()?nullptr:std::make_shared<github::Release>(std::move(row.mapped()));
    }
    const github::Release* Find(const std::wstring& id,const std::wstring& version) const {
        const auto it=programs.find(id);
        if (it==programs.end()) return nullptr;
        const auto row=it->second.find(version);
        return row==it->second.end()?nullptr:&row->second;
    }
};
inline SettingsGrants ScopeGrants(const Json& rule,const Json& profile) {
    SettingsGrants grants;
    const auto binding=L"github/"+rule.At(L"id").String()+L"@"+rule.At(L"minimumVersion").String()+L":"+
        rule.At(L"launchPolicySha256").String();
    for (const auto& key:profile.At(L"settings").array) grants[binding].insert(key.String());
    return grants;
}
inline void Distribution(const Json& profile,const Json& rule,const Json& identity,
                         const Json& build,github::Release& result) {
    const auto& layout=profile.At(L"layout");
    const auto& assets=identity.At(L"assets");
    const auto& version=build.At(L"version").String();
    if (layout.At(L"type").String()==L"rcdata") {
        const auto& setup=assets.At(layout.At(L"asset").String().c_str());
        github::Digest(setup);
        setup.At(L"size").Integer(1,64*1024*1024);
        const auto& old=rule.At(L"release").At(L"asset").String();
        for (const auto& item:assets.object)
            Check(item.first==old || github::Lower(item.first)!=github::Lower(old));
        if (assets.Has(old.c_str())) {
            const auto& sidecar=assets.At(old.c_str());
            const auto bytes=automation::WriteJson(build);
            Check(sidecar.At(L"size").Integer(1,github::MaxDocument)==static_cast<long long>(bytes.size()) &&
                github::Digest(sidecar)==Sha256(bytes));
        }
    } else {
        Check(identity.At(L"tag").String()==github::Expand(rule.At(L"release").At(L"tagTemplate").String(),version,true));
        for (const auto& [path,name]:github::AssetNames(rule,version)) {
            const auto& asset=assets.At(name.c_str());
            const auto& hash=path==rule.At(L"entry").String()?build.At(L"entrySha256"):
                path==L"companion.json"?build.At(L"manifestSha256"):
                path==L"companion.ui.json"?build.At(L"displaySha256"):build.At(L"files").At(path.c_str());
            Check(github::Digest(asset)==hash.String());
            result.sizes.emplace(path,static_cast<DWORD>(asset.At(L"size").Integer(1,8*1024*1024)));
        }
    }
}
inline Bundle ReadBundle(const Root& root,const Status& status,const std::string& bytes,
                         const github::Rules& rules,const Catalog& fixed,long long now) {
    Check(now>=status.stamp.issued && now<status.stamp.expires && bytes.size()<=github::MaxDocument &&
        Sha256(bytes)==status.bundle);
    const auto data=github::Document(bytes);
    data.Fields({L"records"});
    const auto& records=data.At(L"records");
    Check(records.type==Json::Type::Array && records.array.size()<=128);
    Bundle bundle;
    std::map<std::pair<long long,long long>,std::wstring> identities;
    std::set<std::pair<std::wstring,long long>> seen;
    for (const auto& envelope:records.array) {
        if (status.denied.count(L"key:"+envelope.At(L"keyId").String(64))) continue;
        const auto doc=Open(envelope,root.recordKeys,L"launcher-record-v1",status.denied);
        doc.Fields({L"purpose",L"catalog",L"catalogId",L"catalogOwnerId",L"scopeSha256",L"repository",L"ownerId",
                    L"launchPolicySha256",L"release",L"build"});
        auto build=doc.At(L"build");
        const auto id=build.At(L"id").String(128);
        const auto version=build.At(L"version").String(32);
        Check(root.profiles.count(id) && rules.count(id));
        const auto& rule=rules.at(id);
        const auto& profile=root.profiles.at(id);
        const auto& repo=doc.At(L"repository").String();
        const auto& ruleHash=profile.At(L"ruleSha256").String();
        const auto& tag=build.At(L"tag").String(128);
        const auto& commit=build.At(L"sourceCommit").String(40);
        Check(doc.At(L"scopeSha256").String()==github::Hash(profile) && github::Hash(rule)==ruleHash &&
            repo==rule.At(L"repository").String() && Id(doc.At(L"ownerId"))==Id(rule.At(L"ownerId")) &&
            doc.At(L"launchPolicySha256").String()==rule.At(L"launchPolicySha256").String() &&
            Hex(commit,40) && commit.find_first_not_of(L'0')!=commit.npos &&
            chain::CompareVersion(version,rule.At(L"minimumVersion").String())>=0);
        const auto pin=fixed.programs.find(id);
        Check(pin==fixed.programs.end() || !pin->second.count(version));
        auto identity=github::Identify(doc.At(L"release"),L"/repos/"+repo);
        identity[L"commit"]=Json(commit);
        const auto releaseId=Id(identity.At(L"release"));
        const auto hash=github::Hash(identity);
        const auto [found,inserted]=identities.emplace(std::make_pair(Id(rule.At(L"repositoryId")),releaseId),hash);
        Check((inserted || found->second==hash) && seen.emplace(id,releaseId).second);
        github::Release result;
        Distribution(profile,rule,identity,build,result);
        result.project=profile.At(L"project").Bool();
        result.url=L"https://github.com/"+repo+L"/releases/tag/"+tag;
        github::ValidateBuild(build,rule,identity,version);
        if (status.Blocks(id,version,ruleHash,false) ||
            (result.project && status.denied.count(L"project:"+id))) continue;
        if (!status.denied.count(L"settings:"+id)) {
            result.source=rule;
            result.grants=std::make_shared<const SettingsGrants>(ScopeGrants(rule,profile));
        }
        build[L"name"]=rule.At(L"name");
        auto& h=result.history;
        for (const auto field:{L"release",L"published",L"tag",L"commit"}) h[field]=identity.At(field);
        h[L"version"]=Json(version); h[L"component"]=Json(github::Hash(build));
        h[L"identity"]=Json(hash); h[L"rule"]=Json(ruleHash);
        result.proof=Sha256("official:"+automation::Utf8(github::Hash(doc)));
        Check(Hex(result.proof,64));
        result.build=std::move(build);
        auto& byVersion=bundle.programs[result.build.At(L"id").String()];
        auto it=byVersion.find(version);
        if (it!=byVersion.end()) {
            const auto& old=it->second.history;
            Check(old.At(L"component").String()==h.At(L"component").String() &&
                old.At(L"tag").String()!=h.At(L"tag").String());
            if (std::make_pair(github::Date(old.At(L"published")),Id(old.At(L"release"))) >
                std::make_pair(github::Date(h.At(L"published")),releaseId)) continue;
        }
        byVersion.insert_or_assign(version,std::move(result));
    }
    return bundle;
}
} // namespace setup::programs::official
