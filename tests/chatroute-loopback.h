// SPDX-License-Identifier: GPL-3.0-only
// Only synthetic TLS bytes and loopback IPv4. No driver, process inspection or elevation.
namespace {
using namespace route::relay;
void ExpectBytes(SOCKET socket, const std::string& expected) {
    std::string bytes(expected.size(), '\0');
    CHECK(transfer(socket, bytes.data(), static_cast<int>(bytes.size()), false));
    CHECK(bytes == expected);
}
void SendBytes(SOCKET socket, std::string bytes) {
    CHECK(transfer(socket, bytes.data(), static_cast<int>(bytes.size()), true));
}
void LoopbackCase(const std::string& host, bool deny) {
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    Net local, proxy;
    CHECK(listenHere(local, address));
    Net app(socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
    CHECK(timeout(app) && !connect(app, reinterpret_cast<sockaddr*>(&address), sizeof(address)));
    Net client(accept(local, nullptr, nullptr));
    CHECK(client.s != INVALID_SOCKET);
    address.sin_port = 0;
    CHECK(listenHere(proxy, address));
    proxyPort = address.sin_port;
    const auto hello = Record(Message(Name(host)));
    std::thread worker([&] { forwardTls(client); shutdown(client, SD_BOTH); });
    SendBytes(app, hello);
    WSAPOLLFD fd{proxy, POLLRDNORM, 0};
    if (host == "other.invalid") {
        worker.join();
        CHECK(WSAPoll(&fd, 1, 50) == 0);
        return;
    }
    CHECK(WSAPoll(&fd, 1, 3000) == 1);
    Net upstream(accept(proxy, nullptr, nullptr));
    CHECK(timeout(upstream));
    ExpectBytes(upstream, "\5\1\0"s);
    SendBytes(upstream, "\5\0"s);
    ExpectBytes(upstream, "\5\1\0\3"s + Field(host, 1) + "\x01\xbb"s);
    if (deny) {
        SendBytes(upstream, "\5\5\0\1"s);
        worker.join();
        char byte;
        CHECK(recv(upstream, &byte, 1, 0) == 0);
        return;
    }
    SendBytes(upstream, "\5\0\0\1\x7f\0\0\1\0\1"s);
    ExpectBytes(upstream, hello);
    SendBytes(upstream, "response\0"s);
    ExpectBytes(app, "response\0"s);
    SendBytes(app, "request\0"s);
    ExpectBytes(upstream, "request\0"s);
    shutdown(app, SD_SEND);
    worker.join();
}
int LoopbackTests() {
    WSADATA data{};
    CHECK(!WSAStartup(MAKEWORD(2, 2), &data));
    LoopbackCase("chatgpt.com", false);
    LoopbackCase("ab.chatgpt.com", false);
    LoopbackCase("chatgpt.com", true);
    LoopbackCase("other.invalid", false);
    WSACleanup();
    puts("PASS ChatRoute loopback: SOCKS5 domains, unchanged hello, duplex relay, refusal and unknown SNI.");
    return 0;
}
}
