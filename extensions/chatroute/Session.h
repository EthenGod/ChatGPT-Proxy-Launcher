// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <windows.h>

namespace route {
// One set per verified target. No endpoint, payload, or account information.
struct Counts {
    volatile LONG ipv4, ipv6, accepted, rejected, upstream, response, skipped;
};
inline void Count(volatile LONG& n) { InterlockedIncrement(&n); }
struct RtcCounts {
    volatile LONG selected, associated, sent, received, failed;
};
// Shared only inside the user's Windows session. No paths, credentials,
// command lines or protocol tokens cross the elevation boundary.
struct Session {
    DWORD owner, port;
    ULONGLONG created, deadline;
    LONG64 nonce;
    volatile LONG stop, state, worker;
    alignas(8) volatile LONG64 heartbeat;
    Counts targets[2];
    DWORD rtcPort;
    RtcCounts rtc[2];
    DWORD quicPort;
    RtcCounts quic[2];
};
enum State : LONG { Starting, Online, Closing, DriverFailed, LibraryFailed, HostLost };
inline bool Stopped(Session& s) { return InterlockedCompareExchange(&s.stop,0,0)!=0; }
inline void Set(Session& s, State state) { InterlockedExchange(&s.state,state); }
inline void Pulse(Session& s) { InterlockedExchange64(&s.heartbeat,GetTickCount64()); }
int Serve(Session& session, HANDLE owner, USHORT port);
bool LibraryAvailable();
}
