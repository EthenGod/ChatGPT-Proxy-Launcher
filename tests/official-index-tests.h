// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The catalog generates this optional fixture with ephemeral P-256 keys. Never install its root.
static int CheckIndexInterop(const std::wstring& path) {
    using namespace setup::programs;
    const auto read=[&](PCWSTR file){ return automation::ReadBytes(chain::Join(path,file)); };
    const auto rules=github::LoadRules(automation::ParseJson(read(L"sources.json")));
    const auto pinned=official::ParseRoot(automation::ParseJson(read(L"root.json")),rules,rules,{});
    const auto now=feed::Now();
    const auto s=official::ReadStatus(pinned,read(L"status.json"),now);
    const auto entries=official::ReadBundle(pinned,s,read(L"records.json"),rules,{},now);
    const auto* row=entries.Find(L"org.example.widget",L"1.0.0");
    REQUIRE(row && row->project && row->sizes.size()==3 && row->history.At(L"release").Integer(1,99)==7);
    const auto mark=official::NextMark(pinned,s,Json{},now);
    const auto denied=official::ReadStatus(pinned,read(L"revoked.json"),now);
    REQUIRE(denied.Blocks(L"org.example.widget",L"1.0.0",L"",false));
    const auto latest=official::NextMark(pinned,denied,mark,now);
    bool blocked=false;
    try { official::NextMark(pinned,s,latest,now); } catch(const automation::Invalid&) { blocked=true; }
    REQUIRE(blocked);
    puts("PASS catalog PowerShell -> C++: distinct signing keys, raw assets, policy, project, withdrawal and replay");
    return 0;
}

