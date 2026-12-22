// SPDX-License-Identifier: GPL-3.0-only
// Read the staged PE as data. Never run a staged executable to obtain its identity.
#include "../src/SetupChatRoute.h"
#include "../src/VerifiedPrograms.h"
#include "../extensions/chatroute/Context.h"
#include <cstdio>

using automation::Json;
using namespace setup::programs;

static Json Digest(std::string_view bytes) {
    const auto hash = Sha256(bytes);
    if (!Hex(hash, 64)) throw automation::Invalid("digest");
    return Json(hash);
}

int wmain(int argc, wchar_t** argv) {
    if (argc != 6 || !Hex(argv[3], 40)) return 2;
    const auto module = LoadLibraryExW(argv[1], nullptr, LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    if (!module) return 3;
    struct Guard { HMODULE handle; ~Guard() { FreeLibrary(handle); } } guard{module};
    try {
        const auto asset = [&](WORD id) { return setup::chatroute::Asset(id, false, module); };
        const bool present = FindResourceW(module, MAKEINTRESOURCEW(104), RT_RCDATA) != nullptr;
        if (present != (std::wstring_view(argv[5]) == L"embedded")) return 4;
        if (!present) return 0;
        auto manifest = automation::ParseJson(asset(107));
        NormalizeRoute(manifest);
        const auto labels = asset(108);
        const auto display = automation::ParseJson(labels);
        const auto& entry = manifest.At(L"entry").At(L"path");
        if (manifest.At(L"id").String() != route::Id || manifest.At(L"version").String() != route::Version ||
            chain::CompareVersion(route::Version, L"0.3.0") <= 0 || entry.String() != L"ChatRoute.exe" ||
            display.At(L"id").String() != route::Id || display.At(L"developer").String() != L"EthenGod" ||
            display.At(L"projectUrl").String() != L"https://github.com/EthenGod/ChatGPT-Proxy-Launcher") return 5;
        auto build = Json::Object();
        build[L"schemaVersion"] = Json::Number(1);
        build[L"repositoryId"] = Json::Number(1416917976);
        build[L"tag"] = Json(argv[2]);
        build[L"sourceCommit"] = Json(argv[3]);
        build[L"id"] = Json(route::Id);
        build[L"version"] = Json(route::Version);
        build[L"entry"] = entry;
        build[L"entrySha256"] = Digest(asset(104));
        build[L"manifestSha256"] = Digest(automation::WriteJson(manifest));
        build[L"displaySha256"] = Digest(labels);
        build[L"files"] = Json::Object();
        build[L"files"][L"sdk/WinDivert.dll"] = Digest(asset(105));
        manifest[L"version"] = Json(L"0.4.0");
        const auto policy = Digest(automation::WriteJson(manifest));
        automation::ResultFile output;
        output.Reserve(argv[4]);
        output.Write(build);
        wprintf(L"ChatRoute launchPolicySha256 (minimum 0.4.0) = %ls\n", policy.String().c_str());
        return 0;
    } catch (...) { return 6; }
}
