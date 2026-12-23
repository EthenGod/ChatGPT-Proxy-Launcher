[简体中文](release-upload.md) | [English](release-upload.en.md) | [日本語](release-upload.ja.md)

[![快速开始：查看分步教程](https://img.shields.io/badge/%E7%AC%AC%E4%B8%80%E6%AC%A1%E4%BD%BF%E7%94%A8-%E5%BF%AB%E9%80%9F%E5%BC%80%E5%A7%8B-11775B?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.4.2/README.md#%E5%BF%AB%E9%80%9F%E5%BC%80%E5%A7%8B) [![下载 Windows x64 配置器](https://img.shields.io/badge/Windows%20x64-%E4%B8%8B%E8%BD%BD%20ChatGPTLauncherSetup.exe-2563EB?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.4.2/ChatGPTLauncherSetup.exe)

**第一次使用请先看[快速开始](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.4.2/README.md#%E5%BF%AB%E9%80%9F%E5%BC%80%E5%A7%8B)。** 教程中的一行 PowerShell 命令默认下载并打开最新正式版配置器。手动下载和首次设置也有分步说明。

**从旧版升级**，双击打开新版配置器，点 **保存更改**，一起更新启动器和通知程序。[直接下载 v1.4.2 配置器](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.4.2/ChatGPTLauncherSetup.exe)

如果开启了 **应用于 Codex 环境变量**，请先保存 ChatGPT 和 Codex 中的工作。保存设置后，配置器会尝试退出 ChatGPT。

## ✨ 更新内容

- 用管理员权限打开启动器时，ChatGPT 仍会尝试启动。启动器会跳过所有附加程序，避免它们跟着获得管理员权限。
- 如果无法确认启动器的权限，也会跳过附加程序。通知详情会说明原因和处理方法。请用普通权限打开启动器，检查快捷方式是否勾选了“以管理员身份运行”。

## ⚠️ ChatRoute 授权提示

ChatRoute 每次新建转发进程时仍需管理员确认。暂时不用转发时，可在 **高级设置 → 附加程序** 中关闭 ChatRoute。下次启动就会跳过它，原有设置会保留。
