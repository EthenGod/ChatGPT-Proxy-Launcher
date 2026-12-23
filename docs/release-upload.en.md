[简体中文](release-upload.md) | [English](release-upload.en.md) | [日本語](release-upload.ja.md)

> This document may include machine-translated content. If anything differs, refer to the [Chinese original](release-upload.md).

[![Quick start: step-by-step guide](https://img.shields.io/badge/First_time-Quick_start-11775B?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.4.1/README.en.md#quick-start) [![Download the Windows x64 configurator](https://img.shields.io/badge/Windows%20x64-Download%20ChatGPTLauncherSetup.exe-2563EB?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.4.1/ChatGPTLauncherSetup.exe)

**New to the launcher? Start with the [Quick start guide](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.4.1/README.en.md#quick-start).** The one-line PowerShell command downloads and opens the latest stable configurator by default. The guide also covers manual downloads and first-time setup.

**Upgrading from an earlier version?** Open the new configurator and choose **Save changes** to update the launcher and install its notification helper. [Download the v1.4.1 configurator](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.4.1/ChatGPTLauncherSetup.exe)

If **Apply to Codex environment variables** is on, save your work in ChatGPT and Codex first. The configurator will try to quit ChatGPT when you save the settings.

## ✨ What's new

- In **Advanced settings → Companion programs**, the configurator can now check ChatRoute files against the latest stable release on GitHub. **Source matched** means the files match that release. It does not imply a manual review of each version.

## 🛠️ Fixes

- Fixed an issue that could disable both **Use a proxy for local MCP servers** and **Meetings proxy (Python only)** after a ChatGPT update and show a warning about updating Codex settings.
- Undoing proxy changes preserves updated ChatGPT paths and other settings. Changing only the Meetings switch leaves newly added local tools off the proxy.

If the local MCP proxy is off after an update, make sure you trust the tools before turning it back on and saving.
