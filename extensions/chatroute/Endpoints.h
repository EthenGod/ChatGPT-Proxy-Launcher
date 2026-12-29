// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "Relay.h"
#include <iphlpapi.h>
#include <memory>
#include <mutex>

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
// Each worker owns its scratch space. A table can grow between Windows
// calls. Never copy stale rows, cache PIDs or retain a one-off peak forever.
struct OwnerRows {
    const DWORD floor,limit;
    DWORD capacity=0, small=0, hint=0;
    std::unique_ptr<BYTE[]> data;
    OwnerRows(DWORD initial,DWORD maximum):floor(initial),limit(maximum){}
    // A shared caller can destroy the retired storage after unlocking.
    std::unique_ptr<BYTE[]> releasePeak(DWORD keep) {
        if(capacity>keep) {
            // Remember only the allocation size. The next burst can usually
            // query once, without retaining this whole table during idle.
            hint=small ? 0 : capacity;
            capacity=small=0;
            return std::move(data);
        }
        return {};
    }
    static BYTE* allocate(DWORD bytes) { return new(std::nothrow) BYTE[bytes]; }
    template<class Query,class Alloc=decltype(&allocate)>
    bool read(DWORD stride,Query query,Alloc alloc=allocate) {
        if(!stride || floor<sizeof(DWORD) || floor>limit)return false;
        DWORD next=capacity && small<32 ? capacity : std::max(floor,hint);
        hint=0;
        for(int i=0;i<4;++i) {
            if(next!=capacity) {
                // A growth retry has no usable rows. Free the undersized
                // table first, but keep a working table on a failed shrink.
                if(next>capacity && capacity) {
                    data.reset();
                    capacity=small=0;
                }
                if(auto replacement=alloc(next)) {
                    data.reset(replacement);
                    capacity=next;
                } else if(!capacity && next>floor && !i) {
                    next=floor;
                    continue;
                } else if(next>capacity)return false;
                small=0;
            }
            DWORD size=capacity;
            // A successful query must actually replace the previous count.
            memset(data.get(),0xff,sizeof(DWORD));
            const auto rc=query(data.get(),&size);
            if(rc==NO_ERROR) {
                // All four Windows tables start with dwNumEntries. The size
                // argument alone need not reflect actual use on success.
                DWORD count;
                memcpy(&count,data.get(),sizeof(count));
                if(count>(capacity-sizeof(count))/stride)return false;
                small=capacity>floor*4 && count*stride<capacity/4 ? small+1 : 0;
                return true;
            }
            if(rc!=ERROR_INSUFFICIENT_BUFFER || size<=capacity || size>limit)return false;
            next=size+std::min<DWORD>(limit-size,4096);
        }
        return false;
    }
};
// The dispatcher may screen SYNs already returned by ONE receive together.
// Keep the two families separate when Windows interleaves their connections.
// Neither snapshot authorizes a redirect or survives the next receive.
struct TcpOwners {
    static constexpr DWORD limit=16*1024*1024,keep=512*1024;
    struct Snapshot {
        OwnerRows rows{16384,limit};
        bool fresh=false;
    } v4,v6;
    void invalidate() { v4.fresh=v6.fresh=false; }
    void beforeReceive() {
        // Do not let a large, unused family evict the active one every batch.
        const bool prefer6=v6.fresh && (!v4.fresh || v6.rows.capacity>v4.rows.capacity);
        auto& first=prefer6 ? v6.rows : v4.rows;
        auto& second=prefer6 ? v4.rows : v6.rows;
        first.releasePeak(keep);
        second.releasePeak(keep-first.capacity);
        invalidate();
    }
    template<class Query=decltype(&GetExtendedTcpTable)>
    DWORD lookup(const Endpoint& from,const Endpoint& to,Query query=GetExtendedTcpTable) {
        if(from.si_family!=to.si_family || (from.si_family!=AF_INET && from.si_family!=AF_INET6))return 0;
        const bool ipv6=from.si_family==AF_INET6;
        auto& table=ipv6 ? v6 : v4;
        if(!table.fresh) {
            const auto stride=ipv6 ? sizeof(MIB_TCP6ROW_OWNER_PID) : sizeof(MIB_TCPROW_OWNER_PID);
            // Preserve one shared memory budget, even for two large tables.
            auto allocate=[&](DWORD bytes) {
                auto& other=ipv6 ? v4 : v6;
                // A shrink keeps the old allocation until its replacement succeeds.
                if(table.rows.capacity>limit-bytes)return static_cast<BYTE*>(nullptr);
                if(other.rows.capacity>limit-bytes-table.rows.capacity) {
                    other.fresh=false;
                    other.rows.releasePeak(0);
                }
                return OwnerRows::allocate(bytes);
            };
            if(!table.rows.read(static_cast<DWORD>(stride),[&](BYTE* data,DWORD* size){
                return query(data,size,FALSE,from.si_family,TCP_TABLE_OWNER_PID_CONNECTIONS,0);
            },allocate)) {
                invalidate();
                return 0;
            }
            table.fresh=true;
        }
        return find(table.rows,from,to);
    }
    template<class Query=decltype(&GetExtendedTcpTable)>
    bool confirm(const Endpoint& from,const Endpoint& to,DWORD pid,Query query=GetExtendedTcpTable) {
        (from.si_family==AF_INET6 ? v6 : v4).fresh=false;
        const bool match=pid && lookup(from,to,query)==pid;
        // This newer table can screen the next SYN in this batch. Each
        // redirect still needs a separate refresh immediately beforehand.
        if(!match)invalidate();
        return match;
    }
private:
    static DWORD find(const OwnerRows& rows,const Endpoint& from,const Endpoint& to);
};
inline DWORD TcpOwners::find(const OwnerRows& rows,const Endpoint& from,const Endpoint& to) {
    if (from.si_family == AF_INET6) {
        const auto table = reinterpret_cast<const MIB_TCP6TABLE_OWNER_PID*>(rows.data.get());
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
        const auto table = reinterpret_cast<const MIB_TCPTABLE_OWNER_PID*>(rows.data.get());
        for (DWORD k=0; k<table->dwNumEntries; ++k) {
            const auto& t = table->table[k];
            if (t.dwLocalAddr == from.Ipv4.sin_addr.s_addr && t.dwRemoteAddr == to.Ipv4.sin_addr.s_addr &&
                t.dwLocalPort == portOf(from) && t.dwRemotePort == portOf(to) &&
                (t.dwState == MIB_TCP_STATE_SYN_SENT || t.dwState == MIB_TCP_STATE_ESTAB))
                return t.dwOwningPid;
        }
    }
    return 0;
}
// UDP has no remote tuple in the Windows table. Refuse shared ports, even
// with a wildcard binding. Look up every send and reply to catch port reuse.
inline constexpr DWORD udpOwnerFloor=8192,udpOwnerLimit=1024*1024;
inline DWORD findUdpOwner(const Endpoint& local,OwnerRows& rows) {
    if((local.si_family!=AF_INET && local.si_family!=AF_INET6) || !portOf(local))return 0;
    DWORD owner=0;
    const bool v4=local.si_family==AF_INET;
    const auto stride=v4 ? sizeof(MIB_UDPROW_OWNER_PID) : sizeof(MIB_UDP6ROW_OWNER_PID);
    if(!rows.read(static_cast<DWORD>(stride),[&](BYTE* data,DWORD* size){
        return GetExtendedUdpTable(data,size,FALSE,local.si_family,UDP_TABLE_OWNER_PID,0);
    }))return 0;
    if(v4) {
        const auto t=reinterpret_cast<const MIB_UDPTABLE_OWNER_PID*>(rows.data.get());
        for (DWORD i=0;i<t->dwNumEntries;++i) {
            const auto& row=t->table[i];
            if (row.dwLocalPort!=portOf(local) ||
                (row.dwLocalAddr && row.dwLocalAddr!=local.Ipv4.sin_addr.s_addr)) continue;
            if (owner || !row.dwOwningPid) return 0;
            owner=row.dwOwningPid;
        }
        // No IPv4 owner can be recovered from the IPv6 table. If an owner
        // exists, any IPv6 binding on the port vetoes it, regardless of PID.
        if(!owner || !rows.read(sizeof(MIB_UDP6ROW),[](BYTE* data,DWORD* size){
            return GetUdp6Table(reinterpret_cast<PMIB_UDP6TABLE>(data),size,FALSE);
        }))return 0;
        const auto other=reinterpret_cast<const MIB_UDP6TABLE*>(rows.data.get());
        for(DWORD i=0;i<other->dwNumEntries;++i)
            if(other->table[i].dwLocalPort==portOf(local))return 0;
    } else {
        const auto t=reinterpret_cast<const MIB_UDP6TABLE_OWNER_PID*>(rows.data.get());
        for (DWORD i=0;i<t->dwNumEntries;++i) {
            const auto& row=t->table[i];
            if (row.dwLocalPort!=portOf(local)) continue;
            const IN6_ADDR any{};
            if (memcmp(row.ucLocalAddr,&any,16) && memcmp(row.ucLocalAddr,&local.Ipv6.sin6_addr,16)) continue;
            if (owner || !row.dwOwningPid || row.dwLocalScopeId) return 0;
            owner=row.dwOwningPid;
        }
    }
    return owner;
}
// Keep storage local to one flow or dispatcher. Never cache an owner.
struct UdpOwnerRows final : OwnerRows {
    static constexpr DWORD keep=64*1024;
    DWORD trimMs=4000;
    UdpOwnerRows():OwnerRows(udpOwnerFloor,udpOwnerLimit){}
    template<class Query=decltype(&findUdpOwner)>
    DWORD lookup(const Endpoint& local,Query query=findUdpOwner) {
        const auto owner=query(local,*this);
        // A successful IPv4 lookup read two tables. One small read means
        // only the IPv6 veto table was small. Keep the IPv4 allocation hint.
        if(owner && local.si_family==AF_INET && small==1)small=0;
        return owner;
    }
    DWORD flowWait(DWORD left) const noexcept {
        return capacity>keep ? std::min(left,trimMs) : left;
    }
    void trimFlow() noexcept {
        releasePeak(keep);
        // If traffic returns, avoid reallocating on every short keepalive.
        trimMs=32000;
    }
};
// Only the dispatcher calls lookup. Unlike a flow it may block indefinitely
// after the last UDP request. Reuse the worker's existing heartbeat for peaks.
struct MonitorUdpOwners {
    static constexpr unsigned grace=4;
    UdpOwnerRows rows;
    std::mutex gate;
    std::atomic<unsigned> remaining{0};
    template<class Query=decltype(&findUdpOwner)>
    DWORD lookup(const Endpoint& local,Query query=findUdpOwner) {
        // Zero gives the dispatcher exclusive access. Publish a large table
        // only after use. A heartbeat must recheck under the lock.
        std::unique_lock lock(gate,std::defer_lock);
        if(remaining.load(std::memory_order_acquire))lock.lock();
        const auto owner=rows.lookup(local,query);
        remaining.store(rows.capacity>rows.keep ? grace : 0,std::memory_order_release);
        return owner;
    }
    void pulse() noexcept {
        if(!remaining.load(std::memory_order_acquire))return;
        std::unique_ptr<BYTE[]> retired;
        std::unique_lock lock(gate,std::try_to_lock);
        if(!lock)return;
        const auto left=remaining.load(std::memory_order_acquire);
        if(!left)return;
        if(left==1)retired=rows.releasePeak(rows.keep);
        remaining.store(left-1,std::memory_order_release);
    }
};
} // namespace route::relay
