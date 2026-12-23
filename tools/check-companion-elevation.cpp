// SPDX-License-Identifier: GPL-3.0-only
// Offline intake only. Never execute the submitted files or produce a grant.
#include "../src/VerifiedPrograms.h"
#include <cstdio>

namespace {
using automation::Invalid;
using automation::Json;
using namespace setup::programs;

std::wstring Local(const std::wstring& input) {
    const auto path = automation::FullPath(input);
    if (GetDriveTypeW(path.substr(0,3).c_str()) != DRIVE_FIXED) throw Invalid("fixed-drive-required");
    automation::CheckPlainPath(path);
    return path;
}

std::string Read(const std::wstring& file, automation::Handle& lock) {
    const auto length = LockForVerification(file, automation::ParentPath(file), lock);
    if (!length || length > automation::contract::JsonBytes) throw Invalid("invalid-review-file");
    std::string bytes(length, '\0');
    DWORD count = 0;
    if (!ReadFile(lock.value, bytes.data(), length, &count, nullptr) || count != length) throw Invalid("read-error");
    return bytes;
}

// This operation permits exactly two directories. Never descend into submitted links.
void CheckDirectory(const std::wstring& folder, std::initializer_list<std::wstring_view> files, bool allowSdk) {
    automation::CheckPlainPath(folder);
    WIN32_FIND_DATAW data{};
    const auto search = FindFirstFileW(chain::Join(folder,L"*").c_str(), &data);
    if (search == INVALID_HANDLE_VALUE) throw Invalid("package-unreadable");
    struct Close { HANDLE search; ~Close() { FindClose(search); } } close{search};
    do {
        const std::wstring_view name(data.cFileName);
        if (name == L"." || name == L"..") continue;
        const bool directory = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if ((data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
            (directory ? !allowSdk || name != L"sdk" : std::find(files.begin(),files.end(),name) == files.end()))
            throw Invalid("unexpected-package-entry");
    } while (FindNextFileW(search, &data));
    if (GetLastError() != ERROR_NO_MORE_FILES) throw Invalid("package-unreadable");
}

bool Exe(const std::wstring& name) {
    return name.size() > 4 && name.size() <= 80 && name.compare(name.size()-4, 4, L".exe") == 0 &&
        name.find_first_not_of(L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-") == name.size()-4;
}

void Review(const Json& request, const std::string& rawBuild, const std::wstring& root) {
    request.Fields({L"schemaVersion", L"id", L"version", L"repositoryId", L"sourceCommit", L"buildSha256",
        L"operation", L"consent", L"worker", L"necessity", L"alternatives", L"inputs", L"scope", L"shutdown", L"tests"});
    request.At(L"schemaVersion").Integer(1,1);
    for (auto key : {L"necessity", L"alternatives", L"inputs", L"scope", L"shutdown", L"tests"}) {
        const auto& evidence = request.At(key).String(1024);
        if (evidence.find_first_not_of(L" \t\r\n\v\f\u00a0\u1680\u2000\u2001\u2002\u2003\u2004\u2005\u2006\u2007\u2008\u2009\u200a\u2028\u2029\u202f\u205f\u3000\ufeff") == evidence.npos)
            throw Invalid("missing-evidence");
    }
    const auto& consent = request.At(L"consent").String();
    if (consent != L"each-start" && consent != L"once-per-build") throw Invalid("unsupported-consent");
    if (request.At(L"operation").String() != L"windivert-existing-driver") throw Invalid("unsupported-operation");
    const auto& digest = request.At(L"buildSha256").String();
    if (!Hex(digest,64) || Sha256(rawBuild) != digest) throw Invalid("build-mismatch");
    const auto build = automation::ParseJson(rawBuild);
    build.Fields({L"schemaVersion", L"repositoryId", L"tag", L"sourceCommit", L"id", L"version", L"entry",
        L"entrySha256", L"manifestSha256", L"displaySha256", L"files"});
    build.At(L"schemaVersion").Integer(1,1);
    const auto& commit = request.At(L"sourceCommit").String();
    constexpr long long maxId = 9007199254740991LL;
    if (!Hex(commit,40) || commit == std::wstring(40,L'0') || commit != build.At(L"sourceCommit").String() ||
        request.At(L"repositoryId").Integer(1,maxId) != build.At(L"repositoryId").Integer(1,maxId) ||
        build.At(L"tag").String(128).empty() || request.At(L"id").String() != build.At(L"id").String() ||
        request.At(L"version").String() != build.At(L"version").String()) throw Invalid("identity-mismatch");

    const auto& exe = build.At(L"entry").String();
    const auto& worker = request.At(L"worker").String();
    const auto& files = build.At(L"files");
    const bool shared = worker == exe;
    if (!Exe(exe) || !Exe(worker) || (!shared && !_wcsicmp(worker.c_str(),exe.c_str())) ||
        files.type != Json::Type::Object || files.object.size() != (shared ? 1u : 2u) ||
        (!shared && !files.Has(worker.c_str())) || !files.Has(L"sdk/WinDivert.dll"))
        throw Invalid("worker-or-dependency-mismatch");

    // Pin the original manifest. Never normalize away a change of elevation or port settings.
    // Exclude explicit hosts before resolving any path supplied by the manifest.
    CheckDirectory(root, {exe,worker,L"companion.json",L"companion.ui.json"}, true);
    CheckDirectory(chain::Join(root,L"sdk"), {L"WinDivert.dll",L"LICENSE"}, false);
    const auto path = chain::Join(root,L"companion.json");
    automation::Handle manifestLock, displayLock;
    const auto manifest = automation::ParseJson(Read(path,manifestLock));
    const auto& launch = manifest.At(L"entry");
    if (launch.At(L"runtime").String() != L"exe" || launch.Has(L"hostPath") || launch.At(L"path").String() != exe ||
        launch.At(L"workingDirectory").String() != L"." || !Hex(build.At(L"manifestSha256").String(),64) ||
        Sha256(automation::WriteJson(manifest)) != build.At(L"manifestSha256").String())
        throw Invalid("manifest-mismatch");
    const auto entry = chain::ParseManifest(path,manifest,Json::Object(),nullptr);
    if (entry.id != request.At(L"id").String() || entry.version != request.At(L"version").String()) throw Invalid("manifest-identity");
    if (!entry.signal || entry.attempts != 1 || entry.safe || entry.arguments.size() != 1 || entry.arguments[0] != L"--chain")
        throw Invalid("unsafe-launch-policy");
    const auto display = Read(chain::Join(root,L"companion.ui.json"),displayLock);
    automation::Handle controller, dll, helper;
    if (!Hex(build.At(L"displaySha256").String(),64) || Sha256(display) != build.At(L"displaySha256").String() ||
        automation::ParseJson(display).At(L"id").String() != entry.id ||
        !MatchesFile(entry.target,root,build.At(L"entrySha256").String(),controller) ||
        !MatchesFile(chain::Join(root,L"sdk\\WinDivert.dll"),root,files.At(L"sdk/WinDivert.dll").String(),dll) ||
        (!shared && !MatchesFile(chain::Join(root,worker),root,files.At(worker.c_str()).String(),helper)))
        throw Invalid("package-mismatch");
    if (consent == L"once-per-build" && (shared || files.At(worker.c_str()).String() == build.At(L"entrySha256").String()))
        throw Invalid("dedicated-worker-required");
}
}

int wmain(int argc, wchar_t** argv) {
    if (argc != 4) {
        puts("Usage: check-companion-elevation.exe <request.json> <independent-build.json> <package-directory> (absolute paths)");
        return 2;
    }
    try {
        automation::Handle requestLock, buildLock;
        const auto bytes = Read(Local(argv[1]),requestLock);
        Review(automation::ParseJson(bytes), Read(Local(argv[2]),buildLock), Local(argv[3]));
        const auto digest = setup::programs::Sha256(bytes);
        if (digest.empty()) throw automation::Invalid("digest");
        printf("REVIEW REQUIRED. No permission granted. requestSha256=%ls\n",digest.c_str());
        return 0;
    } catch (const automation::Invalid& error) { printf("BLOCKED: %s\n",error.what()); }
      catch (const automation::IoError& error) { printf("BLOCKED: file error %lu\n",error.code); }
      catch (...) { puts("BLOCKED: review unavailable"); }
    return 1;
}
