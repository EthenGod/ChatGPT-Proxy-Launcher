// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "VerifiedPrograms.h"
#include "CompanionSettings.h"
#include "UpdateSchedule.h"
#include "../extensions/chatroute/Restart.h"
#include "../extensions/chatroute/Session.h"
#include "../extensions/chatroute/Context.h"
#include <set>

namespace setup::programs {
inline bool SameInstance(HANDLE process, const std::wstring& image, ULONGLONG birth) {
    if (!process || !birth || route::Birth(process)!=birth || !route::InSession(GetProcessId(process)) ||
        !route::SameUser(process) || WaitForSingleObject(process,0)!=WAIT_TIMEOUT) return false;
    std::wstring path(32768,0);
    DWORD length=static_cast<DWORD>(path.size());
    if (!QueryFullProcessImageNameW(process,0,path.data(),&length)) return false;
    path.resize(length);
    return automation::SamePath(path,image);
}
// A local message pipe is optional. Never allow a server to impersonate the setup process.
inline bool ApplyLive(const chain::Entry& entry, const std::wstring& revision, const Json& values, bool restart) {
    if (entry.kind!=companions::Kind::Exe || !entry.enabled) return false;
    std::wstring sid;
    if (automation::CurrentUserSid(sid)) return false;
    const auto name=L"\\\\.\\pipe\\ChatGPTLauncher."+sid+L"."+entry.id;
    automation::Handle pipe(CreateFileW(name.c_str(),GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_EXISTING,
        FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION,nullptr));
    ULONG pid=0;
    DWORD mode=PIPE_READMODE_MESSAGE;
    if (!pipe || !GetNamedPipeServerProcessId(pipe.value,&pid) || !SetNamedPipeHandleState(pipe.value,&mode,nullptr,nullptr)) return false;
    automation::Handle process(OpenProcess(SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid));
    if (!process) return false;
    const auto birth=route::Birth(process.value);
    if (!SameInstance(process.value,entry.target,birth)) return false;
    GUID nonce{};
    wchar_t token[40]{};
    if (FAILED(CoCreateGuid(&nonce)) || !StringFromGUID2(nonce,token,40)) return false;
    auto request=Json::Object();
    request[L"id"]=Json(entry.id); request[L"version"]=Json(entry.version);
    request[L"revision"]=Json(revision); request[L"token"]=Json(token);
    request[L"operation"]=Json(restart ? L"restart" : L"apply");
    request[L"values"]=values;
    auto bytes=automation::WriteJson(request);
    if (bytes.size()>automation::contract::JsonBytes) return false;
    char response[2048];
    automation::Handle event(CreateEventW(nullptr,TRUE,FALSE,nullptr));
    if (!event) return false;
    OVERLAPPED io{}; io.hEvent=event.value;
    DWORD n=0;
    if (!TransactNamedPipe(pipe.value,bytes.data(),static_cast<DWORD>(bytes.size()),response,sizeof(response),&n,&io)) {
        if (GetLastError()!=ERROR_IO_PENDING) return false;
        if (WaitForSingleObject(event.value,1500)!=WAIT_OBJECT_0) {
            CancelIoEx(pipe.value,&io);
            GetOverlappedResult(pipe.value,&io,&n,TRUE);
            return false;
        }
        if (!GetOverlappedResult(pipe.value,&io,&n,FALSE)) return false;
    }
    const auto ack=automation::ParseJson({response,n});
    if (ack.At(L"token").String()!=token || ack.At(L"revision").String()!=revision ||
        ack.At(L"version").String()!=entry.version || !ack.At(L"applied").Bool()) return false;
    if (!restart) return SameInstance(process.value,entry.target,birth);
    const auto next=static_cast<DWORD>(ack.At(L"pid").Integer(1,MAXDWORD));
    if (next==pid || WaitForSingleObject(process.value,1500)!=WAIT_OBJECT_0) return false;
    automation::Handle replacement(OpenProcess(SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,next));
    const auto created=static_cast<ULONGLONG>(ack.At(L"created").Integer(1,LLONG_MAX));
    return created>birth && SameInstance(replacement.value,entry.target,created);
}
inline bool ManagedRoute(const Paths& paths, const chain::Entry& entry) {
    const auto dir=automation::ParentPath(entry.manifestPath);
    return entry.id==chatroute::Id && entry.manifestPath==Join(dir,L"companion.json") &&
        automation::ParentPath(dir)==Join(paths.defaultDirectory,L"ChatRoute") &&
        chatroute::ManagedFolder(dir.substr(dir.find_last_of(L'\\')+1)) && entry.target==Join(dir,L"ChatRoute.exe");
}
// Upgrade only a v1 folder produced by this setup. Never execute the old files.
// Registration replacement preserves enabled and compares the original record.
inline bool LegacyRoute(const chain::Entry& entry, Json& manifest, const Json& overrides, bool isolated) {
    if (entry.schema!=1 || !chatroute::Available(isolated) ||
        (entry.version!=L"0.4.0" && entry.version!=L"0.3.0")) return false;
    overrides.Fields({L"enabled"});
    auto canonical=manifest;
    NormalizeRoute(canonical);
    auto next=automation::ParseJson(chatroute::Asset(107,isolated));
    auto previous=next;
    previous[L"version"]=Json(entry.version);
    previous[L"schemaVersion"]=Json::Number(1);
    previous.object.erase(L"priority"); previous.object.erase(L"settings");
    previous[L"config"]=canonical.At(L"config");
    if (!automation::SameJson(canonical,previous)) return false;
    const auto& cfg=entry.config;
    const auto port=static_cast<USHORT>(cfg.At(L"socksPort").Integer(1,65535));
    const auto rtc=cfg.At(L"rtcSocksPort").Integer(0,65535), quic=cfg.At(L"quicSocksPort").Integer(0,65535);
    if (!cfg.At(L"requestElevation").Bool() || (rtc && rtc!=port) || (quic && quic!=port)) return false;
    const auto dir=automation::ParentPath(entry.manifestPath);
    const auto key=chatroute::PackageKey(automation::ReadBytes(entry.target,8388608)+
        automation::ReadBytes(Join(dir,L"companion.ui.json")),port,rtc!=0,quic!=0);
    if (dir!=Join(automation::ParentPath(dir),key)) return false;
    auto& settings=next[L"settings"].array;
    settings.at(0)[L"default"]=Json::Number(port);
    settings.at(1)[L"default"]=Json(rtc!=0);
    settings.at(2)[L"default"]=Json(quic!=0);
    if (!rtc && !quic) settings.at(3)[L"default"]=Json(L"");
    next[L"config"][L"requestElevation"]=Json(true);
    manifest=std::move(next);
    return true;
}
inline bool UpgradeRouteSettings(const chain::Entry& entry, Json& manifest, const Json& overrides, bool isolated) {
    const bool hasPolicy=entry.version==L"0.6.0";
    if (entry.schema!=2 || !chatroute::Available(isolated) ||
        (!hasPolicy && entry.version!=L"0.5.0" && entry.version!=L"0.5.1" && entry.version!=L"0.5.2" && entry.version!=L"0.5.3"))
        return false;
    overrides.Fields({L"enabled",L"settings"});
    auto canonical=manifest;
    NormalizeRoute(canonical);
    auto next=automation::ParseJson(chatroute::Asset(107,isolated));
    auto previous=next;
    if (previous.At(L"settings").array.size()!=4) return false;
    if (!hasPolicy) previous[L"settings"].array.pop_back();
    previous[L"version"]=Json(entry.version);
    NormalizeRoute(previous);
    if (!automation::SameJson(canonical,previous) || !entry.config.At(L"requestElevation").Bool()) return false;
    const auto& old=manifest.At(L"settings").array;
    const auto dir=automation::ParentPath(entry.manifestPath);
    const auto key=chatroute::PackageKey(automation::ReadBytes(entry.target,8388608)+
        automation::ReadBytes(Join(dir,L"companion.ui.json"))+
        (hasPolicy ? route::UdpToken(old[3].At(L"default").String(69)) : std::string{}),
        static_cast<USHORT>(old[0].At(L"default").Integer(1,65535)),
        old[1].At(L"default").Bool(),old[2].At(L"default").Bool());
    if (dir!=Join(automation::ParentPath(dir),key)) return false;
    for (size_t i=0;i<old.size();++i) next[L"settings"].array[i][L"default"]=old[i].At(L"default");
    if (!hasPolicy && !entry.config.At(L"rtc").Bool() && !entry.config.At(L"quic").Bool())
        next[L"settings"].array[3][L"default"]=Json(L"");
    next[L"config"][L"requestElevation"]=Json(true);
    manifest=std::move(next);
    return true;
}
inline PCWSTR RestartRoute(const Paths& paths,const chain::Entry& entry,Json manifest,const Json& record) {
    automation::UserLock lock;
    if (lock.Acquire(Join(paths.defaultDirectory,L"chain-start"),0)) return L"unconfirmed";
    const auto dir=automation::ParentPath(entry.manifestPath);
    automation::Handle pins[5];
    const auto pin=[&](size_t index,const std::wstring& path,const std::string& data) {
        if (!LockForVerification(path,paths.defaultDirectory,pins[index])) throw IoError(ERROR_RETRY);
        automation::CheckFileContents(pins[index].value,data);
    };
    pin(0,entry.target,chatroute::Asset(104,false));
    pin(1,Join(dir,L"sdk\\WinDivert.dll"),chatroute::Asset(105,false));
    pin(2,Join(dir,L"companion.ui.json"),chatroute::Asset(108,false));
    pin(3,entry.manifestPath,automation::WriteJson(manifest));
    pin(4,chatroute::Registration(paths),automation::WriteJson(record));
    NormalizeRoute(manifest);
    auto expected=automation::ParseJson(chatroute::Asset(107,false));
    NormalizeRoute(expected);
    if (!automation::SameJson(manifest,expected) ||
        !entry.config.At(L"requestElevation").Bool()) return L"unconfirmed";
    const auto status=route::RestartController(entry.target,
        static_cast<USHORT>(entry.config.At(L"socksPort").Integer(1,65535)),
        entry.config.At(L"rtc").Bool(),entry.config.At(L"quic").Bool(),
        entry.config.Has(L"udpRoute") ? entry.config.At(L"udpRoute").String(69) : L"");
    return status==route::RestartStatus::Ready ? L"restarted" :
        status==route::RestartStatus::Inactive ? L"next" : L"unconfirmed";
}
inline const Json& Value(const Json& field, const Json& overrides) {
    const auto& key=field.At(L"key").String();
    return overrides.Has(L"settings") && overrides.At(L"settings").Has(key.c_str()) ?
        overrides.At(L"settings").At(key.c_str()) : field.At(L"default");
}
inline Json ProgramSettings(const Paths& paths, const Json& request, bool isolated, uint32_t& commit) {
    request.Fields({L"id",L"revision",L"manifest",L"values",L"restart"});
    const auto& id=request.At(L"id").String(128);
    if (!chain::ValidId(id)) throw IoError(ERROR_INVALID_PARAMETER);
    const auto file=Join(Join(paths.defaultDirectory,automation::contract::RegistryFolder),id+L".json");
    if (isolated) CheckIsolatedPath(paths,file);
    const auto raw=automation::ReadBytes(file);
    auto record=automation::ParseJson(raw);
    if (RegistrationRevision(record)!=request.At(L"revision").String() || record.At(L"id").String()!=id ||
        record.At(L"managedBy").String()!=automation::contract::ManagedBy) throw IoError(ERROR_RETRY);
    const auto path=automation::FullPath(record.At(L"manifestPath").String());
    if (isolated) CheckIsolatedPath(paths,path);
    const auto local=[](const std::wstring& fileName) { return ui::ClassifyProgramDrive(fileName)==ui::ProgramDrive::Local; };
    if (!local(path)) throw IoError(ERROR_NOT_READY);
    const auto bytes=automation::ReadBytes(path);
    auto manifest=automation::ParseJson(bytes);
    auto& overrides=record[L"overrides"];
    const auto original=chain::ParseManifest(path,manifest,overrides,local);
    if (original.id!=id) throw IoError(ERROR_RETRY);
    auto result=Json::Object();
    if (id==chatroute::Id && !ManagedRoute(paths,original)) return result;
    const bool upgrading=id==chatroute::Id && (manifest.Has(L"settings") ?
        UpgradeRouteSettings(original,manifest,overrides,isolated) : LegacyRoute(original,manifest,overrides,isolated));
    if (!manifest.Has(L"settings")) return result;
    const auto signature=Sha256(bytes);
    if (signature.empty()) throw IoError(ERROR_INVALID_DATA);
    auto& fields=manifest[L"settings"];
    if (!request.Has(L"values")) {
        // The last startup check is independent of the setup app's update channel.
        if (!isolated && id==updates::CheckerId && automation::SamePath(path,Join(updates::Directory(paths.defaultDirectory),L"companion.json"))) {
            result[L"failedChecks"]=Json::Number(updates::ReadTime(L"Failures"));
            result[L"checkedAt"]=Json::Number(updates::ReadTime(L"Last"));
        }
        if (upgrading) result[L"upgrade"]=Json(true);
        result[L"manifest"]=Json(signature);
        auto& values=result[L"values"]=Json::Object();
        for (const auto& f : fields.array) values[f.At(L"key").String().c_str()]=Value(f,overrides);
        result[L"fields"]=std::move(fields);
        return result;
    }
    if (request.At(L"manifest").String()!=signature) throw IoError(ERROR_RETRY);
    const auto& values=request.At(L"values");
    auto merged=overrides;
    auto& changed=merged[L"settings"]=Json::Object();
    if (values.type!=Json::Type::Object || values.object.size()!=fields.array.size()) throw IoError(ERROR_INVALID_PARAMETER);
    for (const auto& f : fields.array) {
        const auto& key=f.At(L"key").String();
        const auto& value=values.At(key.c_str());
        if (!automation::SameJson(value,f.At(L"default"))) changed[key.c_str()]=value;
    }
    if (changed.object.empty()) merged.object.erase(L"settings");
    const auto effective=chain::ParseManifest(path,manifest,merged,local);
    bool needsRestart=false, next=false, canRestart=false;
    auto immediate=Json::Object(), active=Json::Object();
    std::set<std::wstring> deferred;
    for (const auto& f : fields.array) {
        const auto& key=f.At(L"key").String();
        const auto& apply=f.At(L"apply").String();
        canRestart|=apply==L"restart";
        const auto get=[&](const chain::Entry& entry, const Json& source) -> const Json& {
            if (!f.Has(L"argument")) return entry.config.At(key.c_str());
            const auto idx=static_cast<size_t>(f.At(L"argument").Integer(0,automation::contract::Arguments-1));
            return entry.arguments.at(idx)==chain::settings::Argument(f.At(L"default")) ?
                f.At(L"default") : Value(f,source);
        };
        const auto& now=get(effective,merged);
        active[key.c_str()]=now;
        const bool waits=f.Has(L"when") && deferred.count(f.At(L"when").At(L"key").String());
        if (waits || apply!=L"immediate") deferred.insert(key);
        if (upgrading || automation::SameJson(now,get(original,overrides))) continue;
        if (apply==L"restart") needsRestart=true;
        else if (apply==L"immediate" && !waits) immediate[key.c_str()]=now;
        else next=true;
    }
    const bool restart=request.At(L"restart").Bool() && canRestart && effective.enabled;
    if (id==chatroute::Id) {
        const auto& config=effective.config;
        const auto policy=config.Has(L"udpRoute") ? config.At(L"udpRoute").String(69) : L"";
        const bool udp=config.At(L"rtc").Bool() || config.At(L"quic").Bool();
        if (!route::ValidUdpPolicy(policy) || (!udp && !policy.empty())) throw IoError(ERROR_INVALID_PARAMETER);
        if (upgrading) {
            auto setup=Json::Object();
            setup[L"port"]=config.At(L"socksPort"); setup[L"rtc"]=config.At(L"rtc");
            setup[L"quic"]=config.At(L"quic"); setup[L"remove"]=Json(false);
            setup[L"udpRoute"]=Json(policy);
            automation::Handle pin;
            if (!LockForVerification(path,paths.defaultDirectory,pin)) throw IoError(ERROR_RETRY);
            automation::CheckFileContents(pin.value,bytes);
            chatroute::Configure(paths,setup,isolated,commit,&raw);
            result[L"revision"]=Json(RegistrationRevision(automation::ParseJson(automation::ReadBytes(file))));
            result[L"state"]=Json(L"next");
            result[L"upgraded"]=Json(true);
            return result;
        }
        if (!isolated) chatroute::Preflight(static_cast<USHORT>(config.At(L"socksPort").Integer(1,65535)),
            udp && policy.empty());
    }
    auto change=Json::Object();
    change[L"schemaVersion"]=Json::Number(automation::contract::SetupApi);
    change[L"id"]=Json(id); change[L"overrides"]=merged;
    record[L"overrides"]=merged;
    const auto revision=RegistrationRevision(record);
    {
        automation::UserLock lock;
        if (const auto error=lock.AcquireForSetup(paths,isolated)) throw IoError(error);
        automation::Handle pin(CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if (!pin) throw IoError(GetLastError());
        automation::CheckFileContents(pin.value,bytes);
        auto warnings=Json::Array();
        bool saved=false;
        try { chain::RegistryCommand(L"companion-configure",paths,L"",id,change,false,saved,warnings,&raw); }
        catch (...) { if (!saved) throw; }
        commit=saved ? 1 : 0;
    }
    result[L"revision"]=Json(revision);
    auto state=L"next";
    if (needsRestart && effective.enabled) state=L"pending";
    if (!isolated && effective.enabled && (restart || !immediate.object.empty())) {
        state=L"unconfirmed";
        try {
            if (id==chatroute::Id) state=RestartRoute(paths,effective,manifest,record);
            else if (ApplyLive(effective,revision,restart ? active : immediate,restart))
                state=restart ? L"restarted" : needsRestart ? L"pending" : next ? L"next" : L"applied";
        } catch (...) { /* The save is committed. A missing acknowledgement is never success. */ }
        if (RegistrationRevision(automation::ParseJson(automation::ReadBytes(file)))!=revision) throw IoError(ERROR_RETRY);
    }
    result[L"state"]=Json(state);
    return result;
}
}
