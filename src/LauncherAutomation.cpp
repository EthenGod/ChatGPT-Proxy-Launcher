// SPDX-License-Identifier: GPL-3.0-only
#include "LauncherAutomation.h"
#include "CloudProxy.h"
#include "Localization.h"
#include "AppVersion.h"
#include "DeploymentDiscovery.h"
#include "NativeMemory.h"
#include "NoticeClient.h"
#include <shellapi.h>
#include <optional>

namespace chain {
namespace {

bool Token(PCWSTR& cursor, std::wstring& value) {
    while (*cursor == L' ' || *cursor == L'\t') ++cursor;
    if (!*cursor) return false;
    PCWSTR start = cursor; bool quoted = false, hasQuote = false; size_t slashes = 0;
    for (; *cursor; ++cursor) {
        const wchar_t c = *cursor;
        if (!quoted && (c == L' ' || c == L'\t')) break;
        if (c == L'"') { hasQuote = true; if (slashes % 2 == 0) quoted = !quoted; }
        slashes = c == L'\\' ? slashes + 1 : 0;
    }
    if (quoted) throw automation::Invalid("unclosed-option-quote");
    if (!hasQuote) { value.assign(start, cursor); return true; }
    int count = 0; auto argv = CommandLineToArgvW((L"launcher " + std::wstring(start, cursor)).c_str(), &count);
    if (!argv) throw automation::Invalid("invalid-option");
    native::LocalPtr<LPWSTR> ownedArguments(argv);
    if (count == 2) value = argv[1];
    if (count != 2) throw automation::Invalid("invalid-option"); return true;
}
bool MayStartWith(PCWSTR cursor, std::wstring_view prefix) {
    while (*cursor == L' ' || *cursor == L'\t') ++cursor;
    for (const wchar_t c : prefix) {
        while (*cursor == L'"') ++cursor;
        if (*cursor != c) return false;
        ++cursor;
    }
    return true;
}

int ReadDefaultProxy(Invocation& invocation, PCWSTR cursor) {
    // The setup form (including earlier versions) puts its selected proxy first.
    if (invocation.mode == Invocation::Mode::Check) return 0;
    PCWSTR prefix = cursor;
    while (*prefix == L'"' || cloudproxy::ArgumentSpace(*prefix)) ++prefix;
    if (!MayStartWith(prefix, cloudproxy::ServerPrefix)) return 0;
    try {
        std::wstring first;
        if (!Token(cursor, first)) return 0;
        const auto server = cloudproxy::TrimArgument(first);
        if (server.substr(0, cloudproxy::ServerPrefix.size()) != cloudproxy::ServerPrefix) return 0;
        const auto endpoint = server.substr(cloudproxy::ServerPrefix.size());
        if (!cloudproxy::ValidEndpoint(endpoint)) return 0;
        std::wstring token;
        while (Token(cursor, token)) {
            const auto arg = cloudproxy::TrimArgument(token);
            if (arg == L"--") break;
            if (cloudproxy::ConflictingSwitch(arg)) return 0;
        }
        invocation.cloudProxy = endpoint;
    } catch (const automation::Invalid&) {
        // An ambiguous raw command line still belongs to the client. Leave its environment inherited.
    }
    return 0;
}

int ReadForwarded(Invocation& invocation, PCWSTR cursor) {
    while (*cursor == L' ' || *cursor == L'\t') ++cursor;
    bool disabled = false, fallbackSeen = false;
    while (MayStartWith(cursor, L"--launcher-")) {
        PCWSTR next = cursor;
        std::wstring key;
        if (!Token(next, key)) break;
        if (key == cloudproxy::OffSwitch) {
            if (disabled) return 20;
            disabled = true;
        } else if (launch::IsOption(key)) {
            if (fallbackSeen || key.size() <= launch::Prefix.size()
                || !launch::Parse(std::wstring_view(key).substr(launch::Prefix.size()), invocation.fallback)) return 20;
            fallbackSeen = true;
        } else {
            if ((disabled || fallbackSeen) && (key == L"--launcher-check" || key == L"--launcher-info" || key == L"--launcher-chain")) return 20;
            break;
        }
        cursor = next;
        while (*cursor == L' ' || *cursor == L'\t') ++cursor;
    }
    invocation.forwarded = cursor;
    return disabled ? 0 : ReadDefaultProxy(invocation, cursor);
}

}
Json DeploymentInfo(const std::wstring& root) {
    return automation::ReadDeploymentInfo(root, Join(root, automation::contract::SettingsLink));
}
int Invocation::Parse(PCWSTR raw) noexcept {
    forwarded = raw;
    cloudProxy.clear();
    fallback = launch::DefaultFallback;
    try {
        // Ordinary launch retains the complete original tail and does not initialize JSON or COM.
        PCWSTR cursor = raw;
        // Windows allows quotes around any part of an option. Skip obvious non-options
        // cheaply; Token decodes the actual first argument and locates its raw tail.
        if (!MayStartWith(cursor, L"--launcher-")) return ReadDefaultProxy(*this, cursor);
        std::wstring token;
        if (!Token(cursor, token)) return 0;
        if (token == cloudproxy::OffSwitch || launch::IsOption(token)) return ReadForwarded(*this, raw);
        if (token == L"--launcher-check") {
            mode = Mode::Check;
            return ReadForwarded(*this, cursor);
        }
        if (token == L"--launcher-info") { mode = Mode::Info; if (Token(cursor, token)) return 20; return 0; }
        if (token != L"--launcher-chain") return 0;
        mode = Mode::Chain; std::wstring path; bool feedback = false, delimiter = false;
        while (Token(cursor, token)) {
            if (token == L"--") { delimiter = true; break; }
            const auto key = token; if (!Token(cursor, token)) return 20;
            if (key == L"--result" && path.empty()) path = automation::FullPath(token);
            else if (key == L"--feedback" && !feedback) { feedback = true; if (token != L"quiet" && token != L"notify") return 20; options.feedback = token == L"notify" ? 1 : 0; }
            else return 20;
        }
        if (!delimiter || path.size() < 5 || _wcsicmp(path.c_str() + path.size() - 5, L".json")) return 20;
        if (const int status = ReadForwarded(*this, cursor)) return status;
        options.root = RootDirectory();
        const auto registry = Join(options.root, automation::contract::RegistryFolder) + L"\\";
        if (automation::SamePath(path, Join(options.root, automation::contract::DiscoveryFile)) || automation::SamePath(path, Join(options.root, automation::contract::PolicyFile))
            || (path.size() >= registry.size() && automation::SamePath(path.substr(0, registry.size()), registry))) return 20;
        output.Reserve(path); return 0;
    } catch (const automation::Invalid&) { return 20; } catch (...) { return 70; }
}
int Invocation::Info() noexcept {
    try {
        auto result = DeploymentInfo(RootDirectory()); result[L"currentLauncherVersion"] = Json(automation::FromUtf8(APP_VERSION_TEXT));
        result[L"currentCapabilities"] = automation::CapabilityList(true);
        const auto text = automation::WriteJson(result); const HANDLE stream = GetStdHandle(STD_OUTPUT_HANDLE); DWORD written = 0;
        if (!stream || stream == INVALID_HANDLE_VALUE || !WriteFile(stream, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) || written != text.size()) return 70;
        return 0;
    } catch (...) { return 50; }
}
int Invocation::Finish(DWORD nativeError, Json* report) noexcept {
    try {
        // The caller owns the report. Enrich it in place, retaining entries on a failed write.
        std::optional<Json> local;
        if (!report) report=&local.emplace(Json::Object());
        auto& result=*report;
        if (nativeError) { result[L"entries"] = Json::Array(); result[L"chainStatus"] = Json(L"not-started"); result[L"exitCode"] = Json::Number(50); }
        result[L"schemaVersion"] = Json::Number(automation::contract::ChainProtocol); result[L"operation"] = Json(L"chain-run");
        auto chat = Json::Object(); chat[L"processCreated"] = Json(nativeError == 0); chat[L"nativeError"] = Json::Number(nativeError); result[L"chatgpt"] = std::move(chat);
        output.Write(result); return static_cast<int>(result.At(L"exitCode").Integer(0, 255));
    } catch (const automation::IoError& error) { writeError = error.code; }
      catch (const std::bad_alloc&) { writeError = ERROR_NOT_ENOUGH_MEMORY; }
      catch (...) { writeError = ERROR_GEN_FAILURE; }
    return 70;
}
namespace {
void Dispatch(notice::Stage stage, DWORD code, const Json* report, DWORD resultError) noexcept {
    try {
        USEROBJECTFLAGS flags{}; DWORD needed = 0;
        if (!GetUserObjectInformationW(GetProcessWindowStation(), UOI_FLAGS, &flags, sizeof(flags), &needed)
            || !(flags.dwFlags & WSF_VISIBLE)) return;
        if (!notice::StartNotice(notice::Encode(stage,code,report,resultError))) {
            // A missing or untrusted helper cannot display or record its own failure.
            const HANDLE stream=GetStdHandle(STD_ERROR_HANDLE);
            DWORD written=0;
            if (stream && stream!=INVALID_HANDLE_VALUE) {
                l10n::Initialize();
                const auto text=automation::Utf8(l10n::Text("common.noticemissing"))+"\r\n";
                WriteFile(stream,text.data(),static_cast<DWORD>(text.size()),&written,nullptr);
            }
        }
    } catch (...) {} // Failure to show feedback cannot change the launch or result contract.
}
}
void NotifyLaunch(const RunOptions& options,notice::Stage stage,DWORD code,const Json* report,DWORD resultError) noexcept {
    if ((!code && !report) || options.feedback == 0) return;
    if (options.feedback < 0) {
        try {
            if (!ReadPolicy(options.root.empty() ? RootDirectory() : options.root).notify) return;
        } catch (...) {} // The policy may itself be the failure.
    }
    Dispatch(stage,code,report,resultError);
}
}
