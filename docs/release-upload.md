[简体中文](release-upload.md) | [English](release-upload.en.md) | [日本語](release-upload.ja.md)

[![快速开始：查看分步教程](https://img.shields.io/badge/%E7%AC%AC%E4%B8%80%E6%AC%A1%E4%BD%BF%E7%94%A8-%E5%BF%AB%E9%80%9F%E5%BC%80%E5%A7%8B-11775B?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.4.1/README.md#%E5%BF%AB%E9%80%9F%E5%BC%80%E5%A7%8B) [![下载 Windows x64 配置器](https://img.shields.io/badge/Windows%20x64-%E4%B8%8B%E8%BD%BD%20ChatGPTLauncherSetup.exe-2563EB?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.4.1/ChatGPTLauncherSetup.exe)

**第一次使用请先看[快速开始](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.4.1/README.md#%E5%BF%AB%E9%80%9F%E5%BC%80%E5%A7%8B)。** 教程中的一行 PowerShell 命令默认下载并打开最新正式版配置器。手动下载和首次设置也有分步说明。

**从旧版升级**，双击打开新版配置器，点 **保存更改**，一起更新启动器和通知程序。[直接下载 v1.4.1 配置器](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.4.1/ChatGPTLauncherSetup.exe)

如果开启了 **应用于 Codex 环境变量**，请先保存 ChatGPT 和 Codex 中的工作。保存设置后，配置器会尝试退出 ChatGPT。

## ✨ 更新内容

- 在 **高级设置 → 附加程序** 中，配置器可以联网核对 ChatRoute 的文件。与 GitHub 最新正式版一致时会显示 **发布来源匹配**。这项核对不代表每个版本都经过人工审核。

## 🛠️ 修复内容

- 修复 ChatGPT 更新后，**为本地 MCP 使用代理** 和 **Meetings 代理（仅 Python）** 同时变灰、提示“无法安全修改”的问题。
- 撤销代理设置时，会保留 ChatGPT 更新后的路径和其他设置。单独切换 Meetings 不会给新增的本地工具开启代理。

如果更新后本地 MCP 代理显示关闭，请确认工具可信，再重新开启并保存。
