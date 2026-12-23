[简体中文](release-upload.md) | [English](release-upload.en.md) | [日本語](release-upload.ja.md)

> This document may include machine-translated content. If anything differs, refer to the [Chinese original](release-upload.md).

[![Quick start: step-by-step guide](https://img.shields.io/badge/First_time-Quick_start-11775B?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.4.2/README.en.md#quick-start) [![Download the Windows x64 configurator](https://img.shields.io/badge/Windows%20x64-Download%20ChatGPTLauncherSetup.exe-2563EB?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.4.2/ChatGPTLauncherSetup.exe)

**New to the launcher? Start with the [Quick start guide](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.4.2/README.en.md#quick-start).** The one-line PowerShell command downloads and opens the latest stable configurator by default. The guide also covers manual downloads and first-time setup.

**Upgrading from an earlier version?** Open the new configurator and choose **Save changes** to update the launcher and install its notification helper. [Download the v1.4.2 configurator](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.4.2/ChatGPTLauncherSetup.exe)

If **Apply to Codex environment variables** is on, save your work in ChatGPT and Codex first. The configurator will try to quit ChatGPT when you save the settings.

## ✨ What's new

- When you run the launcher as administrator, it still tries to open ChatGPT. It skips all companion programs so they cannot inherit administrator privileges.
- If the launcher cannot check its privileges, it also skips companion programs. The notification explains why and how to fix it. Open the launcher normally and clear **Run as administrator** in the shortcut properties if selected.

## ⚠️ ChatRoute permission prompt

ChatRoute still asks for administrator approval each time it starts a new relay process. If you don't need the relay, turn off ChatRoute under **Advanced settings → Companion programs**. The launcher will skip it next time and keep its settings.
