[简体中文](release-upload.md) | [English](release-upload.en.md) | [日本語](release-upload.ja.md)

> This document may include machine-translated content. If anything differs, refer to the [Chinese original](release-upload.md).

[![Quick start: step-by-step guide](https://img.shields.io/badge/First_time-Quick_start-11775B?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.5.5/README.en.md#quick-start) [![Download the Windows x64 configurator](https://img.shields.io/badge/Windows%20x64-Download%20ChatGPTLauncherSetup.exe-2563EB?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.5.5/ChatGPTLauncherSetup.exe)

**New to the launcher? Start with the [Quick start guide](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.5.5/README.en.md#quick-start).** The one-line PowerShell command downloads and opens the latest stable configurator by default. The guide also covers manual downloads and first-time setup.

**Upgrading from an earlier version?** [Download Setup v1.5.5](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.5.5/ChatGPTLauncherSetup.exe). Open it, check the version after the arrow and choose **Update now**. Your unsaved settings stay in the form.

Version 1.5.0 may miss this update. Use the download button above to upgrade manually.

## ✨ What changed

- When you launch again, the launcher skips the icon check if the taskbar shortcut hasn't changed.
- Checking the startup order and dependencies uses less memory when you have many companion programs.
- ChatRoute releases unused memory as traffic drops and wakes the CPU less often when idle.

## 🛠️ Fixes

- A late or unreadable startup response is less likely to cause a companion program to open twice.
- Background update checks now time out and exit if a local file takes too long to open or read.

## ⚠️ Using ChatRoute

This release includes ChatRoute 0.5.2. It currently appears as **Adapted**. WinDivert 2.2 must already be running. Each new relay process still requires administrator approval.
