@echo off
rem SPDX-License-Identifier: GPL-3.0-only
rem Called under the native build lock with the selected MSVC environment.
setlocal
set "ERRORLEVEL="
set "dir=%~1"
set "out=%~2"
if not exist "%dir%\notice" mkdir "%dir%\notice"
pushd src
rc /nologo /fo ..\%dir%\notice\NoticeResources.res NoticeResources.rc
if not "%errorlevel%"=="0" (
    popd
    exit /b 1
)
popd
cl /nologo @tools\msvc-common.rsp /DCHATGPT_NOTICE_ONLY /permissive- /bigobj /external:anglebrackets /external:W0 /O1 /MT /MP2 /Fo:%dir%\notice\ /Fe:%out%\ChatGPTLauncherNotice.exe src\AutomationJson.cpp src\Localization.cpp src\LauncherNotice.cpp src\NoticeWindow.cpp %dir%\notice\NoticeResources.res /link /MANIFEST:EMBED /MANIFESTINPUT:src\Notice.manifest /SUBSYSTEM:WINDOWS /OPT:REF /OPT:ICF /DYNAMICBASE /NXCOMPAT windowsapp.lib ole32.lib shell32.lib user32.lib gdi32.lib advapi32.lib dwmapi.lib uuid.lib
if not "%errorlevel%"=="0" exit /b %errorlevel%
powershell.exe -NoProfile -NonInteractive -Command "$ErrorActionPreference='Stop'; $hash=[Security.Cryptography.SHA256]::Create(); try { [IO.File]::WriteAllBytes('%dir%\notice\sha256.bin',$hash.ComputeHash([IO.File]::ReadAllBytes('%out%\ChatGPTLauncherNotice.exe'))) } finally { $hash.Dispose() }"
exit /b %errorlevel%
