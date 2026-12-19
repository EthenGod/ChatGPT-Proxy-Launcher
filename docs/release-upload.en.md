[简体中文](release-upload.md) | [English](release-upload.en.md) | [日本語](release-upload.ja.md)

> This document may include machine-translated content. If anything differs, refer to the [Chinese original](release-upload.md).

# v1.3.0 Skydive launch fix and error notifications

[![Quick start: step-by-step guide](https://img.shields.io/badge/First_time-Quick_start-11775B?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.3.0/README.en.md#quick-start) [![Download the Windows x64 configurator](https://img.shields.io/badge/Windows%20x64-Download%20ChatGPTLauncherSetup.exe-2563EB?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.3.0/ChatGPTLauncherSetup.exe)

**New to the launcher? Start with the [Quick start guide](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.3.0/README.en.md#quick-start).** The one-line PowerShell command downloads and opens the latest stable configurator by default. The guide also covers manual downloads and first-time setup.

**Upgrading from an earlier version?** Open the new configurator and choose **Save changes** to update the launcher and install its notification helper. [Download the v1.3.0 configurator](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.3.0/ChatGPTLauncherSetup.exe)

If **Apply to Codex environment variables** is on, save your work in ChatGPT and Codex first. The configurator will try to quit ChatGPT when you save the settings.

## ✨ What's new

- Click a Windows notification to see why a launch failed, what to do next and the error code. Companion failures appear together.
- In **Advanced settings**, choose what happens if the Windows app alias is unavailable. You can use the app ID, run the executable directly or stop.
- [Optional local logging](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.3.0/README.en.md#quick-start) helps diagnose recurring failures. It is off by default.

## 🛠️ Fixes

- Fixed a launch path that could leave ChatGPT without its Windows package identity and prevent Skydive from opening.
- Activating an existing window by app ID no longer starts companions again. The launcher skips unnecessary checks for healthy shortcuts.

## ⚠️ Known issues

- Silent startup is still unavailable. The main ChatGPT window may appear at launch.
- The cloud Codex proxy may not apply when using the app ID fallback. Skydive may still be unavailable when running ChatGPT.exe directly.
