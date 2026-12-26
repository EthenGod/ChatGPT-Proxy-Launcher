[简体中文](release-upload.md) | [English](release-upload.en.md) | [日本語](release-upload.ja.md)

[![快速开始：查看分步教程](https://img.shields.io/badge/%E7%AC%AC%E4%B8%80%E6%AC%A1%E4%BD%BF%E7%94%A8-%E5%BF%AB%E9%80%9F%E5%BC%80%E5%A7%8B-11775B?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.5.1/README.md#%E5%BF%AB%E9%80%9F%E5%BC%80%E5%A7%8B) [![下载 Windows x64 配置器](https://img.shields.io/badge/Windows%20x64-%E4%B8%8B%E8%BD%BD%20ChatGPTLauncherSetup.exe-2563EB?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.5.1/ChatGPTLauncherSetup.exe)

**第一次使用请先看[快速开始](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.5.1/README.md#%E5%BF%AB%E9%80%9F%E5%BC%80%E5%A7%8B)。** 教程中的一行 PowerShell 命令默认下载并打开最新正式版配置器。手动下载和首次设置也有分步说明。

**从旧版升级**，双击打开新版配置器，点 **保存更改**，一起更新启动器和通知程序。[直接下载 v1.5.1 配置器](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.5.1/ChatGPTLauncherSetup.exe)

如果开启了 **应用于 Codex 环境变量**，请先保存 ChatGPT 和 Codex 中的工作。保存设置后，配置器会尝试退出 ChatGPT。

## 📌 重要更新

**建议在下一版发布前升级到 v1.5.1。** v1.5.0 的自动检查依赖旧版清单。下一版起将不再附带清单。如果错过提醒，可从 [GitHub 发行页](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/latest) 下载最新配置器。

## ✨ 更新内容

- 配置器和启动器都能识别后续版本的更新提醒。检查时无需单独下载更新清单。
- 指定分支时，检查更新更快。发行标签和分支记录指向不同提交时，不再提示安装该版本。
- 核验附加程序时，如果联网期间文件已被替换或验证缓存已清空，配置器会丢弃旧结果。

## ⚠️ ChatRoute 使用提示

本版内含 ChatRoute 0.5.0。它采用新的启动规则，当前显示为 **已适配**。需要已运行的 WinDivert 2.2。每次新建转发进程时仍需确认管理员权限。
