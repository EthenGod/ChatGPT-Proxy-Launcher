# 开发者接入指南

面向希望随 ChatGPT 启动的程序、脚本和插件作者。后台接口仍为 v1。使用优先级或可编辑设置时，请先检查安装版本声明的能力。维护本项目请直接看[项目地图](#项目地图)和[常用修改入口](#常用修改入口)。

安装时先查询，按需部署和注册。运行时读取上下文，完成初始化后报告状态。不要每次启动插件都下载配置器、部署或注册。

可复制的 PowerShell 全流程见[自动化用法](automation-usage.md)。完整字段见[后台接口](automation-design.md)和[链式启动规范](companion-protocol-v1.md)。

## 发布版本与提醒

升级版本时同步修改 [发布级别](../tools/release-level.json)。`tag` 必须与配置器完整版本匹配。正式版修复启动失败、配置丢失或主要功能失效时用 `important`，并把 `latestImportant` 设为本版标签。普通版用 `normal` 并继承上次重要修复的标签。尚无重要版本时写空字符串。测试版用 `preview`，只填确认已经包含的重要修复。配置器和链式检查程序从各自的资源 116 读取同一份发布级别。只有记录中的完整测试版标签与当前版本一致，且修复早于该测试版时，才算已包含。无需额外联网。

新版在核对仓库、不可变发行和标签后，按完整提交号读取 `tools/release-level.json`。不从分支读取。旧附件存在时，用原来的五个字段重建字节，核对附件长度和 GitHub 公布的 SHA-256。冲突或缺少提交文件时停止检查。v1.4.2 及以前没有附件时按普通更新处理。

1. 定好版本与级别后，运行 `powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools\release-version.ps1 -Sync`。它会同步原生版本、三个清单、前端包、锁文件和三语说明中的本版链接。省略 `-Sync` 只检查。再按本版实际变化改写[中文说明](release-upload.md)和两个译本。
2. 运行 `release.cmd -TestPackage` 做隔离检查。测试包的提交号全为零，不能发布。需要内嵌 ChatRoute 时，先按[组件打包说明](chatroute.md)设置 `CHATGPT_CHATROUTE_PACKAGE`。
3. 取回上一版标签。在干净的正式提交运行 [release.cmd](../release.cmd)。版本不一致、输出目录或证据目录已存在时，脚本在编译前停止。发布前再次核对标签、提交、四个附件和校验值。
4. 只上传两个 EXE、源码 ZIP 和 `SHA256SUMS.txt`。`launcher.update.json` 和 `chatroute.build.json` 是本地核对记录，留在 `Releases/.evidence/v版本号`。正式版中文说明复制到 `Releases/README.md`，测试版复制到 `Releases/v版本号.md`。

v1.5.0 的自动检查依赖旧清单。错过 v1.5.1 的用户可从 GitHub 下载最新配置器。旧的组件来源规则也依赖旧清单。未获独立审核的组件仍显示为已适配。

[发行事件工作流](../.github/workflows/notify-release-index.yml)只在正式版公开后向审核目录发送仓库和发行的数字 ID。默认关闭。启用前须在受保护环境单独配置通知权限、确认目录已审核本程序和实际发行物。发布端不保管签名密钥。漏发事件可在目录端用相同的两个编号重新投递，不需重新发布。详见[官方签名发行索引](verification-servers.md#官方签名发行索引)。

[检查程序](../src/UpdateCheck.h) 限定主仓库及所有者数字 ID。用标签指向的提交、附件摘要、完整版本和发布状态核对推荐。分支需包含目标提交。检查异常不会显示已是最新版。只提示，不执行下载内容。

### 启动检查与修复

- 顶部的“配置器更新”只查线上版本。切换范围时立即检查，手动刷新不再写入偏好。刷新期间隐藏旧链接和旧指令。
- “立即更新”按初次读取或保存成功后重新读取的安装位置、版本和内嵌文件执行。不能用表单里的临时目录。配置器版本较低时仍须单独确认回退。
- 配置器显示窗口后异步检查。按版本、通道和分支缓存 10 分钟。手动检查会重新核对仓库、发布和标签引用，仍受限流约束。标签名、对象类型和对象摘要都相同时，可在本次进程内复用已核对的提交和更新等级文件。正式版和测试版各保留一份，最多 10 分钟。命中不续期。通过下载脚本打开时使用本次进程的来源标记。直接运行时也检查父进程。来源只改变提示方式。指令用已校验的标签和分支在本地拼接。
- [更新检查程序](../src/LauncherUpdate.cpp) 在配置器资源 113。清单与展示文件使用 114、115。启动器资源 105 保存本次构建的程序摘要。安装状态与受管文件摘要在部署根目录的 `update-install.json`。该记录只用于补装和防止覆盖，不能授予验证标记。普通更新由 Windows 接受通知后按标签去重。重要更新每次到期确认后都提醒。三种提醒范围分别记录上次成功检查的时间。断网或限流时共用重试间隔。
- 未到期时，链式调度直接跳过检查。到期后，检查程序取得实例锁，按 5 秒总预算设置计时器，再读取本次启动上下文。只有核对成功的检查才会推进成功时间。上下文校验前超时会直接退出。重试和锁的顺序见[复查启动和退出](memory-thread-review.md#复查启动和退出)。
- 启动前先比较桌面程序的最后写入时间。首次部署后或时间变化时，检查同目录管理的辅助程序，离线运行 `--repair`。启动器同时检查任务栏快捷方式。快捷方式检查结束后，只等待 1.5 秒预算中剩余的时间。时间戳未变时不解析用户配置。修复进程记录失败后，5 分钟内不重复处理。创建进程失败、路径不可用或未取得设置锁时，不写入重试时间。独立检查、查询和预检不触发修复。
- `.env` 只按用户明确保存的选项修复。代理地址取自摘要匹配的管理快捷方式，不读取登录自启参数。只补缺少或清空的代理变量。遇到其他代理地址或文件缺失时保留现状。MCP 根据 `config.toml.launcher-owner`、原备份和保存时的摘要重建原授权。保留新服务和桌面端的新路径。命令、参数或插件来源无法确认时跳过。关闭选项、移除服务或没有授权记录时不自动开启。
- [修复库](../frontend/repair/repair.rs) 与配置器共用 TOML 处理代码。只有需要写回时，修复库才通过 [C++ 接口](../src/UpdateRepair.h)交回配置内容。完整构建支持两类修复。仅使用 MSVC 的开发构建只含 `.env` 修复。测试使用隔离目录和替身，不关闭 ChatGPT，不触发真实通知。

## 1. 先选接入方式

| 扩展类型 | 选什么 | 扩展需要做什么 |
| --- | --- | --- |
| 普通程序或快捷方式，只需顺带打开 | 配置器高级页“添加程序” | 沿用 `StartupApps`，状态为 `started-unverified`，无协议依赖和重试 |
| 持续运行的插件、桌面程序 | `signal` | 初始化成功后写一次回执，继续运行 |
| 执行完即退出的脚本或任务 | `exit-code` | 等实际工作完成后返回退出码，不写回执 |
| 已有实例的单实例程序 | `signal` + `already-running` | 先与旧实例确认健康，再回报其 PID 和创建时间 |
| 无法改源码、但能确认功能已可用的程序或宿主插件 | 独立适配器 + `signal` | 通过目标或宿主公开的接口确认后回执 |

上手步骤、普通入口迁移和 Git 分支的用途见[适配指南与 AI 提示词](companion-adaptation.md)。

本项目只部署启动器，不安装 ChatGPT 或脚本运行环境。部署、注册都不会启动 ChatGPT。扩展不能把“创建 ChatGPT 进程成功”当作“ChatGPT 已登录或网络可用”。

## 2. 安装时先查询，不靠文件名猜

使用可信的配置器调用 `--headless info --result <新 JSON 文件>`，或通过下载脚本调用 `-Headless -Operation info`。**本机没有配置器或启动器时，下载入口仍可查询和部署**。

本地 EXE 要先核对来源及数值文件版本至少为 1.1.0，再调用后台命令。不要向旧 EXE 发送新参数试探支持情况。配置器不会随启动器长期留在部署目录中。

读取 `report.data.state`：`managed` 检查能力后注册；`not-deployed` 进入下一节；`legacy`、`missing` 按明确的升级或修复处理；`invalid`、`unknown` 停止自动写入。[完整状态表](companion-protocol-v1.md#查询结果形状)解释各状态。不要把所有非 `managed` 状态当成未安装。

对于 `managed`，检查 `report.data.discovery`：

- `schemaVersion == 1`，`setupApiVersions` 包含 1，`chainProtocolVersions` 包含 1。
- `capabilities` 包含 `companion-registry-v1`，以及作者清单 `requires` 中的每项能力。
- 需要程序化取得一次启动结果时，另检查 `chain-run-result-v1`。

能力不够时提示升级，不按产品版本大小猜测能力。字段位置和返回形状见[发现接口](companion-protocol-v1.md#7-对外发现与兼容)。

## 3. 没有部署时，使用最小请求

复制 [deploy-minimal-v1.json](examples/deploy-minimal-v1.json)。不要每次启动扩展都部署；安装器也不能用自己附带的旧配置器覆盖更高版本。

首次部署时会写入启动器、配套通知程序、管理快捷方式和发现信息。默认不启用代理、不建桌面和登录自启快捷方式。已有配置时保留设置。注册目录与程序文件互相独立。

1. 向用户说明要安装什么、部署到哪里。授权发生在你的安装流程中，后台接口不会再弹确认框。
2. 用此请求运行 `plan`，检查最终目录和 `data.changes`。计划只检查，不保证稍后的磁盘和权限状态。
3. 用户已经认可最终设置后，运行 `deploy`。
4. 检查退出码、`committed`、`warnings` 和 `actionsRequired`。成功后重新 `info`，再次检查协议能力，然后注册。

需要桌面入口或 Windows 登录自启时，在用户选择后显式设置 `settings.desktop` 或 `settings.startup`。代理和 `.env` 是额外功能，不是链式启动前提。[完整部署示例](examples/deploy-v1.json)会修改这些项目，不应直接当作默认安装请求。

退出码 41、70、72 或 `committed:null` 时，先查询实际状态，不循环重试部署。未知归属的文件不能靠删除来绕过保护。恢复方法见[结果处理](automation-usage.md#结果与恢复)。

## 4. 给扩展添加清单

将 `companion.json` 放在扩展的稳定安装目录，入口与清单一起升级。不要从会自动清理的临时下载目录注册。最小常驻 EXE 清单为：

```json
{
  "schemaVersion": 1,
  "id": "org.example.assistant-addon",
  "name": "Example Addon",
  "version": "1.0.0",
  "requires": ["ready-file-v1"],
  "entry": {"runtime": "exe", "path": "Addon.exe", "arguments": []},
  "readiness": {"mode": "signal", "timeoutMs": 15000}
}
```

ID 使用稳定的小写反向域名，不含版本号。入口是清单目录内的相对路径。支持的脚本类型、宿主和参数规则见[入口与参数](companion-protocol-v1.md#3-入口与参数)。

初次接入只尝试一次。可复制的[完整清单](examples/companion-v1.json)也默认关闭重试。只有通过失败清理和单实例测试后，才考虑声明安全重试。

## 5. 注册并确认入口

使用配置器的 `companion register`，或下载脚本的 `-Operation companion-register -Manifest <绝对路径>`。注册会校验并保存记录，**不会马上运行插件**。

注册后用 `companion list` 核对自己的 ID，要求 `valid:true` 和 `enabled:true`。同 ID、同路径重复注册会保留用户覆盖项；可能没有新写入，此时 `committed:false` 不是失败。不要只看这个布尔值。

用户下次通过本启动器或它创建的快捷方式打开 ChatGPT 时，扩展才会启动。从 ChatGPT 原始入口打开不会触发本链。直接运行不带参数的启动器，也不会自动加载管理快捷方式中保存的代理参数；正常使用应走已配置的快捷方式。

不要同时把同一入口放进 `StartupApps`。需要迁移时让用户或安装器处理自己拥有的旧入口，再注册。

## 6. 扩展运行时报告状态

1. 检查 `CGL_CHAIN_PROTOCOL=1` 和 `CGL_CONTEXT_FILE`。变量缺失只说明本次不是协议启动，**不代表启动器未部署**。不要在这里反复安装或递归启动启动器。
2. 读取 UTF-8 上下文，核对版本及本次身份，保存实际需要的参数和配置。文件只在本次尝试期间存在。
3. 使用 `input.arguments` 和 `input.config` 初始化真正的功能。需要连接 ChatGPT 时自行等待连接，但不得超过上下文截止时间。
4. `signal` 模式在初始化成功后写一次 `ready`。启动器继续观察关联进程 1 秒；这 1 秒计入默认 15 秒超时。
5. 初始化失败时发送 `failed`，清理自身资源并退出。配置错误不能请求重试；不要在报告失败后留着一半运行的实例。
6. `exit-code` 模式没有 `replyPath`，不调用回执函数，等待任务完成后按成功或失败退出。

PowerShell 扩展可分发并点调用 [companion-context.ps1](examples/companion-context.ps1)：

```powershell
. (Join-Path $PSScriptRoot 'companion-context.ps1')
$context = Read-CglContext
# 使用 $context.input 完成实际初始化；下面这行只能放在初始化成功后。
Send-CglReply -Context $context -Status ready
# 接着进入扩展自己的正常主循环，不要立即退出。
```

已知配置错误可调用 `Send-CglReply -Context $context -Status failed -ErrorCode invalid-config`，随后退出。复用已有实例前先确认它实际可用，再使用 `-Status already-running -ExistingProcessId <PID>`。

其他语言只需要环境变量、UTF-8 JSON 和文件操作：原样返回 `runId`、`attemptId`、`token`，先写 `reply.json.tmp` 并关闭，再同目录重命名到 `replyPath`，禁止覆盖已有回执。完整字段和限制见[上下文与回执](companion-protocol-v1.md#4-启动上下文与回执)。

## 7. 配置、升级和卸载

使用 `companion configure` 修改配置或停用；它整体替换 `overrides`，不是补丁合并。原目录升级保留 ID 和清单路径；换目录使用 `register --replace`；卸载只 `remove` 自己的 ID。[维护命令](automation-usage.md#配置停用和移除)可直接复制。

按需阅读[应用场景](companion-protocol-v1.md#8-常见接入场景)：已有实例、脚本宿主、一次性任务、多组件依赖、配置与代理、离线安装，以及升级回滚。移除注册不会停止正在运行的扩展，也不应删除共享启动器。

## 8. 接入完成前检查

- 未部署、兼容部署、旧版、文件丢失、权限失败都进入正确分支；未经用户选择不改代理、自启或 `.env`。
- 带空格和中文的路径、空参数、引号都能正确传递；使用参数数组，不经 Shell 拼接用户输入。
- 首次注册、重复注册、停用、升级和移除均有效；错误码 10 的警告没有被丢弃。
- 就绪、初始化失败、超时、已有实例都能得到准确结果。声明重试前验证整个上一轮进程族已退出。
- 验收显式链式结果时，确认 `chatgpt.processCreated` 以及自己的条目状态。该测试会真的启动 ChatGPT，不是只读检查。
- 不把令牌、上下文、代理或完整参数写进公开日志。启动器退出后没有持续健康检查。

## 修改本项目时看哪里

仓库目录和程序入口见下方的[项目地图](#项目地图)。后台接口的公共版本、能力和限制统一维护在 [AutomationContract.h](../src/AutomationContract.h)。

接口变更同步 [Schema](schemas/)、[示例](examples/)和文档。新增公共字段不能直接写入 v1。扩展私有设置优先放 `config`。接口校验与已知边界见[维护记录](automation-maintenance.md)。

新增源码、测试或文档时，更新 `tools/release-sources.ps1`。文档引用的本地文件也要随源码 ZIP 交付。编译、静态分析、完整测试和实际窗口验收的顺序见[开发命令](ui-refactor.md#开发命令)。

性能复测先运行 `cmd /c tests\test-build.cmd`。再用 `powershell -NoProfile -ExecutionPolicy Bypass -File tests\performance-tests.ps1` 单独测耗时和分配。分组、界面测量和对照方法见[性能复测入口](performance-review.md#复测入口)。

## 项目地图

以下路径都从仓库根目录起算。点击路径可以打开目录。新增或移动目录时，同步更新这里和 [源码包清单](../tools/release-sources.ps1)。[文档检查](../tests/documentation-tests.ps1)会核对目录和链接，不需要 Git。也可以用 `git ls-tree -dr --name-only HEAD` 查看上次提交的目录。

| 目录 | 用途 |
| --- | --- |
| [src/](../src/) | 启动器、部署核心、原生界面和 Windows 资源 |
| [extensions/](../extensions/) | 随项目维护的附加程序 |
| [extensions/chatroute/](../extensions/chatroute/) | ChatRoute 转发组件、控制器和清单 |
| [frontend/](../frontend/) | 配置器工程和桌面构建入口 |
| [frontend/.cargo/](../frontend/.cargo/) | Windows x64 的 Rust 编译选项 |
| [frontend/repair/](../frontend/repair/) | 离线修复库，与配置器共用 TOML 处理逻辑 |
| [frontend/setup-core/](../frontend/setup-core/) | 配置器公共 Rust 包，编译同一份 C++ 部署核心 |
| [frontend/setup-core/src/](../frontend/setup-core/src/) | 命令分流、任务队列、MCP 管理和原生调用 |
| [frontend/voice-route/](../frontend/voice-route/) | ChatRoute 和配置器共用的 UDP 选路库 |
| [frontend/voice-route/src/](../frontend/voice-route/src/) | 读取 YAML 和 JSON 节点、按需启动独立代理、转发 UDP over TCP、校验 STUN 回包和测试 ChatGPT 握手 |
| [frontend/src/](../frontend/src/) | 正式页面和模拟页面的入口 |
| [frontend/src/assets/](../frontend/src/assets/) | 附加程序示例图标 |
| [frontend/src/components/](../frontend/src/components/) | 共用控件、滚动和外观过渡 |
| [frontend/src/features/](../frontend/src/features/) | 按功能组织的页面模块 |
| [frontend/src/features/setup/](../frontend/src/features/setup/) | 设置页、更新、参数预览、附加程序和来源核验 |
| [frontend/src/i18n/](../frontend/src/i18n/) | 语言选择与文本回退 |
| [frontend/src/platform/](../frontend/src/platform/) | 窗口接口、原生服务和模拟服务 |
| [frontend/src/styles/](../frontend/src/styles/) | 页面布局和主题样式 |
| [frontend/src-tauri/](../frontend/src-tauri/) | Rust 桌面外壳、Tauri 配置和构建脚本 |
| [frontend/src-tauri/capabilities/](../frontend/src-tauri/capabilities/) | 主窗口权限 |
| [frontend/src-tauri/src/](../frontend/src-tauri/src/) | Tauri 主窗口、权限检查和事件转接 |
| [assets/](../assets/) | Windows 图标及来源说明 |
| [locales/](../locales/) | 语言登记表、翻译文本和校验规则 |
| [docs/](../docs/) | 接入指南、设计与维护记录 |
| [docs/examples/](../docs/examples/) | 部署请求、扩展清单和回执脚本示例 |
| [docs/schemas/](../docs/schemas/) | 后台部署和扩展协议的 JSON Schema |
| [tests/](../tests/) | 原生测试、隔离窗口检查和复测脚本 |
| [tests/fixtures/](../tests/fixtures/) | 合成的测试快照 |
| [tests/frontend/](../tests/frontend/) | 组件和界面交互测试 |
| [tests/rust/](../tests/rust/) | Rust 桥接契约和内嵌资源测试 |
| [tools/](../tools/) | 原生构建、翻译生成、核验和打包工具 |
| [tools/native/](../tools/native/) | 启动器、配置器和静态分析共用的 C++ 编译清单 |
| [.github/](../.github/) | GitHub 仓库配置 |
| [.github/ISSUE_TEMPLATE/](../.github/ISSUE_TEMPLATE/) | 问题反馈和功能建议表单 |
| [.github/workflows/](../.github/workflows/) | 正式发布后通知发行索引的可选工作流 |

### 常用修改入口

| 要改的部分 | 从哪里读起 |
| --- | --- |
| 性能与内存 | [性能复测](performance-review.md#复测入口)按模块列出命令和样本。[启动和后台开销](performance-startup.md)分段记录实测和代价。[资源释放和线程安全](memory-thread-review.md)说明内存、句柄和异步操作的边界。 |
| 链式程序清单 | [CompanionManifest.cpp](../src/CompanionManifest.cpp) 解析并排序。[CompanionRegistry.cpp](../src/CompanionRegistry.cpp) 检查所有权和更新冲突。[设置规范](companion-protocol-v1.md)说明可编辑字段。 |
| 附加程序核验 | [适配等级](companion-adaptation.md)区分构建、来源和项目。[验证服务器](verification-servers.md)说明签名索引、镜像及撤销。 |
| 发布和更新 | [发布级别](#发布版本与提醒)决定提醒范围。[启动检查与修复](#启动检查与修复)说明本地更新和离线修复的边界。 |
| 管理员权限 | [申请与审核规范](companion-elevation.md)规定准入条件。[离线检查工具](../tools/check-companion-elevation.cpp)核对申请和发布包。[调度器](../src/CompanionRunner.cpp)阻止附加程序继承管理员权限。 |
| 启动 ChatGPT | [ChatGPTProxyLauncher.cpp](../src/ChatGPTProxyLauncher.cpp) 查找应用、处理启动参数并创建进程。普通附加程序由 [StartupApps.cpp](../src/StartupApps.cpp) 读取，注册扩展的调度见[后台接口模块表](automation-design.md#5-模块)。 |
| 代理覆盖范围 | [分项对照](proxy-coverage.md)区分启动器、系统代理和 TUN。[代理路径与验证](launcher-review.md#代理路径与验证)说明独立进程、转发方案和验收方法。 |
| 失败通知 | [NoticeClient.h](../src/NoticeClient.h) 校验并启动独立程序。[LauncherNotice.cpp](../src/LauncherNotice.cpp) 处理通知和点击。[NoticeWindow.cpp](../src/NoticeWindow.cpp) 与 [NoticeWindow.xaml](../src/NoticeWindow.xaml) 显示详情。 |
| 通知错误与记录 | [错误码表](notice-errors.md) 按来源查原因和处理方法。[NoticeErrors.h](../src/NoticeErrors.h) 定义匹配规则。[NoticeLog.h](../src/NoticeLog.h) 处理可选的本地记录。 |
| 问题反馈 | [反馈规范](feedback.md) 定义公开字段。[Feedback.h](../src/Feedback.h) 筛选历史记录。[FeedbackDialog.tsx](../frontend/src/features/setup/FeedbackDialog.tsx) 在配置器预览摘要。 |
| 通知滚动条 | [NoticeScroll.h](../src/NoticeScroll.h) 计算滑块位置与长度。[通知测试](../tests/notice-tests.cpp) 覆盖中途反向、连续缩放和关闭动画。 |
| 多语言 | [翻译指南](translating.md)说明如何添加语言。[多语言设计](localization-design.md)说明哪些文本由前端、原生程序和下载脚本共用。 |
| 排查旧版本 | [原生配置器设计](setup-design.md)、[后台接口早期实现](automation-review.md)和[历次维护审查](maintainability-review.md)保留当时的选择。先核对文档所用的版本。 |
| 修改设置页 | [main.tsx](../frontend/src/main.tsx) 接入原生服务，[prototype.tsx](../frontend/src/prototype.tsx) 接入内存模拟服务。两者渲染同一个 [SetupPage.tsx](../frontend/src/features/setup/SetupPage.tsx)。 |
| 迁移配置器界面 | [迁移边界与验收](ui-refactor.md#更换配置器外壳与控件)。用 `frontend/desktop.ps1 -Command core` 单测不依赖界面的 [Rust 服务](../frontend/setup-core/src/service.rs)。用 `-Command host-contract` 跑[独立宿主测试](../tests/rust/setup_host_contract.rs)。 |
| 修改配置器的原生行为 | [entry.rs](../frontend/setup-core/src/entry.rs) 分流后台命令、兼容界面和默认窗口。[main.rs](../frontend/src-tauri/src/main.rs) 负责 Tauri 窗口。[ChatGPTLauncherSetup.cpp](../src/ChatGPTLauncherSetup.cpp) 实现兼容界面。默认窗口通过 [Rust 桥接层](../frontend/setup-core/src/bridge.rs) 调用 [C ABI](../src/SetupBridge.h)。 |
| 修改部署和保存 | [SetupCommandLine.cpp](../src/SetupCommandLine.cpp) 解析后台请求。后台和图形界面共用 [SetupCore.cpp](../src/SetupCore.cpp) 的预检、写入和回滚逻辑。 |
| 增加 C++ 源文件 | 在 [tools/native/](../tools/native/) 选一个清单。`shared` 由启动器和配置器共用，`launcher` 和 `setup` 分别供两者使用，`bridge` 连接界面。通知和更新程序单独构建。同步[源码包清单](../tools/release-sources.ps1)，[交付测试](../tests/delivery-tests.ps1)会检查重复和遗漏。 |
| 修改下载、构建或打包流程 | [setup.ps1](../setup.ps1) 下载并调用配置器。[build.cmd](../build.cmd) 调用 [desktop.ps1](../frontend/desktop.ps1) 构建程序。[release.cmd](../release.cmd) 是生成本地发布附件的入口。 |
| 运行检查 | [test-build.cmd](../tests/test-build.cmd) 运行隔离回归，[analyze.cmd](../tests/analyze.cmd) 运行静态分析。单独核对文档链接和示例用 [documentation-tests.ps1](../tests/documentation-tests.ps1)。 |
