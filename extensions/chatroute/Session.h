// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <windows.h>

namespace route {
// Shared only inside the user's Windows session. No paths, credentials,
// command lines or protocol tokens cross the elevation boundary.
struct Session {
    DWORD owner, port;
    ULONGLONG created, deadline;
    LONG64 nonce;
    volatile LONG stop, state, worker;
    alignas(8) volatile LONG64 heartbeat;
};
enum State : LONG { Starting, Online, Closing, DriverFailed, LibraryFailed, HostLost };
inline bool Stopped(Session& s) { return InterlockedCompareExchange(&s.stop,0,0)!=0; }
inline void Set(Session& s, State state) { InterlockedExchange(&s.state,state); }
inline void Pulse(Session& s) { InterlockedExchange64(&s.heartbeat,GetTickCount64()); }
int Serve(Session& session, HANDLE owner, USHORT port);
bool LibraryAvailable();
}
