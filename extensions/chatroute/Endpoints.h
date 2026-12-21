// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "Relay.h"
#include <iphlpapi.h>
#include <vector>

namespace route::relay {
using Endpoint = SOCKADDR_INET;

inline Endpoint endpoint(ADDRESS_FAMILY family, const void* address, USHORT port) {
    Endpoint result{};
    result.si_family = family;
    if (family == AF_INET6) {
        memcpy(&result.Ipv6.sin6_addr, address, sizeof(IN6_ADDR));
        result.Ipv6.sin6_port = port;
    } else {
        memcpy(&result.Ipv4.sin_addr, address, sizeof(IN_ADDR));
        result.Ipv4.sin_port = port;
    }
    return result;
}
inline USHORT portOf(const Endpoint& ep) {
    return ep.si_family == AF_INET6 ? ep.Ipv6.sin6_port : ep.Ipv4.sin_port;
}
inline bool samePeer(const Endpoint& a, const Endpoint& b) {
    if (a.si_family != b.si_family || portOf(a) != portOf(b)) return false;
    if (a.si_family == AF_INET)
        return a.Ipv4.sin_addr.s_addr == b.Ipv4.sin_addr.s_addr;
    return a.si_family == AF_INET6 && a.Ipv6.sin6_scope_id == b.Ipv6.sin6_scope_id &&
        IN6_ADDR_EQUAL(&a.Ipv6.sin6_addr, &b.Ipv6.sin6_addr);
}
inline bool listenAt(Net& server, Endpoint& local) {
    if (local.si_family == AF_INET) return listenHere(server,local.Ipv4);
    if (local.si_family != AF_INET6) return false;
    server.s = socket(AF_INET6,SOCK_STREAM,IPPROTO_TCP);
    BOOL yes = TRUE;
    int len = sizeof(sockaddr_in6);
    auto addr = reinterpret_cast<sockaddr*>(&local.Ipv6);
    return server.s != INVALID_SOCKET &&
        !setsockopt(server,SOL_SOCKET,SO_EXCLUSIVEADDRUSE,reinterpret_cast<char*>(&yes),sizeof(yes)) &&
        !setsockopt(server,IPPROTO_IPV6,IPV6_V6ONLY,reinterpret_cast<char*>(&yes),sizeof(yes)) &&
        !bind(server,addr,len) && !getsockname(server,addr,&len) && !listen(server,2);
}
inline DWORD tcpOwner(const Endpoint& from, const Endpoint& to) {
    if (from.si_family != to.si_family || (from.si_family != AF_INET && from.si_family != AF_INET6)) return 0;
    thread_local std::vector<BYTE> rows(16384);
    for (int attempt=0; attempt<4; ++attempt) {
        DWORD size = static_cast<DWORD>(rows.size());
        auto rc = GetExtendedTcpTable(rows.data(), &size, FALSE, from.si_family,
                                      TCP_TABLE_OWNER_PID_CONNECTIONS, 0);
        if (rc == ERROR_INSUFFICIENT_BUFFER && size <= 16*1024*1024) {
            rows.resize(size+4096);
            continue;
        }
        if (rc != NO_ERROR) return 0;
        if (from.si_family == AF_INET6) {
            const auto table = reinterpret_cast<const MIB_TCP6TABLE_OWNER_PID*>(rows.data());
            for (DWORD k=0; k<table->dwNumEntries; ++k) {
                const auto& t = table->table[k];
                if (t.dwLocalPort == portOf(from) && t.dwRemotePort == portOf(to) &&
                    !t.dwLocalScopeId && !t.dwRemoteScopeId &&
                    !memcmp(t.ucLocalAddr, &from.Ipv6.sin6_addr, 16) &&
                    !memcmp(t.ucRemoteAddr, &to.Ipv6.sin6_addr, 16) &&
                    (t.dwState == MIB_TCP_STATE_SYN_SENT || t.dwState == MIB_TCP_STATE_ESTAB))
                    return t.dwOwningPid;
            }
        } else {
            const auto table = reinterpret_cast<const MIB_TCPTABLE_OWNER_PID*>(rows.data());
            for (DWORD k=0; k<table->dwNumEntries; ++k) {
                const auto& t = table->table[k];
                if (t.dwLocalAddr == from.Ipv4.sin_addr.s_addr && t.dwRemoteAddr == to.Ipv4.sin_addr.s_addr &&
                    t.dwLocalPort == portOf(from) && t.dwRemotePort == portOf(to) &&
                    (t.dwState == MIB_TCP_STATE_SYN_SENT || t.dwState == MIB_TCP_STATE_ESTAB))
                    return t.dwOwningPid;
            }
        }
        break;
    }
    return 0;
}
} // namespace route::relay
