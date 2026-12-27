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

// The caller owns the command tail. Only a complex quoted argument borrows
// storage from CommandLineToArgvW. Both views are valid until the next Read.
struct Argument {
    std::wstring_view text;
    native::LocalPtr<LPWSTR> decoded;

    bool Read(PCWSTR& cursor) {
        while (*cursor == L' ' || *cursor == L'\t') ++cursor;
        if (!*cursor) return false;
        const auto start = cursor;
        bool quoted = false;
        unsigned quotes = 0;
        for (; *cursor; ++cursor) {
            const wchar_t c = *cursor;
            if (!quoted && (c == L' ' || c == L'\t')) break;
            if (c != L'"') continue;
            ++quotes;
            auto escape = cursor;
            while (escape > start && escape[-1] == L'\\') --escape;
            if ((cursor - escape) % 2 == 0) quoted = !quoted;
        }
        if (quoted) throw automation::Invalid("unclosed-option-quote");
        text = {start, static_cast<size_t>(cursor - start)};
        if (!quotes) return true;
        if (quotes == 2 && *start == L'"' && cursor[-1] == L'"' && cursor[-2] != L'\\') {
            text.remove_prefix(1);
            text.remove_suffix(1);
            return true;
        }
        std::wstring command;
        command.reserve(9 + text.size());
        command.append(L"launcher ").append(text);
        int count = 0;
        decoded.reset(CommandLineToArgvW(command.c_str(), &count));
        if (!decoded || count != 2) throw automation::Invalid("invalid-option");
        text = decoded.get()[1];
        return true;
    }
};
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
        Argument first;
        if (!first.Read(cursor)) return 0;
        const auto server = cloudproxy::TrimArgument(first.text);
        if (server.substr(0, cloudproxy::ServerPrefix.size()) != cloudproxy::ServerPrefix) return 0;
        const auto endpoint = server.substr(cloudproxy::ServerPrefix.size());
        if (!cloudproxy::ValidEndpoint(endpoint)) return 0;
        Argument token;
        while (token.Read(cursor)) {
            const auto arg = cloudproxy::TrimArgument(token.text);
            if (arg == L"--") break;
            if (cloudproxy::ConflictingSwitch(arg)) return 0;
        }
        invocation.cloudProxy = endpoint;
    } catch (const automation::Invalid&) {
        // An ambiguous raw command line still belongs to the client. Leave its environment inherited.
    }
    return 0;
}

int ReadForwarded(Invocation& invocation, PCWSTR cursor, std::wstring_view key = {}) {
    while (*cursor == L' ' || *cursor == L'\t') ++cursor;
    bool disabled = false, fallbackSeen = false;
    Argument token;
    for (;;) {
        auto next = cursor;
        if (key.empty()) {
            if (!MayStartWith(cursor, L"--launcher-") || !token.Read(next)) break;
            key = token.text;
        }
        if (key == cloudproxy::OffSwitch) {
            if (disabled) return 20;
            disabled = true;
        } else if (launch::IsOption(key)) {
            if (fallbackSeen || key.size() <= launch::Prefix.size()
                || !launch::Parse(key.substr(launch::Prefix.size()), invocation.fallback)) return 20;
            fallbackSeen = true;
        } else {
            if ((disabled || fallbackSeen) && (key == L"--launcher-check" || key == L"--launcher-info" || key == L"--launcher-chain")) return 20;
            break;
        }
        key = {};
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
        // cheaply; Read decodes the actual first argument and locates its raw tail.
        if (!MayStartWith(cursor, L"--launcher-")) return ReadDefaultProxy(*this, cursor);
        Argument argument;
        if (!argument.Read(cursor)) return 0;
        const auto& token = argument.text;
        if (token == cloudproxy::OffSwitch || launch::IsOption(token)) return ReadForwarded(*this, cursor, token);
        if (token == L"--launcher-check") {
            mode = Mode::Check;
            return ReadForwarded(*this, cursor);
        }
        if (token == L"--launcher-info") { mode = Mode::Info; if (argument.Read(cursor)) return 20; return 0; }
        if (token != L"--launcher-chain") return 0;
        mode = Mode::Chain; std::wstring path; bool feedback = false, delimiter = false;
        while (argument.Read(cursor)) {
            if (token == L"--") { delimiter = true; break; }
            const bool result = token == L"--result" && path.empty();
            const bool choice = token == L"--feedback" && !feedback;
            if (!argument.Read(cursor)) return 20;
            if (result) path = automation::FullPath(std::wstring(token));
            else if (choice) {
                feedback = true;
                if (token != L"quiet" && token != L"notify") return 20;
                options.feedback = token == L"notify" ? 1 : 0;
            } else return 20;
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
        if (!nativeError && !report) {
            // Dispatch itself may have run out of memory. Use the same reserved
            // handle and durable write as a regular report, without allocating.
            static_assert(automation::contract::ChainProtocol == 1);
            output.WriteLiteral(R"({"chainStatus":"partial","chatgpt":{"nativeError":0,"processCreated":true},)"
                                R"("entries":[],"exitCode":10,"operation":"chain-run","schemaVersion":1})" "\n");
            return 10;
        }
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
