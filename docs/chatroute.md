# ChatRoute 链式转发实验

ChatRoute 是可单独注册的 Windows x64 扩展。它尝试把 Skydive 和 Meetings 原生程序的部分 HTTPS 连接交给本机 SOCKS5 代理。默认不构建、不注册。启动器和配置器不带转发代码、DLL 或驱动。

## 先确认是否适用

- 需要**已运行的 WinDivert 2.2**、同一用户的管理员授权、可信的本机免认证 SOCKS5 或混合端口。只有 HTTP 端口时不能用。扩展不安装驱动，不改系统代理、TUN、hosts 或防火墙。Windows 可能提示网络访问并生成入站规则。不要给公网放行。
- 链式 v1 先创建 ChatGPT，再按依赖派发扩展。首次启动会有等待授权的时间。**已经发出的请求不受影响**。等就绪后再打开 Skydive 或刷新 Meetings。仅激活已有 ChatGPT 窗口时可能不派发扩展。
- 代理范围限于当前用户和会话中，核验过的 `Skydive.exe` 和 `ChatGPT Meetings.exe` 新建的 TCP 443 连接。只转发 TLS 握手里可见的 `chatgpt.com` 和 `ab.chatgpt.com`。按域名向代理请求连接，不解密 TLS，不记录会话内容。
- 支持 IPv4。实验性支持源和目标都在 `2000::/3` 范围内的 IPv6 连接。两种地址都通过 IPv4 回环连接代理，由代理按域名选择出口。没有 IPv6 路由时，应用可能连初始包都发不出。不能据此获得 IPv6 出口。
- 不负责 DNS、UDP、QUIC、WebRTC、通话、屏幕共享或其他域名。Meetings 的列表还可能依赖 Python。它单独使用配置器的 [Meetings 代理（仅 Python）](automation-usage.md#本地-mcp-代理)。扩展不匹配通用 Python 进程。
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
| 查看分项计数 | 在 PowerShell 运行 `& $exe --stats | Out-String`。结果只写标准输出。按程序分别统计，退出即清空。 |
| 立即停止 | 用原包执行 `--stop`。0 表示控制进程已退出，3 表示未找到实例，4 表示等待超时。正在转发的连接会断开。正常情况下，完全退出 ChatGPT 后两个进程会自行退出。 |
| 停用或恢复 | 用[配置请求](automation-usage.md#配置停用和移除)将 `overrides.enabled` 设为 `false` 或 `true`。请求会替换整份覆盖项。若覆盖 `config`，完整保留整数 `socksPort` 和布尔值 `requestElevation`。保留唯一入口参数 `--chain`。 |
| 移除 | 执行 `Invoke-CglLocal @('companion', 'remove', '--id', $id)`。停用和移除只影响以后派发。若要立即退出，先用原包停止。迁移到新包时先停旧包，再显式指定 `--replace` 重新注册，并复查列表和覆盖项。 |

`proxy-unavailable` 先检查 SOCKS5 端口。遇到 `permission-denied` 或 `elevation-cancelled`，核对清单和授权。遇到 `driver-unavailable` 或 `library-invalid`，核对现有驱动和 SDK。遇到 `instance-busy` 或 `config-conflict`，检查原包是否仍在运行。`chat-unavailable` 表示未找到当前用户的桌面应用。`worker-timeout` 或 `worker-not-ready` 表示转发进程未按时就绪。不要反复启动 ChatGPT。

## 如何判断是否接通

`ipv4` 和 `ipv6` 统计核验通过的初始包，重传可能重复计数。`skipped` 表示没有空位或本地转发准备失败。`accepted` 表示本地已接到连接，`rejected` 表示没有得到支持的 TLS 握手。`upstream` 表示代理接受连接且首批数据已发出，`response` 表示至少有一段返回数据转交给了程序。收到 TLS 报错也可能增加该计数。计数只用于排查，不能作为登录、业务成功或所有流量已代理的证据。

Meetings 页面出现“无法检查”时，先核对原生程序的计数和 Python 的代理配置。如果已提示设备暂不支持，请查看 [OpenAI 的 Meetings 平台说明](https://help.openai.com/en/articles/20001546-the-meetings-plugin-in-chatgpt)。当前说明将 Windows 列为即将支持。代理不能替设备开通新建笔记。日历连接不代表开放了笔记权限。

## 验证边界

常规测试不加载驱动，不弹 UAC，不注册到实际部署。运行 `tests\test-build.cmd` 后可分别复查。

- `work\chain-tests.exe "%CD%\work" --chatroute` 用真实注册接口和调度器，转发进程使用替身。覆盖就绪、复用、配置冲突、拒绝、超时、提前退出、停用、移除和宿主退出。
- `work\tls-route-tests.exe --loopback` 用 IPv4 和 IPv6 回环套接字、真实转发函数和模拟 SOCKS5 服务，检查进程归属、域名、双向字节、计数和拒绝。无参数时只检查握手解析。
- 单独构建时加 `-TestPackets`，用 SDK 的用户态函数检查合成的双栈数据包、地址排除和双向转发。无需驱动权限。测试工具留在构建目录，包内不带它。IPv6 公网流量仍需在有路由的设备上验证。
- [早期独立试验](launcher-review.md#不开-tun-的分项验证)观察到 Skydive 可用、Meetings 仅部分可用。链式扩展也已在隔离注册目录配合正在运行的 ChatGPT 做过短时验证。真实转发进程就绪、再次派发复用、移除注册后继续工作、显式停止均通过。观察到经过代理的 HTTPS 回包。两个页面能加载，Meetings 仍提示无法检查可用性。未验证从冷启动开始的第一条请求。
- 复测时分别核对连接归属、代理选路及回包、已保存任务、日历和笔记可用性。Meetings 插件可从原生程序读取缓存的资格判断，账号上下文或客户端版本不匹配时也可能未决。单凭日历状态不能判断笔记是否可用。验证完停止扩展。只处理本次实验新增且路径和创建事件都匹配的防火墙规则。

### 单独检查代理出口

可选的[联网探针](../tests/probe-chatroute.py)需要 Python 3。完整测试还需要 PowerShell 7 和支持 QUIC 的 .NET。手动运行 `python tests/probe-chatroute.py --port 1080`，端口换成本地 SOCKS5 端口。它通过代理连接 Google DNS、Cloudflare STUN 和 TURN 服务及 ChatGPT 的公开入口。它不接触登录态，不使用麦克风，也不打开驱动。常规测试不会运行它。逐行查看结果，完整测试的退出码只表示探测流程能否运行。

- 相同服务分别用 IPv4 和 IPv6 地址做 TLS 握手，保留域名和证书校验。
- 通过 [SOCKS5 UDP 转发](https://www.rfc-editor.org/rfc/rfc1928.html)发送 STUN 请求，用 .NET 做 QUIC 握手并核对协商的 `h3`。UDP 协商成功不保证有回包。
- 使用 TCP 443 对 TURN 服务做 TLS 和 STUN Binding 测试。通过只说明这段连接可用，未验证中继分配、媒体传输或应用能否自动回退。[OpenAI 的语音网络说明](https://help.openai.com/en/articles/9247338-network-recommendations-for-chatgpt-errors-on-web-and-apps)列出了 UDP 3478 和 TCP 443。禁用 QUIC 不能强制 WebRTC 走代理。

### 直接用 Mihomo 验证 WebRTC 地址发现

**只适用于能指定 STUN 服务器的客户端。** 可复用已有的 Mihomo 进程。无需 ChatRoute、驱动、TUN 或系统代理。客户端向回环地址发送 UDP 包，Mihomo 的 [tunnel 监听器](https://wiki.metacubex.one/en/config/inbound/listeners/tunnel/)把它交给[指定线路](https://wiki.metacubex.one/en/config/inbound/listeners/)。[按域名指定 DNS](https://wiki.metacubex.one/en/config/dns/)可避免把请求发往错误的地址。此方案只做地址发现。当前没有确认 ChatGPT 或 Skydive 提供自定义 ICE 服务器的入口。

1. 先在隔离配置中合并[示例片段](examples/chatroute-stun.json)。不要整份覆盖现有配置。保留原有的监听器、节点解析设置、DNS 和其他规则。示例要求已有可用的 Mihomo DNS 配置。配置中的域名策略会影响同一核心内使用这两个域名的其他请求。
2. 将片段里的 `RTC-UDP` 全部换成已验证能收到 UDP 回包的节点或组名。建议用简单的英文别名。确认两个本机端口空闲。只监听 `127.0.0.1`。不要把入站端口当作通用 SOCKS5 代理，也不要把它填进 ChatRoute 的 `socksPort`。
3. 在仓库根目录运行下面两条命令。每条只向指定的本机端口发出最多三个 STUN Binding 请求。退出码 0 表示收到匹配事务且带有有效格式映射地址的应答，1 表示未通过，2 表示参数错误。探针不输出公网地址。

```powershell
python tests/probe-chatroute.py --stun-listener 13478
python tests/probe-chatroute.py --stun-listener 13443
```

4. 在可配置的测试客户端上将 STUN 地址设为 `stun:127.0.0.1:13478`，检查是否出现 `srflx` 候选。第二个端口只用于对照 [Cloudflare 的 UDP 443 入口](https://developers.cloudflare.com/realtime/turn/)。回退时先恢复客户端原设置，再撤销本次添加的监听器和两条域名策略。

**隔离验证。** 同一版 Mihomo 下，原线路可以协商 SOCKS5 UDP，但没有收到 STUN 回包。另一条 AnyTLS 线路使用原解析时也没有回包。给这两个域名单独使用经代理的 HTTPS DNS 后，AnyTLS 线路在 3478 和 443 两个端口连续两轮都成功。独立 ICE 客户端取得了服务器反射候选。原线路采用相同解析仍失败。协议名和 UDP 标记都不能代替实测。

**限制。** 候选地址属于代理出口。对端未必能用它建立连接。固定目标的入口无法转发任意对端的 ICE 连通性检查、协商出的媒体流或 QUIC。未验证 TURN 分配或真实通话。不要用公共 STUN 服务替换应用提供的带凭据 TURN 服务。
