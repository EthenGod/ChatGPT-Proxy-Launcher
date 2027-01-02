// SPDX-License-Identifier: GPL-3.0-only
// Included by the isolated chain runner, using the same registry and child-process paths.
#include "../extensions/chatroute/Session.h"
namespace chatroute_tests {
struct Loopback {
    SOCKET server=INVALID_SOCKET;
    std::atomic<bool> done{false}, reject{false};
    std::atomic<int> association{0};
    std::atomic<HANDLE> stopBeforeReply{nullptr};
    std::thread thread;
    int Start() {
        WSADATA w{};
        if (WSAStartup(MAKEWORD(2,2),&w)) return 0;
        server=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
        sockaddr_in address{}; address.sin_family=AF_INET; address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        int size=sizeof(address);
        if (bind(server,reinterpret_cast<sockaddr*>(&address),size) ||
            getsockname(server,reinterpret_cast<sockaddr*>(&address),&size) || listen(server,2)) return 0;
        thread=std::thread([this] {
            while (!done) {
                WSAPOLLFD fd{server,POLLRDNORM,0};
                if (WSAPoll(&fd,1,50)!=1) continue;
                SOCKET s=accept(server,nullptr,nullptr);
                if (s==INVALID_SOCKET) continue;
                DWORD ms=1000;
                setsockopt(s,SOL_SOCKET,SO_RCVTIMEO,reinterpret_cast<char*>(&ms),sizeof(ms));
                char request[3]{};
                if (recv(s,request,3,MSG_WAITALL)==3 && !memcmp(request,"\5\1\0",3)) {
                    // Stop the isolated session after --status checked its
                    // heartbeat, but before the proxy returns a valid reply.
                    if (const auto map=stopBeforeReply.load()) {
                        auto view=static_cast<route::Session*>(MapViewOfFile(map,FILE_MAP_WRITE,0,0,sizeof(route::Session)));
                        if (view) {
                            InterlockedExchange(&view->stop,1);
                            UnmapViewOfFile(view);
                            stopBeforeReply=nullptr;
                        }
                    }
                    send(s,reject ? "\5\xff" : "\5\0",2,0);
                    char target[10]{};
                    if (!reject && recv(s,target,10,MSG_WAITALL)==10 &&
                        !memcmp(target,"\5\3\0\1\x7f\0\0\1",8) && (target[8] || target[9])) {
                        const auto mode=association.load();
                        target[1]=mode==0 ? 7 : 0;
                        if(mode==2) target[4]=10; // external relay
                        if(mode==3) target[8]=target[9]=0;
                        if(mode==4) memset(target+4,0,4);
                        if(mode==5) target[3]=3; // never look up an unsolicited hostname
                        send(s,target,4,0);
                        send(s,target+4,6,0);
                        // Keep a successful UDP association alive until the probe
                        // closes its TCP control socket. The receive timeout is bounded.
                        if (mode==1 || mode==4) {
                            char tail{};
                            recv(s,&tail,1,0);
                        }
                    }
                }
                closesocket(s);
            }
        });
        return ntohs(address.sin_port);
    }
    ~Loopback(){
        done=true;
        if (thread.joinable()) thread.join();
        if(server!=INVALID_SOCKET) closesocket(server);
        WSACleanup();
    }
};
static DWORD Invoke(const std::wstring& exe,PCWSTR arg) {
    LARGE_INTEGER start{},end{},frequency{};
    QueryPerformanceCounter(&start);
    auto cmd=automation::Quote(exe)+L" "+arg;
    STARTUPINFOW si{}; si.cb=sizeof(si); PROCESS_INFORMATION pi{};
    if(!CreateProcessW(exe.c_str(),cmd.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&si,&pi))
        throw automation::IoError(GetLastError());
    Handle thread(pi.hThread), process(pi.hProcess);
    DWORD code=0;
    if (WaitForSingleObject(process.value,9000)!=WAIT_OBJECT_0 || !GetExitCodeProcess(process.value,&code))
        throw Invalid("fixture-timeout");
    if (!wcscmp(arg,L"--stop") && QueryPerformanceCounter(&end) && QueryPerformanceFrequency(&frequency))
        printf("ChatRoute fixture stop_ms=%.2f\n",1000.0*(end.QuadPart-start.QuadPart)/frequency.QuadPart);
    return code;
}
static int Run(const std::wstring& base,const std::wstring& self) {
    Handle stopMap; // Keep the mapping alive until the proxy has finished, even on failure.
    Loopback proxy;
    const int port=proxy.Start();
    REQUIRE(port>0);
    Case c(base,L"代理 测试",self,L"task");
    const auto testApp=Join(automation::ParentPath(self),L"chatroute-fixture.exe");
    const auto app=Join(c.package,L"ChatRoute.exe");
    REQUIRE(CopyFileW(testApp.c_str(),app.c_str(),TRUE));
    const auto manifest=automation::FullPath(Join(automation::ParentPath(automation::ParentPath(self)),L"extensions\\chatroute\\companion.json"));
    c.document=automation::ParseJson(automation::ReadBytes(manifest));
    REQUIRE(!c.document.At(L"retry").At(L"safe").Bool());
    REQUIRE(c.document.At(L"retry").At(L"maxAttempts").Integer(1,1)==1);
    REQUIRE(!c.document.At(L"config").At(L"requestElevation").Bool());
    REQUIRE(c.document.At(L"priority").String()==L"high" && c.document.At(L"settings").array.size()==4);
    // The isolated legacy launcher has no discovery record. Preserve its v1 override tests.
    c.document[L"schemaVersion"]=Json::Number(1);
    c.document.object.erase(L"priority");
    c.document.object.erase(L"settings");
    auto& config=c.document[L"config"];
    config[L"rtcSocksPort"]=Json::Number(0);
    config[L"quicSocksPort"]=Json::Number(0);
    REQUIRE(config.At(L"rtcSocksPort").Integer(0,0)==0);
    REQUIRE(config.At(L"quicSocksPort").Integer(0,0)==0);
    config.object.erase(L"quicSocksPort");
    config.object.erase(L"rtcSocksPort"); // older overrides keep HTTPS-only behavior
    config[L"socksPort"]=Json::Number(port);
    c.Save();
    const auto host=Join(c.root,L"test-host.json");
    const auto scope=std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64());
    SetEnvironmentVariableW(L"ROUTE_TEST_SCOPE",scope.c_str());
    SetEnvironmentVariableW(L"ROUTE_TEST_HOST",host.c_str());
    SetEnvironmentVariableW(L"ROUTE_TEST_MODE",L"ok");
    SetEnvironmentVariableW(L"CGL_CONTEXT_FILE",nullptr);
    REQUIRE(Invoke(app,L"--chain")==2 && Invoke(app,L"--status")==3);
    const auto restart=[&] { return route::RestartController(app,static_cast<USHORT>(port),false,false); };
    REQUIRE(restart()==route::RestartStatus::Inactive);
    c.Register();
    const auto listed=c.Call(L"companion-list").At(L"data").At(L"entries").array;
    REQUIRE(listed.size()==1 && listed[0].At(L"enabled").Bool() && listed[0].At(L"valid").Bool());
    const auto check=[&](PCWSTR state,PCWSTR code=L"") {
        const auto report=c.Run();
        const auto& item=Last(report);
        if(item.At(L"status").String()==state && item.At(L"code").String()==code) return true;
        printf("ChatRoute unexpected item: %s\n",automation::WriteJson(item).c_str()); return false;
    };
    REQUIRE(check(L"failed",L"chat-unavailable"));
    Write(host,Json::Object());
    REQUIRE(check(L"failed",L"permission-denied"));
    config[L"requestElevation"]=Json(true);
    config[L"socksPort"]=Json::Number(65536); c.Save();
    REQUIRE(check(L"failed",L"invalid-config"));
    config[L"socksPort"]=Json::Number(port); config[L"extra"]=Json(true); c.Save();
    REQUIRE(check(L"failed",L"invalid-config"));
    config.object.erase(L"extra"); c.Save();
    config[L"udpRoute"]=Json(L"node-bad"); c.Save();
    REQUIRE(check(L"failed",L"invalid-config"));
    config[L"udpRoute"]=Json(L"uot1-"+std::wstring(64,L'a'));
    config[L"rtcSocksPort"]=Json::Number(port==65535?65534:port+1); c.Save();
    REQUIRE(check(L"failed",L"invalid-config"));
    config.object.erase(L"udpRoute");
    config.object.erase(L"rtcSocksPort");
    config[L"quicSocksPort"]=Json::Number(-1); c.Save();
    REQUIRE(check(L"failed",L"invalid-config"));
    config[L"quicSocksPort"]=Json::Number(port); c.Save();
    REQUIRE(Invoke(app,L"--check")==9 && check(L"failed",L"quic-proxy-unavailable"));
    config.object.erase(L"quicSocksPort");
    config[L"rtcSocksPort"]=Json::Number(65536); c.Save();
    REQUIRE(check(L"failed",L"invalid-config"));
    config[L"rtcSocksPort"]=Json::Number(port); c.Save();
    for(int mode:{0,2,3,5}) {
        proxy.association=mode;
        REQUIRE(Invoke(app,L"--check")==8);
    }
    REQUIRE(check(L"failed",L"rtc-proxy-unavailable"));
    proxy.association=4;
    REQUIRE(Invoke(app,L"--check")==0);
    config.object.erase(L"rtcSocksPort"); c.Save();
    proxy.reject=true;
    REQUIRE(check(L"failed",L"proxy-unavailable"));
    proxy.reject=false;
    SetEnvironmentVariableW(L"ROUTE_TEST_MODE",L"driver");
    REQUIRE(check(L"failed",L"driver-unavailable"));
    Sleep(100);
    SetEnvironmentVariableW(L"ROUTE_TEST_MODE",L"crash");
    REQUIRE(check(L"failed",L"exited-after-ready"));
    SetEnvironmentVariableW(L"ROUTE_TEST_MODE",L"late");
    c.document[L"readiness"][L"timeoutMs"]=Json::Number(2100); c.Save();
    REQUIRE(check(L"failed",L"worker-timeout"));
    Sleep(150);
    REQUIRE(Invoke(app,L"--status")==3);
    SetEnvironmentVariableW(L"ROUTE_TEST_MODE",L"premature");
    REQUIRE(check(L"failed",L"worker-not-ready") && Invoke(app,L"--status")==3);
    SetEnvironmentVariableW(L"ROUTE_TEST_MODE",L"ok");
    c.document[L"readiness"][L"timeoutMs"]=Json::Number(5000); c.Save();
    REQUIRE(check(L"ready") && Invoke(app,L"--status")==0);
    REQUIRE(check(L"already-running"));
    proxy.reject=true;
    REQUIRE(restart()==route::RestartStatus::Failed);
    proxy.reject=false;
    REQUIRE(Invoke(app,L"--status")==0);
    REQUIRE(restart()==route::RestartStatus::Ready && Invoke(app,L"--status")==0);
    REQUIRE(check(L"already-running"));
    config[L"rtcSocksPort"]=Json::Number(port); c.Save();
    REQUIRE(check(L"failed",L"config-conflict"));
    config[L"rtcSocksPort"]=Json::Number(0); c.Save();
    proxy.reject=true;
    REQUIRE(check(L"failed",L"proxy-unavailable"));
    proxy.reject=false;
    config[L"socksPort"]=Json::Number(port==65535?65534:port+1); c.Save();
    REQUIRE(check(L"failed",L"config-conflict"));
    config[L"socksPort"]=Json::Number(port); c.Save();
    auto change=Json::Object();
    change[L"schemaVersion"]=Json::Number(1);
    change[L"id"]=c.document.At(L"id");
    change[L"overrides"]=Json::Object(); change[L"overrides"][L"enabled"]=Json(false);
    REQUIRE(c.Call(L"companion-configure",change).At(L"exitCode").Integer(0,255)==0);
    REQUIRE(check(L"disabled") && Invoke(app,L"--status")==0);
    REQUIRE(Invoke(app,L"--stop")==0 && Invoke(app,L"--status")==3);
    change[L"overrides"][L"enabled"]=Json(true);
    REQUIRE(c.Call(L"companion-configure",change).At(L"exitCode").Integer(0,255)==0);

