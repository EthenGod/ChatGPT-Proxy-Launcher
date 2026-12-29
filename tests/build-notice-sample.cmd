@echo off
rem SPDX-License-Identifier: GPL-3.0-only
setlocal
set "ERRORLEVEL="
cd /d "%~dp0.."
set "PSModulePath=%SystemRoot%\System32\WindowsPowerShell\v1.0\Modules"
call tools\msvc-env.cmd
if not "%errorlevel%"=="0" exit /b %errorlevel%
if not exist work\notice-sample mkdir work\notice-sample
powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File tools\locales.ps1 -Generate
if not "%errorlevel%"=="0" exit /b %errorlevel%
pushd src
rc /nologo /fo ..\work\notice-sample\NoticeResources.res NoticeResources.rc
if not "%errorlevel%"=="0" (
    popd
    exit /b 1
)
popd
set "noticeSources=src\NoticeWindow.cpp tests\notice-sample.cpp"
set "noticeTarget=ChatGPTLauncherNotice-Sample"
if /i "%~1"=="-TestFeedback" (
    set "noticeSources=tests\notice-feedback-ui.cpp"
    set "noticeTarget=notice-feedback-ui"
)
cl /nologo @tools\msvc-common.rsp /DCHATGPT_NOTICE_ONLY /permissive- /bigobj /external:anglebrackets /external:W0 /O1 /Gy /MT /MP2 /Fo:work\notice-sample\ /Fe:work\notice-sample\%noticeTarget%.exe src\AutomationJson.cpp src\Localization.cpp %noticeSources% work\notice-sample\NoticeResources.res /link /MANIFEST:EMBED /MANIFESTINPUT:src\Notice.manifest /SUBSYSTEM:WINDOWS /OPT:REF /OPT:ICF /DYNAMICBASE /NXCOMPAT windowsapp.lib ole32.lib shell32.lib user32.lib gdi32.lib advapi32.lib dwmapi.lib uuid.lib
if not "%errorlevel%"=="0" exit /b %errorlevel%
if /i "%~1"=="-TestFeedback" work\notice-sample\notice-feedback-ui.exe
exit /b %errorlevel%
