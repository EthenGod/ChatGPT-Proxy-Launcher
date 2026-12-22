[简体中文](release-upload.md) | [English](release-upload.en.md) | [日本語](release-upload.ja.md)

> This document may include machine-translated content. If anything differs, refer to the [Chinese original](release-upload.md).

# v1.4.0 ChatRoute and companion program controls

[![Quick start: step-by-step guide](https://img.shields.io/badge/First_time-Quick_start-11775B?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.4.0/README.en.md#quick-start) [![Download the Windows x64 configurator](https://img.shields.io/badge/Windows%20x64-Download%20ChatGPTLauncherSetup.exe-2563EB?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.4.0/ChatGPTLauncherSetup.exe)

**New to the launcher? Start with the [Quick start guide](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.4.0/README.en.md#quick-start).** The one-line PowerShell command downloads and opens the latest stable configurator by default. The guide also covers manual downloads and first-time setup.

**Upgrading from an earlier version?** Open the new configurator and choose **Save changes** to update the launcher and install its notification helper. [Download the v1.4.0 configurator](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.4.0/ChatGPTLauncherSetup.exe)

If **Apply to Codex environment variables** is on, save your work in ChatGPT and Codex first. The configurator will try to quit ChatGPT when you save the settings.

## ✨ What's new

- If Skydive or Meetings opens but cannot connect, go to **Proxy → Add ChatRoute**. It forwards selected HTTPS connections by default. You can enable voice and QUIC forwarding separately.
- In **Advanced settings → Companion programs**, pause or resume individual programs. Open a program's details to see its version, developer and feedback link when available.
- The list shows protocol support and verification status. This release lists the bundled ChatRoute 0.4.0 as **Protocol v1**.

## ⚠️ Before using ChatRoute

- This optional experiment requires WinDivert 2.2 to be running and a local SOCKS5 or mixed port without authentication. ChatRoute requests administrator access at startup. The configurator leaves drivers and system proxy settings unchanged.
- Wait until ChatRoute is ready before opening Skydive or refreshing Meetings. A proxy cannot enable Meetings on an unsupported device. [See proxy coverage](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.4.0/docs/proxy-coverage.en.md)
