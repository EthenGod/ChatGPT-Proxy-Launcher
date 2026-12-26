[简体中文](release-upload.md) | [English](release-upload.en.md) | [日本語](release-upload.ja.md)

[![快速开始：查看分步教程](https://img.shields.io/badge/%E7%AC%AC%E4%B8%80%E6%AC%A1%E4%BD%BF%E7%94%A8-%E5%BF%AB%E9%80%9F%E5%BC%80%E5%A7%8B-11775B?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.5.0/README.md#%E5%BF%AB%E9%80%9F%E5%BC%80%E5%A7%8B) [![下载 Windows x64 配置器](https://img.shields.io/badge/Windows%20x64-%E4%B8%8B%E8%BD%BD%20ChatGPTLauncherSetup.exe-2563EB?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.5.0/ChatGPTLauncherSetup.exe)

**第一次使用请先看[快速开始](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.5.0/README.md#%E5%BF%AB%E9%80%9F%E5%BC%80%E5%A7%8B)。** 教程中的一行 PowerShell 命令默认下载并打开最新正式版配置器。手动下载和首次设置也有分步说明。

**从旧版升级**，双击打开新版配置器，点 **保存更改**，一起更新启动器和通知程序。[直接下载 v1.5.0 配置器](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.5.0/ChatGPTLauncherSetup.exe)

如果开启了 **应用于 Codex 环境变量**，请先保存 ChatGPT 和 Codex 中的工作。保存设置后，配置器会尝试退出 ChatGPT。

## ✨ 更新内容

- 配置器打开时会检查更新，可选择仅正式版或包含测试版。双击打开时可前往 GitHub 下载。用 PowerShell 打开时，可复制新版命令，关闭配置器后再运行。
- 只有本机启动器需要升级时，点 **立即更新** 即可。未保存的设置会留在界面上。
- 安装或升级后，**启动器更新检查** 默认每 24 小时在下次启动时检查一次，只提醒重要更新。漏过重要修复时，会推荐最新正式版。可在 **高级设置 → 附加程序** 中调整或关闭。
- 附加程序按依赖关系和优先级启动。打开程序详情可查看说明、修改支持的设置。ChatRoute 可以单独重启。
- 附加程序详情会显示验证依据。默认通过 GitHub 核对。使用其他维护者的签名目录时，可以选择镜像或自定义 HTTPS 服务器。
- ChatGPT 桌面端更新后，启动器会尝试恢复你之前开启的 Codex、本地 MCP 和 Meetings Python 代理设置。

## ⚠️ ChatRoute 使用提示

本版内含 ChatRoute 0.5.0。它采用新的启动规则，当前显示为 **已适配**。需要已运行的 WinDivert 2.2。每次新建转发进程时仍需确认管理员权限。
