// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "GitHubRelease.h"
#include <winhttp.h>
#include <atomic>
#pragma comment(lib, "winhttp.lib")

namespace setup::programs::github {
inline std::wstring RedirectPath(std::wstring_view url) {
    constexpr std::wstring_view origin = L"https://release-assets.githubusercontent.com";
    Check(url.size() > origin.size()+1 && url.substr(0,origin.size()) == origin && url[origin.size()] == L'/' &&
        url[origin.size()+1] != L'/' && url.find_first_of(L"\\#") == url.npos);
    for (auto c : url) Check(c >= 33 && c <= 126);
    return std::wstring(url.substr(origin.size()));
}
struct Internet {
    HINTERNET value;
    explicit Internet(HINTERNET h) : value(h) { Check(h != nullptr); }
    Internet(const Internet&) = delete;
    Internet& operator=(const Internet&) = delete;
    ~Internet() { WinHttpCloseHandle(value); }
};
// Only the configurator's source verification opts in. Never guess a proxy or copy credentials.
inline std::wstring LoopbackProxy(std::wstring_view url, bool hasBypass) {
    if (hasBypass || url.substr(0,7) != L"http://") return {};
    url.remove_prefix(7);
    if (!url.empty() && url.back() == L'/') url.remove_suffix(1);
    const auto colon = url.rfind(L':');
    if (colon == url.npos || (url.substr(0,colon) != L"127.0.0.1" && url.substr(0,colon) != L"[::1]")) return {};
    const auto digits = url.substr(colon+1);
    if (digits.empty() || digits.size() > 5 || digits.front() == L'0') return {};
    unsigned port = 0;
    for (auto c : digits) {
        if (c < L'0' || c > L'9') return {};
        port = port*10 + (c-L'0');
    }
    return port <= 65535 ? std::wstring(url) : std::wstring{};
}
inline std::wstring ProgramProxy() {
    wchar_t proxy[64]{}, bypass[2]{};
    const auto size = GetEnvironmentVariableW(L"HTTPS_PROXY",proxy,_countof(proxy));
    if (!size || size >= _countof(proxy)) return {};
    return LoopbackProxy({proxy,size},GetEnvironmentVariableW(L"NO_PROXY",bypass,_countof(bypass)) != 0);
}

enum class Route { System, ProgramSource };
// Share the same GitHub backoff only when both checks use the default route.
struct RateLimits {
    std::atomic<ULONGLONG> system{}, loopback{};
    std::atomic<ULONGLONG>& For(std::wstring_view proxy) { return proxy.empty() ? system : loopback; }
};
class Transport {
    inline static RateLimits limits;
    std::atomic<ULONGLONG>& limitedUntil;
    ULONGLONG deadline;
    const std::atomic<bool>* cancelled;
    static std::wstring Proxy(Route route) {
        return route == Route::ProgramSource ? ProgramProxy() : std::wstring{};
    }
    static HINTERNET Open(const std::wstring& proxy) {
        return WinHttpOpen(L"ChatGPT-Launcher-Verification/1",
            proxy.empty() ? WINHTTP_ACCESS_TYPE_DEFAULT_PROXY : WINHTTP_ACCESS_TYPE_NAMED_PROXY,
            proxy.empty() ? WINHTTP_NO_PROXY_NAME : proxy.c_str(), WINHTTP_NO_PROXY_BYPASS, 0);
    }
    Internet session;
    Internet api{WinHttpConnect(session.value,L"api.github.com",443,0)};
    void Bound(HINTERNET handle) const {
        const auto now = GetTickCount64();
        Check(now < deadline && (!cancelled || !cancelled->load()));
        const int timeout = static_cast<int>((std::min)(deadline-now, 2500ULL));
        Check(WinHttpSetTimeouts(handle,timeout,timeout,timeout,timeout) != FALSE);
    }
    std::string Read(HINTERNET server, const std::wstring& path, Format format, bool redirected) const {
        Internet request(WinHttpOpenRequest(server, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
            WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE | WINHTTP_FLAG_REFRESH));
        const auto h = request.value;
        Bound(h);
        DWORD off = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_AUTHENTICATION | WINHTTP_DISABLE_COOKIES;
        DWORD on = WINHTTP_ENABLE_SSL_REVOCATION;
        Check(WinHttpSetOption(h, WINHTTP_OPTION_DISABLE_FEATURE, &off, sizeof(off)) &&
            WinHttpSetOption(h, WINHTTP_OPTION_ENABLE_FEATURE, &on, sizeof(on)));
        // Only compress public API metadata. Keep manifest, policy and catalog byte streams exact.
        if (format==Format::Metadata) {
            DWORD coding=WINHTTP_DECOMPRESSION_FLAG_GZIP;
            // Older transports can fall back to identity. Bound the decoded bytes in both cases.
            (void)WinHttpSetOption(h,WINHTTP_OPTION_DECOMPRESSION,&coding,sizeof(coding));
        }
        const auto headers = format == Format::Manifest ? L"Accept: application/octet-stream\r\n" :
            (format == Format::Catalog || format == Format::Policy) ? L"Accept: application/vnd.github.raw+json\r\n" : L"Accept: application/vnd.github+json\r\n";
        Check(WinHttpSendRequest(h, headers, static_cast<DWORD>(-1), nullptr,0,0,0) != FALSE);
        Bound(h);
        Check(WinHttpReceiveResponse(h,nullptr) != FALSE);
        DWORD status{}, length = sizeof(status);
        Check(WinHttpQueryHeaders(h,WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,nullptr,&status,&length,nullptr) != FALSE);
        if (status == 302 && format == Format::Manifest && !redirected) {
            // Only legacy manifest redirects need this buffer. Keep it off every request's stack.
            std::wstring url(4096,L'\0');
            length = static_cast<DWORD>(url.size()*sizeof(wchar_t));
            Check(WinHttpQueryHeaders(h,WINHTTP_QUERY_LOCATION,nullptr,url.data(),&length,nullptr) != FALSE &&
                length%sizeof(wchar_t)==0 && length/sizeof(wchar_t)<url.size());
            const auto target = RedirectPath(std::wstring_view(url.data(),length/sizeof(wchar_t)));
            Internet assets(WinHttpConnect(session.value,L"release-assets.githubusercontent.com",443,0));
            return Read(assets.value, target, format, true);
        }
        if (status == 403 || status == 429) {
            DWORD seconds=0, bytes=sizeof(seconds);
            if (!WinHttpQueryHeaders(h,WINHTTP_QUERY_RETRY_AFTER|WINHTTP_QUERY_FLAG_NUMBER,nullptr,&seconds,&bytes,nullptr))
                seconds=60;
            FILETIME now{};
            GetSystemTimeAsFileTime(&now);
            const auto epoch=(((static_cast<ULONGLONG>(now.dwHighDateTime)<<32)|now.dwLowDateTime)/10000000)-11644473600ULL;
            DWORD reset=0;
            bytes=sizeof(reset);
            if (WinHttpQueryHeaders(h,WINHTTP_QUERY_CUSTOM|WINHTTP_QUERY_FLAG_NUMBER,L"X-RateLimit-Reset",&reset,&bytes,nullptr)
                && reset>epoch) seconds=(std::max)(seconds,static_cast<DWORD>(reset-epoch));
            const auto until=GetTickCount64()+1000ULL*std::clamp<DWORD>(seconds,60,86400);
            auto previous=limitedUntil.load();
            while (previous<until && !limitedUntil.compare_exchange_weak(previous,until)) {}
        }
        if (status == 404 || status == 410) throw automation::Invalid("origin-missing");
        Check(status == 200);
        const auto limit = format == Format::Metadata ? MaxMetadata : format == Format::Policy ? 2048u : MaxDocument;
        std::string body;
        // Do not allocate based on an untrusted Content-Length.
        char buffer[4096];
        for (;;) {
            DWORD count{};
            const auto room=(std::min)(sizeof(buffer),limit-body.size()+1);
            Check((!cancelled || !cancelled->load()) && GetTickCount64() < deadline &&
                WinHttpReadData(h,buffer,static_cast<DWORD>(room),&count) && GetTickCount64() < deadline &&
                (!cancelled || !cancelled->load()));
            if (!count) return body;
            Check(count <= limit - body.size());
            body.append(buffer,count);
        }
    }
    Transport(DWORD budget,const std::atomic<bool>* stop,const std::wstring& proxy)
        : limitedUntil(limits.For(proxy)),deadline(GetTickCount64()+budget),cancelled(stop),session(Open(proxy)) {}
public:
    explicit Transport(DWORD budget=12000,const std::atomic<bool>* stop=nullptr,Route route=Route::System)
        : Transport(budget,stop,Proxy(route)) {}
    explicit Transport(Route route) : Transport(12000,nullptr,route) {}
    // The one-shot checker's deadline callback can run while another thread
    // is still in WinHTTP. Reading its route must not allocate or query the environment.
    static ULONGLONG RetryMs() noexcept {
        const auto limit=limits.system.load(), now=GetTickCount64();
        return limit>now ? limit-now : 0;
    }
    static ULONGLONG RetryMs(Route route) {
        if (route==Route::System) return RetryMs();
        const auto limit=limits.For(Proxy(route)).load(), now=GetTickCount64();
        return limit>now ? limit-now : 0;
    }
    std::string operator()(const std::wstring& path, Format format) const {
        Check(path.substr(0,7) == L"/repos/" && GetTickCount64() >= limitedUntil.load());
        return Read(api.value,path,format,false);
    }
};

inline void CheckHistory(const Json& previous) {
    // A corrupt record must not silently reset a previously observed high-water mark.
    previous.Fields({L"release",L"published",L"commit",L"tag",L"version",L"component",L"identity",L"rule"});
    for (auto key : {L"component",L"identity",L"rule"}) Check(Hex(previous.At(key).String(),64));
    const auto& commit = previous.At(L"commit").String(40);
    Check(Hex(commit,40) && commit.find_first_not_of(L'0') != commit.npos && Token(previous.At(L"tag").String(128)));
    Date(previous.At(L"published"));
}
inline bool Advances(const Json& previous, const Json& current) {
    CheckHistory(previous);
    const auto version = chain::CompareVersion(current.At(L"version").String(),previous.At(L"version").String());
    // A newly reviewed policy can supersede the old one only with a newer component and release.
    if (version < 0 || (!version && (previous.At(L"component").String() != current.At(L"component").String() ||
        previous.At(L"rule").String() != current.At(L"rule").String()))) return false;
    if (Id(previous.At(L"release")) == Id(current.At(L"release")))
        return automation::SameJson(previous, current);
    return Date(current.At(L"published")) > Date(previous.At(L"published")) &&
        previous.At(L"tag").String() != current.At(L"tag").String();
}
// Only rollback history is persisted. Serialize compare-and-set across configurators.
inline void Remember(const std::wstring& id, const Json& history) {
    automation::UserLock lock;
    Check(lock.Acquire(L"GitHubVerificationHistory",500) == ERROR_SUCCESS);
    HKEY key{};
    Check(RegCreateKeyExW(HKEY_CURRENT_USER,L"Software\\ChatGPTLauncher\\ReleaseHistory",0,nullptr,0,
        KEY_QUERY_VALUE | KEY_SET_VALUE,nullptr,&key,nullptr) == ERROR_SUCCESS);
    struct Guard { HKEY key; ~Guard() { RegCloseKey(key); } } guard{key};
    BYTE data[2048];
    DWORD size = sizeof(data);
    const auto status = RegGetValueW(key,nullptr,id.c_str(),RRF_RT_REG_BINARY,nullptr,data,&size);
    if (status == ERROR_SUCCESS) {
        const auto previous = Document({reinterpret_cast<const char*>(data),size});
        Check(Advances(previous,history));
        if (Id(previous.At(L"release")) == Id(history.At(L"release"))) return;
    } else Check(status == ERROR_FILE_NOT_FOUND);
    const auto bytes = automation::WriteJson(history);
    Check(bytes.size() <= sizeof(data) && RegSetValueExW(key,id.c_str(),0,REG_BINARY,
        reinterpret_cast<const BYTE*>(bytes.data()),static_cast<DWORD>(bytes.size())) == ERROR_SUCCESS);
}
} // namespace setup::programs::github
