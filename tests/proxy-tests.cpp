// SPDX-License-Identifier: GPL-3.0-only
#include "../src/ProxyDetection.cpp"
#include <stdio.h>
#include <cstring>
#include <map>
#include <chrono>
struct FakeDiscovery : setup::Discovery {
    std::map<std::wstring, std::vector<DWORD>> processes;
    std::map<DWORD, std::wstring> images;
    std::map<std::wstring, std::string> files;
    mutable unsigned configReads = 0;
    std::vector<DWORD> Processes(PCWSTR name) const override {
        const auto item = processes.find(name); return item == processes.end() ? std::vector<DWORD>{} : item->second;
    }
    std::wstring Image(DWORD id) const override {
        const auto item = images.find(id); return item == images.end() ? L"" : item->second;
    }
    std::wstring Folder(REFKNOWNFOLDERID id) const override {
        return IsEqualGUID(id, FOLDERID_Profile) ? L"C:\\Example" : L"C:\\Example\\Local";
    }
    bool File(const std::wstring& path) const override { return files.count(path) != 0; }
    std::string Read(const std::wstring& path) const override {
        ++configReads;
        const auto item = files.find(path); return item == files.end() ? "" : item->second;
    }
};
struct SnapshotDiscovery : setup::Discovery {
    mutable unsigned snapshots = 0, imageReads = 0;
    std::vector<setup::ProcessEntry> fixture = {{L"FlClashCore.exe", 42}, {L"XRAY.EXE", 43}};
    std::vector<setup::ProcessEntry> Snapshot() const override { ++snapshots; return fixture; }
    std::wstring ReadImage(DWORD id) const override {
        ++imageReads; return id == 42 ? L"C:\\Fixture\\FlClashCore.exe" : L"";
    }
};
#define REQUIRE(condition) do { if (!(condition)) { printf("FAIL line %d: %s\n", __LINE__, #condition); return 20; } } while (0)
int main(int argc, char** argv) {
    using namespace setup;
    if (argc == 2 && !strcmp(argv[1], "--benchmark")) {
        std::string config = "mixed-port: 12345\nproxies:\n";
        while (config.size() < 4 * 1024 * 1024 - 80)
            config += "  - name: synthetic-node\n    server: example.invalid\n    port: 443\n";
        unsigned total = 0;
        const auto begin = std::chrono::steady_clock::now();
        for (int i = 0; i < 20; ++i) total += ConfigPort(config, L"http");
        REQUIRE(total == 20 * 12345);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
        printf("YAML benchmark: %.3f ms/parse, %zu synthetic bytes, 20 parses (no user files)\n", ms / 20, config.size());
        // Simulate two workers of one client reading the same large configuration.
        FakeDiscovery shared;
        shared.processes[L"xray.exe"] = {91, 92};
        shared.processes[L"v2rayN.exe"] = {90};
        shared.images[91] = shared.images[92] = L"C:\\Example\\Local\\v2rayN\\bin\\xray\\xray.exe";
        shared.files[L"C:\\Example\\Local\\v2rayN\\binConfigs\\config.json"] =
            R"({"inbounds":[{"protocol":"http","port":12345}],"note":")" + std::string(512 * 1024, 'x') + "\"}";
        const std::vector<Listener> sockets = {{12345, 92}, {23456, 91}};
        const auto check = [&](const std::vector<Listener>& active, bool found) {
            const auto start = std::chrono::steady_clock::now();
            shared.configReads = 0;
            for (int i = 0; i < 12; ++i) {
                std::vector<Candidate> results;
                DiscoverV2rayN(results, L"http", active, shared);
                if (results.size() != static_cast<size_t>(found)) return false;
            }
            const double elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            printf("v2rayN %s: %.3f ms/detection, %u config reads in 12 detections (synthetic)\n",
                found ? "shared" : "no listener", elapsed / 12, shared.configReads);
            return true;
        };
        REQUIRE(check(sockets, true) && check({{12345, 93}}, false));
        return 0;
    }
    REQUIRE(PortNumber("65535") == 65535 && !PortNumber("65536") && !PortNumber("-1"));
    // End the view immediately before an inaccessible page. An accidental
    // extra vector load cannot hide in unused std::string capacity here.
    {
        SYSTEM_INFO system{};
        GetSystemInfo(&system);
        const size_t page = system.dwPageSize;
        struct Pages {
            char* start;
            ~Pages() { if (start) VirtualFree(start, 0, MEM_RELEASE); }
        } pages{static_cast<char*>(VirtualAlloc(nullptr, 2 * page, MEM_RESERVE, PAGE_NOACCESS))};
        REQUIRE(pages.start && VirtualAlloc(pages.start, page, MEM_COMMIT, PAGE_READWRITE));
        for (size_t n = 0; n < 48; ++n) {
            const auto input = "port: 7878\n  list:\n  " + std::string(256 + n, 'x');
            REQUIRE(input.size() <= page);
            auto* start = pages.start + page - input.size();
            std::memcpy(start, input.data(), input.size());
            REQUIRE(ConfigPort({start, input.size()}, L"http") == 7878);
        }
    }
    // Cross every 16-byte boundary, including the final overlap and a last line without LF.
    for (size_t n = 0; n < 48; ++n) {
        const auto run = "proxies:\n  - name: start\n  server: " + std::string(300 + n, 'x') +
            "\n\tport: 8\n  - name: a--b...c\n   port: 5\n   list: " + std::string(64 + n, 'a') + "\n";
        for (const auto& extra : {std::string{}, std::string(300, ' ')}) {
            REQUIRE(ConfigPort(run + "port: 7890" + extra, L"http") == 7890);
            REQUIRE(ConfigPort(run + "socks-port: 4321" + extra, L"socks5") == 4321);
            REQUIRE(!ConfigPort("port: 7890\n" + run + "port: 1234" + extra, L"http"));
            REQUIRE(!ConfigPort("port: 7890\n" + run + " \t---\r" + extra, L"http"));
            REQUIRE(!ConfigPort("port: 7890\n" + run + "   ..." + extra, L"http"));
            REQUIRE(ConfigPort("port: 7890\n" + run + "   ---x" + extra, L"http") == 7890);
        }
    }
    for (const auto length : {size_t{31}, size_t{MAX_PATH - 1}, size_t{MAX_PATH}, size_t{32767}}) {
        const std::wstring expected(length, L'a');
        unsigned calls = 0;
        const auto image = ImagePath([&](wchar_t* buffer, DWORD* capacity) {
            ++calls;
            if (*capacity <= length) { SetLastError(ERROR_INSUFFICIENT_BUFFER); return false; }
            expected.copy(buffer, length);
            *capacity = static_cast<DWORD>(length);
            return true;
        });
        REQUIRE(image == expected && calls == (length < MAX_PATH ? 1u : 2u));
    }
    unsigned attempts = 0;
    REQUIRE(ImagePath([&](PWSTR, DWORD*) { ++attempts; SetLastError(ERROR_ACCESS_DENIED); return false; }).empty());
    REQUIRE(attempts == 1);
    SnapshotDiscovery scan;
    REQUIRE(scan.Processes(L"flclashcore.exe") == std::vector<DWORD>{42});
    REQUIRE(scan.Processes(L"xray.exe") == std::vector<DWORD>{43});
    REQUIRE(scan.Processes(L"missing.exe").empty() && scan.snapshots == 1);
    REQUIRE(scan.Image(42) == scan.Image(42) && scan.imageReads == 1);
    REQUIRE(scan.Image(99).empty() && scan.Image(99).empty() && scan.imageReads == 2);
    scan.fixture.clear();
    REQUIRE(scan.Processes(L"xray.exe") == std::vector<DWORD>{43});
    SnapshotDiscovery next; next.fixture.clear();
    REQUIRE(next.Processes(L"xray.exe").empty() && next.snapshots == 1);
    REQUIRE(next.Processes(L"xray.exe").empty() && next.snapshots == 1);
    REQUIRE(!PortNumber("7890abc") && !PortNumber("0") && !PortNumber("99999999999"));
    REQUIRE(ConfigPort("mixed-port: 12345\nexternal-controller: 127.0.0.1:9090\n", L"http") == 12345);
    REQUIRE(ConfigPort("\xEF\xBB\xBFmixed-port: '23456' # comment\r\n", L"socks5") == 23456);
    REQUIRE(ConfigPort("mixed-port: 0\nport: 12345\nsocks-port: 23456\n", L"http") == 12345);
    REQUIRE(ConfigPort("mixed-port: 0\nport: 12345\nsocks-port: 23456\n", L"socks5") == 23456);
    REQUIRE(!ConfigPort("port: 12345\n", L"socks5"));
    REQUIRE(!ConfigPort("socks-port: 23456\n", L"http"));
    REQUIRE(!ConfigPort("external-controller: 127.0.0.1:9090\nproxies:\n  - name: test\n    port: 443\n", L"http"));
    REQUIRE(!ConfigPort("mixed-port: 12345\nmixed-port: 23456\n", L"http"));
    for (const auto* invalid : {"65536", "-1", "true", "12abc", "[7890]", "&port 7890", "7890#bad"})
        REQUIRE(!ConfigPort(std::string("mixed-port: ") + invalid, L"http"));
    REQUIRE(!ConfigPort("mixed-port: 12345\n---\nmixed-port: 23456\n", L"http"));
    REQUIRE(ConfigPort("# comment\r\n\t\r\nport: \"12345\" # end", L"http") == 12345);
    REQUIRE(ConfigPort("\xef\xbb\xbf", L"http") == 0 && ConfigPort("", L"http") == 0);
    const std::string legacy = R"({"inbounds":[
        {"protocol":"socks","port":12345,"listen":"127.0.0.1","settings":{"auth":"noauth"}},
        {"protocol":"http","port":23456,"listen":"0.0.0.0"},
        {"protocol":"dokodemo-door","port":34567}],
        "outbounds":[{"protocol":"http","port":443}]})";
    REQUIRE(JsonPorts(legacy, L"http").For(false) == std::vector<unsigned>{23456});
    REQUIRE(JsonPorts(legacy, L"http").For(true) == std::vector<unsigned>{23456});
    REQUIRE(JsonPorts(legacy, L"socks5").For(false) == std::vector<unsigned>{12345});
    const std::string modernXray = R"({"inbounds":[{"protocol":"socks","port":12345,"settings":{"auth":"noauth"}}]})";
    REQUIRE(JsonPorts(modernXray, L"http").For(true) == std::vector<unsigned>{12345});
    REQUIRE(JsonPorts(modernXray, L"http").For(false).empty()); // V2Ray SOCKS is not assumed to accept HTTP.
    const std::string sing = R"({"inbounds":[{"type":"tun","listen_port":34567},
        {"type":"mixed","listen_port":23456,"listen":"127.0.0.1","users":[]}],
        "outbounds":[{"type":"http","server_port":443}]})";
    REQUIRE(JsonPorts("\xEF\xBB\xBF", L"http").For(false).empty());
    REQUIRE(JsonPorts(sing + '\0' + "ignored", L"http").For(false).empty());
    REQUIRE(JsonPorts(sing, L"http").For(false) == std::vector<unsigned>{23456});
    REQUIRE(JsonPorts(sing, L"socks5").For(false) == std::vector<unsigned>{23456});
    REQUIRE(JsonPorts("\xEF\xBB\xBF" + sing, L"socks5").For(false) == std::vector<unsigned>{23456});
    for (const auto* invalid : {"0", "65536", "-1", "12.5", "true", "null", "\"1000-2000\""})
        REQUIRE(JsonPorts(std::string(R"({"inbounds":[{"protocol":"http","port":)") + invalid + "}]}", L"http").For(false).empty());
    for (const auto* unsafe : {
        R"({"protocol":"socks","port":12345,"settings":{"auth":"password"}})",
        R"({"protocol":"http","port":12345,"settings":{"accounts":[{"user":"example"}]}})",
        R"({"type":"mixed","listen_port":12345,"users":[{"username":"example"}]})",
        R"({"type":"http","listen_port":12345,"tls":{"enabled":true}})",
        R"({"protocol":"http","port":12345,"streamSettings":{"security":"tls"}})",
        R"({"protocol":"http","port":12345,"listen":"192.0.2.1"})",
        R"({"protocol":"http","port":12345,"listen":"::1"})",
        R"({"protocol":"http","port":12345,"listen":false})"})
        REQUIRE(JsonPorts(std::string("{\"inbounds\":[") + unsafe + "]}", L"http").For(true).empty());
    REQUIRE(JsonPorts(R"({"outbounds":[{"protocol":"http","port":443}]})", L"http").For(false).empty());
    REQUIRE(JsonPorts(R"({"inbounds":[{"protocol":"http","port":12345}]})" "trailing", L"http").For(false).empty());
    REQUIRE(JsonPorts("{broken", L"http").For(false).empty());
    REQUIRE(JsonPorts(std::string(4 * 1024 * 1024 + 1, ' '), L"http").For(false).empty());
    std::string boundary = "{\"inbounds\":[";
    for (int i = 0; i < 255; ++i) boundary += "{\"type\":\"tun\"},";
    boundary += "{\"protocol\":\"http\",\"port\":12345}]}";
    REQUIRE(JsonPorts(boundary, L"http").For(false) == std::vector<unsigned>{12345});
    boundary.insert(boundary.size() - 2, ",{\"type\":\"tun\"}");
    REQUIRE(JsonPorts(boundary, L"http").For(false).empty());
    REQUIRE(V2rayDirectory(L"C:\\Example\\v2rayN\\bin\\xray\\xray.exe") == L"C:\\Example\\v2rayN");
    REQUIRE(V2rayDirectory(L"C:\\示例 路径\\v2rayN\\v2ray.exe") == L"C:\\示例 路径\\v2rayN");
    REQUIRE(V2rayDirectory(L"C:\\Example\\v2rayN\\bin\\sing-box.exe") == L"C:\\Example\\v2rayN");
    REQUIRE(UnderDirectory(L"C:\\CFW\\resources\\clash.exe", L"c:\\cfw"));
    REQUIRE(!UnderDirectory(L"C:\\CFW-other\\clash.exe", L"C:\\CFW"));
    REQUIRE(!UnderDirectory(L"C:\\CFW\\clash.exe", L""));
    REQUIRE(SystemHttpPort(L"127.0.0.1:12345") == 12345);
    REQUIRE(SystemHttpPort(L"http=localhost:12345;https=127.0.0.1:23456") == 12345);
    REQUIRE(SystemHttpPort(L";; https=localhost:23456;  http= LOCALHOST:12345  ;;") == 12345);
    REQUIRE(!SystemHttpPort(L"http= ;socks=localhost:23456; http=localhost:12345"));
    REQUIRE(!SystemHttpPort(L"https=127.0.0.1:23456;socks=127.0.0.1:34567"));
    REQUIRE(!SystemHttpPort(L"http=127.0.0.1:12345;http=127.0.0.1:23456"));
    REQUIRE(!SystemHttpPort(L"proxy.example.com:12345") && !SystemHttpPort(L"127.0.0.1:65536"));
    REQUIRE(!SystemHttpPort(L"http://127.0.0.1:12345") && !SystemHttpPort(L"127.0.0.1:12345;localhost:23456"));
    const std::vector<Listener> listeners = {{12345, 42}, {23456, 43}};
    const std::vector<DWORD> owners = {42}, none;
    REQUIRE(Listening(12345, listeners, &owners) && !Listening(23456, listeners, &owners));
    REQUIRE(!Listening(12345, listeners, &none) && !Listening(34567, listeners));
    FakeDiscovery cfw;
    cfw.processes[L"clash-win64.exe"] = {42};
    cfw.files[L"C:\\Example\\.config\\clash\\config.yaml"] = "port: 12345\nsocks-port: 23456\n";
    std::vector<Candidate> found;
    DiscoverCfw(found, L"http", listeners, cfw);
    REQUIRE(Select(found).port == L"12345");
    found.clear(); DiscoverCfw(found, L"socks5", listeners, cfw);
    REQUIRE(found.empty()); // The configured SOCKS port belongs to another process.
    cfw.files.clear();
    cfw.processes[L"Clash for Windows.exe"] = {1};
    cfw.images[1] = L"C:\\便携 CFW\\Clash for Windows.exe";
    cfw.images[42] = L"C:\\便携 CFW\\resources\\static\\files\\clash-win64.exe";
    cfw.files[L"C:\\便携 CFW\\data\\config.yaml"] = "mixed-port: 12345\n";
    DiscoverCfw(found, L"socks5", listeners, cfw);
    REQUIRE(Select(found).port == L"12345");
    cfw.images[42] = L"C:\\便携 CFW-other\\clash-win64.exe";
    found.clear(); DiscoverCfw(found, L"socks5", listeners, cfw);
    REQUIRE(found.empty());
    FakeDiscovery v2;
    v2.processes[L"xray.exe"] = {42};
    v2.images[42] = L"C:\\示例 v2rayN\\bin\\xray\\xray.exe";
    v2.files[L"C:\\示例 v2rayN\\v2rayN.exe"] = "";
    v2.files[L"C:\\示例 v2rayN\\binConfigs\\config.json"] = modernXray;
    DiscoverV2rayN(found, L"http", listeners, v2);
    REQUIRE(Select(found).port == L"12345");
    v2.files[L"C:\\示例 v2rayN\\binConfigs\\config.json"] = "broken";
    v2.files[L"C:\\示例 v2rayN\\config.json"] = modernXray;
    found.clear(); DiscoverV2rayN(found, L"http", listeners, v2);
    REQUIRE(found.empty()); // Never fall back to old data when the current file is unreadable.
    v2.files.erase(L"C:\\示例 v2rayN\\binConfigs\\config.json");
    v2.images[42] = L"C:\\示例 v2rayN\\xray.exe";
    DiscoverV2rayN(found, L"socks5", listeners, v2);
    REQUIRE(Select(found).port == L"12345");
    v2.files.erase(L"C:\\示例 v2rayN\\v2rayN.exe");
    found.clear(); DiscoverV2rayN(found, L"socks5", listeners, v2);
    REQUIRE(found.empty()); // Standalone Xray is not assumed to be a v2rayN install.
    v2.images[42] = L"C:\\Example\\Local\\v2rayN\\bin\\xray\\xray.exe";
    v2.processes[L"v2rayN.exe"] = {1};
    v2.files[L"C:\\Example\\Local\\v2rayN\\binConfigs\\config.json"] = modernXray;
    v2.configReads = 0;
    DiscoverV2rayN(found, L"http", listeners, v2);
    REQUIRE(Select(found).port == L"12345" && v2.configReads == 1);
    v2.processes[L"xray.exe"] = {42, 43};
    v2.images[43] = v2.images[42];
    v2.configReads = 0;
    found.clear(); DiscoverV2rayN(found, L"http", listeners, v2);
    REQUIRE(Select(found).port == L"12345" && v2.configReads == 1);
    v2.files[L"C:\\Example\\Local\\v2rayN\\binConfigs\\config.json"] =
        R"({"inbounds":[{"protocol":"http","port":23456}]})";
    found.clear(); DiscoverV2rayN(found, L"http", listeners, v2);
    REQUIRE(Select(found).port == L"23456" && v2.configReads == 2);
    v2.processes[L"xray.exe"] = {43};
    v2.images[42] = L"C:\\Example\\Local\\v2rayN\\bin\\v2ray\\v2ray.exe";
    v2.processes[L"v2ray.exe"] = {42};
    v2.files[L"C:\\Example\\Local\\v2rayN\\binConfigs\\config.json"] = modernXray;
    found.clear(); DiscoverV2rayN(found, L"http", listeners, v2);
    REQUIRE(found.empty() && v2.configReads == 3); // PID 42 owns 12345 but is not an Xray worker.
    v2.configReads = 0;
    DiscoverV2rayN(found, L"http", {{12345, 50}}, v2);
    REQUIRE(found.empty() && v2.configReads == 0);
    cfw.images[42] = L"C:\\便携 CFW\\resources\\static\\files\\clash-win64.exe";
    cfw.processes[L"Clash for Windows.exe"].push_back(2);
    cfw.images[2] = cfw.images[1];
    cfw.configReads = 0;
    DiscoverCfw(found, L"http", listeners, cfw);
    REQUIRE(found.size() == 1 && cfw.configReads == 2); // Profile and a single portable directory.
    cfw.configReads = 0;
    found.clear(); DiscoverCfw(found, L"http", {{12345, 50}}, cfw);
    REQUIRE(found.empty() && cfw.configReads == 0);
    FakeDiscovery roaming;
    roaming.processes[L"verge-mihomo.exe"] = {42};
    roaming.processes[L"FlClashCore.exe"] = {43};
    roaming.files[L"C:\\Example\\Local\\io.github.clash-verge-rev.clash-verge-rev\\clash-verge.yaml"] = "mixed-port: 12345\n";
    roaming.files[L"C:\\Example\\Local\\com.follow\\flclash\\config.yaml"] = "mixed-port: 23456\n";
    DiscoverRoaming(found, L"socks5", {{12345,42}}, roaming);
    REQUIRE(Select(found).source == L"Clash Verge Rev" && roaming.configReads == 1);
    found.clear(); DiscoverRoaming(found, L"http", {{23456,43}}, roaming);
    REQUIRE(Select(found).source == L"FlClash" && roaming.configReads == 3);
    found.clear(); DiscoverRoaming(found, L"http", listeners, roaming);
    REQUIRE(found.size() == 2 && Select(found).port.empty());
    REQUIRE(Select({}).port.empty());
    REQUIRE(Select({{12345, L"Clash Verge Rev"}, {12345, L"Windows"}}).port == L"12345");
    REQUIRE(Select({{12345, L"Clash Verge Rev"}, {12345, L"Windows"}}).source == L"Clash Verge Rev");
    REQUIRE(Select({{12345, L"A"}, {23456, L"B"}}).source.empty());
    REQUIRE(Select({{12345, L"Clash Verge Rev"}, {23456, L"FlClash"}}).port.empty());
    REQUIRE(Select({{12345, L"A"}, {23456, L"B"}}).message.find(L"多个") != std::wstring::npos);
    REQUIRE(DetectProxyPort(L"https", L"127.0.0.1").port.empty());
    REQUIRE(DetectProxyPort(L"http", L"proxy.example.com").port.empty());
    REQUIRE(DetectProxyPort(L"socks5", L"[::1]").port.empty());
    puts("Proxy detection tests passed (synthetic inputs, no user configuration accessed).");
    puts("PASS detection lifetime: one process snapshot, image lookup caching, fresh next request and unique config roots");
    return 0;
}
