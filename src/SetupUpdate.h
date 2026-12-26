// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "SetupProgramToggle.h"
#include "UpdateSchedule.h"
#pragma comment(lib,"crypt32.lib")

namespace setup {
namespace update_package {
using automation::Json;
inline bool Exists(const std::wstring& path) {
    automation::CheckPlainPath(path);
    if (GetFileAttributesW(path.c_str())!=INVALID_FILE_ATTRIBUTES) return true;
    const auto code=GetLastError();
    if (code==ERROR_FILE_NOT_FOUND || code==ERROR_PATH_NOT_FOUND) return false;
    throw automation::IoError(code);
}
inline std::string_view Asset(WORD id) {
    const auto res=FindResourceW(nullptr,MAKEINTRESOURCEW(id),RT_RCDATA);
    const auto bytes=res?SizeofResource(nullptr,res):0;
    const auto loaded=res?LoadResource(nullptr,res):nullptr;
    const auto data=loaded?LockResource(loaded):nullptr;
    if (!data || !bytes || bytes>8*1024*1024) throw automation::IoError(ERROR_RESOURCE_DATA_NOT_FOUND);
    return {static_cast<const char*>(data),bytes};
}
inline std::wstring State(const Paths& paths) { return Join(paths.defaultDirectory,L"update-install.json"); }
inline Json ParseState(const std::string& raw) {
    auto state=automation::ParseJson(raw);
    if (state.At(L"id").String()!=updates::CheckerId ||
        state.At(L"files").type!=Json::Type::Object) throw automation::Invalid("update-state");
    state.At(L"pending").Bool();
    return state;
}
}
bool PendingUpdate(const Paths& paths) noexcept try {
    const auto path=update_package::State(paths);
    return update_package::Exists(path) && update_package::ParseState(automation::ReadBytes(path,4096)).At(L"pending").Bool();
} catch (...) { return false; }

bool ProvisionUpdate(const Paths& paths,const Options* saved,bool isolated) noexcept try {
    using namespace update_package;
    using programs::Sha256;
    automation::UserLock lock;
    if (lock.AcquireForSetup(paths,isolated)) return false;
    const auto& root=paths.defaultDirectory;
    const auto path=State(paths);
    if (isolated) CheckIsolatedPath(paths,path);
    if (!isolated) {
        if (saved) {
            updates::SetTime(L"RepairRetry",0);
            updates::SetTime(L"RepairFailed",0);
            updates::SetTime(L"Environment",0);
            if (saved->proxy && saved->codexEnv) {
                auto managed=Json::Object();
                const auto hash=Sha256(automation::ReadBytes(paths.settingsLink));
                managed[L"hash"]=Json(hash);
                if (hash.size()==64 && updates::Write(L"Managed",managed)) updates::SetTime(L"Environment",1);
            }
        }
        if (!updates::ReadTime(L"Desktop")) updates::SetTime(L"Desktop",1);
    }
    const bool hadState=Exists(path);
    std::string previous=hadState?automation::ReadBytes(path,4096):std::string{};
    auto state=hadState?ParseState(previous):Json::Object();
    auto hashes=hadState?state.At(L"files"):Json::Object();
    const auto registration=Join(Join(root,automation::contract::RegistryFolder),std::wstring(updates::CheckerId)+L".json");
    const auto directory=updates::Directory(root);
    const auto manifest=Join(directory,L"companion.json");
    const bool registered=Exists(registration);
    // Removing an installed program is an explicit opt-out. Disabled records keep their overrides.
    const bool removed=hadState && !state.At(L"pending").Bool() && !registered;
    state[L"id"]=Json(updates::CheckerId);
    state[L"files"]=hashes;
    auto save=[&](bool pending) {
        state[L"pending"]=Json(pending);
        auto bytes=automation::WriteJson(state);
        if (bytes==previous) return true;
        if (!PublishManaged(path,bytes,previous.empty()?nullptr:&previous)) return false;
        previous=std::move(bytes);
        return true;
    };
    if (!hadState && !save(true)) return false;
    try {
        std::string record;
        if (registered) {
            record=automation::ReadBytes(registration);
            if (!hadState || !automation::SamePath(automation::ParseJson(record).At(L"manifestPath").String(),manifest))
                throw automation::Invalid("update-id-conflict");
        }
        automation::CheckPathUnderRoot(directory,root);
        if (!CreateDirectoryW(directory.c_str(),nullptr) && GetLastError()!=ERROR_ALREADY_EXISTS)
            throw automation::IoError(GetLastError());
        const struct { PCWSTR leaf; WORD id; } assets[]={
            {updates::CheckerFile,113},{L"companion.json",114},{L"companion.ui.json",115}
        };
        for (const auto& asset:assets) {
            const auto file=Join(directory,asset.leaf);
            automation::CheckPathUnderRoot(file,root);
            const auto bytes=Asset(asset.id);
            const auto digest=Sha256(bytes);
            if (digest.size()!=64) throw automation::Invalid("update-digest");
            const bool exists=Exists(file);
            const auto old=exists?automation::ReadBytes(file,8*1024*1024):std::string{};
            if (old!=bytes) {
                if (exists && (!hashes.Has(asset.leaf) || hashes.At(asset.leaf).String()!=Sha256(old)))
                    throw automation::Invalid("update-file-conflict");
                if (!PublishManaged(file,bytes,exists?&old:nullptr)) throw automation::IoError(ERROR_WRITE_FAULT);
            }
            state[L"files"][asset.leaf]=Json(digest);
        }
        if (removed) return save(false);
        bool committed=false;
        auto warnings=Json::Array();
        chain::RegistryCommand(L"companion-register",paths,manifest,L"",Json::Object(),false,committed,warnings,
            registered?&record:nullptr);
        return save(false);
    } catch (...) {
        save(!removed);
        return false;
    }
} catch (...) { return false; }
}
