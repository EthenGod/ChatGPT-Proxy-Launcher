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
// UDP has no remote tuple in the Windows table. Refuse shared ports, even
// with a wildcard binding. Look up every send and reply to catch port reuse.
inline DWORD udpOwner(const Endpoint& local) {
    thread_local std::vector<BYTE> rows(8192);
    DWORD owner=0;
    for (const auto family : {AF_INET,AF_INET6}) {
        if (local.si_family==AF_INET6 && family==AF_INET) continue;
        DWORD n=static_cast<DWORD>(rows.size());
        auto rc=GetExtendedUdpTable(rows.data(),&n,FALSE,family,UDP_TABLE_OWNER_PID,0);
        if (rc==ERROR_INSUFFICIENT_BUFFER && n<=1024*1024) {
            rows.resize(n+4096);
            n=static_cast<DWORD>(rows.size());
            rc=GetExtendedUdpTable(rows.data(),&n,FALSE,family,UDP_TABLE_OWNER_PID,0);
        }
        if (rc!=NO_ERROR) return 0;
        if (family==AF_INET) {
            auto t=reinterpret_cast<const MIB_UDPTABLE_OWNER_PID*>(rows.data());
            for (DWORD i=0;i<t->dwNumEntries;++i) {
                const auto& row=t->table[i];
                if (row.dwLocalPort!=portOf(local) ||
                    (row.dwLocalAddr && row.dwLocalAddr!=local.Ipv4.sin_addr.s_addr)) continue;
                if (owner || !row.dwOwningPid) return 0;
                owner=row.dwOwningPid;
            }
        } else {
            auto t=reinterpret_cast<const MIB_UDP6TABLE_OWNER_PID*>(rows.data());
            for (DWORD i=0;i<t->dwNumEntries;++i) {
                const auto& row=t->table[i];
                if (row.dwLocalPort!=portOf(local)) continue;
                // A dual-stack wildcard can overlap IPv4, including on
                // systems where the v4 entry is not listed separately.
                if (local.si_family==AF_INET) return 0;
                const IN6_ADDR any{};
                if (memcmp(row.ucLocalAddr,&any,16) && memcmp(row.ucLocalAddr,&local.Ipv6.sin6_addr,16)) continue;
                if (owner || !row.dwOwningPid || row.dwLocalScopeId) return 0;
                owner=row.dwOwningPid;
            }
        }
    }
    return owner;
}
} // namespace route::relay
