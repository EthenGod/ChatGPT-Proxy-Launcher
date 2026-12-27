// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "SetupProgramToggle.h"
#include "UpdateSchedule.h"
#pragma comment(lib,"crypt32.lib")

namespace setup {
namespace update_package {
using automation::Json;
inline constexpr size_t StateLimit=4096;
inline std::string_view Asset(WORD id) {
    const auto bytes=updates::ResourceBytes(nullptr,id,8*1024*1024);
    if (bytes.empty()) throw automation::IoError(ERROR_RESOURCE_DATA_NOT_FOUND);
    return bytes;
}
struct EmbeddedAsset {
    PCWSTR leaf;
    std::string_view bytes;
    std::wstring digest;
    EmbeddedAsset(PCWSTR name,WORD id) : leaf(name),bytes(Asset(id)),digest(programs::Sha256(bytes)) {
        if (digest.size()!=64) throw automation::Invalid("update-digest");
    }
};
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
    using namespace update_package;
    std::string bytes;
    return automation::ReadOptionalBytes(State(paths),bytes,StateLimit) && ParseState(bytes).At(L"pending").Bool();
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
    std::string previous;
    const bool hadState=automation::ReadOptionalBytes(path,previous,StateLimit);
    auto state=hadState?ParseState(previous):Json::Object();
    auto& hashes=state[L"files"];
    if (!hadState) hashes=Json::Object();
    const auto registration=Join(Join(root,automation::contract::RegistryFolder),std::wstring(updates::CheckerId)+L".json");
    const auto directory=updates::Directory(root);
    const auto manifest=Join(directory,L"companion.json");
    const bool registered=automation::CheckPathUnderRoot(registration,root)!=INVALID_FILE_ATTRIBUTES;
    // Removing an installed program is an explicit opt-out. Disabled records keep their overrides.
    const bool removed=hadState && !state.At(L"pending").Bool() && !registered;
    if (!hadState) state[L"id"]=Json(updates::CheckerId);
    auto save=[&](bool pending) {
        state[L"pending"]=Json(pending);
        auto bytes=automation::WriteBoundedJson(state,StateLimit,"update-state-too-large");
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
        // Only the read-only resources in this process are immutable. Always check disk bytes.
        static const EmbeddedAsset assets[]={
            {updates::CheckerFile,113},{L"companion.json",114},{L"companion.ui.json",115}
        };
        // The three names and digests add under 512 bytes. For large records, check
        // every prefix in installation order. "false" takes one more byte than "true".
        if (hadState && automation::JsonSize(state)>StateLimit/2) {
            auto projected=state;
            projected[L"pending"]=Json(false);
            auto& files=projected[L"files"];
            for (const auto& asset:assets) {
                files[asset.leaf]=Json(asset.digest);
                if (automation::JsonSize(projected)>StateLimit) return false;
            }
        }
        const auto attrs=automation::CheckPathUnderRoot(directory,root);
        if (attrs==INVALID_FILE_ATTRIBUTES) {
            if (!CreateDirectoryW(directory.c_str(),nullptr) && GetLastError()!=ERROR_ALREADY_EXISTS)
                throw automation::IoError(GetLastError());
        } else if (!(attrs & FILE_ATTRIBUTE_DIRECTORY)) throw automation::IoError(ERROR_DIRECTORY);
        for (const auto& asset:assets) {
            const auto file=Join(directory,asset.leaf);
            const bool exists=automation::CheckPathUnderRoot(file,root)!=INVALID_FILE_ATTRIBUTES;
            if (exists && hashes.Has(asset.leaf) && hashes.At(asset.leaf).String()==asset.digest) {
                automation::Handle pin(CreateFileW(file.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
                    FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_OPEN_NO_RECALL,nullptr));
                if (!pin) throw automation::IoError(GetLastError());
                automation::CheckFileContents(pin.value,asset.bytes);
                continue;
            }
            const auto old=exists?automation::ReadBytes(file,8*1024*1024):std::string{};
            if (old!=asset.bytes) {
                if (exists && (!hashes.Has(asset.leaf) || hashes.At(asset.leaf).String()!=Sha256(old)))
                    throw automation::Invalid("update-file-conflict");
                if (!PublishManaged(file,asset.bytes,exists?&old:nullptr)) throw automation::IoError(ERROR_WRITE_FAULT);
            }
            hashes[asset.leaf]=Json(asset.digest);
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
