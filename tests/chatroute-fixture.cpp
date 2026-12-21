// SPDX-License-Identifier: GPL-3.0-only
// This build never links the WinDivert worker or triggers elevation.
#include "../extensions/chatroute/Context.h"
#include "../extensions/chatroute/Session.h"
namespace route {
bool LibraryAvailable() { return true; }
int Serve(Session& session,HANDLE owner,USHORT) {
    if (GetEnvironmentVariableW(L"CGL_CONTEXT_FILE",nullptr,0)) return 15;
    auto mode=Env(L"ROUTE_TEST_MODE");
    if (mode==L"driver") { Set(session,DriverFailed); return 10; }
    if (mode==L"late") {
        while (!Stopped(session) && WaitForSingleObject(owner,20)==WAIT_TIMEOUT) {}
        return 11;
    }
    Pulse(session);
    Set(session,Online);
    if (mode==L"crash") { Sleep(320); return 12; }
    const auto until=GetTickCount64()+25000;
    while (!Stopped(session) && GetTickCount64()<until && WaitForSingleObject(owner,40)==WAIT_TIMEOUT)
        Pulse(session);
    Set(session,Closing);
    return 0;
}
}
