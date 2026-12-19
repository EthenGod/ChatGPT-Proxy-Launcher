@echo off
rem SPDX-License-Identifier: GPL-3.0-only
setlocal
cd /d "%~dp0.."
set "PSModulePath=%SystemRoot%\System32\WindowsPowerShell\v1.0\Modules"
call tools\msvc-env.cmd
if errorlevel 1 exit /b %errorlevel%
if not exist work\notice-sample mkdir work\notice-sample
powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File tools\locales.ps1 -Generate
if errorlevel 1 exit /b %errorlevel%
pushd src
rc /nologo /fo ..\work\notice-sample\NoticeResources.res NoticeResources.rc
if errorlevel 1 (
    popd
    exit /b 1
)
popd
cl /nologo @tools\msvc-common.rsp /DCHATGPT_NOTICE_ONLY /permissive- /bigobj /external:anglebrackets /external:W0 /O1 /Gy /MT /MP2 /Fo:work\notice-sample\ /Fe:work\notice-sample\ChatGPTLauncherNotice-Sample.exe src\Localization.cpp src\NoticeWindow.cpp tests\notice-sample.cpp work\notice-sample\NoticeResources.res /link /MANIFEST:EMBED /MANIFESTINPUT:src\Notice.manifest /SUBSYSTEM:WINDOWS /OPT:REF /OPT:ICF /DYNAMICBASE /NXCOMPAT windowsapp.lib ole32.lib shell32.lib user32.lib gdi32.lib advapi32.lib dwmapi.lib uuid.lib
exit /b %errorlevel%