    REQUIRE(check(L"ready"));
    std::wstring sid;
    REQUIRE(!automation::CurrentUserSid(sid));
    const auto mapping=L"Local\\ChatRoute.fixture."+sid+L"."+scope;
    stopMap.Reset(OpenFileMappingW(FILE_MAP_WRITE,FALSE,mapping.c_str()));
    REQUIRE(stopMap);
    proxy.stopBeforeReply=stopMap.value;
    const auto status=Invoke(app,L"--status");
    REQUIRE(!proxy.stopBeforeReply);
    REQUIRE(status==4);
    stopMap.Reset();
    const DWORD stopped=Invoke(app,L"--stop"); // The owner may already have exited.
    REQUIRE((stopped==0 || stopped==3) && Invoke(app,L"--status")==3);
    Loopback rtc;
    const int second=rtc.Start();
    REQUIRE(second>0 && second!=port);
    rtc.association=1;
    config[L"quicSocksPort"]=Json::Number(second); c.Save();
    REQUIRE(Invoke(app,L"--check")==0 && check(L"ready"));
    rtc.association=0;
    REQUIRE(Invoke(app,L"--status")==4 && check(L"failed",L"quic-proxy-unavailable"));
    rtc.association=1;
    REQUIRE(check(L"already-running") && Invoke(app,L"--stop")==0);
    config[L"rtcSocksPort"]=Json::Number(port); c.Save();
    REQUIRE(check(L"ready") && Invoke(app,L"--status")==0);
    rtc.association=0;
    REQUIRE(Invoke(app,L"--check")==9 && Invoke(app,L"--status")==4);
    REQUIRE(Invoke(app,L"--stop")==0);
    rtc.association=1;
    config[L"rtcSocksPort"]=Json::Number(second); c.Save();
    REQUIRE(check(L"ready"));
    REQUIRE(check(L"already-running") && Invoke(app,L"--status")==0);
    config[L"quicSocksPort"]=Json::Number(port); c.Save();
    REQUIRE(check(L"failed",L"config-conflict"));
    config[L"quicSocksPort"]=Json::Number(second); c.Save();
    rtc.association=0;
    REQUIRE(check(L"failed",L"rtc-proxy-unavailable") && Invoke(app,L"--status")==4);
    REQUIRE(DeleteFileW(host.c_str()));
    for(int i=0;i<25 && Invoke(app,L"--status")!=3;++i) Sleep(80);
    REQUIRE(Invoke(app,L"--status")==3);
    REQUIRE(c.Call(L"companion-remove").At(L"exitCode").Integer(0,255)==0);
    REQUIRE(chain::ReadRegistry(c.paths.defaultDirectory).empty());
    puts("PASS ChatRoute: isolated register/list/configure/remove, invalid config, SOCKS refusal, permission, driver, deadline, early exit, ready, healthy reuse, conflict, stop and host exit.");
    return 0;
}
}
