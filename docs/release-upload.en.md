[简体中文](release-upload.md) | [English](release-upload.en.md) | [日本語](release-upload.ja.md)

> This document may include machine-translated content. If anything differs, refer to the [Chinese original](release-upload.md).

[![Quick start](https://img.shields.io/badge/Quick%20start-11775B?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.5.5/README.en.md#quick-start) [![Windows x64 Manual download ChatGPTLauncherSetup.exe](https://img.shields.io/badge/Windows%20x64-Manual%20download%20ChatGPTLauncherSetup.exe-2563EB?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.5.5/ChatGPTLauncherSetup.exe)

**New to the launcher? Start with the [Quick start guide](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.5.5/README.en.md#quick-start).**

Search for **PowerShell** in Windows and open it. Paste the command below and press **Enter**.

```powershell
irm https://raw.githubusercontent.com/EthenGod/ChatGPT-Proxy-Launcher/master/setup.ps1 | iex
```

If you see an error, your network may be unable to reach GitHub, or GitHub may have temporarily limited requests from your proxy.

## ✨ What changed

- When you launch again, the launcher skips the icon check if the taskbar shortcut hasn't changed.
- Checking the startup order and dependencies uses less memory when you have many companion programs.
- ChatRoute releases unused memory as traffic drops and wakes the CPU less often when idle.

## 🛠️ Fixes

- A late or unreadable startup response is less likely to cause a companion program to open twice.
- Background update checks now time out and exit if a local file takes too long to open or read.

## ⚠️ Using ChatRoute

This release includes ChatRoute 0.5.2. It currently appears as **Adapted**. WinDivert 2.2 must already be running. Each new relay process still requires administrator approval.