namespace index_test {
using namespace setup::programs;
struct Key {
    BCRYPT_KEY_HANDLE handle{};
    std::wstring point,kid;
    static std::wstring HexBytes(const BYTE* p) {
        constexpr wchar_t digits[]=L"0123456789abcdef";
        std::wstring text;
        for (size_t i=0;i<64;++i) { text+=digits[p[i]>>4]; text+=digits[p[i]&15]; }
        return text;
    }
    Key() {
        github::Check(BCryptGenerateKeyPair(BCRYPT_ECDSA_P256_ALG_HANDLE,&handle,256,0)>=0);
        try {
            BYTE bytes[sizeof(BCRYPT_ECCKEY_BLOB)+64]; DWORD n{};
            github::Check(BCryptFinalizeKeyPair(handle,0)>=0 && BCryptExportKey(handle,nullptr,BCRYPT_ECCPUBLIC_BLOB,
                bytes,sizeof(bytes),&n,0)>=0 && n==sizeof(bytes));
            point=HexBytes(bytes+sizeof(BCRYPT_ECCKEY_BLOB));
            kid=Sha256(automation::Utf8(point));
        } catch (...) { BCryptDestroyKey(handle); throw; }
    }
    Key(const Key&)=delete;
    Key& operator=(const Key&)=delete;
    ~Key(){BCryptDestroyKey(handle);}
    Json SignPayload(const Json& doc) const {
        const auto bytes=automation::WriteJson(doc);
        BYTE digest[32],signature[64];
        DWORD digestSize=sizeof(digest), signatureSize=0;
        github::Check(CryptHashCertificate2(L"SHA256",0,nullptr,reinterpret_cast<const BYTE*>(bytes.data()),
            static_cast<DWORD>(bytes.size()),digest,&digestSize)!=FALSE && digestSize==sizeof(digest));
        github::Check(BCryptSignHash(handle,nullptr,digest,sizeof(digest),signature,sizeof(signature),&signatureSize,0)>=0
            && signatureSize==sizeof(signature));
        auto e=Json::Object();
        e[L"document"]=Json(automation::FromUtf8(bytes)); e[L"signature"]=Json(HexBytes(signature));
        return e;
    }
    Json Sign(const Json& doc) const {
        auto e=SignPayload(doc);
        e[L"keyId"]=Json(kid);
        return e;
    }
};
inline Json Claim(PCWSTR purpose) {
    auto item=Json::Object();
    item[L"purpose"]=Json(purpose); item[L"catalog"]=Json(official::CatalogName);
    item[L"catalogId"]=Json::Number(1506028113); item[L"catalogOwnerId"]=Json::Number(168217836);
    return item;
}
static int CheckBundle(const std::wstring& root,const std::wstring& isolated,const Catalog& catalog,const Catalog& collision,
                       const Json& rule,const github::Rules& rules,const Json& build,const Json& latest,const std::wstring& candidate,
                       const std::wstring& package) {
    using automation::WriteJson;
    const auto rejected=[](auto call){try { call(); } catch(const automation::Invalid&) { return true; } return false;};
    const Key signing, renewal;
    const auto& id=rule.At(L"id").String();
    const auto& version=build.At(L"version").String();
    auto source=automation::ParseJson(official::PinnedRoot);
    source[L"keys"]=Json::Array(); source[L"programs"]=Json::Array();
    for (const auto& key:{&signing,&renewal}) {
        auto item=Json::Object();
        item[L"publicKey"]=Json(key->point); item[L"role"]=Json(key==&signing?L"record":L"status");
        source[L"keys"].array.push_back(item);
    }
    auto scope=automation::ParseJson(R"({"layout":{"type":"rcdata","asset":"Setup.exe","resources":{"ChatRoute.exe":104,
        "companion.json":107,"companion.ui.json":108,"sdk/WinDivert.dll":105}},"project":false,"settings":[]})");
    scope[L"id"]=Json(id); scope[L"ruleSha256"]=Json(github::Hash(rule));
    source[L"programs"].array.push_back(scope);
    const auto pin=official::ParseRoot(source,rules,{},{});
    REQUIRE(rejected([&]{official::ParseRoot(source,rules,rules,{});}));
    auto doc=Claim(L"launcher-record-v1");
    doc[L"scopeSha256"]=Json(github::Hash(scope)); doc[L"repository"]=rule.At(L"repository");
    doc[L"ownerId"]=rule.At(L"ownerId"); doc[L"launchPolicySha256"]=rule.At(L"launchPolicySha256");
    doc[L"build"]=build;
    doc[L"release"]=latest;
    auto asset=automation::ParseJson(R"({"name":"Setup.exe","size":123,"id":9,"state":"uploaded"})");
    asset[L"digest"]=Json(L"sha256:"+std::wstring(64,L'a'));
    doc[L"release"][L"assets"].array.push_back(asset);
    const auto now=feed::Now();
    auto header=Claim(L"launcher-status-v2");
    header[L"rootSha256"]=Json(pin.hash);
    header[L"sequence"]=Json::Number(4); header[L"issuedAt"]=Json::Number(now-180*86400LL);
    header[L"denied"]=Json::Array();
    auto pack=Json::Object();
    pack[L"records"]=Json::Array();
    pack[L"records"].array.push_back(signing.Sign(doc));
    const auto body=WriteJson(pack);
    header[L"bundleSha256"]=Json(Sha256(body));
    const auto head=WriteJson(renewal.Sign(header));
    const auto status=official::ReadStatus(pin,head,now);
    const auto mark=official::NextMark(pin,status,Json{},now);
    REQUIRE(official::ReadStatus(pin,head,now+600).stamp.digest==status.stamp.digest);
    auto legacy=header;
    legacy[L"purpose"]=Json(L"launcher-status-v1"); legacy[L"expiresAt"]=Json::Number(now+30);
    REQUIRE(rejected([&]{official::ReadStatus(pin,WriteJson(renewal.Sign(legacy)),now);}));
    REQUIRE(rejected([&]{official::NextMark(pin,status,mark,now+600);}));
    REQUIRE(rejected([&]{official::ReadStatus(pin,WriteJson(signing.Sign(header)),now);}));
    REQUIRE(rejected([&]{official::NextMark(pin,status,mark,now-1);}));
    REQUIRE(rejected([&]{official::ReadBundle(pin,status,body+" ",rules,catalog,now);}));
    REQUIRE(rejected([&]{official::ReadBundle(pin,status,body,rules,collision,now);}));
    auto other=doc;
    const auto decode=[&](const Json& contents) {
        auto state=status;
        const auto bytes=WriteJson(contents);
        state.bundle=Sha256(bytes);
        return official::ReadBundle(pin,state,bytes,rules,catalog,now);
    };
    auto changed=pack;
    other[L"ownerId"]=Json::Number(666);
    changed[L"records"].array[0]=signing.Sign(other);
    REQUIRE(rejected([&]{decode(changed);}));
    other=doc;
    asset[L"name"]=rule.At(L"release").At(L"asset");
    other[L"release"][L"assets"].array.push_back(asset);
    other[L"release"][L"assets"].array.back()[L"id"]=Json::Number(10);
    changed[L"records"].array[0]=signing.Sign(other);
    REQUIRE(rejected([&]{decode(changed);}));
    other=doc;
    other[L"release"][L"id"]=Json::Number(8);
    other[L"release"][L"url"]=Json(L"https://api.github.com/repos/EthenGod/ChatGPT-Proxy-Launcher/releases/8");
    other[L"release"][L"published_at"]=Json(L"2026-02-01T00:00:00Z");
    other[L"release"][L"tag_name"]=Json(L"suite-v6"); other[L"build"][L"tag"]=Json(L"suite-v6");
    changed=pack;
    changed[L"records"].array.push_back(signing.Sign(other));
    REQUIRE(decode(changed).Find(id,version)->history.At(L"release").Integer(1,20)==8);
    other[L"build"][L"entrySha256"]=Json(std::wstring(64,L'b'));
    changed[L"records"].array[1]=signing.Sign(other);
    REQUIRE(rejected([&]{decode(changed);}));
    auto deny=header;
    deny[L"denied"].array.emplace_back(L"build:"+id+L"@"+version);
    auto revoked=official::ReadStatus(pin,WriteJson(renewal.Sign(deny)),now);
    REQUIRE(rejected([&]{official::NextMark(pin,revoked,mark,now);}));
    revoked.stamp.sequence=5;
    const auto last=official::NextMark(pin,revoked,mark,now);
    REQUIRE(rejected([&]{official::NextMark(pin,status,last,now);}));
    REQUIRE(!official::ReadBundle(pin,revoked,body,rules,catalog,now).Find(id,version));
    revoked.denied.clear(); revoked.denied.insert(L"key:"+signing.kid);
    REQUIRE(!official::ReadBundle(pin,revoked,body,rules,catalog,now).Find(id,version));
    official::Cache cache;
    feed::Ticket ticket{feed::Settings{},std::make_shared<std::atomic<bool>>(false),L"1"};
    Json high;
    const auto advance=[&](const auto& trust,const auto& s,bool){ high=official::NextMark(trust,s,high,feed::Now()); };
    std::atomic<int> calls=0,mirrors=0;
    const std::wstring commit(40,L'1');
    auto reference=automation::ParseJson(R"({"ref":"refs/heads/main","object":{"type":"commit"}})");
    reference[L"object"][L"sha"]=Json(commit);
    auto publicRelease=doc.At(L"release");
    auto catalogRepo=automation::ParseJson(R"({"id":1506028113,"owner":{"id":168217836},"default_branch":"main",
        "private":false,"disabled":false,"archived":false})");
    catalogRepo[L"full_name"]=Json(official::CatalogName);
    auto owner=catalogRepo;
    owner[L"id"]=rule.At(L"repositoryId"); owner[L"owner"][L"id"]=rule.At(L"ownerId");
    owner[L"full_name"]=rule.At(L"repository");
    auto tag=reference;
    tag[L"ref"]=Json(L"refs/tags/suite-v5");
    tag[L"object"][L"sha"]=build.At(L"sourceCommit");
    const auto base=L"/repos/"+rule.At(L"repository").String();
    std::string signedHead=head,mirrorBody=body;
    auto withdrawals=automation::ParseJson(R"({"schemaVersion":1,"denied":[]})");
    bool limited=false;
    const auto fetch=[&](const std::wstring& path,github::Format format)->std::string {
        ++calls; Sleep(10);
        if (limited) throw automation::Invalid("limited");
        if (format==github::Format::Metadata) {
            if (path==official::CatalogBase) return WriteJson(catalogRepo);
            if (path==official::CatalogBase+L"/git/ref/heads/main") return WriteJson(reference);
            if (path==base) return WriteJson(owner);
            if (path==base+L"/releases/7") return WriteJson(publicRelease);
            if (path==base+L"/git/ref/tags/suite-v5") return WriteJson(tag);
        } else if (format==github::Format::Catalog) {
            if (path==official::At(commit,L"release-root.json")) return WriteJson(source);
            if (path==official::At(commit,L"release-index/status.json")) return signedHead;
            if (path==official::At(commit,L"release-withdrawals.json")) return WriteJson(withdrawals);
            if (path==official::At(commit,L"release-index/records.json")) return body;
        }
        throw std::runtime_error("unbound index request");
    };
    const auto mirror=[&]{++mirrors; return mirrorBody;};
    const auto load=[&](bool fresh){return cache.Read(pin,ticket,rules,catalog,fetch,mirror,advance,fresh);};
    github::SourceChecks checks;
    checks.try_emplace(id,candidate);
    unsigned saved=0;
    const auto save=[&](const auto&,const Json&){++saved;};
    const auto verify=[&](auto& index,auto& get) {
        SignedReview review{cache,index,ticket};
        return VerifySources(root,isolated,catalog,rules,{},checks,get,save,nullptr,true,{},nullptr,nullptr,&review);
    };
    for (int pass=0;pass<3;++pass) {
        calls=0;
        const auto start=std::chrono::steady_clock::now();
        auto verified=load(pass==2);
        const auto rows=verify(verified,fetch);
        REQUIRE(saved==static_cast<unsigned>(pass+1));
        REQUIRE(rows.array.size()==1 && rows.array[0].At(L"signedIndex").Bool() &&
            rows.array[0].At(L"verificationKind").String()==L"source" && calls==(pass==0?10:pass==1?0:6));
        printf("OFFICIAL event %d calls=%d %.2f ms\n",pass,calls.load(),
            std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count());
    }
    // The local package can change while the release or closing ref is on the wire.
    auto changedOnDisk=load(true);
    const auto original=automation::ReadBytes(package);
    const auto swapAtFinish=[&](const std::wstring& path,github::Format format) {
        if (path==official::CatalogBase+L"/git/ref/heads/main") Put(package,original+" ");
        return fetch(path,format);
    };
    const auto staleRows=verify(changedOnDisk,swapAtFinish);
    Put(package,original);
    REQUIRE(staleRows.array.empty() && saved==3);
    auto fork=load(true);
    reference[L"object"][L"sha"]=Json(std::wstring(40,L'2'));
    REQUIRE(rejected([&]{verify(fork,fetch);}) && saved==3);
    reference[L"object"][L"sha"]=Json(commit);
    auto invalidated=load(true);
    std::promise<void> closing,cleared;
    auto resumed=cleared.get_future();
    const auto clearAtFinish=[&](const std::wstring& path,github::Format format) {
        if (path==official::CatalogBase+L"/git/ref/heads/main") {
            closing.set_value();
            if (resumed.wait_for(std::chrono::seconds(5))!=std::future_status::ready)
                throw std::runtime_error("cache clear blocked by a network wait");
        }
        return fetch(path,format);
    };
    auto worker=std::async(std::launch::async,[&]{return rejected([&]{verify(invalidated,clearAtFinish);});});
    const auto reached=closing.get_future().wait_for(std::chrono::seconds(5));
    cache.Clear();
    cleared.set_value();
    REQUIRE(worker.get() && reached==std::future_status::ready && saved==3);
    limited=true;
    REQUIRE(rejected([&]{load(true);}) && rejected([&]{load(false);}));
    limited=false;
    catalogRepo[L"owner"][L"id"]=Json::Number(5);
    REQUIRE(rejected([&]{load(true);}));
    catalogRepo[L"owner"][L"id"]=Json::Number(168217836);
    auto a=load(true);
    publicRelease[L"prerelease"]=Json(true);
    REQUIRE(rejected([&]{cache.Confirm(a,ticket,rule,a.bundle.Find(id,version)->history,fetch);}));
    publicRelease[L"prerelease"]=Json(false);
    reference[L"object"][L"sha"]=Json(std::wstring(40,L'2'));
    REQUIRE(rejected([&]{cache.Finish(a,ticket,fetch);}));
    reference[L"object"][L"sha"]=Json(commit);
    cache.Clear();
    ticket.settings.mode=L"mirror";
    calls=0;
    REQUIRE(rejected([&]{load(false);}) && calls==0 && mirrors==0);
    ticket.settings.later=true;
    mirrorBody="{}";
    REQUIRE(rejected([&]{load(false);}) && mirrors==1);
    mirrorBody=body;
    auto stale=load(false);
    withdrawals[L"denied"]=deny.At(L"denied");
    REQUIRE(rejected([&]{load(true);}));
    deny[L"sequence"]=Json::Number(5);
    signedHead=WriteJson(renewal.Sign(deny));
    auto withdrawn=load(true);
    REQUIRE(!withdrawn.bundle.Find(id,version));
    cache.Finish(withdrawn,ticket,fetch);
    REQUIRE(rejected([&]{cache.Finish(stale,ticket,fetch);}));
    cache.Clear();
    signedHead=head;
    withdrawals[L"denied"]=Json::Array();
    REQUIRE(rejected([&]{load(false);}));
    *ticket.cancelled=true;
    calls=0;
    REQUIRE(rejected([&]{load(true);}) && calls==0);
    puts("PASS event index: stable across months, authoritative head, offline, opt-out, mirror replay, fork and withdrawal");
    return 0;
}
}
