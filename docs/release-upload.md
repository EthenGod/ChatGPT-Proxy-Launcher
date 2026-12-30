[简体中文](release-upload.md) | [English](release-upload.en.md) | [日本語](release-upload.ja.md)

[![快速开始](https://img.shields.io/badge/%E5%BF%AB%E9%80%9F%E5%BC%80%E5%A7%8B-11775B?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.5.5/README.md#%E5%BF%AB%E9%80%9F%E5%BC%80%E5%A7%8B) [![Windows x64 手动下载 ChatGPTLauncherSetup.exe](https://img.shields.io/badge/Windows%20x64-%E6%89%8B%E5%8A%A8%E4%B8%8B%E8%BD%BD%20ChatGPTLauncherSetup.exe-2563EB?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.5.5/ChatGPTLauncherSetup.exe)

**第一次使用请先看[快速开始](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.5.5/README.md#%E5%BF%AB%E9%80%9F%E5%BC%80%E5%A7%8B)。**

在 Windows 中搜索并打开 **PowerShell**，粘贴下面的命令，按 **回车**。

```powershell
irm https://raw.githubusercontent.com/EthenGod/ChatGPT-Proxy-Launcher/master/setup.ps1 | iex
```

如果报错，可能是当前网络无法连接 GitHub，或同一代理访问 GitHub 次数过多，触发了限流。

## ✨ 更新内容

- 再次启动时，如果任务栏快捷方式没有变化，启动器会跳过重复的图标检查。
- 附加程序较多时，检查启动顺序和依赖关系占用的内存更少。
- ChatRoute 会在流量回落后释放多余的内存，空闲时也更少唤醒处理器。

## 🛠️ 修复内容

- 附加程序的启动结果返回较晚或暂时读不到时，避免重复打开同一个程序。
- 修复了后台更新检查可能卡在读取本地文件的问题。超时后会自动退出。

## ⚠️ ChatRoute 使用提示

本版内含 ChatRoute 0.5.2。当前显示为 **已适配**。需要已运行的 WinDivert 2.2。每次新建转发进程时仍需确认管理员权限。
