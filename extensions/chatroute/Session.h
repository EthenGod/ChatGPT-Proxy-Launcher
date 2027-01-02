// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <windows.h>
#include "../../src/AutomationIO.h"

namespace route {
inline bool SameUser(HANDLE process) {
    automation::Handle theirs, ours;
    if (!OpenProcessToken(process,TOKEN_QUERY,&theirs.value) ||
        !OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&ours.value)) return false;
    alignas(void*) BYTE a[sizeof(TOKEN_USER)+SECURITY_MAX_SID_SIZE]{}, b[sizeof(a)]{};
    DWORD n;
    return GetTokenInformation(theirs.value,TokenUser,a,sizeof(a),&n) &&
           GetTokenInformation(ours.value,TokenUser,b,sizeof(b),&n) &&
           EqualSid(reinterpret_cast<TOKEN_USER*>(a)->User.Sid,reinterpret_cast<TOKEN_USER*>(b)->User.Sid);
}
inline bool InSession(DWORD pid) {
    DWORD a,b;
    return ProcessIdToSessionId(pid,&a) && ProcessIdToSessionId(GetCurrentProcessId(),&b) && a==b;
}
// One set per verified target. No endpoint, payload, or account information.
struct Counts {
    volatile LONG ipv4, ipv6, accepted, rejected, upstream, response, skipped;
};
// The controller and relay have separate mappings. Use Win32 interlocked
// operations on the existing aligned fields without changing the wire layout.
inline LONG ReadShared(volatile LONG& n) {
    return InterlockedCompareExchange(&n,0,0);
}
// Preserve the existing session layout. Never print a negative total on a
// long-running, high-rate stream.
inline void Count(volatile LONG& n) {
    LONG old=ReadShared(n);
    while(old<LONG_MAX) {
        const LONG seen=InterlockedCompareExchange(&n,old+1,old);
        if(seen==old)return;
        old=seen;
    }
}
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
    char udpPolicy[70]; // Mode and opaque selector only. No configuration bytes.
};
enum State : LONG { Starting, Online, Closing, DriverFailed, LibraryFailed };
inline bool Stopped(Session& s) { return ReadShared(s.stop)!=0; }
inline void Set(Session& s, State state) { InterlockedExchange(&s.state,state); }
// Do not mistake a sleeping machine for a hung worker after resume.
inline ULONGLONG ActiveMillis() {
    ULONGLONG ticks{};
    return QueryUnbiasedInterruptTime(&ticks) ? ticks/10000 : GetTickCount64();
}
// Sleep is excluded from ActiveMillis. Never extend a heartbeat when the
// timestamp is invalid, and never poll faster just because a deadline passed.
constexpr DWORD HeartbeatRemaining(LONG64 beat,ULONGLONG now) noexcept {
    constexpr DWORD lifetime=2500;
    if (beat<=0 || static_cast<ULONGLONG>(beat)>now) return 0;
    const auto age=now-static_cast<ULONGLONG>(beat);
    return age>=lifetime ? 0 : lifetime-static_cast<DWORD>(age);
}
inline void Pulse(Session& s) { InterlockedExchange64(&s.heartbeat,ActiveMillis()); }
inline DWORD HealthWindow(Session& s) {
    if (Stopped(s) || ReadShared(s.state)!=Online) return 0;
    const auto beat=InterlockedCompareExchange64(&s.heartbeat,0,0);
    return HeartbeatRemaining(beat,ActiveMillis());
}
// The last heartbeat can outlive a process that exited during a proxy probe.
// Use the original process handle so a recycled PID cannot confirm readiness.
inline bool LiveSession(Session& s,HANDLE process) {
    return HealthWindow(s) && WaitForSingleObject(process,0)==WAIT_TIMEOUT;
}
// Local handles only. Keep the shared layout and the stop flag compatible.
struct Signals {
    automation::Handle ready, stop;
    bool SignalReady() {
        const bool ok=ready && SetEvent(ready.value);
        ready.Reset();
        return ok;
    }
    bool wait(HANDLE owner,HANDLE monitor=nullptr) const {
        const HANDLE events[]={owner,stop.value,monitor};
        return WaitForMultipleObjects(monitor?3:2,events,FALSE,900)==WAIT_TIMEOUT;
    }
};
int Serve(Session& session,HANDLE owner,USHORT port,Signals& signals);
bool LibraryAvailable();
}
