[简体中文](release-upload.md) | [English](release-upload.en.md) | [日本語](release-upload.ja.md)

# v1.4.0 ChatRoute 与附加程序管理

[![快速开始：查看分步教程](https://img.shields.io/badge/%E7%AC%AC%E4%B8%80%E6%AC%A1%E4%BD%BF%E7%94%A8-%E5%BF%AB%E9%80%9F%E5%BC%80%E5%A7%8B-11775B?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.4.0/README.md#%E5%BF%AB%E9%80%9F%E5%BC%80%E5%A7%8B) [![下载 Windows x64 配置器](https://img.shields.io/badge/Windows%20x64-%E4%B8%8B%E8%BD%BD%20ChatGPTLauncherSetup.exe-2563EB?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.4.0/ChatGPTLauncherSetup.exe)

**第一次使用请先看[快速开始](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.4.0/README.md#%E5%BF%AB%E9%80%9F%E5%BC%80%E5%A7%8B)。** 教程中的一行 PowerShell 命令默认下载并打开最新正式版配置器。手动下载和首次设置也有分步说明。

**从旧版升级**，双击打开新版配置器，点 **保存更改**，一起更新启动器和通知程序。[直接下载 v1.4.0 配置器](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.4.0/ChatGPTLauncherSetup.exe)

如果开启了 **应用于 Codex 环境变量**，请先保存 ChatGPT 和 Codex 中的工作。保存设置后，配置器会尝试退出 ChatGPT。

## ✨ 更新内容

- Skydive 或 Meetings 能打开却连不上网时，可以在 **代理 → 添加 ChatRoute** 中为它们单独设置代理。默认只转发部分 HTTPS 连接。语音和 QUIC 转发可单独开启。
- 在 **高级设置 → 附加程序** 中，可以逐项暂停和恢复启动。点开支持详情的程序，可查看版本、开发者和反馈入口。
- 附加程序列表会标明适配和验证状态。本版内嵌的 ChatRoute 0.4.0 显示为 **已适配**。

## ⚠️ 使用 ChatRoute 前

- 这是可选的实验功能。需要已运行的 WinDivert 2.2 和本机免认证 SOCKS5 或混合端口。组件启动时会请求管理员权限。配置器不安装驱动，不改系统代理。
- 等 ChatRoute 就绪后再打开 Skydive 或刷新 Meetings。若 Meetings 提示设备暂不支持，代理无法开启该功能。[查看代理覆盖范围](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.4.0/docs/proxy-coverage.md)
