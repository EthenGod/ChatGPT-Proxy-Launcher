[简体中文](release-upload.md) | [English](release-upload.en.md) | [日本語](release-upload.ja.md)

# v1.3.0 修复 Skydive 启动问题，新增错误通知

[![快速开始：查看分步教程](https://img.shields.io/badge/%E7%AC%AC%E4%B8%80%E6%AC%A1%E4%BD%BF%E7%94%A8-%E5%BF%AB%E9%80%9F%E5%BC%80%E5%A7%8B-11775B?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.3.0/README.md#%E5%BF%AB%E9%80%9F%E5%BC%80%E5%A7%8B) [![下载 Windows x64 配置器](https://img.shields.io/badge/Windows%20x64-%E4%B8%8B%E8%BD%BD%20ChatGPTLauncherSetup.exe-2563EB?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.3.0/ChatGPTLauncherSetup.exe)

**第一次使用请先看[快速开始](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.3.0/README.md#%E5%BF%AB%E9%80%9F%E5%BC%80%E5%A7%8B)。** 教程中的一行 PowerShell 命令默认下载并打开最新正式版配置器。手动下载和首次设置也有分步说明。

**从旧版升级**，双击打开新版配置器，点 **保存更改**，一起更新启动器和通知程序。[直接下载 v1.3.0 配置器](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.3.0/ChatGPTLauncherSetup.exe)

如果开启了 **应用于 Codex 环境变量**，请先保存 ChatGPT 和 Codex 中的工作。保存设置后，配置器会尝试退出 ChatGPT。

## ✨ 更新内容

- 启动失败时，点开 Windows 通知就能看到原因、解决办法和错误码。多个附加程序同时出错时，会合在一起显示。
- 在 **高级设置** 中，可以选择 Windows 启动别名不可用时按应用 ID 启动、直接运行或停止启动。
- 需要排查反复出现的错误时，可以[开启本地日志](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.3.0/docs/launcher-review.md#失败记录)。默认关闭。

## 🛠️ 修复内容

- 修复从启动器打开 ChatGPT 后，因缺少 Windows 应用身份导致 Skydive 不可用的问题。
- Windows 激活已有窗口时，避免重复打开附加程序。快捷方式正常时，跳过不必要的检查。

## ⚠️ 已知问题

- **静默启动** 暂不可用，启动时仍可能看到 ChatGPT 主窗口。
- 按应用 ID 备用启动时，云端 Codex 代理可能不生效。直接运行 ChatGPT.exe 时，Skydive 仍可能不可用。
