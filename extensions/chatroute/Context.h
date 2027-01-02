// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "../../src/AutomationIO.h"
#include "UdpPolicy.h"
#include <algorithm>
#include <cwchar>

namespace route {
using automation::Json;
using automation::Handle;
using automation::Invalid;
constexpr wchar_t Id[] = L"io.github.ethengod.chatroute";
constexpr wchar_t Version[] = L"0.6.1";

inline std::wstring Env(PCWSTR key) {
    DWORD n = GetEnvironmentVariableW(key, nullptr, 0);
    if (n < 2 || n > 32767) throw Invalid("invalid-environment");
    std::wstring value(n, 0);
    if (GetEnvironmentVariableW(key, value.data(), n) != n-1) throw Invalid("invalid-environment");
    value.resize(n-1);
    return value;
}
inline ULONGLONG Stamp(FILETIME time) {
    return (static_cast<ULONGLONG>(time.dwHighDateTime) << 32) | time.dwLowDateTime;
}
inline ULONGLONG Birth(HANDLE process) {
    FILETIME created{}, exited{}, kernel{}, user{};
    return GetProcessTimes(process, &created, &exited, &kernel, &user) ? Stamp(created) : 0;
}
inline ULONGLONG Deadline(const std::wstring& s) {
    SYSTEMTIME utc{};
    FILETIME ft{}, now{};
    int used = 0;
    if (s.size() != 24 || swscanf_s(s.c_str(), L"%4hu-%2hu-%2huT%2hu:%2hu:%2hu.%3huZ%n",
        &utc.wYear, &utc.wMonth, &utc.wDay, &utc.wHour, &utc.wMinute, &utc.wSecond,
        &utc.wMilliseconds, &used) != 7 || used != 24 || !SystemTimeToFileTime(&utc, &ft))
        throw Invalid("invalid-time");
    GetSystemTimeAsFileTime(&now);
    if (Stamp(ft) <= Stamp(now)) throw Invalid("expired");
    return GetTickCount64() + (std::min)(30000ULL, (Stamp(ft) - Stamp(now))/10000);
}

struct Context {
    Json response = Json::Object();
    Json input;
    std::wstring reply;
    ULONGLONG deadline = 0;
    USHORT port = 0;
    USHORT rtcPort = 0;
    USHORT quicPort = 0;
    std::wstring udpRoute;
    bool requestElevation = false;
    bool sent = false;
    Handle restartReady;

