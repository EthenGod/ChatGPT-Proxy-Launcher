@echo off
rem SPDX-License-Identifier: GPL-3.0-only
setlocal
set "ERRORLEVEL="
cd /d "%~dp0.."
set "nativeObjects=work"
set "launcher=outputs\ChatGPTProxyLauncher.exe"
if /i "%~1"=="--reuse-build" goto native_ready
if not "%~1"=="" exit /b 2
call build.cmd native
if not "%errorlevel%"=="0" exit /b %errorlevel%
set "nativeObjects=work\ui-native"
set "launcher=work\ui-native\ChatGPTProxyLauncher.exe"
:native_ready
call tools\msvc-env.cmd
if not "%errorlevel%"=="0" exit /b %errorlevel%
cl /nologo @tools\msvc-common.rsp /O1 /MT /c /Fo:work\ @tools\native\bridge.rsp
if not "%errorlevel%"=="0" exit /b %errorlevel%
cl /nologo @tools\msvc-common.rsp /O1 /MT /DSETUP_UI_EMBEDDED /c /Fo:work\SetupNative.obj src\ChatGPTLauncherSetup.cpp
if not "%errorlevel%"=="0" exit /b %errorlevel%
rem The compatibility entry needs SETUP_UI_EMBEDDED. The actions test includes SetupBridge.cpp directly.
setlocal EnableDelayedExpansion
set "BRIDGE_OBJECTS=work\SetupNative.obj %nativeObjects%\SetupResources.res"
for /f %%F in (tools\native\shared.rsp tools\native\setup.rsp) do if not "%%~nF"=="ChatGPTLauncherSetup" set "BRIDGE_OBJECTS=!BRIDGE_OBJECTS! %nativeObjects%\%%~nF.obj"
for /f %%F in (tools\native\bridge.rsp) do if not "%%~nF"=="SetupBridge" set "BRIDGE_OBJECTS=!BRIDGE_OBJECTS! work\%%~nF.obj"
endlocal & set "BRIDGE_OBJECTS=%BRIDGE_OBJECTS%"
set "BRIDGE_LIBS=kernel32.lib user32.lib shell32.lib ole32.lib uuid.lib shlwapi.lib windowscodecs.lib crypt32.lib advapi32.lib xmllite.lib version.lib gdi32.lib gdiplus.lib comctl32.lib uxtheme.lib dwmapi.lib iphlpapi.lib ws2_32.lib runtimeobject.lib"
cl /nologo @tools\msvc-common.rsp /O1 /MT /Fo:work\setup-bridge-tests.obj /Fe:work\setup-bridge-tests.exe tests\setup-bridge-tests.cpp work\SetupBridge.obj %BRIDGE_OBJECTS% /link /LTCG /MANIFEST:NO /SUBSYSTEM:CONSOLE %BRIDGE_LIBS%
if not "%errorlevel%"=="0" exit /b %errorlevel%
work\setup-bridge-tests.exe "%CD%\work" "%CD%\%launcher%"
if not "%errorlevel%"=="0" exit /b %errorlevel%
cl /nologo @tools\msvc-common.rsp /O1 /MT /Fo:work\chatroute-build.obj /Fe:work\chatroute-build.exe tools\chatroute-build.cpp %BRIDGE_OBJECTS% /link /LTCG /MANIFEST:NO /SUBSYSTEM:CONSOLE %BRIDGE_LIBS%
if not "%errorlevel%"=="0" exit /b %errorlevel%
rc.exe /nologo /fowork\chatroute-fixture.res tests\chatroute-fixture.rc
if not "%errorlevel%"=="0" exit /b %errorlevel%
cl /nologo @tools\msvc-common.rsp /O1 /MT /Fo:work\setup-bridge-actions-tests.obj /Fe:work\setup-bridge-actions-tests.exe tests\setup-bridge-actions-tests.cpp work\chatroute-fixture.res %BRIDGE_OBJECTS% /link /LTCG /MANIFEST:NO /SUBSYSTEM:CONSOLE %BRIDGE_LIBS%
if not "%errorlevel%"=="0" exit /b %errorlevel%
work\setup-bridge-actions-tests.exe "%CD%\work" "%CD%\%launcher%"
if not "%errorlevel%"=="0" exit /b %errorlevel%
cl /nologo @tools\msvc-common.rsp /O1 /MT /Fo:work\setup-bridge-runner.obj /Fe:work\setup-bridge-runner.exe tests\setup-bridge-runner.cpp %BRIDGE_OBJECTS% /link /LTCG /MANIFEST:NO /SUBSYSTEM:WINDOWS %BRIDGE_LIBS%
exit /b %errorlevel%
