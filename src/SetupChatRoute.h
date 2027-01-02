// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "SetupCommandLine.h"
#include "CompanionManifest.h"
#include "../extensions/chatroute/Probe.h"
#include "../extensions/chatroute/UdpPolicy.h"
#include <shlobj.h>
#include <wincrypt.h>
#include <string_view>

namespace setup::chatroute {
using automation::IoError;
using automation::Json;
inline constexpr wchar_t Id[] = L"io.github.ethengod.chatroute";

inline std::wstring Registration(const Paths& paths) {
    return Join(Join(paths.defaultDirectory, automation::contract::RegistryFolder), std::wstring(Id) + L".json");
}

inline bool Available(bool isolated) {
    return isolated || FindResourceW(nullptr, MAKEINTRESOURCEW(104), RT_RCDATA) != nullptr;
}

inline std::string Asset(WORD id, bool isolated, HMODULE module = GetModuleHandleW(nullptr)) {
    // Isolated roots may exercise registration but never receive a working worker or DLL.
    if (isolated && id != 107 && id != 108) return "isolated ChatRoute fixture";
    const auto resource = FindResourceW(module, MAKEINTRESOURCEW(id), RT_RCDATA);
    if (!resource) throw IoError(ERROR_RESOURCE_DATA_NOT_FOUND);
    const auto size = SizeofResource(module, resource);
    const auto loaded = LoadResource(module, resource);
    if (!loaded) throw IoError(ERROR_RESOURCE_DATA_NOT_FOUND);
    const auto data = static_cast<const char*>(LockResource(loaded));
    if (!data || !size || size > 8 * 1024 * 1024) throw IoError(ERROR_INVALID_DATA);
    return {data, size};
}

inline void Preflight(USHORT port, bool udp) {
    if (!route::DriverRunning()) throw IoError(ERROR_SERVICE_NOT_ACTIVE);
    WSADATA ws{};
    if (WSAStartup(MAKEWORD(2,2), &ws)) throw IoError(WSASYSNOTREADY);
    struct Cleanup { ~Cleanup() { WSACleanup(); } } cleanup;
    if (!route::Socks(port)) throw IoError(WSAECONNREFUSED);
    if (udp && !route::UdpAvailable(port)) throw IoError(WSAEOPNOTSUPP);
}

// Only the layout emitted by PackageKey belongs to the setup removal button.
inline bool ManagedFolder(std::wstring_view name) {
    constexpr size_t hex = 24;
    if (name.size() < hex + 5 || name.size() > hex + 9 || name[hex] != L'-' ||
        name.substr(0, hex).find_first_not_of(L"0123456789abcdef") != name.npos) return false;
    const auto suffix = name.substr(name.size() - 3);
    if (suffix != L"-nn" && suffix != L"-rn" && suffix != L"-nq" && suffix != L"-rq") return false;
    const auto port = name.substr(hex + 1, name.size() - hex - 4);
    return port.front() != L'0' && port.find_first_not_of(L"0123456789") == port.npos &&
        (port.size() < 5 || port <= L"65535");
}

// Keep each build and port choice immutable. An active instance may still use
// its files after unregistering. Re-adding the same package reuses exact bytes.
inline std::wstring PackageKey(const std::string& exe, USHORT port, bool rtc, bool quic) {
    BYTE digest[32];
    DWORD length = sizeof(digest);
    if (!CryptHashCertificate2(L"SHA256", 0, nullptr, reinterpret_cast<const BYTE*>(exe.data()),
            static_cast<DWORD>(exe.size()), digest, &length) || length != sizeof(digest)) throw IoError(ERROR_INVALID_DATA);
    std::wstring key;
    constexpr wchar_t digits[] = L"0123456789abcdef";
    for (size_t i = 0; i < 12; ++i) {
        key += digits[digest[i] >> 4];
        key += digits[digest[i] & 15];
    }
    return key + L"-" + std::to_wstring(port) + (rtc ? L"-r" : L"-n") + (quic ? L"q" : L"n");
}

struct PackageFile {
    std::wstring path;
    std::string bytes;
    automation::Handle pin;
    bool created = false;
    PackageFile(std::wstring file, std::string content) : path(std::move(file)), bytes(std::move(content)) {}
    void Publish() {
        automation::CheckPlainPath(path);
        automation::Handle file(CreateFileW(path.c_str(), GENERIC_WRITE | DELETE, 0, nullptr, CREATE_NEW,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (file) {
            try { automation::WriteBytes(file.value, bytes); }
            catch (...) {
                FILE_DISPOSITION_INFO discard{TRUE};
                SetFileInformationByHandle(file.value, FileDispositionInfo, &discard, sizeof(discard));
                throw;
            }
            created = true;
            file.Reset();
        } else if (GetLastError() != ERROR_FILE_EXISTS) throw IoError(GetLastError());
        pin.Reset(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
            FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (!pin) throw IoError(GetLastError());
        automation::CheckFileContents(pin.value, bytes);
    }
    ~PackageFile() {
        if (!created) return;
        pin.Reset();
        try { automation::RemoveUnchangedFile(path, bytes); } catch (...) {}
    }
};

inline void Configure(const Paths& paths, const Json& request, bool isolated, uint32_t& commit,
                      const std::string* upgrading = nullptr) {
    if (!Available(isolated)) throw IoError(ERROR_RESOURCE_DATA_NOT_FOUND);
    request.Fields({L"remove", L"port", L"rtc", L"quic", L"udpRoute"});
    const bool remove = request.At(L"remove").Bool();
    const auto port = static_cast<USHORT>(request.At(L"port").Integer(remove ? 0 : 1, remove ? 0 : 65535));
    const bool rtc = request.At(L"rtc").Bool(), quic = request.At(L"quic").Bool();
    const auto policy = request.Has(L"udpRoute") ? request.At(L"udpRoute").String(69) : (rtc || quic ? L"uot1" : L"");
    if (!route::ValidUdpPolicy(policy) || (!policy.empty() && !rtc && !quic)) throw IoError(ERROR_INVALID_PARAMETER);
    if (remove && (rtc || quic)) throw IoError(ERROR_INVALID_PARAMETER);
    const auto root = Join(paths.defaultDirectory, L"ChatRoute");
    const auto registration = Registration(paths);
    if (isolated) {
        CheckIsolatedPath(paths, registration);
        CheckIsolatedPath(paths, root);
    }
    std::string exe;
    if (!remove) {
        exe = Asset(104, isolated);
        if (!isolated) Preflight(port, policy.empty() && (rtc || quic));
    }
    automation::UserLock lock;
    if (const auto error = lock.AcquireForSetup(paths, isolated)) throw IoError(error);
    automation::CheckPlainPath(registration);
    auto updateRegistry = [&](const std::wstring& manifest, const std::string* expected) {
        auto warnings = Json::Array();
        bool saved = false;
        try {
            chain::RegistryCommand(remove ? L"companion-remove" : L"companion-register", paths,
                manifest, remove ? Id : L"", Json::Object(), upgrading != nullptr, saved, warnings, expected, upgrading != nullptr);
        } catch (...) {
            // Creating dependency warnings may fail after the record changed.
            if (!saved) throw;
        }
        commit = saved ? 1 : 0;
    };
    if (remove) {
        // Never remove a same-ID installation imported from another package.
        const auto bytes = automation::ReadBytes(registration);
        const auto current = automation::ParseJson(bytes);
        const auto manifest = automation::FullPath(current.At(L"manifestPath").String());
        const auto directory = automation::ParentPath(manifest);
        if (automation::ParentPath(directory) != root || manifest != Join(directory, L"companion.json") ||
            !ManagedFolder(std::wstring_view(directory).substr(root.size() + 1)))
            throw IoError(ERROR_ALREADY_EXISTS);
        updateRegistry(L"", &bytes);
        return;
    }
    if (!upgrading) {
        if (GetFileAttributesW(registration.c_str()) != INVALID_FILE_ATTRIBUTES) throw IoError(ERROR_ALREADY_EXISTS);
        const auto lookup = GetLastError();
        if (lookup != ERROR_FILE_NOT_FOUND && lookup != ERROR_PATH_NOT_FOUND) throw IoError(lookup);
    }
    chain::ReadPolicy(paths.defaultDirectory);
    auto manifest = automation::ParseJson(Asset(107, isolated));
    if (manifest.At(L"id").String() != Id) throw IoError(ERROR_INVALID_DATA);
    auto& config = manifest[L"config"];
    auto& settings = manifest[L"settings"].array;
    if (settings.size() != 4 || settings[3].At(L"key").String() != L"udpRoute") throw IoError(ERROR_INVALID_DATA);
    settings[0][L"default"] = Json::Number(port);
    settings[1][L"default"] = Json(rtc);
    settings[2][L"default"] = Json(quic);
    settings[3][L"default"] = Json(policy);
    config[L"requestElevation"] = Json(true);
    auto display = Asset(108, isolated);
    const auto folder = Join(root, PackageKey(exe + display + route::UdpToken(policy), port, rtc, quic));
    const auto sdk = Join(folder, L"sdk");
    PackageFile program(Join(folder, L"ChatRoute.exe"), std::move(exe));
    PackageFile dll(Join(sdk, L"WinDivert.dll"), Asset(105, isolated));
    PackageFile license(Join(sdk, L"LICENSE"), Asset(106, isolated));
    PackageFile entry(Join(folder, L"companion.json"), automation::WriteJson(manifest));
    PackageFile presentation(Join(folder, L"companion.ui.json"), std::move(display));
    automation::CheckPathUnderRoot(sdk, paths.defaultDirectory);
    const auto result = SHCreateDirectoryExW(nullptr, sdk.c_str(), nullptr);
    if (result != ERROR_SUCCESS && result != ERROR_ALREADY_EXISTS) throw IoError(result);
    automation::CheckPathUnderRoot(sdk, paths.defaultDirectory);
    const auto files = {&program, &dll, &license, &entry, &presentation};
    for (auto* file : files) file->Publish();
    updateRegistry(entry.path, upgrading);
    for (auto* file : files) file->created = false;
}
} // namespace setup::chatroute