    void Read() {
        auto path = automation::FullPath(Env(L"CGL_CONTEXT_FILE"));
        // ReadBytes checks the full path and the opened file before parsing.
        auto c = automation::ParseJson(automation::ReadBytes(path));
        const auto& entry = c.At(L"entry");
        const auto& launcher = c.At(L"launcher");
        const auto& chat = c.At(L"chatgpt");
        if (Env(L"CGL_CHAIN_PROTOCOL") != L"1" || Env(L"CGL_ATTEMPT") != L"1" ||
            Env(L"CGL_ENTRY_ID") != Id || Env(automation::contract::Guard) != L"1" ||
            c.At(L"schemaVersion").Integer(1,1) != 1 || c.At(L"protocolVersion").Integer(1,1) != 1 ||
            c.At(L"runId").String() != Env(L"CGL_RUN_ID") ||
            entry.At(L"id").String() != Id || entry.At(L"attempt").Integer(1,1) != 1 ||
            entry.At(L"version").String() != Version ||
            launcher.At(L"path").String() != Env(L"CGL_LAUNCHER_PATH") ||
            launcher.At(L"version").String() != Env(L"CGL_LAUNCHER_VERSION") ||
            !chat.At(L"processCreated").Bool() || chat.At(L"readiness").String() != L"unknown")
            throw Invalid("invalid-context");
        for (auto key : {L"runId", L"attemptId", L"token"}) {
            auto& field = c[key];
            const auto& value = field.String(64);
            if (value.size()!=64 || value.find_first_not_of(L"0123456789abcdef") != value.npos)
                throw Invalid("invalid-context");
            response[key].Swap(field);
        }
        const auto folder = automation::ParentPath(path);
        auto& target = c[L"replyPath"];
        if (path != folder + L"\\context.json" || target.String() != folder + L"\\reply.json")
            throw Invalid("invalid-reply-path");
        response[L"schemaVersion"] = Json::Number(1);
        deadline = Deadline(c.At(L"deadlineUtc").String());
        if (!c.Has(L"input")) throw Invalid("invalid-context");
        input.Swap(c[L"input"]);
        reply.swap(target.text);
    }
    // After readiness the monitor needs neither the reply token nor the configuration tree.
    void ReleaseStartup() noexcept {
        sent = true;
        restartReady.Reset();
        input = Json{};
        response = Json{};
        std::wstring{}.swap(reply);
    }
    void Configure() {
        rtcPort=quicPort=0;
        const auto& args = input.At(L"arguments");
        if (args.type != Json::Type::Array || args.array.size()!=1 || args.array[0].String()!=L"--chain")
            throw Invalid("invalid-arguments");
        const auto& cfg = input.At(L"config");
        cfg.Fields({L"socksPort", L"requestElevation", L"rtcSocksPort", L"quicSocksPort", L"rtc", L"quic", L"udpRoute"});
        port = static_cast<USHORT>(cfg.At(L"socksPort").Integer(1,65535));
        if (cfg.Has(L"rtcSocksPort")) rtcPort = static_cast<USHORT>(cfg.At(L"rtcSocksPort").Integer(0,65535));
        if (cfg.Has(L"quicSocksPort")) quicPort = static_cast<USHORT>(cfg.At(L"quicSocksPort").Integer(0,65535));
        if (cfg.Has(L"rtc")) rtcPort = cfg.At(L"rtc").Bool() ? (rtcPort ? rtcPort : port) : 0;
        if (cfg.Has(L"quic")) quicPort = cfg.At(L"quic").Bool() ? (quicPort ? quicPort : port) : 0;
        udpRoute=cfg.Has(L"udpRoute") ? cfg.At(L"udpRoute").String(69) : L"";
        if (!ValidUdpPolicy(udpRoute) || (!udpRoute.empty() &&
            ((rtcPort && rtcPort!=port) || (quicPort && quicPort!=port)))) throw Invalid("invalid-udp-route");
        if (!rtcPort && !quicPort) udpRoute.clear();
        requestElevation = cfg.At(L"requestElevation").Bool();
    }
    bool Send(PCWSTR status, PCWSTR error = nullptr, DWORD pid = 0, ULONGLONG birth = 0) {
        if (restartReady) return !error && !wcscmp(status,L"ready") && SetEvent(restartReady.value);
        if (sent || reply.empty() || GetTickCount64() >= deadline) return false;
        sent = true;
        response[L"status"] = Json(status);
        if (error) {
            response[L"errorCode"] = Json(error);
            response[L"retryable"] = Json(false);
        } else if (pid) {
            wchar_t stamp[17]{};
            swprintf_s(stamp, L"%016llx", birth);
            response[L"readyProcessId"] = Json::Number(pid);
            response[L"readyProcessCreationTime"] = Json(stamp);
        }
        auto bytes = automation::WriteJson(response);
        if (bytes.size() > automation::contract::ReplyBytes) return false;
        const auto tmp = reply + L".tmp";
        automation::CheckPlainPath(tmp);
        Handle file(CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!file) return false;
        // The launcher consumes this one-attempt reply immediately. Publish
        // only a complete, closed file. Never replace another writer's reply.
        automation::WriteTemporaryBytes(file.value, bytes);
        file.Reset();
        return GetTickCount64() < deadline && MoveFileExW(tmp.c_str(), reply.c_str(), 0);
    }
    int Fail(PCWSTR code) { Send(L"failed", code); return 1; }
};
}
