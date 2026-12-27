[简体中文](release-upload.md) | [English](release-upload.en.md) | [日本語](release-upload.ja.md)

> This document may include machine-translated content. If anything differs, refer to the [Chinese original](release-upload.md).

[![Quick start: step-by-step guide](https://img.shields.io/badge/First_time-Quick_start-11775B?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.5.2/README.en.md#quick-start) [![Download the Windows x64 configurator](https://img.shields.io/badge/Windows%20x64-Download%20ChatGPTLauncherSetup.exe-2563EB?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.5.2/ChatGPTLauncherSetup.exe)

**New to the launcher? Start with the [Quick start guide](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.5.2/README.en.md#quick-start).** The one-line PowerShell command downloads and opens the latest stable configurator by default. The guide also covers manual downloads and first-time setup.

**Upgrading from an earlier version?** [Download Setup v1.5.2](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.5.2/ChatGPTLauncherSetup.exe). Open it, check the version after the arrow and choose **Update now**. Your unsaved settings stay in the form.

Version 1.5.0 may miss this update. Use the download button above to upgrade manually.

## ✨ What changed

- **Setup updates** at the top checks for a new version of Setup. **Update now** appears only when your installed launcher is older.
- Fixed a menu that opened behind the companion details dialog. You can now change and save which updates trigger a reminder and how often to check.
- Repeat checks for the same version make fewer requests. Verifying the installed update checker also uses less memory.

## ⚠️ Using ChatRoute

This release includes ChatRoute 0.5.0. Its startup rules changed, so it currently appears as **Adapted**. WinDivert 2.2 must already be running. Each new relay process still requires administrator approval.
