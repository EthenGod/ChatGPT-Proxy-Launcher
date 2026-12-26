[简体中文](README.md) | [English](README.en.md) | [日本語](README.ja.md)

# ChatGPT 轻量启动器

用于 Windows x64 的非官方 ChatGPT 启动器。支持为 ChatGPT 指定代理、创建桌面快捷方式和设置登录自启。启动后即退出，不修改系统代理。

## 快速开始

[![小黑盒 | 查看简要使用教程](https://img.shields.io/badge/%E5%B0%8F%E9%BB%91%E7%9B%92-%E6%9F%A5%E7%9C%8B%E7%AE%80%E8%A6%81%E4%BD%BF%E7%94%A8%E6%95%99%E7%A8%8B-1F2328?style=for-the-badge)](https://www.xiaoheihe.cn/app/bbs/link/196448409)

**开始前：**按键盘上的 **Windows 徽标键（Win）**，输入 `ChatGPT`。如果能找到并打开 ChatGPT 桌面应用，就可以继续。如果平时只在浏览器里用 ChatGPT，请先从 [ChatGPT 官方下载页](https://chatgpt.com/download/) 安装 Windows 版。本工具只负责设置启动方式。

下面两种方式打开的是同一个配置器。**选一种就行，推荐方式一。**

### 方式一：用 PowerShell 一行打开（推荐）

1. 按 **Win**，输入 `Windows PowerShell`，点击搜索结果中的 **Windows PowerShell**。用系统自带的版本即可；如果想用 PowerShell 7，可从 [PowerShell 7 官方发布页](https://github.com/PowerShell/PowerShell/releases/latest) 下载。
2. 点下面代码框右上角的复制按钮。如果没看到按钮，用鼠标从 `irm` 选到最后的 `iex`，按 **Ctrl+C** 复制。

   ```powershell
   irm https://raw.githubusercontent.com/EthenGod/ChatGPT-Proxy-Launcher/master/setup.ps1 | iex
   ```

3. 点击刚打开的 PowerShell 窗口，按 **Ctrl+V** 粘贴，再按 **Enter（回车）** 运行。

   如果提示缺少 WebView2，输入 **1** 并按回车安装（推荐）。想直接用兼容界面继续设置，可以输入 **2** 并按回车。

4. PowerShell 会显示获取版本、下载和校验的进度。等 **ChatGPT Launcher** 配置窗口出现，继续看下面的 **“打开后怎么设置”**。先别关 PowerShell，退出配置器后会自动清理并关闭。

如果出现报错而没有打开配置器，可以改用方式二。

### 方式二：手动下载并打开

[![打开 ChatGPT 轻量启动器的最新版下载页](https://img.shields.io/badge/GitHub-%E6%89%93%E5%BC%80%E6%9C%80%E6%96%B0%E7%89%88%E4%B8%8B%E8%BD%BD%E9%A1%B5-2563EB?style=for-the-badge&logo=github)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/latest)

1. 点击上方蓝色按钮（或[点这里打开下载页](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/latest)）。向下翻到 **Assets（附件）**；如果没看到文件列表，点一下 **Assets** 展开。
2. 点击 **`ChatGPTLauncherSetup.exe`** 下载。只需这一个文件，不用下载另一个 EXE 或源码 ZIP。
3. 等下载完成，在浏览器按 **Ctrl+J** 打开下载记录。找到 `ChatGPTLauncherSetup.exe`，点击旁边的文件夹图标或“在文件夹中显示”。
4. 在打开的文件夹里双击刚下载的文件。看到 **ChatGPT Launcher** 配置窗口后，按下面的步骤设置。缺少 WebView2 的电脑会自动打开兼容界面。

### 打开后怎么设置（两种方式相同）

配置器默认跟随 Windows 界面语言，支持简体中文、English 和日本語；没有匹配语言时显示中文。右上角可以切换语言，也可以选择 **跟随系统**。选择会自动记住，不需要重新部署。

1. **选择什么时候启动。** 找到 **登录时启动**。想让 ChatGPT 每次登录电脑时打开，就保持开启；只想自己手动打开，就点击右侧开关把它关闭。
2. **在桌面放一个启动图标。** 打开 **桌面快捷方式**，方便稍后双击启动。不想创建就保持关闭。下面灰色的 **静默启动** 暂不可用，跳过即可。
3. **设置代理。** 需要代理时：
   - 先打开平时用的代理软件，让它保持运行，再回到配置器，打开 **代理** 右侧的开关。
   - 在 **协议** 中选择代理软件提供的类型。例如，软件显示“HTTP 端口”，就选 **HTTP**。如果代理软件就在这台电脑上，**地址** 保留默认的 `127.0.0.1`。
   - 打开代理开关时会检测一次端口，也可点击端口框右侧的 **检测端口** 按钮。请核对检测结果；识别错误时，按代理软件中所选协议的端口号修改。右下角提示可点开查看检测来源，检测成功不代表联网成功。
   - **应用于 Codex 环境变量** 默认开启。它把同一代理写入 Codex 的 `.env`。点击旁边的 **?** 可查看说明。
   - **修复云端 Codex 对话无法连接** 默认开启，可以单独关闭。保存后，用配置好的快捷方式启动 ChatGPT，新进程可使用所选的 HTTP 或 HTTPS 代理。代理地址须免填账号和密码，国际化域名请用 Punycode 填写。新进程继承已有的 `NO_PROXY`。如果启动参数指定了要绕过的地址，Node 进程沿用原有的代理环境变量。点击旁边的 **?** 可查看说明。
   - **为本地 MCP 使用代理** 和 **Meetings 代理（仅 Python）** 可单独开启。只给可信的本地工具开启。Meetings 包含主程序和 Python 辅助程序。后一个开关只让 Python 辅助程序通过 HTTP 代理加载会议列表等数据，主程序和录音不受影响。关闭对应开关并保存即可撤销。
4. **保存设置。** 下方的 **启动参数预览** 会自动更新，不用在里面打字。第一次使用可以跳过 **高级设置**，直接点右下角 **部署并保存**。如果以前部署过，按钮叫 **保存更改**。
5. **如果保存后提示检查登录自启：**点 **打开启动应用设置**，确认 Windows 中 **ChatGPT** 的开关为**关**、**ChatGPT Launcher** 的开关为**开**。也可通过底部的 **查看详情** 返回这条提示。
6. **关闭配置器。** 回到配置器，看到 **已保存** 后点 **完成**，不用再部署一次。用方式一的用户，PowerShell 会先清理临时下载文件，再显示 Star 提示。按任意键会立即打开本项目主页并退出；不操作则在 10 秒后自动打开并退出。只想退出、不打开网页时，直接关闭 PowerShell 窗口。若下载、校验或清理失败，会保留窗口显示错误。
7. **试着启动。** 保存设置不会立即打开 ChatGPT。如果创建了桌面图标，回到桌面双击 **ChatGPT Launcher**。如果 ChatGPT 已在运行，先完整退出它，再双击图标。如果只开启了登录自启，下次登录 Windows 时会自动尝试启动。

**Skydive 提示“该进程没有程序包标识符”时**，先保存工作，完全退出 ChatGPT，再通过更新后的快捷方式启动。启动器会先使用 Windows 注册的 `chatgpt-desktop.exe` 别名。

**Skydive 或 Meetings 能打开却连不上网时**，它们可能绕过主程序的代理。需要代理时，检查网络工具是否接管了这两个程序。查看[启动器、系统代理与 TUN 的覆盖范围](docs/proxy-coverage.md)。

在 **高级设置 → Windows 启动别名不可用时** 选择备用方式。保存后，桌面和登录自启快捷方式都会应用这个选择。别名正常时不受影响。

- **停止启动（默认）** 不再尝试其他入口，也不打开附加程序。
- **按应用 ID 启动** 保留应用包身份和普通代理参数。Windows 选择工作目录，启动器无法单独设置云端 Codex 代理。若 Windows 复用已有进程或无法确认新进程，就跳过附加程序。
- **直接启动 ChatGPT.exe** 沿用旧版方式，保留云端 Codex 代理和工作目录。Skydive 可能无法打开。

1.3.0 默认按应用 ID 启动。升级后，旧快捷方式没有指定备用方式时，别名不可用就会停止启动。要继续按应用 ID 启动，请重新选择并保存。

如果 Windows 拒绝创建进程，启动器直接返回错误。

**启动失败时**，默认会收到一条 Windows 通知。点开可查看原因、处理建议和错误代码，也可以复制详情。附加程序的问题会合成一条通知。系统明确禁用通知或发送失败时，程序会尝试直接打开详情。勿扰模式可能只将通知放进通知中心。

新版配置器保存时会把 `ChatGPTLauncherNotice.exe` 放在启动器旁。首次发送通知时，它会为当前用户注册点击入口。成功启动时它不会运行。单独下载启动器仍能启动 ChatGPT，但没有图形报错。需要通知时，请用配置器保存一次。

需要排查反复失败时，在通知程序所在目录打开 PowerShell，运行 `.\ChatGPTLauncherNotice.exe --log-on`。用 `.\ChatGPTLauncherNotice.exe --log-off` 停止记录。默认关闭。开启后会记录收到的失败摘要和通知处理结果，保存在 `%LOCALAPPDATA%\ChatGPTLauncher.Notice`，最多 256 KiB。不保存程序名、路径、启动参数或代理信息。停止记录后保留已有文件。

收不到通知时，先打开通知中心。找不到时，请用原配置器[核对两个程序](docs/launcher-review.md#如何核对文件)。查原因和解决办法，见[错误码表](docs/notice-errors.md)。

旧版图标可能仍叫 **ChatGPT Proxy Launcher**。用新版配置器保存后，本工具管理的快捷方式会改用新名称。

**以后想改设置：**用方式一重新运行命令，或用方式二再次双击下载好的配置器。改完点 **保存更改** 即可。

如果配置器已经打开，再次运行会显示原窗口。如果它开在同一账户的另一个 Windows 会话，请切回那个会话继续设置。

**如果开启了 Codex 的 .env 配置：**先保存 ChatGPT 和 Codex 中的工作。配置器保存成功后会尝试退出整个 ChatGPT 桌面应用，最多等待 10 秒。请根据底部提示重新打开 ChatGPT；如果提示未能确认已退出，请先手动完全退出。配置器会在 `%USERPROFILE%\.codex\.env` 中更新 `all_proxy`、`ALL_PROXY`、`HTTP_PROXY` 和 `HTTPS_PROXY`，缺少的变量会补上，其他内容保留。这项设置独立于启动器参数，不作用于 Chat。关闭选项后再保存，只停止更新，不删除已写入的内容；更换代理端口时请重新保存。它可能有助于解决 Codex 的重连问题，但不保证联网成功。

## 使用说明

想帮忙添加或改进翻译，请看[社区翻译指南](docs/translating.md)。只需编辑语言文件，无需修改 C++。

### 启动 ChatGPT 时一起打开插件或其他程序

请用普通权限打开启动器。以管理员身份运行时，启动器会跳过所有附加程序。程序的验证标记不代表它已获得管理员权限。

启动器会先启动已适配的程序，再打开普通快捷方式。需要其他程序先就绪时，先等它就绪。同等条件下按程序声明的优先级启动。

如果配置器带有 ChatRoute，可在 **代理 → 添加 ChatRoute** 中检查本机 SOCKS5 或混合端口，确认后加入链式启动。需要已运行的 WinDivert 2.2。每次新建转发进程时会请求管理员权限。可在原处移除。[适用范围和限制](docs/chatroute.md#通过配置器添加)

1. 打开配置器，展开 **高级设置**。**附加程序** 会列出启动目录中的入口和已注册的扩展。点程序可查看名称、路径、参数和开发者提供的信息。增删或替换文件后，点刷新重新核对。
   - **未适配** 包括普通启动项和无法确认清单的程序。
   - **已适配** 表示已注册，启动清单有效。
   - **已验证** 表示程序文件和清单还与内置的[公开目录](https://github.com/EthenGod/ChatGPT-Launcher-Verified-Programs)相符。点详情里的 **验证记录** 可以核对来源。
   - **发布来源匹配** 表示文件与指定 GitHub 仓库的最新正式版一致。维护者没有逐版审核。请只运行信任的程序。
2. 点 **添加程序…**，选中插件平时用来启动的文件（支持类型见下表），再点 **打开**。配置器会为它创建快捷方式；如果选的是已有快捷方式，就复制一份。原文件不移动，同名文件不会被覆盖。
3. 添加立即生效。第一次使用或从旧版升级时，还需点底部 **部署并保存**（已部署过则点 **保存更改**）。之后通过本工具的桌面快捷方式或登录自启打开 ChatGPT，就会一起打开附加程序。从 ChatGPT 官方图标启动不会触发。
4. 用程序右侧的开关选择是否跟随启动。开关立即保存，下次启动时生效。停用不会关闭正在运行的程序。普通入口停用后会移到启动目录的 `.cgl-disabled` 子目录，重新启用时移回。已注册的扩展会保留原设置。
5. 要移除普通程序，点添加按钮旁的文件夹图标 **打开启动目录**，把对应入口移出目录。也可以直接放入支持的文件。如果插件依赖其他文件，建议添加快捷方式，保留插件原来的位置。已注册的扩展通过其安装工具管理。

启动目录是 `%LOCALAPPDATA%\ChatGPTProxyLauncher\StartupApps`，不是 Windows 自启文件夹。只处理第一层的本机程序、脚本，以及指向它们的普通快捷方式。每次通过启动器成功创建 ChatGPT 进程后都会尝试启动这些入口，不等窗口加载，也不检查插件是否已经运行。

| 选择的文件 | 打开方式 |
| --- | --- |
| `.exe`、`.lnk` | 直接启动程序，或使用指向本表中程序、脚本的普通快捷方式。 |
| `.bat`、`.cmd`、`.ps1` | 批处理使用 cmd；PS1 使用 Windows PowerShell，遵循本机执行策略。批处理需要的参数请写在文件内。 |
| `.vbs`、`.js`、`.wsf` | 使用 Windows Script Host。电脑需启用相应脚本引擎。这里的 JS 是传统 Windows JScript。 |
| `.py`、`.pyw` | 需要 Python。`.py` 使用 `python.exe`，无控制台脚本 `.pyw` 使用 `pythonw.exe`。 |
| `.cjs`、`.mjs` | 需要 Node.js（`node.exe`）。若插件用 Node.js 运行普通 `.js`，请选择它原有的 Node.js 启动快捷方式。 |
| `.jar` | 需要 Java（`java.exe`），只适合本身能用 `java -jar` 启动的程序包。 |

提示找不到 Python、Node.js 或 Java 时，请确认对应程序已安装、其目录在 Windows 的 `PATH` 中，然后重新打开配置器。也可以选择已有快捷方式，让它直接指向插件使用的解释器 EXE，并在参数里指定脚本。这也适用于 Python 虚拟环境和需要特定版本的插件。工具不会自动安装运行环境。

### 其他设置

- **版本信息：** 标题旁显示配置器自身版本，标题下显示已部署启动器的版本，打开配置器和保存后自动检查。旧版没有版本信息时显示“版本无法识别”；用新版配置器保存一次后即可读取新版启动器的版本。这里显示的是本机部署版本，不是联网检查最新版本。
- **代理端口：** 自动检测限于本机地址 `127.0.0.1` 或 `localhost` 的 HTTP、SOCKS5 代理。可识别 Clash Verge Rev、FlClash、Clash for Windows 和 v2rayN 的常见配置。检测到端口不代表联网成功。若 ChatGPT 已在运行，请完整退出后再通过启动器启动，以使用新的启动参数。
- **桌面快捷方式：** 默认不创建。开启后，保存配置会同步更新快捷方式的目标和参数；关闭后再保存，只移除本工具管理的桌面快捷方式。
- **静默启动：** 暂不可用，开关已置灰。旧配置中的勾选状态会保留，但不能保证隐藏主窗口。
- **任务栏图标：** ChatGPT 更新后，如果图标空白，可通过本启动器启动一次。它会检查开始菜单快捷方式，确认属于 ChatGPT 才尝试修复；独立固定到任务栏的旧快捷方式不在修复范围内。详见[任务栏图标修复说明](docs/taskbar-repair.md)。

## 命令行用法

如需手动配置，可从同一发布页下载独立的 `ChatGPTProxyLauncher.exe`。以下示例使用本机 HTTP 代理，请将端口换成代理软件显示的值：

```cmd
ChatGPTProxyLauncher.exe --proxy-server=http://127.0.0.1:7897
```

在命令提示符中，将 `--launcher-check` 放在第一个参数位置，可查看程序路径和待传参数。此模式不会启动 ChatGPT 或修改快捷方式：

```cmd
ChatGPTProxyLauncher.exe --launcher-check --proxy-server=http://127.0.0.1:7897 > check.txt
```

`check.txt` 含实际路径和完整参数，分享前请移除个人路径、私人代理地址和凭据。

## 从源码构建

[项目地图](docs/developer-guide.md#项目地图)列出了仓库目录，以及启动器、配置器和测试的源码入口。

**供脚本和插件作者使用：** v1.1.0 起支持后台部署、部署查询，以及带启动确认和有限重试的插件接口。先看[开发者接入指南](docs/developer-guide.md)，完整命令见[自动化用法](docs/automation-usage.md)。在线命令需要对应脚本及 EXE 已发布到 GitHub。普通用户继续使用上面的配置器步骤即可。

完整构建需要 Visual Studio 2022 Build Tools 的 C++ 工具、Windows SDK、Node.js（24.x 从 24.15 起，或 26 及以上版本），以及 Rust 1.99 以上的 MSVC 工具链（含 Clippy、rustfmt）。先安装锁定的前端依赖：

```powershell
cd frontend
npm ci
cd ..
```

然后在项目根目录运行。仅构建独立启动器或旧 GUI 时，不需要 Node.js 和 Rust。Rust 不在 PATH 时，见[工具链配置](docs/ui-refactor.md#开发命令)。

| 命令 | 用途 |
| --- | --- |
| `cmd /c build.cmd` | 构建启动器、通知程序和图形配置器，产物在 `outputs/`。 |
| `cmd /c build.cmd native` | 单独构建旧 GUI，配置器在 `work/ui-native/`，不替换默认配置器。 |
| `cmd /c build.cmd launcher` | 构建启动器和配套通知程序，产物在 `outputs/`。 |
| `cmd /c tests\test-build.cmd` | 重新构建并运行隔离测试，不启动 ChatGPT，不修改真实自启项。 |
| `cmd /c tests\analyze.cmd` | 运行 C++ 静态分析、TypeScript、Rust 格式与 Clippy 检查。 |
| `cmd /c release.cmd` | 构建、测试并生成本地发布附件，存入 `Releases/v版本号/`。不会上传到 GitHub。 |

## 许可证

本项目代码使用 [GNU GPL 第 3 版](LICENSE)（仅此版本，`GPL-3.0-only`）。ChatGPT 名称和图标的相关权利归 OpenAI 所有，图标不在本项目代码许可证的授权范围内。详见[图标来源与权利说明](assets/README.md)。
