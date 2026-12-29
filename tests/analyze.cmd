@echo off
rem SPDX-License-Identifier: GPL-3.0-only
setlocal
set "ERRORLEVEL="
set "PSModulePath=%SystemRoot%\System32\WindowsPowerShell\v1.0\Modules"
cd /d "%~dp0.."
powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File tools\locales.ps1 -Generate
if not "%errorlevel%"=="0" exit /b %errorlevel%
call tools\msvc-env.cmd
if not "%errorlevel%"=="0" exit /b %errorlevel%
if not exist work\analysis mkdir work\analysis
cl /nologo @tools\msvc-common.rsp /analyze /analyze:external- /external:anglebrackets /external:W0 /c /MT /Fo:work\analysis\ src\Localization.cpp src\ChatGPTProxyLauncher.cpp src\TaskbarShortcut.cpp src\StartupApps.cpp src\ChatGPTLauncherSetup.cpp src\SetupUiServices.cpp src\SetupCore.cpp src\SetupArguments.cpp src\CodexEnv.cpp src\StartupIntegration.cpp src\ProxyDetection.cpp src\CodexClose.cpp src\AutomationJson.cpp src\AutomationIO.cpp src\DeploymentDiscovery.cpp src\SetupCommandLine.cpp src\SetupBridge.cpp src\SetupProgramIcons.cpp src\CompanionManifest.cpp src\CompanionRegistry.cpp src\CompanionProtocol.cpp src\CompanionRunner.cpp src\LauncherAutomation.cpp tools\check-companion-elevation.cpp
if not "%errorlevel%"=="0" exit /b %errorlevel%
cl /nologo @tools\msvc-common.rsp /permissive- /bigobj /analyze /analyze:external- /external:anglebrackets /external:W0 /c /MT /DLAUNCHER_TOML_REPAIR /Fo:work\analysis\ src\LauncherNotice.cpp src\NoticeWindow.cpp src\LauncherUpdate.cpp
if not "%errorlevel%"=="0" exit /b %errorlevel%
powershell.exe -NoProfile -ExecutionPolicy Bypass -File frontend\desktop.ps1 -Command check
exit /b %errorlevel%
