[简体中文](release-upload.md) | [English](release-upload.en.md) | [日本語](release-upload.ja.md)

> This document may include machine-translated content. If anything differs, refer to the [Chinese original](release-upload.md).

[![Quick start: step-by-step guide](https://img.shields.io/badge/First_time-Quick_start-11775B?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.5.1/README.en.md#quick-start) [![Download the Windows x64 configurator](https://img.shields.io/badge/Windows%20x64-Download%20ChatGPTLauncherSetup.exe-2563EB?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.5.1/ChatGPTLauncherSetup.exe)

**New to the launcher? Start with the [Quick start guide](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.5.1/README.en.md#quick-start).** The one-line PowerShell command downloads and opens the latest stable configurator by default. The guide also covers manual downloads and first-time setup.

**Upgrading from an earlier version?** Open the new configurator and choose **Save changes** to update the launcher and install its notification helper. [Download the v1.5.1 configurator](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.5.1/ChatGPTLauncherSetup.exe)

If **Apply to Codex environment variables** is on, save your work in ChatGPT and Codex first. The configurator will try to quit ChatGPT when you save the settings.

## 📌 Important update

**Upgrade to v1.5.1 before the next release.** Automatic checks in v1.5.0 depend on a file that will no longer ship with future releases. If you miss the notification, download the latest configurator from [GitHub Releases](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/latest).

## ✨ What changed

- The configurator and launcher can check future releases without downloading a separate update manifest.
- Checking a specific branch is faster. If the release tag resolves to a different commit from the one checked on the branch, the configurator skips that recommendation.
- The configurator discards outdated verification results if a companion file is replaced or the verification cache is cleared during a network check.

## ⚠️ Using ChatRoute

This release includes ChatRoute 0.5.0. Its startup rules changed, so it currently appears as **Adapted**. WinDivert 2.2 must already be running. Each new relay process still requires administrator approval.
