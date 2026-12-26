// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "GitHubBatch.h"
#include "GitHubTransport.h"
#include <dpapi.h>

// A third-party signature vouches only for its own catalogue. It cannot add a launch rule,
// impersonate the official directory or authorize a settings override.
namespace setup::programs::feed {
using github::Check;
using github::Id;
inline long long Now() {
    FILETIME time{};
    GetSystemTimeAsFileTime(&time);
    return static_cast<long long>(((static_cast<ULONGLONG>(time.dwHighDateTime)<<32)|time.dwLowDateTime)/10000000) - 11644473600LL;
}
struct Address { std::wstring host,path; };
inline Address Endpoint(const std::wstring& url) {
    Check(url.size() <= 512 && url.compare(0,8,L"https://") == 0);
    const auto slash = url.find(L'/',8);
    Check(slash != url.npos && slash > 8 && slash <= 261);
    Address a{url.substr(8,slash-8),url.substr(slash)};
    Check(a.host.find(L'.') != a.host.npos && a.host.back()!=L'.' && a.path.size()>1 && a.path.back()!=L'/');
    size_t i=0;
    while (i<a.host.size()) {
        const auto end = a.host.find(L'.',i);
        const auto label=a.host.substr(i,end-i);
        Check(github::Token(label,L"-") && label.size()<=63 && label.front()!=L'-' && label.back()!=L'-');
        if (end==a.host.npos) {
            Check(label.size()>=2 && label.find_first_not_of(L"abcdefghijklmnopqrstuvwxyz")==label.npos &&
                label!=L"local" && label!=L"internal" && label!=L"localhost" && label!=L"home" &&
                label!=L"arpa" && label!=L"lan" && label!=L"onion");
            break;
        }
        i=end+1;
    }
    Check(github::Token(a.path,L"/._-@") && a.path.find(L"//")==a.path.npos &&
        a.path.find(L"/.")==a.path.npos);
    return a;
}
struct Settings {
    std::wstring mode=L"github", catalog, key, id, url;
    bool later=false;
    DWORD seconds=12;
    bool Direct() const { return mode==L"github" || mode==L"mirror"; }
    std::wstring Url() const {
        if (mode==L"raw") return L"https://raw.githubusercontent.com/"+catalog+L"/main/verification.json";
        if (mode==L"cdn") return L"https://cdn.jsdelivr.net/gh/"+catalog+L"@main/verification.json";
        return url;
    }
    Json Encode() const {
        auto j=Json::Object();
        j[L"mode"]=Json(mode); j[L"catalog"]=Json(catalog); j[L"key"]=Json(key); j[L"id"]=Json(id);
        j[L"url"]=Json(url); j[L"later"]=Json(later); j[L"seconds"]=Json::Number(seconds);
        return j;
    }
    std::wstring Scope() const {
        // Mirrors, timeouts, cache clearing and key rotation must not reset a catalogue's sequence.
        const auto scope=Sha256(automation::Utf8(github::Lower(catalog)+L"/"+id));
        Check(Hex(scope,64));
        return scope;
    }
};
inline Settings Parse(const Json& j, const github::Rules& rules) {
    j.Fields({L"mode",L"catalog",L"key",L"id",L"url",L"later",L"seconds"});
    Settings s;
    s.mode=j.At(L"mode").String(12);
    s.seconds=static_cast<DWORD>(j.At(L"seconds").Integer(3,30));
    if (s.mode==L"mirror") {
        s.later=j.At(L"later").Bool();
        s.url=j.At(L"url").String(480);
        Endpoint(s.url+L"/status.json");
        Endpoint(s.url+L"/records.json");
        return s;
    }
    if (s.Direct()) return s;
    Check(s.mode==L"raw" || s.mode==L"cdn" || s.mode==L"custom");
    s.id=j.At(L"id").String(128);
    const auto rule=rules.find(s.id);
    Check(rule!=rules.end() && rule->second.At(L"release").At(L"method").String()==L"manifest");
    s.key=github::Lower(j.At(L"key").String(128));
    Check(Hex(s.key,128));
    s.catalog=j.At(L"catalog").String(140);
    const auto slash=s.catalog.find(L'/');
    Check(slash>0 && slash<=39 && s.catalog.size()-slash<=101 && github::Token(s.catalog.substr(0,slash),L"-") &&
        s.catalog.front()!=L'-' && s.catalog[slash-1]!=L'-' && github::Token(s.catalog.substr(slash+1)) && s.catalog[slash+1]!=L'.' &&
        github::Lower(s.catalog)!=L"ethengod/chatgpt-launcher-verified-programs");
    if (s.mode==L"custom") s.url=j.At(L"url").String(512);
    s.later=j.At(L"later").Bool();
    Endpoint(s.Url());
    return s;
}

inline void Decode(const std::wstring& hex, BYTE* target) {
    Check(Hex(hex,128));
    auto digit=[](wchar_t c){return c<=L'9'?c-L'0':c-L'a'+10;};
    for (size_t i=0;i<64;++i) target[i]=static_cast<BYTE>((digit(hex[2*i])<<4)|digit(hex[2*i+1]));
}
struct PublicKey {
    BCRYPT_KEY_HANDLE handle{};
    PublicKey(const PublicKey&)=delete;
    PublicKey& operator=(const PublicKey&)=delete;
    explicit PublicKey(const std::wstring& key) {
        struct Blob { BCRYPT_ECCKEY_BLOB header; BYTE xy[64]; } blob{{BCRYPT_ECDSA_PUBLIC_P256_MAGIC,32},{}};
        Decode(key,blob.xy);
        Check(BCryptImportKeyPair(BCRYPT_ECDSA_P256_ALG_HANDLE,nullptr,BCRYPT_ECCPUBLIC_BLOB,
            &handle,reinterpret_cast<BYTE*>(&blob),sizeof(blob),0)>=0);
    }
    ~PublicKey() { if (handle) BCryptDestroyKey(handle); }
    void Verify(const std::string& bytes, const std::wstring& proof) const {
        BYTE signature[64], hash[32];
        Decode(proof,signature);
        DWORD length=sizeof(hash);
        Check(CryptHashCertificate2(L"SHA256",0,nullptr,reinterpret_cast<const BYTE*>(bytes.data()),
            static_cast<DWORD>(bytes.size()),hash,&length) && length==sizeof(hash) &&
            BCryptVerifySignature(handle,nullptr,hash,length,signature,sizeof(signature),0)>=0);
    }
};
struct Index {
    long long sequence=0, issued=0, expires=0;
    std::wstring digest;
    bool withdrawn=false;
    std::map<std::wstring,github::Release> releases;
};
inline Index Read(const std::string& body, const Settings& s, const Json& rule, long long now) {
    const auto envelope=github::Document(body);
    envelope.Fields({L"document",L"signature"});
    const auto bytes=automation::Utf8(envelope.At(L"document").String(24000));
    PublicKey(s.key).Verify(bytes,envelope.At(L"signature").String(128));
    const auto data=github::Document(bytes,24000);
    data.Fields({L"purpose",L"catalog",L"id",L"repository",L"repositoryId",L"ownerId",L"launchPolicySha256",
        L"sequence",L"issuedAt",L"expiresAt",L"withdrawn",L"releases"});
    Check(data.At(L"purpose").String()==L"launcher-directory-v1" && data.At(L"catalog").String()==s.catalog &&
        data.At(L"id").String()==s.id && s.id==rule.At(L"id").String() &&
        data.At(L"repository").String()==rule.At(L"repository").String() &&
        Id(data.At(L"repositoryId"))==Id(rule.At(L"repositoryId")) && Id(data.At(L"ownerId"))==Id(rule.At(L"ownerId")) &&
        data.At(L"launchPolicySha256").String()==rule.At(L"launchPolicySha256").String());
    Index index;
    index.sequence=Id(data.At(L"sequence"));
    index.issued=Id(data.At(L"issuedAt"));
    index.expires=Id(data.At(L"expiresAt"));
    index.digest=Sha256(bytes);
    Check(Hex(index.digest,64));
    if (index.issued>now || index.expires<=now || index.expires-index.issued>900)
        throw automation::Invalid("stale-index");
    index.withdrawn=data.At(L"withdrawn").Bool();
    std::set<long long> seen;
    const auto& records=data.At(L"releases");
    Check(records.type==Json::Type::Array && records.array.size()<=8 && (!index.withdrawn || records.array.empty()));
    const auto proofPrefix="external:"+automation::Utf8(s.Scope()+s.key);
    for (const auto& item : records.array) {
        item.Fields({L"releaseId",L"publishedAt",L"immutable",L"draft",L"prerelease",L"build"});
        Check(item.At(L"immutable").Bool() && !item.At(L"draft").Bool() && !item.At(L"prerelease").Bool());
        github::Release release;
        auto& build=release.build=item.At(L"build");
        const auto tag=build.At(L"tag").String(128);
        const auto commit=build.At(L"sourceCommit").String(40);
        const auto version=build.At(L"version").String(32);
        Check(github::Token(tag) && tag.front()!=L'.' && Hex(commit,40) && commit!=std::wstring(40,L'0') &&
            chain::CompareVersion(version,rule.At(L"minimumVersion").String())>=0);
        auto& h=release.history;
        h[L"tag"]=Json(tag); h[L"commit"]=Json(commit); h[L"version"]=Json(version);
        const auto releaseId=Id(item.At(L"releaseId"));
        Check(seen.insert(releaseId).second);
        h[L"release"]=Json::Number(releaseId);
        h[L"published"]=Json(github::Date(item.At(L"publishedAt")));
        github::ValidateBuild(build,rule,h,version);
        for (auto key : {L"entry",L"name",L"id"}) build[key]=rule.At(key);
        h[L"component"]=Json(github::Hash(build));
        h[L"rule"]=Json(github::Hash(rule));
        h[L"identity"]=Json(github::Hash(item));
        release.url=L"https://github.com/"+rule.At(L"repository").String()+L"/releases/tag/"+tag;
        release.proof=Sha256(proofPrefix+automation::WriteJson(h));
        Check(Hex(release.proof,64) && index.releases.emplace(version,std::move(release)).second);
    }
    return index;
}

// Keep the monotonic mark separate from disposable evidence. DPAPI is an extra local integrity
// check. It does not authorize a publisher, or protect against the account owner deleting history.
inline constexpr wchar_t StoreKey[]=L"Software\\ChatGPTLauncher\\DirectoryV1";
struct Blob {
    DATA_BLOB data{};
    ~Blob() { LocalFree(data.pbData); }
};
inline Json Load(const std::wstring& name) {
    BYTE bytes[8192];
    DWORD length=sizeof(bytes);
    const auto status=RegGetValueW(HKEY_CURRENT_USER,StoreKey,name.c_str(),RRF_RT_REG_BINARY,nullptr,bytes,&length);
    if (status==ERROR_FILE_NOT_FOUND || status==ERROR_PATH_NOT_FOUND) return {};
    Check(status==ERROR_SUCCESS && length>0);
    DATA_BLOB data{length,bytes};
    Blob clear;
    Check(CryptUnprotectData(&data,nullptr,nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&clear.data)!=FALSE);
    const auto record=github::Document({reinterpret_cast<const char*>(clear.data.pbData),clear.data.cbData},4096);
    Check(record.At(L"name").String()==name);
    return record.At(L"value");
}
inline void Store(const std::wstring& name, const Json& value) {
    auto record=Json::Object();
    record[L"name"]=Json(name);
    record[L"value"]=value;
    auto bytes=automation::WriteJson(record);
    DATA_BLOB data{static_cast<DWORD>(bytes.size()),reinterpret_cast<BYTE*>(bytes.data())};
    Blob sealed;
    Check(bytes.size()<=4096 && CryptProtectData(&data,nullptr,nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&sealed.data)
        && sealed.data.cbData<=8192 && RegSetKeyValueW(HKEY_CURRENT_USER,StoreKey,name.c_str(),REG_BINARY,
            sealed.data.pbData,sealed.data.cbData)==ERROR_SUCCESS);
}
inline Json Advance(const Index& index, const Json& prior, long long now) {
    if (index.issued>now || now>=index.expires) throw automation::Invalid("stale-index");
    if (prior.type!=Json::Type::Null) {
        const auto high=Id(prior.At(L"sequence"));
        if (now<Id(prior.At(L"seen")) || index.sequence<high || index.issued<Id(prior.At(L"issued")) ||
            (index.sequence==high && index.digest!=prior.At(L"digest").String(64)))
            throw automation::Invalid("stale-index");
    }
    auto record=Json::Object();
    record[L"sequence"]=Json::Number(index.sequence);
    record[L"issued"]=Json::Number(index.issued);
    record[L"seen"]=Json::Number(now);
    record[L"digest"]=Json(index.digest);
    return record;
}
inline void Observe(const Settings& s, const Index& index) {
    automation::UserLock lock;
    Check(lock.Acquire(L"VerificationCatalogue",500)==ERROR_SUCCESS);
    const auto name=s.Scope();
    const auto prior=Load(name);
    const auto next=Advance(index,prior,Now());
    if (prior.type==Json::Type::Null || Id(next.At(L"seen"))!=Id(prior.At(L"seen")) ||
        index.sequence!=Id(prior.At(L"sequence"))) Store(name,next);
}
inline bool SameRelease(const Json& left,const Json& right) {
    for (auto field : {L"component",L"commit",L"version",L"tag",L"published",L"rule"})
        if (left.At(field).String()!=right.At(field).String()) return false;
    return Id(left.At(L"release"))==Id(right.At(L"release"));
}
// Never let one third-party feed advance the official record. A later official check can veto it.
inline void CheckOfficial(const std::wstring& id,const Json& h) {
    BYTE bytes[2048];
    DWORD n=sizeof(bytes);
    const auto status=RegGetValueW(HKEY_CURRENT_USER,L"Software\\ChatGPTLauncher\\ReleaseHistory",id.c_str(),
        RRF_RT_REG_BINARY,nullptr,bytes,&n);
    if (status==ERROR_FILE_NOT_FOUND || status==ERROR_PATH_NOT_FOUND) return;
    Check(status==ERROR_SUCCESS);
    const auto previous=github::Document({reinterpret_cast<const char*>(bytes),n});
    if (SameRelease(previous,h)) github::CheckHistory(previous);
    else Check(github::Advances(previous,h));
}

inline std::wstring VetoKey(const std::wstring& id,const Json& rule) {
    return L"origin-"+id+L"-"+github::Hash(rule);
}
inline void CheckVeto(const std::wstring& id,const Json& rule) {
    const auto veto=Load(VetoKey(id,rule));
    if (veto.type!=Json::Type::Null && veto.Bool()) throw automation::Invalid("origin-conflict");
}
inline void Veto(const std::wstring& id,const Json& rule,bool denied) {
    const auto name=VetoKey(id,rule);
    const auto old=Load(name);
    if (old.type==Json::Type::Null ? denied : old.Bool()!=denied) Store(name,Json(denied));
}

struct Ticket {
    Settings settings;
    std::shared_ptr<std::atomic<bool>> cancelled;
    std::wstring stamp;
};
// A queued review is only valid for this settings generation and this signed document.
inline std::wstring ReviewToken(const Ticket& ticket,const Index& index) {
    const auto token=Sha256(automation::Utf8(ticket.stamp+L"/"+index.digest));
    Check(Hex(token,64));
    return token;
}
class Runtime {
    std::mutex mutex;
    std::optional<Ticket> current;
    std::string raw;
    ULONGLONG fetched=0;
    long long expires=0;
    std::map<std::wstring,ULONGLONG> limited;
    unsigned long long generation=0;
    Ticket New(const Settings& s) {
        return {s,std::make_shared<std::atomic<bool>>(false),std::to_wstring(++generation)};
    }
public:
    Ticket Start() {
        std::lock_guard guard(mutex);
        if (!current) {
            const auto saved=Load(L"settings");
            current=New(saved.type==Json::Type::Null ? Settings{} : Parse(saved,github::EmbeddedRules()));
        }
        return *current;
    }
    void Change(const Settings& s, bool persist) {
        std::lock_guard guard(mutex);
        auto next=New(s);
        if (persist) Store(L"settings",s.Encode());
        if (current) *current->cancelled=true;
        raw.clear();
        current=std::move(next);
    }
    std::string Cached(const Ticket& ticket, bool fresh) {
        std::lock_guard guard(mutex);
        Check(!*ticket.cancelled);
        if (fresh || GetTickCount64()-fetched>=github::ReuseMs || expires<=Now()+1) raw.clear();
        return raw;
    }
    // A probe of an already trusted key must not leave an older badge visible after revocation.
    // Never commit evidence from a key still being entered.
    bool ObserveTest(const Settings& s,const Index& index,const std::string& body) {
        std::lock_guard guard(mutex);
        if (!current || current->settings.Direct() || current->settings.key!=s.key ||
            current->settings.catalog!=s.catalog || current->settings.id!=s.id) return false;
        Observe(s,index);
        auto next=New(current->settings);
        *current->cancelled=true;
        current=std::move(next);
        raw.clear();
        if (s.Url()==current->settings.Url()) {
            raw=body;
            expires=index.expires;
            fetched=GetTickCount64();
        }
        return true;
    }
    void Limit(const std::wstring& url,bool limitedNow) {
        std::lock_guard guard(mutex);
        const auto now=GetTickCount64();
        for (auto it=limited.begin();it!=limited.end();) {
            if (it->second<=now) it=limited.erase(it); else ++it;
        }
        if (!limitedNow && limited.count(url)) throw automation::Invalid("limited");
        if (limitedNow && limited.size()<32) limited[url]=now+60000;
    }
    // Serialize the last check and its side effects with source switches and newer evidence.
    template<class Fn>
    void Current(const Ticket& ticket,std::string_view body,Fn apply) {
        std::lock_guard guard(mutex);
        Check(!*ticket.cancelled && (body.empty() || body==raw));
        apply();
    }
    void Accept(const Ticket& ticket,const Index& index,const std::string& body,bool cached,
        void (*observe)(const Settings&,const Index&)=Observe) {
        std::lock_guard guard(mutex);
        Check(!*ticket.cancelled && (!cached || body==raw));
        observe(ticket.settings,index);
        if (!cached) {
            expires=index.expires;
            raw=body;
            fetched=GetTickCount64();
        }
    }
};
} // namespace setup::programs::feed
