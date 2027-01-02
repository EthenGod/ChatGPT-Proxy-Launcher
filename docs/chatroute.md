# ChatRoute 链式转发实验

ChatRoute 是可单独注册的 Windows x64 扩展。它尝试把 Skydive 和 Meetings 原生程序的部分 HTTPS 连接交给本机 SOCKS5 代理。可按需开启 [WebRTC 和 QUIC 转发](#可选的-webrtc-udp-转发)。普通构建不打包扩展。可选配置器内嵌 ChatRoute 和 WinDivert 用户态 DLL，不含驱动。启动器本体不带转发代码。

## 先确认是否适用

- 需要**已运行的 WinDivert 2.2**、同一用户的管理员授权、可信的本机免认证 SOCKS5 或混合端口。只有 HTTP 端口时不能用。扩展不安装驱动，不改系统代理、TUN、hosts 或防火墙。Windows 可能提示网络访问并生成入站规则。不要给公网放行。
- 链式 v1 先创建 ChatGPT，再按依赖派发扩展。首次启动会有等待授权的时间。**已经发出的请求不受影响**。等就绪后再打开 Skydive 或刷新 Meetings。仅激活已有 ChatGPT 窗口时可能不派发扩展。
- 只处理当前用户和会话中，核验过的 `Skydive.exe` 和 `ChatGPT Meetings.exe`。默认仅处理新建的 TCP 443 连接。只转发 TLS 握手里可见的 `chatgpt.com` 和 `ab.chatgpt.com`。按域名向代理请求连接，不解密 TLS，不记录会话内容。
- 支持 IPv4。实验性支持源和目标都在 `2000::/3` 范围内的 IPv6 连接。两种地址都通过 IPv4 回环连接代理。HTTPS 按域名转交，UDP 按原始 IP 转交。没有 IPv6 路由时，应用可能连初始包都发不出。不能据此获得 IPv6 出口。
- 不接管 DNS。WebRTC 和 QUIC 默认都关闭。Meetings 的列表还可能依赖 Python。它单独使用配置器的 [Meetings 代理（仅 Python）](automation-usage.md#本地-mcp-代理)。扩展不匹配通用 Python 进程。
- 驱动会先检查符合地址条件的出站 TCP 443 初始空 SYN。其他程序也可能增加建连延迟。先查连接归属，再核对进程和文件。首次命中时读取目标文件，之后只缓存仍存活的进程。最多同时处理 16 条 TCP 连接。每条使用独立的本地监听和两个工作线程。监听绑定原始本机网卡地址，只接收与预期远端地址和端口一致的连接。
- 已接管的连接遇到未知域名、加密或缺少域名、代理拒绝时会断开。归属不明、更新后核验失败、达到上限或转发进程退出时，连接可能直连。**不能用它保证所有流量都走代理**。本机代理还可能按自己的规则选择直连。

## Skydive 更新

桌面应用更新后，Skydive 文件可能不变。这时原摘要仍可用。文件改变时，带有版本基准的新版 ChatRoute 默认检查当前用户注册的最新商店包。更新发生在转发期间时，完全退出 ChatGPT，再通过启动器打开，等待 ChatRoute 就绪。旧版 ChatRoute 需要先换成支持此功能的版本。

- 只接受同一包系列的 x64 主包。版本必须高于构建基准。Windows 必须确认[商店来源](https://learn.microsoft.com/windows/win32/api/appmodel/nf-appmodel-getstagedpackageorigin)。只查包内的 `app\resources\skydive\Skydive.exe`。
- 用 [WinVerifyTrust](https://learn.microsoft.com/windows/win32/api/wintrust/nf-wintrust-winverifytrust) 离线检查文件签名和发布者。再核对[已签名的包清单](https://learn.microsoft.com/windows/win32/api/appxpackaging/nf-appxpackaging-iappxfactory-createvalidatedblockmapreader)和[文件各块的内容](https://learn.microsoft.com/windows/win32/api/appxpackaging/nf-appxpackaging-iappxblockmapfile-validatefilehash)。从已核验的数据计算本次运行使用的 SHA-256。接管前还须核对进程的用户、会话、完整包名、路径和文件摘要。
- 新版签名、证书缓存、包来源、路径或文件有任一项不能核实时，拒绝新增匹配。保留原文件的精确匹配。不会把识别结果写入磁盘，不会自动下载或替换文件。Meetings 和 WinDivert DLL 仍须匹配构建时的摘要。ChatRoute 自身的[验证等级](companion-adaptation.md#适配等级)另行核对。

## 通过配置器添加

每次新建转发进程都可能出现 Windows 授权提示。复用健康实例时无需再次授权。不要把用户可写目录中的 ChatRoute 直接登记为高权限任务。见[管理员权限审核示例](companion-elevation.md#chatroute-复核示例)。

1. 用内含 ChatRoute 的配置器展开 **代理**。在 **Skydive 和 Meetings 代理** 一行点击 **添加 ChatRoute**。
2. 阅读授权与代理范围。填写本机免认证 SOCKS5 或混合端口。默认只选 HTTPS。需要测试语音或 QUIC 时，分别打开 WebRTC 或 QUIC。两个选项共用该端口。
3. 需要时先[测试和切换 UDP](#测试和切换-udp)。点击 **加入链式启动**。配置器检查驱动服务状态和本机 SOCKS5 握手。未选备用策略时也检查所选 UDP 关联。不会安装驱动、请求提权或启动 ChatGPT。确认后立即写入，不需要再保存。首次部署或启动器早于 v1.1.0 时，仍需部署新版启动器。
4. 在 **高级设置 → 附加程序** 确认 ChatRoute 已列出。[来源标记](companion-adaptation.md#适配等级)与是否启用分开判断。点开条目可查看[扩展说明](../extensions/chatroute/companion.ui.json)、版本、开发者和反馈地址。下次启动器新建 ChatGPT 进程时再确认 Windows 授权。若此前已有请求失败，请在组件就绪后重新打开目标页面。
5. 暂时不用时，在 **高级设置 → 附加程序** 关闭 ChatRoute 右侧的开关。下次启动会跳过它，端口和选项都会保留。关闭普通代理开关不会停用 ChatRoute。
6. 如需移除，回到 **代理**，点击 **移除 ChatRoute**。停用和移除都不会中断当前实例。在 **高级设置 → 附加程序** 点击 ChatRoute 可修改端口、WebRTC 和 QUIC。保存后下次启动生效。选择 **保存并重启此程序** 会断开当前转发，重新请求管理员权限。未运行时只保存。配置器管理的旧包首次保存时升级，完全退出并重新打开 ChatGPT 后生效。手动注册的包仍由原工具管理。

注册只使用配置器内置的程序和清单。组件存放在默认配置目录的 `ChatRoute` 子目录，和普通启动目录分开。不同构建和端口组合分开保存。重新添加时逐字节检查文件，遇到冲突不会覆盖。移除注册会保留文件。设置中的通用代理端口只用于首次填入，之后更改不会自动改写此扩展。

### 测试和切换 UDP

在添加窗口或 **高级设置 → 附加程序 → ChatRoute** 中打开 WebRTC 或 QUIC。两个开关初始都关闭。首次开启时，备用方案默认选 **UDP over TCP v1**，跟随当前代理。已有的备用方案会保留。

1. 点 **测试当前代理** 和 **测试备用方案**，在同一张表里比较结果。每次测试并行检查 `chatgpt.com` 的 TLS、QUIC 握手和 [Cloudflare STUN](https://developers.cloudflare.com/realtime/turn/) 的两个端口。时间包括代理协商。无需登录、说话或共享屏幕。
2. 语音先看 **STUN / UDP 3478**。[OpenAI 的网络说明](https://help.openai.com/zh-hans-cn/articles/9247338-network-recommendations-for-chatgpt-errors-on-web-and-apps)列出了语音所需的端口。UDP 443 的 STUN 只测双向收发。QUIC 显示“仅收到回包”表示 HTTP/3 握手没有完成。实际媒体地址可能不同，最后请用通话确认。
3. 在 **原生 UDP 不通时** 选择方案。v1 或 v2 可直接跟随当前代理，无需读取节点。也可点 **读取本机节点** 后指定线路。[UDP over TCP](https://github.com/SagerNet/sing/tree/dev/common/uot) 需要服务端识别对应版本。选择 **改用指定节点** 则直接使用该节点的 UDP 能力。如果当前代理提前处理了封装，可在列表里直接选同一个节点重测。要关闭备用方案，选 **仅用当前代理**。
4. 保存后，新启动的 ChatRoute 分别检查已开启的项目。WebRTC 测 UDP 3478，QUIC 测 UDP 443。仅在收不到有效 STUN 回包时尝试备用方案。HTTPS 仍走原端口。跟随当前代理时，如果重试失败且本机关联正常，仍保留原线路。显式指定的备用节点也失败时会报告错误。运行中不轮询、不自动切换。选择 **仅用当前代理** 时跳过启动时的公网探测。

**读取节点** 会查找本机代理客户端常用目录中的 YAML 和 JSON 配置。支持内联的 `proxies` 或 `outbounds`。不下载订阅、不执行脚本、不展开外部提供器。重名、需要其他节点或外部文件的配置会跳过。只支持 TCP 的节点可尝试 UDP over TCP。改名、更换地址或端口后请重新选择。

**指定节点** 需要用普通权限运行配置器，并打开对应的客户端。配置器只保存策略和节点标识。临时进程只接收所选节点的配置，监听本机临时端口，随测试或 ChatRoute 结束。跟随当前代理时不启动额外进程。两种方式都不切换全局节点、不改订阅。检查和重试可能增加数秒启动时间。

## 单独构建

构建还需要 Rust MSVC 工具链。脚本通过 Cargo 编译 UDP 选路静态库。运行 `frontend/desktop.ps1 -Command core` 检查节点配置、切换策略和回环收发。联网测试默认跳过。

[节点读取](../frontend/voice-route/src/catalog.rs)支持 Clash 系列 YAML。[JSON 适配](../frontend/voice-route/src/outbound.rs)读取 sing-box、Xray、V2Ray 常见目录和 v2rayN 的活动配置。指定节点只运行[已核对摘要的内核](../frontend/voice-route/src/core.rs)。有原生版本开关时优先使用，其他可用的 TCP 出站通过[流式适配](../frontend/voice-route/src/uot.rs)转发。当前代理通过本机 SOCKS5 端口接入，不依赖节点文件或内核名单。

本机回环测试使用四种内核、SOCKS5、HTTP 和 VLESS 三种出站，以及 v1 和 v2 两个版本。24 组都核对了服务名，并完成 20、1200 和 300 字节的双向收发。这个结果只验证本地封装和收发。具体服务端能否转发，需要单独测试。

使用可信来源的两个目标程序和 WinDivert 2.2.2-A x64。建一个 SDK 目录，直接放入原版 `WinDivert.dll`、`windivert.h` 和 `LICENSE`。[构建脚本](../extensions/chatroute/build.ps1)核对 DLL 和头文件的 SHA-256。构建时固定两个目标程序和 DLL 的长度与摘要。不要放入驱动文件。

建议把 `-SkydiveExe` 指向商店包中的原文件。脚本从安装目录读取四段版本号作为基准。若使用单独复制的 EXE，传入 `-SkydivePackageVersion` 和对应的四段包版本号。没有可靠版本号时保留严格的文件匹配。切勿用猜测的版本号降低门槛。

在仓库根目录运行 PowerShell，按需替换示例路径和端口。加上 `-RequestElevation` 表示每次新建转发进程时允许请求 UAC。省略时普通用户启动会报告权限不足。不要以管理员身份启动 ChatGPT。

```powershell
$manifest = & .\extensions\chatroute\build.ps1 -Sdk 'D:\SDK\WinDivert' -SkydiveExe 'D:\Trusted\Skydive.exe' -MeetingsExe 'D:\Trusted\ChatGPT Meetings.exe' -SocksPort 1080 -RequestElevation
$package = Split-Path $manifest
$exe = Join-Path $package 'ChatRoute.exe'
$check = Start-Process -FilePath $exe -ArgumentList '--check' -WindowStyle Hidden -Wait -PassThru
if ($check.ExitCode -ne 0) { throw "ChatRoute preflight failed ($($check.ExitCode))" }
```

给上面的构建命令加 `-WithSetup` 可同时构建 `outputs\ChatGPTLauncherSetup.exe`。这会先运行离线包测试，再为本次构建设置 `CHATGPT_CHATROUTE_PACKAGE`。构建环境只应指定自己审核过的包。配置器内嵌该目录的 EXE、用户态 DLL 和许可证，启动清单和展示信息使用仓库模板。普通构建不要求 SDK。Meetings 文件变化或 Skydive 新版无法核验时，重新核对来源后构建新包。

### 随配置器发布

保留 `0.3.0` 的固定记录。[首次来源审核](https://github.com/EthenGod/ChatGPT-Launcher-Verified-Programs/pull/2)以 [v1.4.0](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/tag/v1.4.0) 内的 ChatRoute `0.4.0` 为样本。该配置器发布时尚未内置来源规则，仍显示“已适配”。后续内置[来源快照](../src/VerifiedSources.json)的配置器可联网核对对应的不可变正式版。现有来源只支持“发布来源匹配”。未授予 ChatRoute 或同仓其他程序持续信任。启动规则变更后须重新审核。

1. 先从已审核的源码构建 ChatRoute。在运行 `release.cmd` 的进程中将 `CHATGPT_CHATROUTE_PACKAGE` 指向该次生成的绝对包目录。`-WithSetup` 只在自身构建期间设置它。
2. 打包工具直接从暂存配置器的资源 104、105、107、108 生成 `chatroute.build.json`。控制台输出以最低版本规范化的 `launchPolicySha256`，用于人工比对。旧包只还原三个端口和提权选项。0.5.0 起还原内置端口、两个转发开关的默认值及提权选项。0.6.0 起还要严格核对备用策略格式。0.6.0 的清单默认值还原为空。0.6.1 还原为 `uot1`。保留优先级和字段约束。测试包使用全零提交号，禁止发布。
3. 正式打包要求干净的工作区和对应的 Git 提交。核对发布标签指向该提交。上传两个 EXE、源码 ZIP 和校验文件。两份清单只留在本地。公开不可变发行后，目录维护者可按[官方签名发行索引](verification-servers.md#官方签名发行索引)独立提取资源。0.6.1 仍按已适配程序处理。更新组件版本不会自动获得授信。
4. 每次对照上次发布的清单。组件文件、启动清单或展示摘要变动时同步提高 `Context.h` 和 `companion.json` 的版本。打包时还会比对本地保留的发布清单。仅启动器变化可复用完全相同的组件。权限或启动策略变化须重新审核。

输出到新建的 `work\chatroute-…\package`。保留整个目录。长期使用前移到只有自己和管理员能写入的本地固定位置，更新上面的三个路径变量。不要将 EXE 另放入普通附加程序目录。不要分享带本机配置的包。

`--check` 检查包内 DLL、驱动服务状态和清单所指端口的 SOCKS5 握手。退出码 0 表示检查通过，2 表示参数或清单错误，5 表示 DLL 或过滤条件不可用，6 表示驱动未运行或不可查询，7 表示 HTTPS 所用的代理不可用，8 表示 WebRTC 端口未通过关联检查，9 表示 QUIC 端口未通过检查。两者共用一个端口时只检查一次，失败返回 8。它只检查原端口，不打开驱动、不读取备用节点，也不检验外网。

## 可选的 WebRTC UDP 转发

**默认关闭。** 构建时加 `-RtcSocksPort 1080` 开启 WebRTC。加 `-QuicSocksPort 1080` 开启 QUIC。两项可以单独启用。把 1080 换成本机 SOCKS5 或混合端口。可以和 `-SocksPort` 共用，也可以分开。扩展使用 [SOCKS5 UDP ASSOCIATE](https://www.rfc-editor.org/rfc/rfc1928.html#section-7)。默认由原代理选择出口。只有主动选择[备用策略](#测试和切换-udp)后，才按策略读取本机节点并尝试独立出口。

| 内核 | 要检查的设置 | 本机双端 ICE 测试 |
| --- | --- | --- |
| [Mihomo](https://wiki.metacubex.one/config/inbound/listeners/socks/) 1.19.35 | SOCKS 入口允许 UDP。Clash Verge、FlClash 等外壳还要核对实际端口 | SOCKS 通过 |
| [sing-box](https://sing-box.sagernet.org/configuration/inbound/socks/) 1.14.10 | SOCKS 或 mixed 入站 | 两种入口均通过 |
| [Xray](https://xtls.github.io/config/inbounds/socks.html) 26.11.9 | SOCKS 入站开启 `udp`，核对返回的本机地址 | 通过 |
| [V2Ray / V2Fly](https://www.v2fly.org/config/protocols/socks.html) 5.53.0 | SOCKS 入站开启 `udp`。v2rayN 用户先核对正在使用的内核 | 通过 |
| [Shadowsocks-Rust](https://github.com/shadowsocks/shadowsocks-rust) 1.25.0 | 本地端和服务端都支持 UDP。测试双方使用 `-U` | 本地配对通过 |
| [Hysteria 2](https://v2.hysteria.network/docs/advanced/Full-Client-Config/) 2.14.1 | SOCKS5 的 `disableUDP` 为 `false`，服务端允许 UDP | 本地配对通过 |

其他 Clash 分支、TUIC、Trojan 等取决于本机入口和实际出口。本轮未分别实测。只提供 HTTP、SOCKS4、只转发 TCP 或要求口令的端口不能用于本实验。代理控制端口和固定目标转发端口也不适用。

- **WebRTC**　只从两个已核验进程发往 UDP 3478 或 443 的 STUN Binding 或 TURN Allocate 请求开始。
- **QUIC**　只从同一范围的进程发往 UDP 443 的 [v1](https://www.rfc-editor.org/rfc/rfc9000.html#section-17.2.2) 或 [v2](https://www.rfc-editor.org/rfc/rfc9369.html#section-3.2) Initial 包开始。检查公开包头、连接 ID 和长度字段。不解密负载。连接迁移或进程已在传输时，可能错过首包。
- **目的地**　只跟进相同的本地和远端地址、端口对。两种 UDP 都按原始 IP 转发，无法限定到 HTTPS 的两个域名。扩展不改解析，也不会自动启用下面的 Mihomo 示例。DNS 错误仍可能导致失败。
- **边界**　没有匹配首包的连接、其他端口、变更地址后的普通数据、常见私网和 `198.18.0.0/15` 虚拟地址不接管。仅支持普通 IPv4、IPv6 头。忽略 SOCKS 分片和不匹配的回包。代理须通过 `127.0.0.1` 提供免认证服务，关联返回 `127.0.0.1` 或通配地址及有效端口。扩展只向本机回环发包。
- **开销**　跟随当前代理不增加进程。启用流式转发时，所有关联共用一个异步工作线程。使用指定节点期间多一个独立内核。开启时驱动先筛选符合特征的请求，其他程序发出同类请求也会经过归属检查。每条入选连接使用一个工作线程和一个代理关联。两种协议合计最多 8 条，每包最多 8192 字节。空闲 90 秒、控制连接断开或目标进程退出时释放。逐包复核本地端口归属。归属不明或共享端口可能直连。已选中的首包遇到关联失败或无空位时丢弃。扩展无法阻止程序另建直连。
- **排查**　`rtc-proxy-unavailable` 或 `quic-proxy-unavailable` 表示对应的本机代理未接受 UDP 关联，或中继地址不可用。开启备用策略时也要核对相应线路的 STUN 回包。共用端口时优先报告 WebRTC 错误。切换端口前先停止原实例。将 `rtcSocksPort` 和 `quicSocksPort` 都设为 `0` 或移除这两个字段，重新启动后只处理 HTTPS。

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
| 停用或恢复 | 用[配置请求](automation-usage.md#配置停用和移除)将 `overrides.enabled` 设为 `false` 或 `true`。请求会替换整份覆盖项。若覆盖 `config`，完整保留整数 `socksPort` 和布尔值 `requestElevation`。按需保留整数 `rtcSocksPort` 和 `quicSocksPort`。保留唯一入口参数 `--chain`。 |
| 移除 | 执行 `Invoke-CglLocal @('companion', 'remove', '--id', $id)`。停用和移除只影响以后派发。若要立即退出，先用原包停止。迁移到新包时先停旧包，再显式指定 `--replace` 重新注册，并复查列表和覆盖项。 |

`proxy-unavailable` 先检查 SOCKS5 端口。遇到 `permission-denied` 或 `elevation-cancelled`，核对清单和授权。遇到 `driver-unavailable` 或 `library-invalid`，核对现有驱动和 SDK。遇到 `instance-busy` 或 `config-conflict`，检查原包是否仍在运行。`chat-unavailable` 表示未找到当前用户的桌面应用。`worker-timeout` 或 `worker-not-ready` 表示转发进程未按时就绪。不要反复启动 ChatGPT。

## 如何判断是否接通

启用 UDP 时，`--stats` 另列每个目标的计数。依次看选中首包 `rtcSelected`、接受代理关联 `rtcAssociated`、发给代理的包 `rtcSent`、向应用交回的包 `rtcReceived` 和处理失败 `rtcFailed`。QUIC 用 `quic` 前缀，含义相同。`rtcFallback` 和 `quicFallback` 为 1 时，表示该项已使用备用方案，可能仍跟随当前代理。只有发送没有回包时，检查线路、解析和目的地址。没有命中首包时，先确认发包进程和端口。单凭这些计数无法证明音视频正常。

`ipv4` 和 `ipv6` 统计核验通过的初始包，重传可能重复计数。`skipped` 表示没有空位或本地转发准备失败。`accepted` 表示本地已接到连接，`rejected` 表示没有得到支持的 TLS 握手。`upstream` 表示代理接受连接且首批数据已发出，`response` 表示至少有一段返回数据转交给了程序。收到 TLS 报错也可能增加该计数。计数只用于排查，不能作为登录、业务成功或所有流量已代理的证据。

Meetings 页面出现“无法检查”时，先核对原生程序的计数和 Python 的代理配置。如果已提示设备暂不支持，请查看 [OpenAI 的 Meetings 平台说明](https://help.openai.com/en/articles/20001546-the-meetings-plugin-in-chatgpt)。当前说明将 Windows 列为即将支持。代理不能替设备开通新建笔记。日历连接不代表开放了笔记权限。

### Skydive 停在 Starting voice

先打开一次新窗口，对照打开前后的 `--stats`。只看本次增加的计数。

1. 若 `ipv4` 增加，`accepted` 和 `skipped` 没变，检查连接是否停在 `SYN_SENT`。此时本地转发还没接到连接。旧版可能沿用了错误的 IPv4 包头校验值。0.5.3 起会重算这个值。系统包头错误数会统计其他程序，只能辅助判断。
2. 若 `response` 已增加，继续核对 WebRTC。若 `rtcSent` 增加而 `rtcReceived` 不变，用同一线路[检查 UDP 回包](#单独检查代理出口)。地址解析也要核对。ChatRoute 按 IP 转发，按域名测试成功时，同一服务的其他 IP 仍可能不通。
3. 收到双向流量后，实际说一句话并确认能听到回答。测试前隐藏私人窗口和通知，结束后关闭共享。

0.5.3 的回归测试用 [WinDivert](https://reqrypt.org/windivert-doc.html) 完整重算包头和传输层校验值。两个方向都测零值、错误的非零值和重算后恰好为零的有效值。客户端源端口也是 443 时，按本地独占监听端口区分方向。带选项或扩展头的 TCP 包继续交给 SDK。计算失败就停止转发该包。

## 验证边界

常规测试不加载驱动，不弹 UAC，不注册到实际部署。运行 `tests\test-build.cmd` 后可分别复查。

- `work\chain-tests.exe "%CD%\work" --chatroute` 用真实注册接口和调度器，转发进程使用替身。覆盖就绪、复用、配置冲突、拒绝、超时、提前退出、停用、移除和宿主退出。
- `work\tls-route-tests.exe --loopback` 用 IPv4 和 IPv6 回环套接字、真实转发函数和模拟 SOCKS5 服务，检查进程归属、域名、双向字节、计数和拒绝。无参数时只检查握手解析。
- 单独构建时加 `-TestPackets`，用 SDK 的用户态函数检查合成的双栈数据包、地址排除和双向转发。无需驱动权限。测试工具留在构建目录，包内不带它。IPv6 公网流量仍需在有路由的设备上验证。
- [早期独立试验](launcher-review.md#不开-tun-的分项验证)观察到 Skydive 可用、Meetings 仅部分可用。链式扩展也已在隔离注册目录配合正在运行的 ChatGPT 做过短时验证。真实转发进程就绪、再次派发复用、移除注册后继续工作、显式停止均通过。观察到经过代理的 HTTPS 回包。这次两个页面能加载，Meetings 最初提示无法检查，重开后提示设备暂不支持。未验证从冷启动开始的第一条请求。
- 复测时分别核对连接归属、代理选路及回包、已保存任务、日历和笔记可用性。Meetings 插件可从原生程序读取缓存的资格判断，账号上下文或客户端版本不匹配时也可能未决。单凭日历状态不能判断笔记是否可用。验证完停止扩展。只处理本次实验新增且路径和创建事件都匹配的防火墙规则。

### 复测本机 UDP 和 ICE

单独构建加 `-TestPackets`。离线检查双栈包头、目标、端口、错误回包和默认关闭。用测试专用的 SOCKS5 入口，将 `127.0.0.1` 目标送到本机，拒绝其他目标。不要用日常节点转发回环测试。最后一条命令需要隔离环境中的 Python 3.11 或以上和 `aioice==0.10.2`。运行扩展本身无需 Python。

```powershell
$test = Join-Path (Split-Path $package) 'packet-tests.exe'
& $test --bench-owner
& $test --rtc-loopback 1080
python tests/probe-chatroute-ice.py $test --port 1080
```

第一项测量 1000 次本机端口归属查询，并显示每条 UDP 连接及满载时的接收缓冲容量。第二项检查首包和同一连接的后续包。[第三项](../tests/probe-chatroute-ice.py)用两个 ICE 客户端建立连接。只有发起端拿到测试入口。接收端必须从代理发来的包中发现对端地址。双向核对 16、512 和 1200 字节的随机数据。以上表格记录的是这项测试。使用真实的 SOCKS5 入口和扩展转发代码，以回环套接字模拟驱动收发。不加载驱动，不访问公网 STUN，不采集声音或画面。

### 复测音视频和 QUIC

[传输测试](../tests/probe-chatroute-transport.py)沿用上面的回环入口。用独立的 Python 3.11 或更高版本环境。测试使用 `aioquic==1.3.0`、`aiortc==1.17.2`、`aioice==0.15.1` 和 `dnspython`。这些依赖只用于手动测试。运行时不加载驱动。

```powershell
python tests/probe-chatroute-transport.py $test --port 1080 --media
python tests/probe-chatroute-transport.py $test --port 1080
python tests/probe-chatroute-transport.py $test --port 1080 --v2
```

- **回环**　上表六种内核共七个入口都通过。两个 WebRTC 客户端分别发送 440 Hz 和 660 Hz 合成音。接收端核对解码后的频率和 36 帧测试图案，要求至少变化三次。没有采集麦克风或屏幕。QUIC v1、v2 分别核对 4096 字节的双向传输。
- **公网**　换用允许公网 UDP 的隔离 SOCKS5 入口。第二条命令加 `--public google`、`--public cloudflare` 或 `--public adguard`。默认连接所选服务的 IPv4 地址和 UDP 443。Google 和 Cloudflare 还支持加 `--ipv6` 指定各自的固定 IPv6 地址。核对服务证书、HTTP/3 状态和 `example.com` 的 DNS 应答。加 `--v2` 强制 v2。加 `--timing` 另测握手和 20 次 QUIC PING 的确认耗时。确认耗时包含对端处理，不能当作语音延迟。
- **延迟对照**　把 `--timing` 换成 `--baseline`，其余参数不变。该组仍走同一个本机 SOCKS5 端口，省去 ChatRoute 数据包测试程序。按转发、对照、对照、转发的顺序重复，分别比较握手、确认耗时中位数和第 95 百分位。两组都用了本机适配器，测试不包含真实驱动、语音识别和生成回答的时间。
- **结果**　隔离 AnyTLS 出口通过三家服务的 v1 测试。强制 v2 时，AdGuard 连续两次通过，Google 未协商到共同版本，Cloudflare 当次没有回包。测试把指定数据送进扩展转发代码，不能证明应用实际发起了 QUIC。
- **实机**　不开 TUN 和系统代理，临时用现有驱动转发。Skydive 两次都出现 WebRTC 双向流量。语音可用，接通和对话仍有明显延迟。第二轮在记事本中更改测试数字，Skydive 两次都读对，回答约需 4 到 5 秒。该结果只说明画面可更新，无法从计数判断每类数据走哪条连接。[Skydive](https://help.openai.com/en/articles/20001745-using-skydive-on-mac-and-windows) 可见屏幕内容，复测前先隐藏私人窗口和通知，结束后停止任务并静音。
- **边界**　两轮均有部分 HTTPS 握手未入选。Meetings 原生程序有 HTTPS 回包，但页面仍提示设备暂不支持。未观察到两个应用命中 QUIC，也未确认 Meetings 的 UDP或 TURN 分配。不能保证所有流量经过扩展。

### 单独复测 IPv6

1. 先查本机是否有可用的公网 IPv6 地址和默认路由。回环通不代表有公网路由。代理也可能通过 IPv4 入口提供 IPv6 出口。
2. 让隔离的 SOCKS5 入口只允许本机 `::1` 和 `127.0.0.1`。在上面的本机 QUIC 测试加 `--ipv6`。六种内核的七个入口均完成了 IPv6 双向传输。这里模拟驱动收发，使用真实的 IPv6 回环套接字、进程归属检查和 SOCKS5 IPv6 目标。
3. 切到允许公网的测试入口。分别用 `--public google` 和 `--public cloudflare` 验证 IPv4，再分别加 `--ipv6` 和 `--ipv6 --baseline`。使用 [Google](https://developers.google.com/speed/public-dns/docs/using) 和 [Cloudflare](https://developers.cloudflare.com/1.1.1.1/ip-addresses/) 公布的地址。只有 HTTP/3 状态和 DNS 应答都通过才算该出口可用。

一次隔离测试中，本机没有公网 IPv6 路由。两个目标的 IPv4 对照通过，IPv6 的 TLS 握手提前断开。IPv6 QUIC 经过扩展和只走 SOCKS5 都没有收到回包。这个结果无法证明其他线路的 IPv6 能力。真实应用的公网 IPv6 仍待验证。

### 资源开销与复测

- **TCP 收发**　每条连接用栈上的 2 KiB 收发短消息。长握手和连续传输按需扩至约 16 KiB 和 64 KiB。两个方向共用一块缓冲。发送受阻时，该方向暂存未发完的数据。反向仍能收发。连续读满 64 KiB 且双方没有等待写入或关闭时，最多连续处理四块，不等待凑数。
- **回收**　连续 16 次发送不足 2 KiB 时回到栈。大缓冲连续 16 次只用到不足中档容量时尝试降至约 16 KiB。重新扩容后，连续 64 次满足条件才再次降至中档。缩容失败继续用原缓冲。没有待发数据时，空闲约 1 秒后释放堆缓冲并清掉上一次大包的长度。下一条短保活无需重新扩容或唤醒清理。
- **TCP 校验**　出站包转为入站时，网卡不会再补齐发送校验。即使 `IPChecksum=1`，普通 IPv4 包也重算 20 字节的包头。计算时跳过原校验字段。交换地址不改变校验结果。TCP 校验有效时，只对端口变化做[增量校验](https://www.rfc-editor.org/rfc/rfc1624.html)。否则读取完整 TCP 段，抵消旧端口和原校验字段，再计入新端口。
- **UDP 收发**　只处理无分片、无额外头部且 IP 和 UDP 长度均吻合的包。每条连接保留一个 48 字节的回包头模板和两个校验和初值。更换地址、端口或地址族时重建模板。每包仍核对来源，填入长度并校验整段负载。长度在 UDP 头和伪首部中各计入一次。校验结果为零时发送 `0xffff`。离线测试逐字节递增负载，从 1 字节测到 8192 字节，并核对双栈连接复用。
- **异常处理**　等待 TLS 握手最多 7 秒，连续无数据最多 3.5 秒。SOCKS5 协商总计最多 3.5 秒。单次转发写入最多等 3.5 秒。一端结束发送后，最多再等 3.5 秒收完另一端的数据。慢速连接可能超时。单条 TCP 转发失败只停止该连接。主通道失效或连续 3 次发包失败时，扩展停止接管并退出，避免持续影响其他程序。
- **长期运行**　心跳不计系统睡眠时间。单项计数到 2147483647 后保持不变，重新启动实例后清零。系统连接表查询最多尝试 4 次。TCP 两个地址族的查询缓冲合计最多 16 MiB，进入下一次等待时合计最多保留 512 KiB。每个 UDP 查表缓冲最多 1 MiB。缓冲超过初始容量的 4 倍且连续 32 次使用量低于四分之一时，下次查询从初始容量重新分配。无法确定归属时不接管。
- **UDP 空闲回收**　只回收超过 64 KiB 的查询缓冲。接收线程连续 4 次心跳没有查表时回收。忙时继续复用，心跳不等查表。单条转发连接首次空闲 4 秒时回收。恢复流量后，下一次需连续空闲 32 秒才回收，避免每次保活都重新分配。再次收发前重新向 Windows 核对归属。回收不会延长连接的空闲上限。
- **接收缓冲**　只对已经选中的 UDP 连接缩小缓冲。每条从 65536 字节改为 8240 字节，容纳 8192 字节负载和最长 48 字节的普通 IPv6 与 UDP 头。8 条合计少预留约 448 KiB。入口和 TCP 继续保留原容量。这是缓冲容量差值，不能用它推算整个程序的内存降幅。
- **启停**　控制进程为每次会话创建就绪和停止事件。事件沿用共享内存的访问限制。控制进程预检后释放 DLL，转发进程独立校验和加载。代理探测结束后再核对进程句柄、状态和心跳，才报告就绪。运行时同时等待停止、转发进程退出或宿主进程退出。宿主退出后重新查找同一用户和会话的 ChatGPT 进程。转发进程每 900 毫秒更新心跳。控制进程按上次心跳剩余的有效时间等待，满 2.5 秒未更新就视为失效。
- **空闲等待**　UDP 工作线程等待网络事件、进程退出、统一停止信号或剩余空闲时间。两路数据都就绪时交替处理，停止、退出和控制事件优先。停止时先唤醒线程，再取消并等待未完成的读操作，最后释放缓冲。仍保留 90 秒空闲上限。
- **身份核验**　启动转发前检查[商店更新](#skydive-更新)。同版不生成新摘要。包版本升高时，如果 Skydive 文件长度和完整摘要都与构建时一致，继续沿用原规则。文件变化时仍须完整核验签名和包内分块。首次命中进程时重新核对程序、用户、会话和文件摘要。打不开文件、短读或计算失败时拒绝本次接管，下次重新检查。
- **进程复用**　每个目标最多保留一个通过核验的进程句柄和一个文件不符的进程句柄。另保留最近四个名称不符的进程句柄。只有同一进程仍在运行时才能复用结果。进程号被回收后必须重查。核验结果随转发进程退出而释放。
- **TCP 同时建连**　系统查表会列出该地址族的整张连接表。用 [WinDivertRecvEx](https://reqrypt.org/windivert-doc.html#divert_recv_ex) 一次接收最多 16 个已排队的初始包，不主动等待凑数。同批的 IPv4 和 IPv6 各保留一张表用于初筛，交替出现时不重复取表。每次准备接管都重新查表并核对原进程句柄。接收下一批、复核失败或内存不足时丢弃相应的旧结果。
- **端口归属**　UDP 每次收发都重查归属。找不到 IPv4 所属进程时立即停止判断。存在唯一 IPv4 所属进程时，还要查 IPv6 端口表。发现同端口绑定或无法确定归属时不接管。UDP 线程只持有已核验进程的等待权限。
- **复测**　固定本机 SOCKS5 入口、客户端和编译选项，交替运行改动前后的 `packet-tests.exe`。给本机 QUIC 测试加 `--timing`。单独比较 `packet fixture exit`，从停止输入到测试进程退出，不含握手和业务响应。一次每版各 5 轮的对照中，退出中位数从约 391 毫秒降到约 2 毫秒。这个指标不代表完整扩展的退出速度或实时语音延迟。

#### TCP 压力测试

运行 `tests\test-build.cmd` 后可用以下命令。测试只连接本机回环地址，模拟应用和代理两端，不依赖驱动。测试进程包含两端套接字和核对数据的开销。

| 命令 | 检查内容 |
| --- | --- |
| `work\tls-route-tests.exe --stress` | 常规回归。测试慢握手、取消、代理重置、UDP 中继地址拒绝和 16 条空闲连接同时停止。上传 4 MiB 时让接收端停读，核对反向回复和剩余数据。再分 64 组建立 1024 条双栈连接。 |
| `work\tls-route-tests.exe --bench-io` | 测 16 条连接收发 256 字节短消息、64 KiB 突发后转为短消息或 4 KiB 消息、空闲后单次保活。分别报告私有提交量和随后 1.15 秒内的转发线程周期数。另测 21 次 SOCKS5 代理不回答时的取消耗时，以及逐块核对的 64 MiB 单向传输。 |
| `work\chain-tests.exe "%CD%\work" --chatroute` | 在 CMD 中运行。用驱动替身核对链式就绪、提前信号、超时和退出。停止计时从创建命令进程前开始，包含等待控制程序退出的时间。 |
| `work\tls-route-tests.exe --bench-tcp` | 预热后保持 16 条连接。测 5 秒空闲和双向合计 32 MiB 传输。分开记录整个测试进程和 16 条转发线程的 CPU 周期。另记句柄、私有提交量和工作集。 |
| `work\tls-route-tests.exe --soak 604800` | 可选长测。参数为 1 到 604800 秒。每 2 秒收发，每分钟重建一组连接。回收后若句柄超过预热值 2 个，或私有提交量超过预热值 4 MiB，测试失败。 |

用 `-TestPackets` 生成的 `packet-tests.exe --bench-packet` 分别测 IPv4 和 IPv6。TCP 分开测原校验有效和需要完整计算的包。UDP 分开测解析并提取端点（`udp_parse`）和原地生成回包（`udp_reply`）。先用 SDK 完整重算核对结果。对照时用同一份测试代码，按旧版、新版、新版、旧版的顺序重复运行，比较各项中位数。计时不含驱动收发、进程归属查询和网络等待。`--bench-owner` 分别计时 Windows 的 UDP 端口归属查询和重复排除同一非目标进程。后者不含 Windows 查表。

在装有商店版 ChatGPT 的测试机上，可选运行 `packet-tests.exe --check-installed-skydive`。测试用低版本基准模拟更新，分别检查文件未变、长度变化、长度相同但摘要变化。确认同版和更低版本不能走新增规则。不会改动安装文件或启动 Skydive。此项不能证明真实进程已经转发。

用 `packet-tests.exe --bench-tcp-owner` 建立 16 对本机连接，分别测每批 1、4、16 条。`screen` 只做初筛，`selected` 逐条增加一次复核。对照 `single` 和 `batch` 的每条耗时与 CPU 周期。一次五轮对照中，后台另有 1024 对回环连接。每批 16 条时，双栈初筛的 CPU 周期减少约 94%，带复核时减少约 47%。单条差异很小。测试不含驱动收发、进程核验和代理延迟，真实收益取决于同时到达的请求数。

用 `packet-tests.exe --bench-mixed-owner` 交替处理 IPv4 和 IPv6。每批 16 条，7 轮中每轮各测 48 批。只做初筛时，每批查询从 16 次降到 2 次，每条中位耗时 270.31 → 33.77 µs。逐条复核时，每批从 32 次降到 18 次，每条 469.61 → 278.84 µs。每批只有 1 条时，查询次数不变。代价是两种地址族同时出现时，两张表起始容量合计 32 KiB，原先单表为 16 KiB。

用隔离进程核对控制程序身份和启动文件，交替 13 轮。按[本程序路径](https://learn.microsoft.com/en-us/windows/win32/api/libloaderapi/nf-libloaderapi-getmodulefilenamew)的实际长度准备[进程路径](https://learn.microsoft.com/en-us/windows/win32/api/winbase/nf-winbase-queryfullprocessimagenamew)缓冲，超长路径保留完整读取。该样本每次路径核对的 C++ 申请量从 131182 B 降为 320 B，时间基本不变。上下文读取和解析从 503 → 282 µs。控制程序在确认就绪后释放启动参数、回执和一次性事件句柄。

对照时固定编译选项和测试负载，新旧版本交替运行，各取 5 轮中位数。分开看单包耗时、取消耗时、持续传输和小块往返。回环数据无法推算真实语音延迟。长测结束还应检查句柄和私有提交量是否持续增长。

一次本机对照使用相同的测试负载和 `/O2 /guard:cf` 编译选项，基线为 `ebd0ed8`。短消息后的采样区间内，有过 CPU 活动的转发线程从 16 个降到 0 个，合计周期从约 59 万降到 0。单独测稳定空闲的 5 秒时，两版都没有转发线程活动。该结果只覆盖回环转发线程。控制进程和转发进程的心跳检查仍然保留。单向 64 MiB 和双向 32 MiB 的用时有所下降，短消息往返用时略有上升，不能据此判断实际应用提速。

另将两版控制循环和心跳放入隔离进程，各运行 180 秒。用 Windows 事件代替宿主和监视线程，结束时发出宿主退出信号。工作线程都发送了 198 次心跳。控制线程等待返回 179 → 99 次，包含最后一次退出信号。检查宿主句柄 179 → 1 次。控制线程约用 1003 万 → 465 万个 CPU 周期。两版都在 1 秒上限内响应退出。该项只测等待循环，没有加载驱动，不能据此推算整机功耗。

用 `--soak 2100` 测 35 分钟，16 条连接每分钟重建一次。35 次回收后的采样均为 66 个句柄，私有提交量为 960 至 1188 KiB。另用只接受回环对端的测试替身复测了 ICE、合成音视频及 IPv4 和 IPv6 上的 QUIC v1、v2。未测试真实驱动、公网服务、休眠唤醒和连续 7 天运行。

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
