@echo off
setlocal
cd /d "%~1" || exit /b 1
call tools\msvc-env.cmd || exit /b 1
if /i "%~4"=="probe" goto probe
if /i "%~4"=="observer" goto observer
cl /nologo @tools\msvc-common.rsp /I. /DCHATGPT_LAUNCHER_ONLY /O1 /GL /MT /Fo:"%~3.obj" /Fe:"%~3" "%~2\launch.cpp" work\AutomationJson.obj work\AutomationIO.obj work\DeploymentDiscovery.obj work\CompanionManifest.obj work\CompanionProtocol.obj work\StartupApps.obj work\LauncherAutomation.obj work\Localization.obj work\LauncherResources.res /link /LTCG /MANIFEST:EMBED /MANIFESTINPUT:src\Launcher.manifest /SUBSYSTEM:WINDOWS kernel32.lib shell32.lib ole32.lib uuid.lib advapi32.lib bcrypt.lib version.lib comctl32.lib user32.lib psapi.lib
exit /b %errorlevel%
:probe
cl /nologo @tools\msvc-common.rsp /O1 /MT /Fo:"%~3.obj" /Fe:"%~3" "%~2\probe.cpp" /link /SUBSYSTEM:WINDOWS kernel32.lib shell32.lib ole32.lib uuid.lib user32.lib
exit /b %errorlevel%
:observer
cl /nologo @tools\msvc-common.rsp /O1 /MT /Fo:"%~3.obj" /Fe:"%~3" "%~2\observe.cpp" /link /SUBSYSTEM:WINDOWS kernel32.lib
exit /b %errorlevel%
