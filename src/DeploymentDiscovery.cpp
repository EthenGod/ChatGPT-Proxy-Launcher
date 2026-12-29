// SPDX-License-Identifier: GPL-3.0-only
#include "DeploymentDiscovery.h"
#include "ReleaseVersion.h"
#include "SetupCore.h"
#include <shlobj.h>
#include <wrl/client.h>
#include <algorithm>

namespace automation {
namespace {
using Microsoft::WRL::ComPtr;
std::wstring Join(const std::wstring& root, std::wstring_view leaf) {
    if (root.empty()) throw Invalid("empty-directory");
    std::wstring path;
    path.reserve(root.size() + leaf.size() + 1);
    path.append(root);
    if (root.back() != L'\\') path.push_back(L'\\');
    path.append(leaf);
    return path;
}
// The wire limit is 16. Keep the validated scalars and borrowed names
// locally instead of allocating a tree and copying every capability name.
void Versions(const Json& list) {
    if (list.type != Json::Type::Array || list.array.size() > contract::Capabilities) throw Invalid("invalid-api-versions");
    long long seen[contract::Capabilities]{};
    auto end = seen;
    for (const auto& value : list.array) {
        const auto version = value.Integer(1, MAXDWORD);
        if (std::find(seen, end, version) != end) throw Invalid("duplicate-api-version");
        *end++ = version;
    }
}
void ValidateDiscovery(const Json& record, const std::wstring& path, const std::wstring& version) {
    record.Fields({L"schemaVersion", L"managedBy", L"launcherPath", L"launcherVersion", L"setupApiVersions", L"chainProtocolVersions", L"capabilities"});
    if (record.At(L"schemaVersion").Integer(0, MAXDWORD) != contract::DiscoverySchema
        || record.At(L"managedBy").String() != contract::ManagedBy || version.empty()
        || !SamePath(FullPath(record.At(L"launcherPath").String()), path)
        || record.At(L"launcherVersion").String() != version) throw Invalid("invalid-discovery");
    Versions(record.At(L"setupApiVersions")); Versions(record.At(L"chainProtocolVersions"));
    const auto& list = record.At(L"capabilities");
    if (list.type != Json::Type::Array || list.array.size() > contract::Capabilities) throw Invalid("invalid-capabilities");
    std::wstring_view seen[contract::Capabilities];
    auto end = seen;
    for (const auto& value : list.array) {
        const std::wstring_view name = value.String(64);
        if (name.empty() || name[0] < L'a' || name[0] > L'z' || name.find_first_not_of(L"abcdefghijklmnopqrstuvwxyz0123456789-") != name.npos
            || std::find(seen, end, name) != end) throw Invalid("invalid-capability");
        *end++ = name;
    }
}
}
void PreferFixedSettingsPath(IShellLinkW& link) noexcept {
    // Discovery must match the original absolute path in discovery.json.
    // Avoid rebuilding the target relative to a redirected known folder.
    // Older Shell implementations can keep their default serialization.
    ComPtr<IShellLinkDataList> data;
    DWORD flags = 0;
    if (SUCCEEDED(link.QueryInterface(IID_PPV_ARGS(&data))) && SUCCEEDED(data->GetFlags(&flags)))
        data->SetFlags(flags | SLDF_DISABLE_KNOWNFOLDER_RELATIVE_TRACKING);
}
std::wstring ReadAppVersion(const std::wstring& path, bool includeReleaseLabel) {
    DWORD ignored = 0;
    const DWORD size = GetFileVersionInfoSizeW(path.c_str(), &ignored);
    if (!size || size > 1024 * 1024) return {};
    // Both shipped version blocks fit locally. Still use the size reported
    // by Windows for larger resources, including localized release labels.
    alignas(VS_FIXEDFILEINFO) BYTE local[1536]{};
    std::vector<BYTE> extended;
    if (size > sizeof(local)) extended.resize(size);
    auto* data = extended.empty() ? local : extended.data();
    if (!GetFileVersionInfoW(path.c_str(), 0, size, data)) return {};
    LPVOID value = nullptr; UINT length = 0;
    if (!VerQueryValueW(data, L"\\", &value, &length) || !value || length < sizeof(VS_FIXEDFILEINFO)) return {};
    VS_FIXEDFILEINFO info{}; CopyMemory(&info, value, sizeof(info));
    if (info.dwSignature != VS_FFI_SIGNATURE || info.dwFileType != VFT_APP || (!info.dwFileVersionMS && !info.dwFileVersionLS)) return {};
    auto version = std::to_wstring(HIWORD(info.dwFileVersionMS)) + L"." + std::to_wstring(LOWORD(info.dwFileVersionMS))
        + L"." + std::to_wstring(HIWORD(info.dwFileVersionLS));
    if (LOWORD(info.dwFileVersionLS)) version += L"." + std::to_wstring(LOWORD(info.dwFileVersionLS));
    if (includeReleaseLabel && VerQueryValueW(data, L"\\StringFileInfo\\040904B0\\ProductVersion", &value, &length)
        && value && length > version.size() + 2 && length <= 128) {
        const auto* text = static_cast<const wchar_t*>(value);
        if (text[length - 1] == L'\0' && updates::MatchesPreview({text,length-1},version))
            return {text,length-1};
    }
    return version;
}
Json CapabilityList(bool launcherOnly) {
    auto list = Json::Array();
    list.array.reserve(_countof(contract::CapabilityTable));
    for (const auto& cap : contract::CapabilityTable) if (!launcherOnly || cap.launcher) list.array.emplace_back(cap.name);
    return list;
}
Json MakeDiscoveryRecord(const std::wstring& path, const std::wstring& version) {
    auto record = Json::Object();
    record[L"schemaVersion"] = Json::Number(contract::DiscoverySchema);
    record[L"managedBy"] = Json(contract::ManagedBy);
    record[L"launcherPath"] = Json(path); record[L"launcherVersion"] = Json(version);
    record[L"setupApiVersions"] = Json::Array(); record[L"setupApiVersions"].array.push_back(Json::Number(contract::SetupApi));
    record[L"chainProtocolVersions"] = Json::Array(); record[L"chainProtocolVersions"].array.push_back(Json::Number(contract::ChainProtocol));
    record[L"capabilities"] = CapabilityList(); return record;
}
Json ReadDeploymentInfo(const std::wstring& root, const std::wstring& settings) {
    auto result = Json::Object(); result[L"schemaVersion"] = Json::Number(contract::DiscoverySchema);
    result[L"state"] = Json(L"not-deployed"); result[L"launcherPath"] = Json(L""); result[L"launcherVersion"] = Json(L"");
    try {
        if (CheckPlainPath(settings) == INVALID_FILE_ATTRIBUTES) return result;
        const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        struct Apartment { HRESULT hr; ~Apartment() { if (SUCCEEDED(hr)) CoUninitialize(); } } apartment{com};
        if (FAILED(com) && com != RPC_E_CHANGED_MODE) throw IoError(ERROR_NOT_SUPPORTED);
        ComPtr<IShellLinkW> link; ComPtr<IPersistFile> persist;
        if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))
            || FAILED(link->QueryInterface(IID_PPV_ARGS(&persist)))) throw IoError(ERROR_NOT_SUPPORTED);
        const HRESULT loaded = persist->Load(settings.c_str(), STGM_READ);
        if (loaded == E_ACCESSDENIED || loaded == STG_E_ACCESSDENIED || loaded == STG_E_SHAREVIOLATION
            || loaded == STG_E_LOCKVIOLATION || loaded == HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION)) throw IoError(static_cast<DWORD>(loaded));
        if (FAILED(loaded)) throw Invalid("invalid-settings");
        // Most managed shortcuts fit in MAX_PATH. Keep the previous full-capacity
        // read for ambiguous lengths or a Shell implementation that needs more space.
        wchar_t path[MAX_PATH]{}, marker[256]{};
        std::vector<wchar_t> extended;
        auto status = link->GetPath(path, _countof(path), nullptr, SLGP_RAWPATH);
        if (status == HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER) || path[_countof(path) - 2]) {
            extended.resize(32768);
            status = link->GetPath(extended.data(), static_cast<int>(extended.size()), nullptr, SLGP_RAWPATH);
        }
        if (status != S_OK || (extended.empty() ? path[_countof(path) - 1] : extended.back())
            || FAILED(link->GetDescription(marker, _countof(marker))) || marker[_countof(marker) - 1]
            || wcscmp(marker, setup::Marker)) throw Invalid("foreign-settings");
        auto target = FullPath(extended.empty() ? path : extended.data());
        const auto attr = CheckPlainPath(target);
        const auto leaf = target.find_last_of(L'\\') + 1;
        if (CompareStringOrdinal(target.c_str() + leaf, -1, setup::LauncherName, -1, TRUE) != CSTR_EQUAL)
            throw Invalid("invalid-target");
        result[L"launcherPath"] = Json(std::move(target));
        const auto& executable = result.At(L"launcherPath").String();
        if (attr == INVALID_FILE_ATTRIBUTES) { result[L"state"] = Json(L"missing"); return result; }
        if (attr & FILE_ATTRIBUTE_DIRECTORY) throw Invalid("invalid-target");
        const auto version = ReadAppVersion(executable); result[L"launcherVersion"] = Json(version); result[L"state"] = Json(L"legacy");
        std::string bytes;
        if (!ReadOptionalBytes(Join(root, contract::DiscoveryFile), bytes, contract::JsonBytes)) return result;
        auto record = ParseJson(bytes); ValidateDiscovery(record, executable, version);
        result[L"discovery"] = std::move(record); result[L"state"] = Json(L"managed");
    } catch (const IoError&) { result[L"state"] = Json(L"unknown"); }
    catch (const Invalid&) { result[L"state"] = Json(L"invalid"); }
    return result;
}
}
