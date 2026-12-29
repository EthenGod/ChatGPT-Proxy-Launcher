@echo off
rem SPDX-License-Identifier: GPL-3.0-only
setlocal
set "ERRORLEVEL="
set "dir=%~1\update"
if not exist "%dir%" mkdir "%dir%"
set "repair="
if not defined CHATGPT_UI_TEST_LAUNCHER goto compile
set "CARGO_TARGET_DIR=%CD%\work\repair-target"
powershell.exe -NoProfile -NonInteractive -Command "$env:CARGO_ENCODED_RUSTFLAGS='-Ctarget-feature=+crt-static'+[char]31+'--remap-path-prefix='+$pwd.Path+'=.'; & cargo.exe build --locked --release --manifest-path frontend\repair\Cargo.toml; exit $LASTEXITCODE"
if not "%errorlevel%"=="0" exit /b 1
set "repair=/DLAUNCHER_TOML_REPAIR work\repair-target\release\launcher_repair.lib"
:compile
pushd src
rc /nologo /fo "..\%dir%\UpdateResources.res" UpdateResources.rc
if not "%errorlevel%"=="0" (
    popd
    exit /b 1
)
popd
cl /nologo @tools\msvc-common.rsp /permissive- /bigobj /external:anglebrackets /external:W0 /O1 /GL /MT /MP2 /DCHATGPT_UPDATE_ONLY /Fo:%dir%\ /Fe:%dir%\ChatGPTLauncherUpdate.exe %repair% src\LauncherUpdate.cpp src\SetupCore.cpp src\SetupArguments.cpp src\CodexEnv.cpp src\Localization.cpp src\AutomationJson.cpp src\AutomationIO.cpp src\DeploymentDiscovery.cpp %dir%\UpdateResources.res /link /LTCG /SUBSYSTEM:WINDOWS /ENTRY:wmainCRTStartup /DYNAMICBASE /NXCOMPAT /OPT:REF /OPT:ICF windowsapp.lib shell32.lib ole32.lib uuid.lib user32.lib advapi32.lib shlwapi.lib version.lib comctl32.lib crypt32.lib ws2_32.lib ntdll.lib userenv.lib bcrypt.lib
if not "%errorlevel%"=="0" exit /b 1
powershell.exe -NoProfile -NonInteractive -Command "$ErrorActionPreference='Stop'; [IO.File]::WriteAllBytes('%dir%\sha256.bin',[Security.Cryptography.SHA256]::Create().ComputeHash([IO.File]::ReadAllBytes('%dir%\ChatGPTLauncherUpdate.exe')))"
exit /b %errorlevel%
