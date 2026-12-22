// SPDX-License-Identifier: GPL-3.0-only
#include "TlsRoute.h"
#include "../extensions/chatroute/Endpoints.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <io.h>
#include <random>
#include <string>

using namespace tlsroute;
using namespace std::string_literals;
#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #expr); std::exit(1); } } while (0)

namespace {
std::string Field(const std::string& data, size_t width = 2) {
    std::string header(width, '\0');
    size_t n = data.size();
    while (width) { header[--width] = static_cast<char>(n & 255); n >>= 8; }
    CHECK(n == 0);
    return header + data;
}
std::string Name(const std::string& name) {
    return "\0\0"s + Field(Field("\0"s + Field(name)));
}
std::string Message(const std::string& extensions) {
    const auto body = "\x03\x03"s + std::string(32, '\0') + Field("", 1) +
        Field("\x13\x01"s) + Field("\0"s, 1) + Field(extensions);
    return "\x01"s + Field(body, 3);
}
std::string Record(const std::string& payload) {
    return "\x16\x03\x01"s + Field(payload);
}
Result Select(View input) {
    Hello hello;
    return hello.Feed(input);
}

std::string ConnectRequest(const Result& result) {
    if (result.state != State::Selected) return {};
    return "\x05\x01\x00\x03"s + Field(std::string(result.host), 1) + "\x01\xbb"s;
}

// The only non-test mode consumes one locally generated ClientHello on stdin.
// Emit only a fixed-target SOCKS5 CONNECT request. No socket, log or file I/O.
int Request() {
    if (_setmode(_fileno(stdin), _O_BINARY) < 0 || _setmode(_fileno(stdout), _O_BINARY) < 0) return 1;
    Hello hello;
    std::array<char, 2048> chunk{};
    for (;;) {
        const auto count = std::fread(chunk.data(), 1, chunk.size(), stdin);
        if (!count) return 2;
        const auto r = hello.Feed({chunk.data(), count});
        if (r.state == State::Reject) return 2;
        if (r.state == State::More) continue;
        const auto request = ConnectRequest(r);
        return std::fwrite(request.data(), 1, request.size(), stdout) == request.size() ? 0 : 1;
    }
}
}

#include "chatroute-loopback.h"
#include "chatroute-stress.h"

int main(int argc, char** argv) {
    if (argc == 3 && View(argv[1]) == "--soak") {
        const View arg(argv[2]);
        if (arg.empty() || arg.size()>6 || arg.find_first_not_of("0123456789")!=View::npos) return 2;
        const unsigned seconds=std::strtoul(argv[2],nullptr,10);
        return seconds && seconds<=604800 ? StressRelay(0,seconds) : 2;
    }
    if (argc == 2 && View(argv[1]) == "--stress") return StressRelay(64);
    if (argc == 2 && View(argv[1]) == "--bench-tcp") return StressRelay(0);
    if (argc == 2 && View(argv[1]) == "--bench-io") return StressRelay(0,0,true);
    if (argc == 2 && View(argv[1]) == "--loopback") return LoopbackTests();
    if (argc == 2 && View(argv[1]) == "--socks-request") return Request();
    if (argc != 1) return 2;
    const auto target = Name("CHATGPT.com");
    const auto message = Message("\x00\x17\x00\x00"s + target);
    const auto record = Record(message);
    CHECK(Select(record).host == "chatgpt.com");
    CHECK(ConnectRequest(Select(record)) == "\x05\x01\x00\x03\x0b" "chatgpt.com\x01\xbb"s);
    CHECK(ConnectRequest(Select("")).empty());
    CHECK(ConnectRequest(Select(Record(Message(Name("example.org"))))).empty());
    CHECK(Select(Record(Message(Name("ab.chatgpt.com")))).host == "ab.chatgpt.com");
    for (size_t i = 0; i < record.size(); ++i) {
        Hello h;
        CHECK(h.Feed(View(record).substr(0, i)).state == State::More);
        CHECK(h.Buffered() == (i > 5));
        CHECK(h.Feed(View(record).substr(i)).host == "chatgpt.com");
        CHECK(!h.Buffered());
    }
    for (size_t i = 1; i < message.size(); ++i) {
        Hello h;
        const auto split = Record(message.substr(0, i)) + Record(message.substr(i));
        for (const auto& c : split) h.Feed({&c, 1});
        CHECK(h.Feed({}).host == "chatgpt.com");
    }
    for (const auto& ext : {""s, Name(""), Name("chatgpt.com.example"), Name("x.chatgpt.com"),
        Name("chatgpt.com\0"s), Name("codex-cloud-backend.chatgpt.com"), target + target,
        target + "\xfe\x0d\x00\x00"s, "\xfe\x0d\x00\x00"s + target, target + "\0"s,
        "\0\0"s + Field(Field("\0"s + Field("chatgpt.com") + "\0"s + Field("ab.chatgpt.com")))})
        CHECK(Select(Record(Message(ext))).state == State::Reject);
    CHECK(Select(Record("")).state == State::Reject);
    CHECK(Select(Record(message + "x")).state == State::Reject);
    CHECK(Select("\x16\x03\x01\x40\x01"s).state == State::Reject);
    CHECK(Select(Record("\x01\xff\xff\xff"s)).state == State::Reject);
    CHECK(Select("\x17\x03\x03\x00\x01x"s).state == State::Reject);
    Hello over;
    for (size_t n = 0; n < MaxRecords; ++n) over.Feed(Record(message.substr(n, 1)));
    CHECK(over.Feed(record).state == State::Reject && !over.Buffered());
    const auto pad = MaxHello - Message(target).size() - 4;
    const auto big = Record(Message(target + "\x00\x15"s + Field(std::string(pad, '\0'))));
    CHECK(big.size() == MaxHello + 5 && Select(big).host == "chatgpt.com");
    CHECK(Select(big + "\x17\x03\x03\x00\x01x"s).host == "chatgpt.com");
    std::mt19937 rng(0x8301);
    for (int i = 0; i < 5000; ++i) {
        auto damaged = record;
        damaged[rng() % damaged.size()] ^= static_cast<char>(1u + rng() % 255u);
        const auto whole = Select(damaged);
        CHECK(whole.host.empty() || whole.host == "chatgpt.com");
        Hello streamed;
        for (const auto& c : damaged) streamed.Feed({&c, 1});
        CHECK(streamed.Feed({}).state == whole.state && streamed.Feed({}).host == whole.host);
    }
    std::printf("PASS TLS routing: split input, split records, invalid names, ECH, bounds, 5000 mutations. State %zu bytes.\n", sizeof(Hello));
    return 0;
}
