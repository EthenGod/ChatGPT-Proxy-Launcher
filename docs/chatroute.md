# ChatRoute 链式转发实验

ChatRoute 是可单独注册的 Windows x64 扩展。它尝试把 Skydive 和 Meetings 原生程序的部分 HTTPS 连接交给本机 SOCKS5 代理。默认不构建、不注册。启动器和配置器不带转发代码、DLL 或驱动。

## 先确认是否适用

- 需要**已运行的 WinDivert 2.2**、同一用户的管理员授权、可信的本机免认证 SOCKS5 或混合端口。只有 HTTP 端口时不能用。扩展不安装驱动，不改系统代理、TUN、hosts 或防火墙。Windows 可能提示网络访问并生成入站规则。不要给公网放行。
- 链式 v1 先创建 ChatGPT，再按依赖派发扩展。首次启动会有等待授权的时间。**已经发出的请求不受影响**。等就绪后再打开 Skydive 或刷新 Meetings。仅激活已有 ChatGPT 窗口时可能不派发扩展。
- 代理范围限于当前用户和会话中，核验过的 `Skydive.exe` 和 `ChatGPT Meetings.exe` 新建的 IPv4 TCP 443 连接。仅转发 TLS 握手里可见的 `chatgpt.com` 和 `ab.chatgpt.com`。按域名向代理请求连接，不解密 TLS，不记录会话内容。
- 不负责 DNS、IPv6、UDP、QUIC、WebRTC、通话、屏幕共享或其他域名。Meetings 的列表还可能依赖 Python。它单独使用配置器的 [Meetings 代理（仅 Python）](automation-usage.md#本地-mcp-代理)。扩展不匹配通用 Python 进程。
- 驱动会先检查符合地址条件的出站 TCP 443 初始空 SYN。其他程序也可能增加建连延迟。先查连接归属，再核对进程和文件。首次命中时读取目标文件，之后只缓存仍存活的进程。每次最多同时处理 16 条连接。每条使用独立的本地监听和两个工作线程。监听绑定原始本机网卡地址，只接收与预期远端地址和端口一致的连接。
- 已接管的连接遇到未知域名、加密或缺少域名、代理拒绝时会断开。归属不明、文件更新、达到上限或转发进程退出时，连接可能直连。**不能用它保证所有流量都走代理**。本机代理还可能按自己的规则选择直连。

## 单独构建

使用可信来源的两个目标程序和 WinDivert 2.2.2-A x64。建一个 SDK 目录，直接放入原版 `WinDivert.dll`、`windivert.h` 和 `LICENSE`。[构建脚本](../extensions/chatroute/build.ps1)核对 DLL 和头文件的 SHA-256。构建时固定两个目标程序的文件摘要。程序升级后重新核对来源，再构建新包。不要放入驱动文件。

在仓库根目录运行 PowerShell，按需替换示例路径和端口。加上 `-RequestElevation` 表示每次新建转发进程时允许请求 UAC。省略时普通用户启动会报告权限不足。不要以管理员身份启动 ChatGPT。

```powershell
$manifest = & .\extensions\chatroute\build.ps1 -Sdk 'D:\SDK\WinDivert' -SkydiveExe 'D:\Trusted\Skydive.exe' -MeetingsExe 'D:\Trusted\ChatGPT Meetings.exe' -SocksPort 1080 -RequestElevation
$package = Split-Path $manifest
$exe = Join-Path $package 'ChatRoute.exe'
$check = Start-Process -FilePath $exe -ArgumentList '--check' -WindowStyle Hidden -Wait -PassThru
if ($check.ExitCode -ne 0) { throw "ChatRoute preflight failed ($($check.ExitCode))" }
```

输出到新建的 `work\chatroute-…\package`。保留整个目录。长期使用前移到只有自己和管理员能写入的本地固定位置，更新上面的三个路径变量。不要将 EXE 另放入普通附加程序目录。不要分享带本机配置的包。

`--check` 只检查包内 DLL、驱动服务状态和清单所指端口的 SOCKS5 握手。退出码 0 表示检查通过，2 表示参数或清单错误，5 表示 DLL 或过滤条件不可用，6 表示驱动未运行或不可查询，7 表示本机代理不可用。它不打开驱动，也不检验外网。

## 交给启动器管理

先执行[本地配置器命令](automation-usage.md#本地配置器命令)中的 PowerShell 函数定义，取得 `$info`。只用核对过的配置器。将 `$manifest` 指向最终目录的 `companion.json`，再运行以下代码。注册不会启动应用。

```powershell
$id = 'io.github.ethengod.chatroute'
$d = $info.data.discovery
if ($info.data.state -ne 'managed' -or $d.schemaVersion -ne 1 -or
    $d.setupApiVersions -notcontains 1 -or $d.chainProtocolVersions -notcontains 1 -or
    $d.capabilities -cnotcontains 'companion-registry-v1' -or
    $d.capabilities -cnotcontains 'ready-file-v1') { throw 'Incompatible launcher' }
$manifest = (Resolve-Path -LiteralPath $manifest).Path
$registered = Invoke-CglLocal @('companion', 'register', '--manifest', ('"' + $manifest + '"'))
$listed = Invoke-CglLocal @('companion', 'list')
$item = @($listed.data.entries | Where-Object { $_.id -ceq $id })
if ($item.Count -ne 1 -or !$item[0].valid -or !$item[0].enabled) { throw 'Check registration' }
```

下次由启动器新建 ChatGPT 时，扩展按[清单](../extensions/chatroute/companion.json)运行。只尝试一次，最多等待 30 秒，也受全链剩余预算限制。取消授权只影响本项和依赖它的后续项。需要等它的扩展可按[链式规范](companion-protocol-v1.md)将它列入依赖。

| 操作 | 如何判断 |
| --- | --- |
| 就绪 | 普通权限的控制进程确认 ChatGPT、驱动句柄、转发进程心跳和本机代理握手后提交 `ready`。就绪不代表业务联网成功。 |
| 重复派发 | 同一会话、同一路径和端口的健康实例返回 `already-running`，附原控制进程的 PID 和创建时间。端口变化时先停旧实例。 |
| 查看当前状态 | 将上面 `Start-Process` 中的参数换成 `--status`。0 表示心跳和本机代理正常，3 表示未找到可核验的本包实例，4 表示尚未就绪或不可用。 |
| 立即停止 | 用原包执行 `--stop`。0 表示控制进程已退出，3 表示未找到实例，4 表示等待超时。正在转发的连接会断开。正常情况下，完全退出 ChatGPT 后两个进程会自行退出。 |
| 停用或恢复 | 用[配置请求](automation-usage.md#配置停用和移除)将 `overrides.enabled` 设为 `false` 或 `true`。请求会替换整份覆盖项。若覆盖 `config`，完整保留整数 `socksPort` 和布尔值 `requestElevation`。保留唯一入口参数 `--chain`。 |
| 移除 | 执行 `Invoke-CglLocal @('companion', 'remove', '--id', $id)`。停用和移除只影响以后派发。若要立即退出，先用原包停止。迁移到新包时先停旧包，再显式指定 `--replace` 重新注册，并复查列表和覆盖项。 |

`proxy-unavailable` 先检查 SOCKS5 端口。遇到 `permission-denied` 或 `elevation-cancelled`，核对清单和授权。遇到 `driver-unavailable` 或 `library-invalid`，核对现有驱动和 SDK。遇到 `instance-busy` 或 `config-conflict`，检查原包是否仍在运行。`chat-unavailable` 表示未找到当前用户的桌面应用。`worker-timeout` 或 `worker-not-ready` 表示转发进程未按时就绪。不要反复启动 ChatGPT。

## 验证边界

常规测试不加载驱动，不弹 UAC，不注册到实际部署。运行 `tests\test-build.cmd` 后可分别复查。

- `work\chain-tests.exe "%CD%\work" --chatroute` 用真实注册接口和调度器，转发进程使用替身。覆盖就绪、复用、配置冲突、拒绝、超时、提前退出、停用、移除和宿主退出。
- `work\tls-route-tests.exe --loopback` 用真实转发函数和本地模拟 SOCKS5 服务检查域名、双向字节、拒绝和未知域名。无参数时只检查握手解析。
- [早期独立试验](launcher-review.md#不开-tun-的分项验证)观察到 Skydive 可用、Meetings 仅部分可用。链式扩展也已在隔离注册目录配合正在运行的 ChatGPT 做过短时验证。真实转发进程就绪、再次派发复用、移除注册后继续工作、显式停止均通过。观察到经过代理的 HTTPS 回包。两个页面能加载，Meetings 仍提示无法检查可用性。未验证从冷启动开始的第一条请求。
- 复测时分别核对连接归属、代理选路及回包、已保存任务、日历和笔记可用性。Meetings 插件可从原生程序读取缓存的资格判断，账号上下文或客户端版本不匹配时也可能未决。单凭日历状态不能判断笔记是否可用。验证完停止扩展。只处理本次实验新增且路径和创建事件都匹配的防火墙规则。
