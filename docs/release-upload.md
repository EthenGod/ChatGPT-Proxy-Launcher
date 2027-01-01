[简体中文](release-upload.md) | [English](release-upload.en.md) | [日本語](release-upload.ja.md)

[![快速开始](https://img.shields.io/badge/%E5%BF%AB%E9%80%9F%E5%BC%80%E5%A7%8B-11775B?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.5.6/README.md#%E5%BF%AB%E9%80%9F%E5%BC%80%E5%A7%8B) [![Windows x64 手动下载 ChatGPTLauncherSetup.exe](https://img.shields.io/badge/Windows%20x64-%E6%89%8B%E5%8A%A8%E4%B8%8B%E8%BD%BD%20ChatGPTLauncherSetup.exe-2563EB?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.5.6/ChatGPTLauncherSetup.exe)

**第一次使用请先看[快速开始](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.5.6/README.md#%E5%BF%AB%E9%80%9F%E5%BC%80%E5%A7%8B)。**

在 Windows 中搜索并打开 **PowerShell**，粘贴下面的命令，按 **回车**。

```powershell
irm https://raw.githubusercontent.com/EthenGod/ChatGPT-Proxy-Launcher/master/setup.ps1 | iex
```

如果报错，可能是当前网络无法连接 GitHub，或同一代理访问 GitHub 次数过多，触发了限流。

## ✨ 更新内容

- 内含 ChatRoute 0.5.3。转发语音和共享画面时，处理数据包所需的 CPU 时间更少。

## 🛠️ 修复内容

- 修复了部分电脑通过 ChatRoute 连接时，Skydive 一直停在 **Starting voice** 的问题。

## ⚠️ ChatRoute 使用提示

如果语音仍连不上，请检查 ChatRoute 的 **WebRTC** 开关，并确认所选代理线路能双向收发 UDP。WebRTC 默认关闭。

ChatRoute 当前显示为 **已适配**。需要已运行的 WinDivert 2.2。每次新建转发进程时仍需确认管理员权限。
