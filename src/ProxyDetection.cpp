// SPDX-License-Identifier: GPL-3.0-only
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include "Localization.h"
#include <windows.h>
#include "NativeMemory.h"
#include <iphlpapi.h>
#include <tlhelp32.h>
#include <shlobj.h>
#include <roapi.h>
#include <windows.data.json.h>
#include <wrl.h>
#include <wrl/wrappers/corewrappers.h>
#include "ProxyDetection.h"
#include <algorithm>
#include <emmintrin.h>
#include <map>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

namespace setup {
namespace {
struct Listener { unsigned port; DWORD process; };
struct Candidate { unsigned port; std::wstring source; };
struct Handle {
    HANDLE value;
    ~Handle() { if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value); }
};
using Microsoft::WRL::ComPtr;
using Microsoft::WRL::Wrappers::HString;
using Microsoft::WRL::Wrappers::HStringReference;
using namespace ABI::Windows::Data::Json;
struct RuntimeScope {
    HRESULT result = RoInitialize(RO_INIT_MULTITHREADED);
    ~RuntimeScope() { if (SUCCEEDED(result)) RoUninitialize(); }
};
std::wstring JsonString(IJsonObject* object, PCWSTR key) {
    HString value;
    if (FAILED(object->GetNamedString(HStringReference(key).Get(), value.GetAddressOf()))) return {};
    UINT32 length = 0;
    const wchar_t* text = value.GetRawBuffer(&length);
    return std::wstring(text, length);
}
bool HasJsonMember(IJsonObject* object, PCWSTR key) {
    ComPtr<IJsonValue> value;
    return SUCCEEDED(object->GetNamedValue(HStringReference(key).Get(), &value));
}
struct InboundPorts {
    std::vector<unsigned> explicitPorts, xrayMixed;
    const std::vector<unsigned>& For(bool xray) const & {
        return xray && explicitPorts.empty() ? xrayMixed : explicitPorts;
    }
    std::vector<unsigned> For(bool xray) && {
        return std::move(xray && explicitPorts.empty() ? xrayMixed : explicitPorts);
    }
};
// Windows' native JSON parser keeps outbound/server ports and nested fields separate.
InboundPorts JsonPorts(const std::string& text, const std::wstring& protocol) {
    if (text.empty() || text.size() > 4 * 1024 * 1024 || text.find('\0') != text.npos) return {};
    RuntimeScope runtime;
    if (FAILED(runtime.result) && runtime.result != RPC_E_CHANGED_MODE) return {};
    const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (!length) return {};
    std::wstring wide(static_cast<size_t>(length), L'\0');
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), wide.data(), length)) return {};
    // The input remains alive until the parser and its objects have been released.
    const size_t skip = wide.front() == 0xFEFF ? 1 : 0;
    if (skip == wide.size()) return {};
    HStringReference json(wide.c_str() + skip, static_cast<UINT32>(wide.size() - skip));
    ComPtr<IJsonObjectStatics> factory;
    if (FAILED(RoGetActivationFactory(HStringReference(RuntimeClass_Windows_Data_Json_JsonObject).Get(), IID_PPV_ARGS(&factory)))) return {};
    ComPtr<IJsonObject> root;
    if (FAILED(factory->Parse(json.Get(), &root))) return {};
    ComPtr<IJsonArray> inbounds;
    if (FAILED(root->GetNamedArray(HStringReference(L"inbounds").Get(), &inbounds))) return {};
    InboundPorts ports;
    for (UINT32 index = 0; index <= 256; ++index) {
        ComPtr<IJsonObject> inbound;
        const HRESULT result = inbounds->GetObjectAt(index, &inbound);
        if (result == E_BOUNDS) return ports;
        if (FAILED(result) || index == 256) return {};
        const bool singbox = HasJsonMember(inbound.Get(), L"type");
        const std::wstring kind = JsonString(inbound.Get(), singbox ? L"type" : L"protocol");
        const bool mixed = !singbox && protocol == L"http" && kind == L"socks";
        const bool matches = singbox
            ? kind == L"mixed" || kind == (protocol == L"http" ? L"http" : L"socks")
            : kind == (protocol == L"http" ? L"http" : L"socks") || mixed;
        if (!matches) continue;
        const std::wstring listen = JsonString(inbound.Get(), L"listen");
        if (HasJsonMember(inbound.Get(), L"listen") && listen != L"127.0.0.1" && listen != L"0.0.0.0" && listen != L"localhost") continue;
        // Authenticated or TLS/custom-transport inbounds cannot be represented by this port field.
        if (HasJsonMember(inbound.Get(), L"tls") || HasJsonMember(inbound.Get(), L"streamSettings")) continue;
        ComPtr<IJsonArray> users;
        if (HasJsonMember(inbound.Get(), L"users")) {
            if (FAILED(inbound->GetNamedArray(HStringReference(L"users").Get(), &users))) continue;
            ComPtr<IJsonObject> user;
            if (users->GetObjectAt(0, &user) != E_BOUNDS) continue;
        }
        ComPtr<IJsonObject> settings;
        if (HasJsonMember(inbound.Get(), L"settings")) {
            if (FAILED(inbound->GetNamedObject(HStringReference(L"settings").Get(), &settings))) continue;
            if (HasJsonMember(settings.Get(), L"auth") && JsonString(settings.Get(), L"auth") != L"noauth") continue;
            if (HasJsonMember(settings.Get(), L"accounts")) {
                if (FAILED(settings->GetNamedArray(HStringReference(L"accounts").Get(), &users))) continue;
                ComPtr<IJsonObject> user;
                if (users->GetObjectAt(0, &user) != E_BOUNDS) continue;
            }
        }
        double port = 0;
        if (FAILED(inbound->GetNamedNumber(HStringReference(singbox ? L"listen_port" : L"port").Get(), &port))) continue;
        if (port >= 1 && port <= 65535 && port == static_cast<unsigned>(port)) {
            // Older configs may provide separate HTTP and SOCKS ports. Prefer explicit HTTP.
            auto& target = mixed ? ports.xrayMixed : ports.explicitPorts;
            target.push_back(static_cast<unsigned>(port));
        }
    }
    return {}; // Unreasonably large inbound arrays need manual confirmation.
}
std::string_view TrimView(std::string_view value) {
    const auto first = value.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    return value.substr(first, value.find_last_not_of(" \t\r\n") - first + 1);
}
unsigned PortNumber(std::string_view text) {
    if (text.empty() || text.size() > 5) return 0;
    unsigned port = 0;
    for (char c : text) {
        if (c < '0' || c > '9') return 0;
        port = port * 10 + (c - '0');
    }
    return port <= 65535 ? port : 0;
}
// Skip only whole, indented lines. A top-level key must follow a newline
// without indentation. Even indented "---" and "..." still need the parser.
// Include the byte following each vector so matches across blocks are visible.
size_t IndentedPrefix(std::string_view text) noexcept {
    size_t offset = 0;
    while (text.size() - offset >= 17) {
        const auto* p = text.data() + offset;
        const auto v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p));
        const auto next = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p + 1));
        const auto indent = _mm_or_si128(_mm_cmpeq_epi8(next, _mm_set1_epi8(' ')),
            _mm_cmpeq_epi8(next, _mm_set1_epi8('\t')));
        const auto line = _mm_andnot_si128(indent, _mm_cmpeq_epi8(v, _mm_set1_epi8('\n')));
        const auto mark = _mm_or_si128(_mm_cmpeq_epi8(v, _mm_set1_epi8('-')),
            _mm_cmpeq_epi8(v, _mm_set1_epi8('.')));
        if (_mm_movemask_epi8(_mm_or_si128(line, _mm_and_si128(mark, _mm_cmpeq_epi8(v, next))))) break;
        offset += 16;
    }
    if (!offset) return 0;
    const auto end = text.rfind('\n', offset - 1);
    return end == text.npos ? 0 : end + 1;
}
// Accept only simple top-level port scalars, never node/controller ports.
unsigned ConfigPort(std::string_view text, const std::wstring& protocol) {
    if (text.compare(0, 3, "\xEF\xBB\xBF") == 0) text.remove_prefix(3);
    unsigned ports[3]{};
    bool seen[3]{};
    while (!text.empty()) {
        const auto end = text.find('\n');
        const auto line = text.substr(0, end);
        text.remove_prefix(end == text.npos ? text.size() : end + 1);
        if (line.size() < 3) continue;
        const auto head = line.front();
        if (head != 'm' && head != 'p' && head != 's') {
            if (head != ' ' && head != '\t' && head != '\r' && head != '-' && head != '.') continue;
            auto visible = line;
            while (!visible.empty() && (visible.front() == ' ' || visible.front() == '\t' || visible.front() == '\r'))
                visible.remove_prefix(1);
            const auto prefix = visible.substr(0, 3);
            if ((prefix == "---" || prefix == "...") && TrimView(visible.substr(3)).empty()) return 0;
            if (head != '\r') {
                if (text.size() >= 256 && (text.front() == ' ' || text.front() == '\t'))
                    text.remove_prefix(IndentedPrefix(text));
                continue;
            }
        }
        const auto colon = line.find(':');
        if (colon == line.npos) continue;
        const auto key = TrimView(line.substr(0, colon));
        const int index = key == "mixed-port" ? 0 : key == "port" ? 1 : key == "socks-port" ? 2 : -1;
        if (index < 0) continue;
        if (seen[index]) return 0;
        seen[index] = true;
        auto value = TrimView(line.substr(colon + 1));
        const auto comment = value.find('#');
        if (comment != std::string::npos) {
            if (!comment || (value[comment - 1] != ' ' && value[comment - 1] != '\t')) return 0;
            value = TrimView(value.substr(0, comment));
        }
        if (value.size() >= 2 && ((value.front() == '\'' && value.back() == '\'') || (value.front() == '"' && value.back() == '"')))
            value = value.substr(1, value.size() - 2);
        ports[index] = PortNumber(value);
        if (!ports[index] && value != "0") return 0;
    }
    return ports[0] ? ports[0] : ports[protocol == L"http" ? 1 : 2];
}
std::string ReadConfig(const std::wstring& path) {
    Handle file{CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr)};
    if (file.value == INVALID_HANDLE_VALUE) return {};
    LARGE_INTEGER size{};
    std::string text;
    if (GetFileSizeEx(file.value, &size) && size.QuadPart > 0 && size.QuadPart <= 4 * 1024 * 1024) {
        text.resize(static_cast<size_t>(size.QuadPart));
        DWORD count = 0;
        if (!ReadFile(file.value, text.data(), static_cast<DWORD>(text.size()), &count, nullptr) || count != text.size()) text.clear();
    }
    return text;
}
std::vector<Listener> Listeners() {
    DWORD size = sizeof(MIB_TCPTABLE_OWNER_PID);
    std::vector<BYTE> buffer(size);
    for (int attempt = 0; attempt < 3; ++attempt) {
        const DWORD result = GetExtendedTcpTable(buffer.data(), &size, FALSE,
            AF_INET, TCP_TABLE_OWNER_PID_LISTENER, 0);
        if (result == NO_ERROR && !buffer.empty()) {
            const auto table = reinterpret_cast<const MIB_TCPTABLE_OWNER_PID*>(buffer.data());
            const size_t capacity = (buffer.size() - offsetof(MIB_TCPTABLE_OWNER_PID, table)) / sizeof(MIB_TCPROW_OWNER_PID);
            if (table->dwNumEntries > capacity) return {};
            std::vector<Listener> listeners;
            for (DWORD i = 0; i < table->dwNumEntries; ++i) {
                const auto& row = table->table[i];
                if (row.dwLocalAddr == 0 || row.dwLocalAddr == htonl(INADDR_LOOPBACK))
                    listeners.push_back({ntohs(static_cast<u_short>(row.dwLocalPort)), row.dwOwningPid});
            }
            return listeners;
        }
        if (result != ERROR_INSUFFICIENT_BUFFER || size < sizeof(MIB_TCPTABLE_OWNER_PID) || size > 16 * 1024 * 1024) return {};
        buffer.resize(size);
    }
    return {};
}
struct ProcessEntry { std::wstring name; DWORD id; };
std::vector<ProcessEntry> ReadProcesses() {
    std::vector<ProcessEntry> processes;
    Handle snapshot{CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0)};
    if (snapshot.value == INVALID_HANDLE_VALUE) return processes;
    PROCESSENTRY32W entry{}; entry.dwSize = sizeof(entry);
    if (Process32FirstW(snapshot.value, &entry)) do {
        for (PCWSTR name : {L"clash-win64.exe", L"clash-win64-n.exe", L"clash-win32.exe", L"Clash for Windows.exe",
            L"v2rayN.exe", L"xray.exe", L"v2ray.exe", L"sing-box.exe", L"verge-mihomo.exe", L"FlClashCore.exe"}) {
            if (!_wcsicmp(entry.szExeFile, name)) { processes.push_back({entry.szExeFile, entry.th32ProcessID}); break; }
        }
    } while (Process32NextW(snapshot.value, &entry));
    if (GetLastError() != ERROR_NO_MORE_FILES) processes.clear();
    return processes;
}
bool Listening(unsigned port, const std::vector<Listener>& listeners, const std::vector<DWORD>* ids = nullptr) {
    return port && std::any_of(listeners.begin(), listeners.end(), [&](const Listener& item) {
        return item.port == port && (!ids || std::find(ids->begin(), ids->end(), item.process) != ids->end());
    });
}
std::wstring KnownFolder(REFKNOWNFOLDERID id) {
    PWSTR path = nullptr;
    if (FAILED(SHGetKnownFolderPath(id, KF_FLAG_DONT_VERIFY, nullptr, &path))) return {};
    native::TaskPtr<wchar_t> ownedPath(path);
    return path;
}
template<class Query>
std::wstring ImagePath(Query query) {
    wchar_t shortPath[MAX_PATH];
    DWORD length = MAX_PATH;
    if (query(shortPath, &length)) return length <= MAX_PATH ? std::wstring(shortPath, length) : std::wstring{};
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER) return {};
    std::wstring image(32768, L'\0');
    length = static_cast<DWORD>(image.size());
    if (!query(image.data(), &length) || length > image.size()) return {};
    image.resize(length);
    return image;
}
std::wstring ProcessImage(DWORD id) {
    Handle process{OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id)};
    if (!process.value) return {};
    return ImagePath([&](PWSTR buffer, DWORD* length) {
        return QueryFullProcessImageNameW(process.value, 0, buffer, length);
    });
}
std::wstring ParentDirectory(const std::wstring& path) {
    const auto separator = path.find_last_of(L"\\/");
    return separator == std::wstring::npos ? L"" : path.substr(0, separator);
}
bool UnderDirectory(const std::wstring& image, const std::wstring& directory) {
    return !directory.empty() && image.size() > directory.size() && image[directory.size()] == L'\\'
        && !_wcsnicmp(image.c_str(), directory.c_str(), directory.size());
}
std::wstring V2rayDirectory(const std::wstring& image) {
    const auto directory = ParentDirectory(image);
    const auto bin = ParentDirectory(directory);
    const auto separator = bin.find_last_of(L"\\/");
    if (separator != std::wstring::npos && !_wcsicmp(bin.substr(separator + 1).c_str(), L"bin"))
        return ParentDirectory(bin); // Current layout: <app>/bin/<core>/<core>.exe.
    if (directory.size() >= 4 && !_wcsicmp(directory.substr(directory.size() - 4).c_str(), L"\\bin"))
        return ParentDirectory(directory);
    return directory; // Older portable versions keep their core beside v2rayN.exe.
}
bool RegularFile(const std::wstring& path) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}
// Discovery I/O is replaceable so tests never consult the user's tools or configuration.
struct Discovery {
    // This object belongs to one detection attempt; never retain PIDs across clicks.
    mutable bool processesLoaded = false;
    mutable std::vector<ProcessEntry> processList;
    mutable std::vector<std::pair<DWORD, std::wstring>> images;
    virtual ~Discovery() = default;
    virtual std::vector<ProcessEntry> Snapshot() const { return ReadProcesses(); }
    virtual std::wstring ReadImage(DWORD id) const { return ProcessImage(id); }
    virtual std::vector<DWORD> Processes(PCWSTR name) const {
        if (!processesLoaded) { processList = Snapshot(); processesLoaded = true; }
        std::vector<DWORD> ids;
        for (const auto& process : processList) if (!_wcsicmp(process.name.c_str(), name)) ids.push_back(process.id);
        return ids;
    }
    std::vector<DWORD> ListeningProcesses(PCWSTR name, const std::vector<Listener>& listeners) const {
        auto ids = Processes(name);
        ids.erase(std::remove_if(ids.begin(), ids.end(), [&](DWORD id) {
            return std::none_of(listeners.begin(), listeners.end(), [id](const Listener& item) { return item.process == id; });
        }), ids.end());
        return ids;
    }
    virtual std::wstring Image(DWORD id) const {
        for (const auto& entry : images) if (entry.first == id) return entry.second;
        return images.emplace_back(id, ReadImage(id)).second;
    }
    virtual std::wstring Folder(REFKNOWNFOLDERID id) const { return KnownFolder(id); }
    virtual bool File(const std::wstring& path) const { return RegularFile(path); }
    virtual std::string Read(const std::wstring& path) const { return ReadConfig(path); }
};
void AddYaml(std::vector<Candidate>& candidates, const std::wstring& path, PCWSTR name,
    const std::wstring& protocol, const std::vector<Listener>& listeners, const std::vector<DWORD>& ids, const Discovery& io) {
    const unsigned port = ConfigPort(io.Read(path), protocol);
    if (Listening(port, listeners, &ids)) candidates.push_back({port, name});
}
void DiscoverCfw(std::vector<Candidate>& candidates, const std::wstring& protocol, const std::vector<Listener>& listeners, const Discovery& io) {
    std::vector<DWORD> ids;
    for (const auto* name : {L"clash-win64.exe", L"clash-win64-n.exe", L"clash-win32.exe"}) {
        const auto found = io.ListeningProcesses(name, listeners); ids.insert(ids.end(), found.begin(), found.end());
    }
    if (ids.empty()) return;
    const auto profile = io.Folder(FOLDERID_Profile);
    if (!profile.empty()) AddYaml(candidates, profile + L"\\.config\\clash\\config.yaml", L"CFW", protocol, listeners, ids, io);
    // Several GUI processes can share the same portable configuration.
    std::set<std::wstring> directories;
    for (DWORD gui : io.Processes(L"Clash for Windows.exe")) {
        const auto directory = ParentDirectory(io.Image(gui));
        if (directory.empty() || !directories.insert(directory).second) continue;
        std::vector<DWORD> owned;
        for (DWORD id : ids) if (UnderDirectory(io.Image(id), directory)) owned.push_back(id);
        if (!owned.empty()) AddYaml(candidates, directory + L"\\data\\config.yaml", L"CFW", protocol, listeners, owned, io);
    }
}
void DiscoverV2rayN(std::vector<Candidate>& candidates, const std::wstring& protocol, const std::vector<Listener>& listeners, const Discovery& io) {
    const auto local = io.Folder(FOLDERID_LocalAppData);
    const auto userRoot = local.empty() ? std::wstring{} : local + L"\\v2rayN";
    const bool runningGui = !io.Processes(L"v2rayN.exe").empty();
    // Group only within one click. Xray has a different HTTP fallback. Keep
    // its PIDs separate even when two cores read the same file.
    struct Owners { std::vector<DWORD> standard, xray; };
    std::map<std::wstring, Owners> owners;
    for (const auto* name : {L"xray.exe", L"v2ray.exe", L"sing-box.exe"}) {
        const bool xray = !_wcsicmp(name, L"xray.exe");
        auto add = [&](const std::wstring& path, DWORD pid) {
            auto& group = owners[path];
            (xray ? group.xray : group.standard).push_back(pid);
        };
        for (DWORD id : io.ListeningProcesses(name, listeners)) {
            const auto root = V2rayDirectory(io.Image(id));
            if (root.empty()) continue;
            const bool isLocal = !userRoot.empty() && !_wcsicmp(root.c_str(), userRoot.c_str());
            if (!(isLocal && runningGui) && !io.File(root + L"\\v2rayN.exe")) continue;
            add(root, id);
            if (!isLocal && !userRoot.empty()) add(userRoot, id);
        }
    }
    for (const auto& [directory, group] : owners) {
        const auto modern = directory + L"\\binConfigs\\config.json";
        const auto path = io.File(modern) ? modern : directory + L"\\config.json";
        const auto ports = JsonPorts(io.Read(path), protocol);
        for (bool xray : {false, true}) {
            const auto& ids = xray ? group.xray : group.standard;
            if (ids.empty()) continue;
            for (unsigned port : ports.For(xray))
                if (Listening(port, listeners, &ids)) candidates.push_back({port, L"v2rayN"});
        }
    }
}
void DiscoverRoaming(std::vector<Candidate>& candidates, const std::wstring& protocol, const std::vector<Listener>& listeners, const Discovery& io) {
    const auto root = io.Folder(FOLDERID_RoamingAppData);
    if (root.empty()) return;
    const auto verge = io.ListeningProcesses(L"verge-mihomo.exe", listeners);
    if (!verge.empty())
        AddYaml(candidates, root + L"\\io.github.clash-verge-rev.clash-verge-rev\\clash-verge.yaml",
            L"Clash Verge Rev", protocol, listeners, verge, io);
    const auto fl = io.ListeningProcesses(L"FlClashCore.exe", listeners);
    if (!fl.empty()) for (const auto* path : {L"\\com.follow\\clash\\config.yaml", L"\\com.follow\\flclash\\config.yaml"})
        AddYaml(candidates, root + path, L"FlClash", protocol, listeners, fl, io);
}
unsigned SystemHttpPort(const std::wstring& server) {
    // A Windows "https=" entry selects target URLs; it does not imply TLS to the proxy.
    if (server.size() > 4096) return 0;
    std::string ascii;
    for (wchar_t c : server) { if (c > 127) return 0; ascii += static_cast<char>(c); }
    std::string_view endpoint;
    std::string_view entries(ascii);
    if (entries.find('=') == entries.npos) endpoint = TrimView(entries);
    else {
        bool found = false;
        while (!entries.empty()) {
            const auto end = entries.find(';');
            const auto entry = TrimView(entries.substr(0, end));
            entries.remove_prefix(end == entries.npos ? entries.size() : end + 1);
            if (entry.compare(0, 5, "http=") == 0) {
                if (found) return 0;
                found = true; endpoint = TrimView(entry.substr(5));
            }
        }
    }
    const auto colon = endpoint.find(':');
    if (colon == std::string::npos) return 0;
    const std::string host(endpoint.substr(0, colon));
    if (host != "127.0.0.1" && _stricmp(host.c_str(), "localhost")) return 0;
    return PortNumber(endpoint.substr(colon + 1));
}
ProxyDetection Select(const std::vector<Candidate>& candidates) {
    if (candidates.empty()) return {};
    const auto& first = candidates.front();
    for (const auto& item : candidates) if (item.port != first.port)
        return {L"", l10n::Text("proxy.multiple")};
    return {std::to_wstring(first.port), l10n::Format("proxy.detected", {{"source", first.source}}), first.source};
}
}
ProxyDetection DetectProxyPort(const std::wstring& protocol, const std::wstring& host) {
    if (_wcsicmp(host.c_str(), L"localhost") && host != L"127.0.0.1")
        return {L"", l10n::Text("proxy.localonly")};
    if (protocol != L"http" && protocol != L"socks5")
        return {L"", l10n::Text("proxy.httpsmanual")};
    const auto listeners = Listeners();
    if (listeners.empty()) return {}; // No candidate can be verified; skip configuration I/O.
    std::vector<Candidate> candidates;
    const Discovery io;
    DiscoverCfw(candidates, protocol, listeners, io);
    DiscoverV2rayN(candidates, protocol, listeners, io);
    DiscoverRoaming(candidates, protocol, listeners, io);
    if (protocol == L"http") {
        constexpr PCWSTR key = L"Software\\Microsoft\\Windows\\CurrentVersion\\Internet Settings";
        DWORD enabled = 0, size = sizeof(enabled);
        if (RegGetValueW(HKEY_CURRENT_USER, key, L"ProxyEnable", RRF_RT_REG_DWORD, nullptr, &enabled, &size) == ERROR_SUCCESS && enabled == 1) {
            wchar_t server[4097]{}; size = sizeof(server);
            if (RegGetValueW(HKEY_CURRENT_USER, key, L"ProxyServer", RRF_RT_REG_SZ, nullptr, server, &size) == ERROR_SUCCESS) {
                const unsigned port = SystemHttpPort(server);
                if (Listening(port, listeners)) candidates.push_back({port, l10n::Text("proxy.system")});
            }
        }
    }
    return Select(candidates);
}
}
