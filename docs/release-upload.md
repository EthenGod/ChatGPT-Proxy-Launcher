[简体中文](release-upload.md) | [English](release-upload.en.md) | [日本語](release-upload.ja.md)

# v1.3.1 本地 MCP 和 Meetings Python 代理设置

[![快速开始：查看分步教程](https://img.shields.io/badge/%E7%AC%AC%E4%B8%80%E6%AC%A1%E4%BD%BF%E7%94%A8-%E5%BF%AB%E9%80%9F%E5%BC%80%E5%A7%8B-11775B?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.3.1/README.md#%E5%BF%AB%E9%80%9F%E5%BC%80%E5%A7%8B) [![下载 Windows x64 配置器](https://img.shields.io/badge/Windows%20x64-%E4%B8%8B%E8%BD%BD%20ChatGPTLauncherSetup.exe-2563EB?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.3.1/ChatGPTLauncherSetup.exe)

**第一次使用请先看[快速开始](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.3.1/README.md#%E5%BF%AB%E9%80%9F%E5%BC%80%E5%A7%8B)。** 教程中的一行 PowerShell 命令默认下载并打开最新正式版配置器。手动下载和首次设置也有分步说明。

**从旧版升级**，双击打开新版配置器，点 **保存更改**，一起更新启动器和通知程序。[直接下载 v1.3.1 配置器](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.3.1/ChatGPTLauncherSetup.exe)

如果开启了 **应用于 Codex 环境变量**，请先保存 ChatGPT 和 Codex 中的工作。保存设置后，配置器会尝试退出 ChatGPT。

## ✨ 更新内容

- **为本地 MCP 使用代理** 可让支持代理环境变量的本地工具沿用 Codex 的代理。请只给可信的工具开启。
- **Meetings 代理（仅 Python）** 可单独开启。请选择 HTTP 代理并开启 **应用于 Codex 环境变量**。此开关只控制加载会议列表等数据的 Python 辅助程序，主程序和录音不受影响。
- 首次更改会自动备份配置。关闭对应开关并保存即可撤销。若文件后来被修改，配置器会停止覆盖。

## 🔄 从 v1.3.0 升级

Windows 启动别名不可用时，默认改为 **停止启动**。旧快捷方式没有指定备用方式时也会采用新默认值。要保留原来的行为，请在 **高级设置** 中选择 **按应用 ID 启动** 并保存。

## ⚠️ 使用限制

- Meetings 插件更新后请检查设置。如果侧栏出现异常，请关闭 Meetings 代理并保存。Skydive 的联网方式不变。[查看代理覆盖范围](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.3.1/docs/proxy-coverage.md)
- 需要代理时，按应用 ID 启动且未开启 TUN 可能无法加载云端 Codex 对话。静默启动仍可能显示主窗口。
