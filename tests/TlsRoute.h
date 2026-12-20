// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <array>
#include <memory>
#include <new>
#include <string_view>

// Experiment only. The caller must establish process ownership and TCP/443
// before using this selector. No network I/O, shared DNS cache or TLS secrets.
namespace tlsroute {
using View = std::string_view;
constexpr size_t MaxHello = 16384;
constexpr size_t MaxRecords = 8;
constexpr View Targets[] = {"chatgpt.com", "ab.chatgpt.com"};

enum class State { More, Reject, Selected };
struct Result {
    State state;
    View host{}; // Always points to a constant above.
};

namespace detail {
struct Cursor {
    View rest;
    bool skip(size_t n) noexcept {
        if (n > rest.size()) return false;
        rest.remove_prefix(n);
        return true;
    }
    bool number(size_t width, size_t& value) noexcept {
        if (width > rest.size()) return false;
        value = 0;
        for (size_t i = 0; i < width; ++i)
            value = value * 256 + static_cast<unsigned char>(rest[i]);
        return skip(width);
    }
    bool field(size_t width, View& value) noexcept {
        size_t length;
        if (!number(width, length) || length > rest.size()) return false;
        value = rest.substr(0, length);
        return skip(length);
    }
};

inline View AllowedName(View name) noexcept {
    for (const auto target : Targets) {
        if (name.size() != target.size()) continue;
        size_t i = 0;
        for (; i < name.size(); ++i) {
            char c = name[i];
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
            if (c != target[i]) break;
        }
        if (i == name.size()) return target;
    }
    return {};
}

// Read the complete extension list, even if SNI is first. Reject ambiguous
// names and encrypted ClientHello (including potential GREASE placeholders).
inline View ServerName(View body) noexcept {
    Cursor c{body};
    View session, suites, compression, extensions;
    if (!c.skip(34) || !c.field(1, session) || session.size() > 32 ||
        !c.field(2, suites) || suites.empty() || suites.size() % 2 ||
        !c.field(1, compression) || compression.empty() ||
        !c.field(2, extensions) || !c.rest.empty()) return {};
    Cursor list{extensions};
    View host;
    while (!list.rest.empty()) {
        size_t type;
        View data;
        if (!list.number(2, type) || !list.field(2, data) || type == 0xfe0d) return {};
        if (type != 0) continue;
        Cursor sni{data};
        View names, name;
        if (!host.empty() || !sni.field(2, names) || !sni.rest.empty()) return {};
        Cursor entry{names};
        size_t kind;
        if (!entry.number(1, kind) || kind != 0 || !entry.field(2, name) || !entry.rest.empty()) return {};
        host = AllowedName(name);
        if (host.empty()) return {};
    }
    return host;
}

inline Result Inspect(View payload) noexcept {
    if (payload.size() < 4) return {State::More};
    Cursor message{payload};
    size_t type, length;
    if (!message.number(1, type) || type != 1 || !message.number(3, length) ||
        length > MaxHello - 4 || length < message.rest.size()) return {State::Reject};
    if (length != message.rest.size()) return {State::More};
    const auto host = ServerName(message.rest);
    return {host.empty() ? State::Reject : State::Selected, host};
}
} // namespace detail

// Feed successive chunks of the first flight into one instance per connection.
// Retain the original bytes separately for TLS. More is bounded by size and record count;
// the caller must also impose a time limit and reject incomplete input at EOF.
class Hello {
    std::unique_ptr<char[]> fragments;
    size_t used = 0, records = 0, remaining = 0;
    std::array<char, 5> header;
    size_t headerUsed = 0;
    Result result{State::More};
    Result Finish(Result r) noexcept {
        fragments.reset();
        return result = r;
    }
public:
    Hello() = default;
    Hello(const Hello&) = delete;
    Hello& operator=(const Hello&) = delete;
    bool Buffered() const noexcept { return fragments != nullptr; }

    Result Feed(View input) noexcept {
        while (result.state == State::More && !input.empty()) {
            if (!remaining) {
                const auto n = input.copy(header.data() + headerUsed, header.size() - headerUsed);
                input.remove_prefix(n);
                headerUsed += n;
                if (headerUsed != header.size()) return result;
                headerUsed = 0;
                detail::Cursor record{View(header.data(), header.size())};
                size_t type, version;
                if (!record.number(1, type) || type != 22 || !record.number(2, version) ||
                    version < 0x0301 || version > 0x0303 || !record.number(2, remaining) ||
                    !remaining || remaining > MaxHello - used || ++records > MaxRecords)
                    return Finish({State::Reject});
            }
            if (!fragments) {
                if (input.size() >= remaining) {
                    const auto r = detail::Inspect(input.substr(0, remaining));
                    if (r.state != State::More) return Finish(r);
                }
                if (input.empty()) return result;
                fragments.reset(new (std::nothrow) char[MaxHello]);
                if (!fragments) return Finish({State::Reject});
            }
            const auto n = input.copy(fragments.get() + used, remaining);
            used += n;
            input.remove_prefix(n);
            remaining -= n;
            if (remaining) return result;
            const auto r = detail::Inspect({fragments.get(), used});
            if (r.state != State::More) return Finish(r);
            if (records == MaxRecords || used == MaxHello) return Finish({State::Reject});
        }
        return result;
    }
};
} // namespace tlsroute
