[简体中文](release-upload.md) | [English](release-upload.en.md) | [日本語](release-upload.ja.md)

> This document may include machine-translated content. If anything differs, refer to the [Chinese original](release-upload.md).

[![Quick start: step-by-step guide](https://img.shields.io/badge/First_time-Quick_start-11775B?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.5.0/README.en.md#quick-start) [![Download the Windows x64 configurator](https://img.shields.io/badge/Windows%20x64-Download%20ChatGPTLauncherSetup.exe-2563EB?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.5.0/ChatGPTLauncherSetup.exe)

**New to the launcher? Start with the [Quick start guide](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.5.0/README.en.md#quick-start).** The one-line PowerShell command downloads and opens the latest stable configurator by default. The guide also covers manual downloads and first-time setup.

**Upgrading from an earlier version?** Open the new configurator and choose **Save changes** to update the launcher and install its notification helper. [Download the v1.5.0 configurator](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.5.0/ChatGPTLauncherSetup.exe)

If **Apply to Codex environment variables** is on, save your work in ChatGPT and Codex first. The configurator will try to quit ChatGPT when you save the settings.

## ✨ What's new

- The configurator checks for updates when it opens. Choose stable releases only or include previews. When you open it directly, you can download the update from GitHub. If you started it from PowerShell, copy the new command, close the configurator, then run it.
- If only the installed launcher needs an update, choose **Update now**. Unsaved settings stay on screen.
- Installation and upgrades add **Launcher Update**. By default it checks on the next launch after 24 hours and only alerts you to important updates. If you missed an important fix, it recommends the latest stable release. Change the interval or disable checks under **Advanced settings → Companion programs**.
- Companion programs start in dependency and priority order. Open a program to see its description and edit supported settings. You can restart ChatRoute on its own.
- Program details show how each match was verified. GitHub is the default. For a signed directory from another maintainer, you can choose a mirror or a custom HTTPS server.
- After a ChatGPT desktop update, the launcher tries to restore proxy settings you enabled for Codex, local MCP servers and Meetings Python.

## ⚠️ Using ChatRoute

This release includes ChatRoute 0.5.0. Its startup rules changed, so it currently appears as **Adapted**. WinDivert 2.2 must already be running. Each new relay process still requires administrator approval.
