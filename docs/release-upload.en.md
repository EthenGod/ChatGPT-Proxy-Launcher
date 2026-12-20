[简体中文](release-upload.md) | [English](release-upload.en.md) | [日本語](release-upload.ja.md)

> This document may include machine-translated content. If anything differs, refer to the [Chinese original](release-upload.md).

# v1.3.1 Proxy settings for local MCP servers and the Meetings Python helper

[![Quick start: step-by-step guide](https://img.shields.io/badge/First_time-Quick_start-11775B?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.3.1/README.en.md#quick-start) [![Download the Windows x64 configurator](https://img.shields.io/badge/Windows%20x64-Download%20ChatGPTLauncherSetup.exe-2563EB?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.3.1/ChatGPTLauncherSetup.exe)

**New to the launcher? Start with the [Quick start guide](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.3.1/README.en.md#quick-start).** The one-line PowerShell command downloads and opens the latest stable configurator by default. The guide also covers manual downloads and first-time setup.

**Upgrading from an earlier version?** Open the new configurator and choose **Save changes** to update the launcher and install its notification helper. [Download the v1.3.1 configurator](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.3.1/ChatGPTLauncherSetup.exe)

If **Apply to Codex environment variables** is on, save your work in ChatGPT and Codex first. The configurator will try to quit ChatGPT when you save the settings.

## ✨ What's new

- **Use a proxy for local MCP servers** lets compatible local tools use the proxy environment variables from Codex. Enable it only for tools you trust.
- **Meetings proxy (Python only)** is a separate switch. Select HTTP and enable **Apply to Codex environment variables**. The setting covers the Python helper that loads data such as the meeting list. It leaves the main Meetings app and recording unchanged.
- The configurator backs up the original settings before the first change. Turn off either switch and save to undo it. If the file has changed since then, the configurator stops before overwriting it.

## 🔄 Upgrading from v1.3.0

If the Windows app alias is unavailable, the launcher now stops by default. This also applies to older shortcuts with no explicit fallback. To keep the previous behavior, select **Use the app ID** in **Advanced settings** and save.

## ⚠️ Limitations

- Check your settings after updating the Meetings plugin. If the sidebar stops working, turn off the Meetings proxy and save. Skydive networking is unchanged. [See proxy coverage](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.3.1/docs/proxy-coverage.en.md)
- If you need a proxy, cloud Codex conversations may fail to load when using the app ID without TUN. The main window may still appear during silent startup.
