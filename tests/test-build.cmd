@echo off
rem SPDX-License-Identifier: GPL-3.0-only
setlocal
rem Native crashes and missing PowerShell scripts can return negative codes.
set "ERRORLEVEL="
set "PSModulePath=%SystemRoot%\System32\WindowsPowerShell\v1.0\Modules"
cd /d "%~dp0.."
powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -File tests\build-lock-tests.ps1
if not "%errorlevel%"=="0" exit /b %errorlevel%
call build.cmd
if not "%errorlevel%"=="0" exit /b %errorlevel%
powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -File tests\mcp-proxy-tests.ps1
if not "%errorlevel%"=="0" exit /b %errorlevel%
set "SETUP_VALUE_OBJECTS=work\SetupArguments.obj work\CodexEnv.obj work\AutomationJson.obj work\AutomationIO.obj work\DeploymentDiscovery.obj advapi32.lib"
call tools\msvc-env.cmd
if not "%errorlevel%"=="0" exit /b %errorlevel%
cl /nologo @tools\msvc-common.rsp /O1 /MT /Fo:work\localization-tests.obj /Fe:work\localization-tests.exe tests\localization-tests.cpp /link /SUBSYSTEM:CONSOLE advapi32.lib
if not "%errorlevel%"=="0" exit /b %errorlevel%
work\localization-tests.exe
if not "%errorlevel%"=="0" exit /b %errorlevel%
cl /nologo @tools\msvc-common.rsp /O1 /MT /Fo:work\update-tests.obj /Fe:work\update-tests.exe tests\update-tests.cpp work\AutomationJson.obj work\repair-target\release\launcher_repair.lib /link /LTCG crypt32.lib advapi32.lib ws2_32.lib userenv.lib ntdll.lib bcrypt.lib
if not "%errorlevel%"=="0" exit /b %errorlevel%
work\update-tests.exe
if not "%errorlevel%"=="0" exit /b %errorlevel%
work\update-tests.exe --repair "%CD%\work"
if not "%errorlevel%"=="0" exit /b %errorlevel%
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0release-level-tests.ps1"
if not "%errorlevel%"=="0" exit /b %errorlevel%
cl /nologo @tools\msvc-common.rsp /permissive- /bigobj /external:anglebrackets /external:W0 /O1 /MT /Fo:work\notice-tests.obj /Fe:work\notice-tests.exe tests\notice-tests.cpp work\notice\Localization.obj work\AutomationJson.obj work\AutomationIO.obj work\LauncherResources.res /link /LTCG /SUBSYSTEM:CONSOLE windowsapp.lib ole32.lib shell32.lib user32.lib advapi32.lib uuid.lib
if not "%errorlevel%"=="0" exit /b %errorlevel%
cl /nologo @tools\msvc-common.rsp /O1 /MT /Fo:work\notice-perf-tests.obj /Fe:work\notice-perf-tests.exe tests\notice-perf.cpp work\notice\Localization.obj work\AutomationJson.obj /link /LTCG /SUBSYSTEM:CONSOLE advapi32.lib
if not "%errorlevel%"=="0" exit /b %errorlevel%
work\notice-tests.exe "%CD%"
if not "%errorlevel%"=="0" exit /b %errorlevel%
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0localization-tests.ps1"
if not "%errorlevel%"=="0" exit /b %errorlevel%
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0documentation-tests.ps1"
if not "%errorlevel%"=="0" exit /b %errorlevel%
cl /nologo @tools\msvc-common.rsp /O1 /MT /Fo:work\contract-tests.obj /Fe:work\contract-tests.exe tests\contract-tests.cpp work\CompanionManifest.obj work\AutomationJson.obj work\AutomationIO.obj work\DeploymentDiscovery.obj /link /LTCG /SUBSYSTEM:CONSOLE kernel32.lib shell32.lib ole32.lib uuid.lib advapi32.lib version.lib
if not "%errorlevel%"=="0" exit /b %errorlevel%
work\contract-tests.exe "%CD%"
if not "%errorlevel%"=="0" exit /b %errorlevel%
cl /nologo @tools\msvc-common.rsp /O1 /MT /Fo:work\check-companion-elevation.obj /Fe:work\check-companion-elevation.exe tools\check-companion-elevation.cpp work\CompanionManifest.obj work\AutomationJson.obj work\AutomationIO.obj /link /LTCG /SUBSYSTEM:CONSOLE kernel32.lib shell32.lib ole32.lib uuid.lib advapi32.lib crypt32.lib version.lib
if not "%errorlevel%"=="0" exit /b %errorlevel%
powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -File "%~dp0companion-elevation-tests.ps1"
if not "%errorlevel%"=="0" exit /b %errorlevel%
cl /nologo @tools\msvc-common.rsp /O1 /MT /Fo:work\file-tests.obj /Fe:work\file-tests.exe tests\file-tests.cpp work\AutomationJson.obj /link /LTCG /SUBSYSTEM:CONSOLE kernel32.lib advapi32.lib
if not "%errorlevel%"=="0" exit /b %errorlevel%
work\file-tests.exe "%CD%\work"
if not "%errorlevel%"=="0" exit /b %errorlevel%
rem Compile the downlevel path too, even when the current SDK has the fast API.
cl /DNTDDI_VERSION=0x0A000006 /D_WIN32_WINNT=0x0A00 /nologo @tools\msvc-common.rsp /O1 /MT /Fo:work\win10-file-tests.obj /Fe:work\win10-file-tests.exe tests\file-tests.cpp work\AutomationJson.obj /link /LTCG /SUBSYSTEM:CONSOLE kernel32.lib advapi32.lib
if not "%errorlevel%"=="0" exit /b %errorlevel%
work\win10-file-tests.exe "%CD%\work"
if not "%errorlevel%"=="0" exit /b %errorlevel%
cl /nologo @tools\msvc-common.rsp /O1 /MT /Fo:work\launcher-tests.obj /Fe:work\launcher-tests.exe tests\launcher-tests.cpp work\AutomationJson.obj work\AutomationIO.obj work\DeploymentDiscovery.obj work\CompanionManifest.obj work\LauncherAutomation.obj work\Localization.obj /link /LTCG /SUBSYSTEM:CONSOLE kernel32.lib shell32.lib ole32.lib uuid.lib advapi32.lib version.lib user32.lib comctl32.lib
if not "%errorlevel%"=="0" exit /b %errorlevel%
work\launcher-tests.exe "%CD%\work\launcher-tests"
if not "%errorlevel%"=="0" exit /b %errorlevel%
cl /nologo @tools\msvc-common.rsp /O1 /MT /Fo:work\startup-flow-tests.obj /Fe:work\startup-flow-tests.exe tests\startup-flow-tests.cpp work\AutomationJson.obj work\AutomationIO.obj work\DeploymentDiscovery.obj work\CompanionManifest.obj work\LauncherAutomation.obj work\Localization.obj work\CompanionProtocol.obj work\StartupApps.obj /link /LTCG /SUBSYSTEM:CONSOLE kernel32.lib shell32.lib ole32.lib uuid.lib advapi32.lib version.lib user32.lib comctl32.lib bcrypt.lib ws2_32.lib
if not "%errorlevel%"=="0" exit /b %errorlevel%
work\startup-flow-tests.exe "%CD%\work"
if not "%errorlevel%"=="0" exit /b %errorlevel%
cl /nologo @tools\msvc-common.rsp /O1 /MT /Fo:work\companion-tests.obj /Fe:work\companion-tests.exe tests\companion-tests.cpp work\SetupCore.obj %SETUP_VALUE_OBJECTS% work\Localization.obj /link /LTCG /SUBSYSTEM:CONSOLE kernel32.lib shell32.lib ole32.lib uuid.lib shlwapi.lib version.lib
if not "%errorlevel%"=="0" exit /b %errorlevel%
work\companion-tests.exe "%CD%\work"
if not "%errorlevel%"=="0" exit /b %errorlevel%
cl /nologo @tools\msvc-common.rsp /O1 /MT /Fo:work\taskbar-tests.obj /Fe:work\taskbar-tests.exe tests\taskbar-tests.cpp /link /SUBSYSTEM:CONSOLE kernel32.lib shell32.lib ole32.lib uuid.lib
if not "%errorlevel%"=="0" exit /b %errorlevel%
work\taskbar-tests.exe "%CD%\work" "%CD%\outputs\ChatGPTProxyLauncher.exe"
if not "%errorlevel%"=="0" exit /b %errorlevel%
cl /nologo @tools\msvc-common.rsp /O1 /MT /Fo:work\setup-tests.obj /Fe:work\setup-tests.exe tests\setup-tests.cpp %SETUP_VALUE_OBJECTS% work\Localization.obj /link /LTCG /SUBSYSTEM:CONSOLE kernel32.lib shell32.lib ole32.lib uuid.lib shlwapi.lib version.lib
if not "%errorlevel%"=="0" exit /b %errorlevel%
work\setup-tests.exe "%CD%\work" "%CD%\outputs\ChatGPTProxyLauncher.exe" "%CD%\outputs\ChatGPTLauncherSetup.exe"
if not "%errorlevel%"=="0" exit /b %errorlevel%
cl /nologo @tools\msvc-common.rsp /O1 /MT /Fo:work\memory-tests.obj /Fe:work\memory-tests.exe tests\memory-tests.cpp %SETUP_VALUE_OBJECTS% work\Localization.obj /link /LTCG /SUBSYSTEM:CONSOLE kernel32.lib shell32.lib ole32.lib uuid.lib shlwapi.lib version.lib
if not "%errorlevel%"=="0" exit /b %errorlevel%
work\memory-tests.exe
if not "%errorlevel%"=="0" exit /b %errorlevel%
cl /nologo @tools\msvc-common.rsp /O1 /MT /Fo:work\startup-tests.obj /Fe:work\startup-tests.exe tests\startup-tests.cpp work\SetupCore.obj %SETUP_VALUE_OBJECTS% work\Localization.obj /link /LTCG /SUBSYSTEM:CONSOLE kernel32.lib shell32.lib ole32.lib uuid.lib shlwapi.lib advapi32.lib xmllite.lib version.lib
if not "%errorlevel%"=="0" exit /b %errorlevel%
work\startup-tests.exe
if not "%errorlevel%"=="0" exit /b %errorlevel%
cl /nologo @tools\msvc-common.rsp /O1 /MT /Fo:work\proxy-tests.obj /Fe:work\proxy-tests.exe tests\proxy-tests.cpp work\Localization.obj /link /SUBSYSTEM:CONSOLE kernel32.lib shell32.lib ole32.lib uuid.lib advapi32.lib iphlpapi.lib ws2_32.lib runtimeobject.lib
if not "%errorlevel%"=="0" exit /b %errorlevel%
work\proxy-tests.exe
if not "%errorlevel%"=="0" exit /b %errorlevel%
cl /nologo @tools\msvc-common.rsp /O1 /MT /Fo:work\tls-route-tests.obj /Fe:work\tls-route-tests.exe tests\tls-route-tests.cpp ws2_32.lib iphlpapi.lib
if not "%errorlevel%"=="0" exit /b %errorlevel%
work\tls-route-tests.exe
if not "%errorlevel%"=="0" exit /b %errorlevel%
work\tls-route-tests.exe --loopback
if not "%errorlevel%"=="0" exit /b %errorlevel%
work\tls-route-tests.exe --stress
if not "%errorlevel%"=="0" exit /b %errorlevel%
cl /nologo @tools\msvc-common.rsp /O1 /MT /Fo:work\codex-close-tests.obj /Fe:work\codex-close-tests.exe tests\codex-close-tests.cpp /link /SUBSYSTEM:CONSOLE kernel32.lib user32.lib advapi32.lib
if not "%errorlevel%"=="0" exit /b %errorlevel%
work\codex-close-tests.exe
if not "%errorlevel%"=="0" exit /b %errorlevel%
cl /nologo @tools\msvc-common.rsp /O1 /MT /Fo:work\setup-ui-tests.obj /Fe:work\setup-ui-tests.exe tests\setup-ui-tests.cpp work\SetupCore.obj work\SetupCommandLine.obj work\CompanionManifest.obj work\CompanionRegistry.obj %SETUP_VALUE_OBJECTS% work\Localization.obj /link /LTCG /SUBSYSTEM:CONSOLE /MANIFEST:EMBED /MANIFESTINPUT:src\Setup.manifest kernel32.lib user32.lib gdi32.lib gdiplus.lib shell32.lib ole32.lib uuid.lib shlwapi.lib comctl32.lib uxtheme.lib dwmapi.lib advapi32.lib xmllite.lib version.lib
if not "%errorlevel%"=="0" exit /b %errorlevel%
work\setup-ui-tests.exe "%CD%\work"
if not "%errorlevel%"=="0" exit /b %errorlevel%
cl /nologo @tools\msvc-common.rsp /O1 /MT /Fo:work\automation-tests.obj /Fe:work\automation-tests.exe tests\automation-tests.cpp work\SetupCore.obj work\SetupCommandLine.obj work\CompanionManifest.obj work\CompanionRegistry.obj work\StartupIntegration.obj %SETUP_VALUE_OBJECTS% work\Localization.obj /link /LTCG /SUBSYSTEM:CONSOLE kernel32.lib shell32.lib ole32.lib uuid.lib shlwapi.lib advapi32.lib xmllite.lib version.lib
if not "%errorlevel%"=="0" exit /b %errorlevel%
work\automation-tests.exe "%CD%\work" "%CD%\outputs\ChatGPTProxyLauncher.exe" "%CD%\outputs\ChatGPTLauncherSetup.exe"
if not "%errorlevel%"=="0" exit /b %errorlevel%
cl /nologo @tools\msvc-common.rsp /O1 /MT /DCHATROUTE_FIXTURE /Fo:work\ /Fe:work\chatroute-fixture.exe extensions\chatroute\Controller.cpp tests\chatroute-fixture.cpp work\AutomationJson.obj work\AutomationIO.obj /link /LTCG /SUBSYSTEM:WINDOWS /ENTRY:wmainCRTStartup ws2_32.lib bcrypt.lib advapi32.lib shell32.lib ole32.lib
if not "%errorlevel%"=="0" exit /b %errorlevel%
cl /nologo @tools\msvc-common.rsp /O1 /MT /Fo:work\chain-tests.obj /Fe:work\chain-tests.exe tests\chain-tests.cpp work\CompanionProtocol.obj work\CompanionManifest.obj work\CompanionRegistry.obj work\StartupApps.obj work\SetupCore.obj work\SetupCommandLine.obj work\StartupIntegration.obj %SETUP_VALUE_OBJECTS% work\Localization.obj /link /LTCG /SUBSYSTEM:CONSOLE kernel32.lib shell32.lib ole32.lib uuid.lib shlwapi.lib advapi32.lib bcrypt.lib xmllite.lib version.lib user32.lib comctl32.lib ws2_32.lib
if not "%errorlevel%"=="0" exit /b %errorlevel%
work\chain-tests.exe "%CD%\work"
if not "%errorlevel%"=="0" exit /b %errorlevel%
work\chain-tests.exe "%CD%\work" --chatroute
if not "%errorlevel%"=="0" exit /b %errorlevel%
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0release-channel-tests.ps1"
if not "%errorlevel%"=="0" exit /b %errorlevel%
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0headless-download-tests.ps1"
if not "%errorlevel%"=="0" exit /b %errorlevel%
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0protocol-example-tests.ps1"
if not "%errorlevel%"=="0" exit /b %errorlevel%
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0download-tests.ps1"
if not "%errorlevel%"=="0" exit /b %errorlevel%
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0webview-download-tests.ps1"
if not "%errorlevel%"=="0" exit /b %errorlevel%
call tests\test-bridge.cmd --reuse-build
if not "%errorlevel%"=="0" exit /b %errorlevel%
powershell.exe -NoProfile -ExecutionPolicy Bypass -File frontend\desktop.ps1 -Command test -ReuseNativeBuild
if not "%errorlevel%"=="0" exit /b %errorlevel%
powershell.exe -NoProfile -ExecutionPolicy Bypass -File tests\ui-stage1-tests.ps1 -SkipGui -BuildHarness
if not "%errorlevel%"=="0" exit /b %errorlevel%
powershell.exe -NoProfile -ExecutionPolicy Bypass -File tests\delivery-tests.ps1
exit /b %errorlevel%
