# 启动器复查范围

目标：原生、轻量、启动后退出；参数原样传给显式路径的 ChatGPT，不通过命令解释器，不修改系统代理。

## 实现约定

- 从 Windows 当前用户的包信息选择数字版本最高的主应用包，排除资源包和其他身份。
- 包列表或路径变化最多重查 3 次；权限等错误立即返回，缺少最高版本程序不回退。
- 缓冲区按需要分配，成功路径直接返回；正常运行不写日志、不显示额外窗口。
- 首参经 Windows 解码为 `--launcher-check` 时只检查路径与参数。引号和前导空白均可识别。诊断输出列出将传给 ChatGPT 的参数。启动器会先去掉开头的 `--launcher-fallback=…` 和 `--launcher-no-cloud-proxy`。
- 正常启动前调用 `TaskbarShortcut.cpp`，有限修复已确认身份的开始菜单快捷方式；失败不阻止启动，检查模式跳过。细节及测试边界见 [任务栏修复说明](taskbar-repair.md)。

## Skydive 与程序包身份

直接运行安装目录里的 `ChatGPT.exe` 可能没有 MSIX 程序包身份。此时打开 Skydive 会报错。主应用和 Skydive 可以共用一个 EXE。普通启动和链式启动都通过 [PackagedChat.h](../src/PackagedChat.h) 选择主应用入口。任务栏修复和附加程序上下文仍使用真实程序路径。

- 先检查当前用户 WindowsApps 下包系列专用目录中的 `chatgpt-desktop.exe`，再检查 WindowsApps 根目录的同名别名。只解析已知的 v3 桌面应用格式。核对包系列、主应用 ID、程序路径和桌面类型。保持别名文件打开，直到 `CreateProcessW` 返回。工作目录、原始参数和子进程代理环境保持不变。
- 两种配置界面的高级设置共用 [LaunchFallback.h](../src/LaunchFallback.h)。已保存的快捷方式和启动参数预览用同一套规则。新版没有备用参数时默认停止启动。旧版按应用 ID 启动通常不写参数，升级后若要继续使用，需重新选中并保存。显式指定的三种方式仍有效。只有别名缺失、无法核验或创建时遇到路径、文件占用或格式问题才尝试备用方式。权限错误直接返回。启动成功后不走备用入口。
- `--launcher-fallback=app-id` 通过 `IApplicationActivationManager` 激活 `OpenAI.Codex_2p2nqsd0c76g0!App`。此时仍传入参数，但无法指定工作目录和子进程环境。`direct` 显式允许旧版直接启动，保留工作目录和代理环境，可能缺少程序包身份。`stop` 返回错误。两种备用启动方式都只尝试一次。
- 激活前后各取一次系统时间。对返回的 PID 只打开一次查询句柄。用同一个句柄读取创建时间和应用 ID。只在创建时间晚于激活开始、不晚于返回时间，且应用 ID 匹配时派发附加程序。已有进程、时间不确定、身份不符或无法核验都跳过。普通模式仍承认 Windows 接受了激活请求。显式链式模式按未创建处理，不重复启动。
- 隔离测试覆盖错误入口、未知格式、数据截断、参数、失败策略、进程复用和附加程序调用次数。运行完整测试后，可在实际用户账号下执行 `work\launcher-tests.exe --check-installed-alias`。此命令只读核对本机别名，不启动程序，不输出路径。返回 0 表示别名匹配，1 表示查找应用包失败，2 表示别名不可用。
- 完整验收时，先保存工作并完全退出旧进程。用更新后的快捷方式启动。确认主进程的 `GetPackageFamilyName` 返回 `OpenAI.Codex_2p2nqsd0c76g0`，再从侧边栏打开 Skydive，并复查云端 Codex。只读检查无法证明新进程已获得包身份。

## 代理路径与验证

[用户对照表](proxy-coverage.md)记录每项功能的覆盖范围。这里记录判断依据和复测方法。适用版本与对照表相同。以下方案不改变已发布程序。

### 从哪个环节判断

| 环节 | 代码与边界 |
| --- | --- |
| ChatGPT 主进程 | [SetupArguments.cpp](../src/SetupArguments.cpp) 生成 `--proxy-server` 和可选的 `--proxy-bypass-list`。[Electron](https://www.electronjs.org/docs/latest/api/command-line-switches) 的参数覆盖系统设置，只适用于使用相应网络栈的请求。[Chromium](https://chromium.googlesource.com/chromium/src/+/HEAD/net/docs/proxy.md) 的 SOCKS5 代理覆盖 TCP 型网址请求。 |
| 云端对话 | [LauncherAutomation.cpp](../src/LauncherAutomation.cpp) 去掉启动器选项后检查首个转发参数。[CloudProxy.h](../src/CloudProxy.h) 排除无效地址、重复设置和冲突选项。[ChatGPTProxyLauncher.cpp](../src/ChatGPTProxyLauncher.cpp) 仅为本次新建的 ChatGPT 构造环境。[Node.js 代理支持](https://nodejs.org/learn/http/enterprise-network-configuration) 还取决于调用方使用的客户端。 |
| Codex 运行时 | [CodexEnv.cpp](../src/CodexEnv.cpp) 管理 `all_proxy`、`ALL_PROXY`、`HTTP_PROXY` 和 `HTTPS_PROXY`。[系统代理支持](https://learn.chatgpt.com/docs/enterprise/managed-configuration) 取决于客户端版本及 `features.respect_system_proxy` 等设置。登录或云配置请求的系统代理回退不代表插件或所有命令都能联网。 |
| Skydive | Windows 注册入口与负责联网的 `Skydive.exe` 是两个环节。当前桌面包的原生启动接口没有给本启动器提供独立代理参数。备用的普通子进程路径也自行构造环境。主窗口持有参数不能证明原生进程采用它们。 |
| Meetings 原生程序 | 核对当前插件的 `scripts/native_runtime_manager.py` 和 `scripts/native_runtime.py`。插件为 Windows 子进程单独建立允许列表，未透传代理变量。给主程序补齐大小写不同的变量仍无法穿过这一步。 |
| Meetings 辅助进程 | 观察到的调用链包含 Codex、Node、Python 和原生程序。插件清单没有明确请求代理变量。`scripts/meetings_api_client_transport.py` 的 HTTPS 连接池使用 [Python 的代理发现](https://docs.python.org/3/library/urllib.request.html#urllib.request.getproxies)。未命中绕过规则时，该路径只接受 `http://` 代理端点，通过 CONNECT 访问 HTTPS 目标。只给 `ALL_PROXY`、使用 `https://` 或 `socks5://` 端点都不能代替该路径需要的 HTTP 代理。 |
| 附加程序和通知 | [StartupApps.cpp](../src/StartupApps.cpp)、[CompanionRunner.cpp](../src/CompanionRunner.cpp) 和 [NoticeClient.h](../src/NoticeClient.h) 从启动器侧创建进程。它们不会自动获得只传给 ChatGPT 的变量。 |

### 不开 TUN 的分项验证

目标是找出只传启动参数和环境变量就能解决的部分。以下对照关闭了 TUN 和系统代理。没有修改桌面包、在用插件或登录设置。测试程序按需退出。

**本地 stdio MCP**　用 Codex CLI 0.179.0-alpha.5.1 的 `app-server` 和独立的空 `CODEX_HOME` 启动测试服务器。通过初始化和工具列表触发请求。每组使用不同的回环目标端口，记录代理实际收到的请求。对照 [Codex MCP 配置](https://learn.chatgpt.com/docs/extend/mcp?surface=cli) 的 `env_vars`。远程 HTTP MCP 不在此试验内。

| 子进程 | 显式传入的变量 | 回环代理收到的请求 |
| --- | --- | --- |
| Python urllib | 不传，或只传 `ALL_PROXY` | 两组均无 |
| Python urllib | 只传 `HTTP_PROXY` 或只传 `HTTPS_PROXY` | 分别收到 HTTP 请求和 HTTPS 的 CONNECT |
| Python urllib | 同时传上面两项 | 两种请求都收到 |
| Node 24.22.1 fetch | 只传 `HTTPS_PROXY` | 无 |
| Node 24.22.1 fetch | 再传 `NODE_USE_ENV_PROXY=1` | 收到 CONNECT |
| Python 和 Node | 分别加匹配目标的 `NO_PROXY` | 两组均绕过代理 |

另开隔离 MCP，分别用 Python、Node 和 Meetings 原版 `_PooledHTTPSOpener._new_connection` 访问 `https://chatgpt.com/`。只发匿名 HEAD。三组均返回 200，均按本地源端口核对了代理出口和双向流量。没有加载会议记录。只有自己控制的服务才适合按需显式传入变量。不要把含凭据的地址写进清单。

**Meetings 原生程序**　正式插件的安装注册和运行中副本校验通过。原版 `windows_companion_environment` 过滤了表中五个变量。把它生成的环境交给 curl 子进程时，回环模拟站点直接收到 TLS 握手。仅在测试环境补入 `HTTPS_PROXY` 后，回环代理收到 CONNECT。这个对照只验证了环境传递。curl 也能使用 `ALL_PROXY`，不能据此推断 Meetings 的客户端行为。

空的 Codex 主目录没有独立的已验证运行副本。指向原插件时，原路径又不属于这个空目录的插件缓存。注册函数可能按本地源码处理并提前返回。先验证缓存归属，再检查注册和活动版本。为避免复用在用实例，未在此条件下另启原生程序。它是否采用手动传入的代理仍待独立环境验证。

**实时通信**　用 Electron 47.0.0-nightly.20261112 做隔离对照。它与桌面包的 Chromium 同属 159.0.8154 分支，桌面包另有定制。只创建数据通道，不申请音视频权限。

- 默认、传入 `--force-webrtc-ip-handling-policy=disable_non_proxied_udp` 和单独关闭 QUIC 三组，读取的策略均为 `default`，均产生 UDP 候选地址。通过 [WebContents API](https://www.electronjs.org/docs/latest/api/web-contents/#contentssetwebrtciphandlingpolicypolicy) 设置策略后，读回值改变，未产生本地 UDP 候选地址。启动器不能替桌面应用调用这个内部接口。
- 配置回环 HTTP 代理后，模拟的 TURN TLS 目标触发了到 443 端口的 CONNECT。代理仅记录请求并拒绝连接。没有验证 TURN 分配或媒体。回环 STUN 接收器在各组都没有收到包，不用该指标判断 UDP 是否被禁用。
- 另用本地 HTTPS 目标强制尝试 QUIC。默认组收到 UDP 包。传 `--disable-quic` 后只收到 TCP 连接尝试。这个开关不能替代 WebRTC 策略。[ChatGPT Voice 的网络要求](https://help.openai.com/en/articles/9247338-network-recommendations-for-chatgpt-errors-on-web-and-apps)提到 TCP 443 回退。这组 Electron 测试没有验证真实通话。

**Skydive**　从正常入口重新打开后，用有限查询权限核对进程包系列名。采样到两个目标的 TCP 443 直连处于 `SYN_SENT`，没有匹配的代理请求。界面停在连接中并提示无法加载已保存的任务。包身份正确也可能发生这种情况。当前 `launchSkydive` 调用只提供别名、管道标识和预期映像。没有替换原生激活链，也没有单独给子进程传变量。无法据此判断它在显式收到变量后会如何处理。

**对照已有的独立转发试验**　复用已运行的 WinDivert，按进程核验后把指定 HTTPS 域名交给 SOCKS5。Skydive 收到回包，窗口可用。Meetings 原生程序有回包时，列表进程仍可能直连。单独覆盖已核验的辅助进程后能显示日历状态，但笔记可用性检查仍失败。插件的 `meetings_rpc.py` 在本地调度器拒收请求时也会返回 `-32000 Server busy`。这条错误不能单独定位网络故障。此试验需要临时管理员转发进程，未并入启动器。

后续的 [ChatRoute 链式扩展](chatroute.md) 单独构建。默认只处理两个原生程序的部分 HTTPS 请求，可单独开启 WebRTC 和 QUIC 转发。[音视频和 QUIC 实验](chatroute.md#复测音视频和-quic)分开验证链式就绪、收到回包和用户实际体验。

### 不开 TUN 时如何选

当前启动器退出后不会继续转发流量。桌面端随时可以创建新进程。已经直连的流量不会自动进入 Clash。[Mihomo 入站](https://wiki.metacubex.one/en/config/inbound/)决定哪些流量进内核，[进程规则](https://wiki.metacubex.one/en/config/rules/)只对已进入内核的连接选出口。单独加 `PROCESS-NAME` 规则无法截获这些直连。

| 方案 | 条件和代价 | 可承诺的范围 |
| --- | --- | --- |
| 保留当前启动方式 | 启动器用完即退，沿用现有代理客户端 | 能使用启动参数或环境变量的请求。独立程序仍可能直连。 |
| [固定域名转发](#固定域名转发) | 复用已运行的 Mihomo。还需要客户端把指定域名解析到本机。 | 可转发已知目标的 TCP 连接。共享解析会影响其他程序，无法按进程限定。 |
| 已有按应用转发能力的网络工具 | 让现有工具识别程序及其子进程，把外连交给代理。不增加启动器后台任务。 | 对被识别的连接生效。是否覆盖 UDP、IPv6 和 DNS 需单测。 |
| 额外的按程序转发工具 | 例如 [ProxiFyre](https://github.com/wiresock/proxifyre) 需要 Windows Packet Filter 驱动和运行中的转发引擎。可在使用应用期间运行引擎。 | 支持按应用转发 TCP 和 UDP 到 SOCKS5。会多一个运行中的组件。当前项目没有安装或集成它。 |
| 在已有网关上按设备转发 | 需要能管理网关，由网关处理外连。本机可保持原设置。 | 网关通常无法识别 Windows 进程，可能同时影响其他应用。 |
| 自建 Windows 过滤和转发层 | [WFP 连接重定向](https://learn.microsoft.com/en-us/windows-hardware/drivers/network/using-bind-or-connect-redirection) 需要驱动参与，还要有能识别原目标并转发的组件。 | 单纯改目的端口不会生成 HTTP CONNECT 或 SOCKS5 握手。驱动签名、部署、更新和故障恢复均超出当前轻量启动器的职责。 |

**如果已有合适的转发引擎**，先用以下范围做隔离实验。独立试验只覆盖指定的 HTTPS 连接，未验证以下所有规则。

1. 在引擎启动后再打开 ChatGPT。使用代理软件实际提供的本机 SOCKS5 或[混合端口](https://wiki.metacubex.one/en/config/inbound/port/)。保持回环通信直连，排除代理内核、转发引擎和本地控制通道，避免循环。
2. 核对当前安装路径后匹配 `ChatGPT.exe`、`codex.exe`、`Skydive.exe`、`ChatGPT Meetings.exe`。不能只匹配短暂运行的启动器。包更新后重新核对路径。
3. 若支持[子进程规则](https://github.com/wiresock/proxifyre/blob/main/docs/configuration.md)，只纳入符合用途的后代。Meetings 的 Python 辅助进程可以先于原生程序启动，匹配原生程序的子进程无法覆盖它。只按 `python.exe`、`node.exe` 或 `cmd.exe` 全局匹配会影响无关程序。整棵 Codex 进程树也可能包含用户命令。
4. 同时核对 IPv4、IPv6、TCP、UDP 和 DNS。Windows 的共享 DNS 服务可能代应用查询。ProxiFyre 默认让常规 DNS 直连，全局 DNS 规则可能影响其他应用。其项目还列出了 IPv6 分片等例外。
5. 若要求断开代理时也不允许直连，需要另行验证拦截策略。分别测试转发程序退出、代理不可达、程序升级、进程归属识别失败和网络切换。只能证明常规请求走代理时，不承诺所有流量都受控。

### ProxiFyre 按程序转发评估

**结论**　可做独立的 HTTPS 兼容性试验。暂不把驱动或服务并入启动器，也不承诺会议媒体可用。依据为 [ProxiFyre 2.11.0](https://github.com/wiresock/proxifyre/releases/tag/v2.11.0) 的源码和 Mihomo 1.19.35 的隔离对照。未安装 ProxiFyre，未验证驱动能否匹配真实应用。

#### 为什么要同时测域名和 IP

ProxiFyre 拿到的是程序发起连接时使用的地址。其 [SOCKS5 请求](https://github.com/wiresock/proxifyre/blob/v2.11.0/netlib/src/proxy/socks5_tcp_proxy_socket.h#L1061-L1078)填写 IPv4 或 IPv6 地址。若本机解析到不可用的地址，进程规则命中了也可能连不上。只用远端解析的 SOCKS5 测试会漏掉这类问题。

关闭 TUN 和系统代理。用同一个测试客户端向 `chatgpt.com`、`ab.chatgpt.com` 和 `codex-cloud-backend.chatgpt.com` 发出不带凭据的 HTTPS HEAD 请求。保留原域名、TLS 证书校验和代理出口。按本地端口核对代理记录。

| 对照条件 | 通过 TLS 校验的目标 |
| --- | --- |
| 把域名交给 SOCKS5 | 3/3 |
| 把本机解析出的 IPv4 交给 SOCKS5 | 0/3，已进入代理，握手失败 |
| 改用经代理查询的公共 DNS 返回的 IPv4 | 3/3 |
| 本机 IPv4 先经隔离的 Mihomo 转发，关闭域名识别 | 0/3 |
| 只开启 TLS 域名识别并用识别结果连接目标 | 两轮均为 3/3 |

成功组依次收到 200、403 和 401。只说明能收到服务响应。解析结果不同有多种原因，不能据此判断 DNS 被篡改。Mihomo 的[域名识别](https://wiki.metacubex.one/en/config/sniff/)使用 `parse-pure-ip` 和 `override-destination`，测试仅限 TCP 443 的 TLS 握手。没有解密正文。应用在解析阶段就失败、握手中无法识别目标域名或使用其他协议时，这项办法不保证有效。共享内核开启该选项还可能改变其他应用的目标或分流。

#### 集成前需要解决的问题

- **范围**　先匹配经过核对的 Skydive 和 Meetings 原生程序路径。保留主窗口和云端 Codex 已有的代理路径。排除代理内核和转发程序，避免循环。单独核对辅助进程。启用子进程继承会增加进程跟踪，服务重启后还可能丢失已经退出的祖先进程。见[规则、进程继承和例外](https://github.com/wiresock/proxifyre/blob/v2.11.0/docs/configuration.md#child-processes)。
- **DNS 和 UDP**　[DNS 转发](https://github.com/wiresock/proxifyre/blob/v2.11.0/docs/configuration.md#dns-routing)默认直连。启用后会转发捕获到的所有普通 53 端口查询，无法只限定两个应用。本机 UDP 回环校验通过。代理接受关联后，STUN 和 DNS 测试均记录到上传，没有有效回包。应先核对出口，避免直接开启全机 DNS 转发。IPv6 和真实通话另测。
- **直连风险**　没有匹配规则时仍可能直连。上游有[短生命周期 UDP 套接字绕过规则的报告](https://github.com/wiresock/proxifyre/issues/193)。实测时要区分代理不可达、引擎停止、程序升级和进程识别失败。需要禁止直连时，必须另外验证阻断策略。
- **开销**　[过滤器](https://github.com/wiresock/proxifyre/blob/v2.11.0/netlib/src/ndisapi/queued_multi_interface_packet_filter.h#L659-L668)启动时预分配 16 组缓冲区，每组 512 个。按[每帧 1514 字节](https://github.com/wiresock/ndisapi/blob/fc03ee7b42775cf3b109edd71d291fde0577c8ae/include/Common.h#L93-L97)算，单是帧数据容量约 11.8 MiB。还需工作线程、进程表和连接缓冲。这是源码估算。实际 CPU、工作集、延迟和对无关流量的影响需要在相同负载下与现有代理和 TUN 比较。
- **部署与回退**　[安装器](https://github.com/wiresock/proxifyre/blob/v2.11.0/docs/installer.md)涉及 Windows Packet Filter、服务和两条程序级入站防火墙规则。上游自有安装包未签名。安装前应核对来源和校验值。升级后检查服务是否重新启动。卸载仍会保留驱动、配置和日志。不要自动删除其他应用也在使用的驱动。

### 按程序代理的替代方案

优先验证现成工具能否把原始域名交给代理。保留 ChatGPT 主窗口和云端 Codex 的现有代理路径。只为 Skydive 和 Meetings 的独立请求增加转发。以下工具未安装到实机。

| 方案 | 适用条件 | 仍需核对 |
| --- | --- | --- |
| [ProxyBridge Windows 4.4.0](https://github.com/InterceptSuite/ProxyBridge/releases/tag/v4.4.0_Windows) | 需要按应用选择 TCP 和 UDP，允许使用 WinDivert。开启 [Let proxy resolve DNS](https://proxybridge.interceptsuite.com/docs/windows-proxy-servers/) 后，可以把已识别的域名交给 SOCKS5。 | 只查到 IP 时仍会提交 IP。普通版使用后台服务，[命令行版](https://proxybridge.interceptsuite.com/docs/windows-cli/)需要管理员权限并保持运行。外部 UDP 回包仍取决于出口。 |
| [Proxifier](https://www.proxifier.com/docs/win-v4/dns.html) | 优先解决 HTTPS，可限定要通过代理解析的域名。 | 远端解析使用本机占位 IP，按实际 IP 匹配的规则会受影响。[Windows 产品说明](https://www.proxifier.com/features.html)列出的是 TCP 连接。 |
| [NetDetour](https://www.netdetour.com/) | 需要代理端解析和按应用设置规则。 | [不支持 UDP 代理](https://www.netdetour.com/support/kb/is-udp-proxying-planned/)。禁止 UDP 只有在应用能回退到 TCP 时才有用。 |

**ProxyBridge 的限制**　Windows 版从普通 DNS 应答学习域名。[IPv4 缓存](https://github.com/InterceptSuite/ProxyBridge/blob/v4.4.0_Windows/Windows/src/pb_dns.c#L13-L69)按 IP 查找。[转发代码](https://github.com/InterceptSuite/ProxyBridge/blob/v4.4.0_Windows/Windows/src/pb_relay.c#L288-L304)在缓存未命中时改用 IP。隔离编译缓存函数，用合成地址验证了空缓存、正常命中、同 IP 两个域名和过期四种情况。共用 IP 时只保留后写入的名称。缓存没有看到原始查询、应用使用加密 DNS 或多个域名共用地址时，不能保证还原正确目标。

复测前述三个公开目标。两轮分别交给 SOCKS5 域名时，TLS 校验通过 2/3、3/3。使用本机 IPv4 时两轮均为 0/3。第二轮改用独立解析得到的 IPv4 时通过 3/3。域名路径仍有一次握手中断。真实应用需分别在代理先启动、应用先启动、系统 DNS 已有缓存时测试。

### 最小 HTTPS 域名选择试验

目标是让按程序转发的 HTTPS 请求使用正确的域名，不依赖整机 DNS 缓存。现有 ChatGPT 和 Codex 的代理逻辑不变。以下代码仅用于测试，正式程序没有安装驱动、监听端口或接管连接。

| 差异 | ProxyBridge Windows 4.4.0 | ProxiFyre 2.11.0 |
| --- | --- | --- |
| 如何接收连接 | [WinDivert 和本地转发服务](https://proxybridge.interceptsuite.com/docs/windows-how-it-works/) | [Windows Packet Filter 和转发引擎](https://github.com/wiresock/proxifyre/blob/v2.11.0/docs/installer.md) |
| 交给上游的内容 | 在 SOCKS5 域名选项开启且 DNS 缓存命中时发送域名，否则发送 IP | 普通 SOCKS5 连接发送 IP。可另行代理捕获到的普通 DNS 请求，影响其他应用 |
| 可借鉴的部分 | 按程序选择，握手后复用转发线程，域名可直接交给现有代理 | 精确路径模式、可选的子进程跟踪和有界缓冲 |

**建议先做独立组件。** 如果验证进程归属的前置组件可用，先只处理 Skydive 和 Meetings 的外部 TCP 443。排除回环、内网和代理自身。不要把通用的 Python、Node 或整棵 Codex 进程树纳入。只保留一个已验证的本机代理入口。组件必须在第一条请求之前就绪。不要由启动器自动安装驱动、替用户改动代理或在每次启动时运行探测。

**目前验证的环节**　[独立选择器](../tests/TlsRoute.h)只检查测试客户端生成的 [TLS 握手](https://www.rfc-editor.org/rfc/rfc6066.html#section-3)。首条握手消息最多 16 KiB，最多跨 8 条 TLS 记录。命中 `chatgpt.com` 或 `ab.chatgpt.com` 时生成指向原域名的 SOCKS5 请求。未命中、重名、畸形或出现 [ECH 扩展](https://www.rfc-editor.org/rfc/rfc9849.html)时不选目标。为避免误用外层域名，试验也拒绝仅用于兼容性测试的 ECH 占位扩展。没有有效域名时不自动直连。

- [离线测试](../tests/tls-route-tests.cpp)覆盖逐字节输入、跨记录分段、大小边界、无效目标和 5000 次变异。默认测试不联网。Windows x64 构建中，每个选择器的固定状态占 72 字节。完整握手直接读取输入。分片时才额外分配 16 KiB，得出结论或销毁对象时释放。这些数字不含套接字、输入和转发缓冲。
- [可选联网试验](../tests/probe-tls-route.py)仅用 Python 3 标准库为上述两个公开域名分别生成 TLS 1.2 和 1.3 握手。先校验选择器生成的目标，再连接本机 SOCKS5 端口并发送原始握手。测试客户端校验证书，发送不带登录信息的 HEAD 请求。运行前先执行 `tests\test-build.cmd`。示例中的端口要换成实际 SOCKS5 或混合端口。Python 不参与正式构建。

```powershell
python -I -B tests/probe-tls-route.py --socks-port 1080
```

**隔离结果**　四条连接均通过证书校验。按源端口确认四条都使用代理出口。两个 TLS 版本访问第一个目标均收到 HTTP 200，访问第二个目标均收到 HTTP 403。403 表示请求被拒绝。只证明这条连接路径能到达服务。

**仍需验证**　选择器没有识别真实进程、接入驱动或转发其他应用的流量。若应用在 DNS 阶段就失败，不会产生可供选择的握手。真实客户端使用的其他域名、加密握手、QUIC、UDP 和会议功能均未覆盖。接入前还需限制并发和等待时间，处理进程退出、证书错误和断网恢复。不能将试验结果作为完整代理的性能或安全承诺。

### ProxiFyre 定制边界

1. **先核对进程。** 当前 Meetings 插件内有三份同名程序，包含两个路径不同的 x64 文件。核对实际运行路径、架构和版本，更新后重新发现。不要靠文件名或全局匹配 Python、Node。隔离调用 [2.11.0 的匹配函数](https://github.com/wiresock/proxifyre/blob/v2.11.0/netlib/src/proxy/app_match_pattern.h#L347-L364)时，裸文件名也匹配了追加文件扩展名的样例。用限定目录和版本段的完整路径模式可排除该样例。
2. **只做独立组件。** 保留上游驱动接口、原生转发核心、权限隔离和停机清理。先复用现有引擎与配置文件。只在确认托管层有明显开销后，才评估用独立的原生服务替换托管外壳。移除图形界面不会消除驱动、转发线程和缓存开销。分发前单独核对[上游许可](https://github.com/wiresock/proxifyre/blob/v2.11.0/LICENSE)和驱动条款。
3. **先做小范围验证。** 初期仅验证所选程序的 HTTPS。保留证书校验，先核对代理能否识别目标。不要自动修改共享 DNS、代理内核或 hosts。不能把启动后的附加程序当作前置代理，第一批请求可能已经发出。
4. **优化有条件。** [缓冲池对照](performance-review.md#按需分配代理缓冲区)支持继续测试按需增长和空闲回收。真实驱动的吞吐、延迟、丢包和无关程序开销仍未测量。仅在现成方案不满足要求、且实测收益明确后再维护独立分支。

### 固定域名转发

目标是让不读代理设置的客户端也能访问已知的 HTTPS 目标。复用已有 Mihomo 的 [tunnel 监听器](https://wiki.metacubex.one/en/config/inbound/listeners/tunnel/)，无需虚拟网卡或新的常驻进程。它按端口转发原始 TCP 数据。客户端仍用原域名发送 TLS 握手并校验证书。无需安装证书。

以下是配置片段。每个域名分配一个空闲的回环地址，保留目标端口。将 `per-domain` 替换为[现有的代理节点或组](https://wiki.metacubex.one/en/config/inbound/listeners/)，确认实际出口不走 `DIRECT`。不要把出口指回同一内核的混合端口。合并时保留原有监听器。

```json
{
  "listeners": [
    {
      "name": "chat-https", "type": "tunnel", "network": ["tcp"],
      "listen": "127.77.10.2", "port": 443,
      "target": "chatgpt.com:443", "proxy": "per-domain"
    },
    {
      "name": "ab-https", "type": "tunnel", "network": ["tcp"],
      "listen": "127.77.10.3", "port": 443,
      "target": "ab.chatgpt.com:443", "proxy": "per-domain"
    }
  ]
}
```

**隔离验证**使用 Mihomo 1.19.35 的临时实例。测试出口经 SOCKS5 接到另一个已运行的代理内核。原有配置、系统代理、TUN 和系统解析保持不变。测试结束后临时实例退出。

1. 测试客户端不带代理变量和参数。两轮对照中，保持系统解析时，直连 `chatgpt.com` 和 `ab.chatgpt.com` 均失败。两个域名都遇到过超时和连接重置。
2. 只在测试客户端内分别将这两个域名解析到上述地址。对同一路径发出不带凭据的 HTTPS HEAD 请求。两轮证书校验均通过，两个域名分别收到 200、403。另测 `codex-cloud-backend.chatgpt.com` 收到 401。按端口核对，三个目标均进入代理并使用了代理出口。
3. 这些响应仅验证传输路径。未让真实 Skydive 或 Meetings 使用该映射。403 仍是拒绝请求，401 仍需认证。不能据此判断实际页面、会议服务或通话可用。

**接入与回退**需另行验证。启动器不自动改写解析或代理配置。

- 先核对监听地址和端口。仅绑定本机回环地址。没有指向监听器的解析时，单加配置不会改变应用的直连。可以先在隔离环境中验证客户端是否采用映射、是否允许回环连接。
- [Windows 的 hosts 映射](https://learn.microsoft.com/en-us/windows-server/networking/dns/queries-lookups)通常需要管理员权限，会影响同机其他使用该解析的程序。若采用此方案，先备份，避免覆盖已有条目。代理出口必须能解析到真正的目标。检查 [Mihomo 的 DNS 配置](https://wiki.metacubex.one/en/config/dns/)和上游解析，避免代理再次读到本机映射。单改 `use-system-hosts` 不能证明上游解析正确。
- 停用前先撤销本次添加的解析映射，确认新请求不再命中本地地址，再停监听。代理异常退出时也要能恢复解析。只恢复代理配置会让其他程序继续连接失效的端口。
- 这两条规则只覆盖命中映射的 TCP 443。绕过映射的独立 DNS、IPv6 地址、直接指定的 IP、其他域名或端口需要单独核对。UDP、QUIC 和动态协商的媒体地址不在这两条规则内。

### 复测与维护

- 记录启动器、桌面包、插件版本以及启动方式。先分别检查代理内核和 Windows 路由。界面保存的开关与内核运行状态可能不同。
- 对照三种条件。第一组只开启动器代理。第二组在隔离的 Windows 环境里只用系统代理，排除遗留的 `.env` 和进程环境变量。第三组保留第一组设置并开启 TUN。不要自动切换用户的网络。
- 每组从新请求开始。依次检查主页面、文件、持续的 WebSocket、已有云端对话、Skydive、Meetings 和实际通话。组件停止重试时，先保存工作再重新打开。对比相同组件与同一目标。
- 用进程号和创建时间核对进程树，防止误认复用的进程号。按时间、协议、源地址和源端口匹配代理记录。确认入口、目标、出口和双向字节。隧道路由、代理端口、连接状态单独使用都可能误判。
- HTTPS 探测只验证握手和响应。401、403 或 404 可以说明已收到 HTTP 回复，不能证明业务成功。代理返回 `DIRECT`、没有返回数据和应用认证失败要分开记录。
- SOCKS5 的 [UDP ASSOCIATE](https://www.rfc-editor.org/rfc/rfc1928.html#section-7) 成功仅代表代理接受了关联。用标准 [STUN](https://developers.cloudflare.com/realtime/turn/) 请求核对事务号和回包，再单测真实媒体。普通 DNS 的 UDP 探测也可能受单独规则影响。不要据此把某个节点或所有 UDP 判为永久不可用。
- 复测时更新[中文](proxy-coverage.md)、[英文](proxy-coverage.en.md)和[日文](proxy-coverage.ja.md)明细。只保留可复用结论，区分实测、实现支持和未验证。不要提交个人配置、请求正文、进程完整参数或抓包文件。

## 失败记录

目标是让用户排查反复发生的错误。启动器仍然只把失败摘要交给通知程序，创建进程后立即退出。启动器不读日志开关，不打开日志文件。没有新增常驻进程或后台线程。

在配置器中点爱心右侧的「反馈问题」，可开启或关闭本机记录。是否附带记录由用户每次单独选择。字段筛选和操作步骤见[问题反馈与诊断记录](feedback.md)。

在通知程序所在文件夹中，运行 `ChatGPTLauncherNotice.exe` 并加上下表中的参数。开关只影响当前用户。失败记录默认开启。已关过的用户保留关闭状态。也可在配置器右上角点「反馈问题」更改。首次需要写入时才创建目录。

| 命令 | 行为 |
|---|---|
| `--log-on` | 允许记录收到的失败摘要 |
| `--log-off` | 停止记录，保留旧文件 |
| `--record "v1\|1\|5\|0"` | 只记录一次启动失败，不显示窗口，不发送通知。关闭记录时不写入 |
| `--notify <摘要>` | 先尝试通知，再按开关记录本次失败和通知结果。日志失败不影响详情显示 |

单独记录时，退出码 0 表示写入成功，20 表示参数或摘要无效，50 表示开关关闭或写入失败。调用方应等待进程退出。开关保存在当前用户的 `Software\Community\ChatGPTLauncherSetup` 下，值为 `NoticeFailureLog`。没有这个值时按默认设置记录，不主动写入注册表。DWORD 1 开启，0 关闭。值异常或无法读取时暂停记录。

单一错误使用 `v1|阶段|系统错误码|失败总数`。如果保存结果也失败，使用 `v2|保存错误码|阶段|系统错误码|失败总数`。两个错误共用一次通知。每个附加项追加 `|名称;状态;错误码;尝试次数;耗时毫秒`。阶段 0 到 5 依次表示查找、启动、激活、附加程序、结果输出和启动器选项。总长最多 1200 个 UTF-16 代码单元。接收端校验全部字段，不能指定输出路径。该入口供同一用户的本地程序使用，记录不能证明事件来源。不要传入凭据或敏感信息。

日志位于 `%LOCALAPPDATA%\ChatGPTLauncher.Notice`。文件名为 `failures-0.jsonl` 和 `failures-1.jsonl`。第一行记录格式和代数，代数大的文件较新。每份最多 128 KiB。当前文件放不下整条记录时，复用上一代文件。末行不完整时换到另一份。短写时尝试回退到原始长度。无法核对文件头、读取末尾失败、文件长时间被占用、存在硬链接或路径异常时放弃本条。不会因为读取失败就清空旧记录。

### 如何读日志

先打开代数较大的文件，从最后一个完整的 JSON 行往前看。时间采用 UTC。只解析完整行。保留原文件头格式 `ChatGPTLauncherNotice/1`。新行标记 `v=3`，旧的 `v=2` 行仍可用于反馈。历史行可能缺少下面的字段，不能据此推断投递成功。

| 字段 | 含义 |
|---|---|
| `build` | 写入时通知程序的三段数字版本。仅 `v=3` 有此字段。旧记录不补填当前版本 |
| `utc`、`stage` | 时间和失败环节。查找、启动、激活、附加程序、写结果、选项、通知程序分别对应 `find`、`start`、`activation`、`chain`、`result`、`options`、`notice` |
| `error`、`resultError` | 当前环节的系统错误码。若同时写结果失败，第二个字段记录该错误。0 表示该字段无错误码 |
| `event`、`eventError` | [通知处理结果](notice-errors.md#通知与日志)及对应数字。按事件分别解释为 Windows 错误码、通知设置值、HRESULT 或窗口返回值。不能把所有数字都当成系统错误码 |
| `total`、`omitted` | 失败项总数、摘要因长度限制省略的项数。主程序单独失败时二者都为 0 |
| `items` | 每项含固定类别 `reason`、匹配到的规则 `code`、尝试次数 `attempts` 和耗时 `elapsedMs`。系统创建失败另带 `win32`，任务退出另带 `exitCode`。自定义短码只保留匹配到的固定规则或 `*` |

`toast-accepted` 表示系统接受了请求。用户是否看到横幅取决于系统设置。点击成功不重复记录原故障。点击、窗口或摘要投递失败时，另记一行 `stage=notice`。多次启动的记录可能交错，不能仅凭时间认定两行属于同一次启动。

日志不保存程序名、扩展 ID、自定义错误串、代理地址、参数、环境和原始摘要。静默模式、正常启动、检查、模拟和预览不自动记录。手动 `--record` 可检查写入是否成功。磁盘已满、日志关闭、通知程序缺失或校验失败时，可能没有日志。启动器不再启动额外进程记录日志故障。

### 如何核对文件

从源码根目录运行[文件核对工具](../tools/verify-launcher.ps1)。默认检查本次构建的 `outputs`。检查其他文件夹时，用当初部署时可信的原配置器作为对照。请把下面的示例路径换成实际路径。

```powershell
.\tools\verify-launcher.ps1 -Setup 'D:\Backup\ChatGPTLauncherSetup.exe' -Directory 'D:\Launcher'
```

工具以资源方式读取配置器内嵌的两个文件，再核对待查文件的长度和 SHA-256。不会运行三个程序或改写它们。两个文件都显示 `OK` 时返回 0。缺失、被占用、不可读或内容不一致时返回 1。无法取得对照时返回 2。同版本的不同构建也可能不同。工具无法证明配置器本身的来源，也无法检查 ChatGPT 安装包或扩展是否可信。

## 失败通知

按[错误码表](notice-errors.md)核对来源、基本含义、错误解释、可能原因和解决方案。附加程序出现具体错误时优先保留它的含义。例如任务的退出码不属于 Windows 系统错误码，不能直接用系统消息解释。

正常启动和检查模式不读取通知程序。启动失败或附加程序未就绪时，启动器先看反馈设置和交互桌面。允许通知时，它会读取同目录的 `ChatGPTLauncherNotice.exe`，按 8 KiB 分块核对 SHA-256。读取失败、长度异常或摘要不同都停止。保持只读文件句柄到创建进程返回，再释放句柄。启动器不加载 XAML，不等待用户操作。

配置器内嵌启动器和通知程序。两者共用一次部署和回滚。若发现同名文件内容不同，只有原受管启动器的摘要能确认旧通知程序时才替换。不能核验时保留原文件并报告冲突。

显式链式启动先写结果，再把失败交给通知程序。调度锁覆盖附加程序的执行过程，在写结果和通知前释放。普通启动没有附加程序目录时，跳过构造结果字段。配置文件损坏、快捷方式损坏和调度锁访问失败会保留相应错误码。程序主动跳过自身、递归启动或不支持的目标，避免重复执行。

独立程序首次发送时在当前用户下注册通知标识和 COM 点击入口。只传递阶段、错误码、失败数及有限的失败项摘要。上限为 1200 个 UTF-16 代码单元。Windows 可能把摘要保存在通知中心。程序设置 12 小时过期时间。不要把密钥放入扩展 ID、普通程序文件名或错误码。完整结果通过显式链式入口读取。

通知发出后程序退出。点击时，Windows 重新启动它并通过 COM 传回摘要。程序核对应用标识和字段后打开详情。点击后如果详情无法显示，程序尝试再发一条通知，列出首项原因、处理办法和错误码。点击这条摘要直接结束，避免重复报错。通知被禁用或同步发送失败时直接尝试打开详情。两个渠道都不可用时返回错误，不再弹系统对话框。勿扰模式、系统延迟或发送后被丢弃都可能没有横幅。配套程序无法启动时保留原来的错误返回。若有可写的标准错误流，启动器会尝试输出检查配套文件的提示。

首次发通知时只生成标题。打开详情时才准备错误说明、原因、解决办法、错误码及含义。详情和模拟版共用 C++/WinRT 和 Windows XAML Islands。标题栏、按钮、滚动条和卡片沿用 Ethen-UI 风格。四边各留 20 个逻辑像素。Windows 合成器直接画窗口圆角，内部面板和卡片单独绘制。模拟器详情左上角显示返回箭头。正式通知直接打开详情，右上角关闭。

警告图标和错误总标题固定在面板上方。正文单独滚动。复制按钮悬浮在右下角，正文可以排到按钮旁边。只有最后一组错误码或末尾的计数给按钮留出横向空间。鼠标停在标题或复制按钮上时也能用滚轮翻动正文。

各项错误靠间距分组。错误码使用 Consolas 等宽字体。冒号后显示含义。界面文字默认不可选。可以单独选中附加程序名、错误码和含义。右下角的复制按钮仍会复制整页详情。所有错误内容都作为纯文本处理。

图标提示共用一个气泡。首次悬停等待 500 毫秒，移开后等待 100 毫秒再收起。相邻按钮间距不超过 24 个逻辑像素时，气泡用 200 毫秒移动并改变大小。只缩放背景，文字依次淡出和淡入。复制结果立即显示，停留 1.6 秒。此时如果指针仍在复制按钮上，气泡就变回悬停提示。

窗口先完成布局，再让外框和内容一起显示。打开和还原用 250 毫秒。关闭和最小化用 200 毫秒。点击分类时，矩形从原位置展开，标题移到上方。窗口同步调整高度。展开用 310 毫秒，返回用 260 毫秒。展开中按 Esc 可以直接折返。关闭 Windows 动画时跳过过渡。

进入反馈页用 300 毫秒，返回用 250 毫秒。圆角框从反馈按钮的悬停范围展开到内容区。虫形图标先加速，再减速停在反馈标题左侧，过渡成对话框图标。两边沿用同一条路径。中途按 Esc 时，图标会先减速再折返。换向最多用 32 毫秒。返回后恢复阅读位置。中途最小化时先淡出，恢复窗口前完成切换。切换当前窗口的深浅色用 210 毫秒。使用系统高对比度时跳过颜色过渡。

窗口自己绘制四周的缩放区域。切到其他窗口或最小化时取消未完成的按压和拖动。切回后恢复键盘输入。模拟版返回首页时重新创建列表按钮，避免沿用之前的悬停状态。Tab 和 Shift+Tab 在窗口内循环。内容超出窗口时，滚动条用 250 毫秒淡入。停止操作 500 毫秒后用 200 毫秒淡出。拖动或用键盘聚焦滚动区时保持显示。没有滚动空间时，滚动条不接收鼠标操作。

检查排版时，同时核对标题栏、列表、悬停提示、详情和反馈页。标题换行后，图标应与整段标题上下居中。收起历史记录按钮后，诊断框和状态文字之间只留一处间距。

检查动画时要看中间帧。对比移动标题的起止中心、卡片上下边界与静止时的位置。把长列表滚到底，检查固定标题、末行和复制按钮，再返回首页。拉窄窗口后再测错误码换行、相邻提示切换、最小化和恢复。退出后检查本次测试进程是否结束。

滑块相对外层面板定位。每帧合并正文滚动和尺寸变化。翻页或重排时，位置和长度用 150 毫秒过渡。中途改变方向时从当前画面继续。直接拖动或正文正在平滑滚动时同步跟随。退出页面时保留最后的位置和长度，避免标题收起时发生跳动。过渡结束后撤销渲染回调。

用 `outputs\ChatGPTLauncherNotice.exe --preview-chain` 和 `outputs\ChatGPTLauncherNotice.exe --preview-launch --light` 预览模拟错误。也可运行 `cmd /c tests\build-notice-sample.cmd`，双击 `work/notice-sample/ChatGPTLauncherNotice-Sample.exe` 检查六个场景。最后一项同时演示快捷方式损坏、配置编码无效和结果磁盘写满。这些入口不发通知，不注册点击入口。验收时检查明暗切换、长列表滚动、键盘返回和进程退出。`tests/notice-tests.cpp` 检查三语错误信息、摘要、通知 XML、COM 回调和程序配对。验收真实通知时，需在授权的测试账号中确认发出通知后进程退出，再从通知中心点击并核对窗口内容。

## 验证

运行 `cmd /c tests\test-build.cmd`，脚本先构建正式程序，再运行测试。测试覆盖包筛选、更新竞态、内存分配失败、错误码、工作目录、参数原样传递和长度边界。测试替换接口只编入隔离测试程序。

`tests/launcher-tests.cpp` 还覆盖顶层入口分流、成功启动后的句柄释放、1,000 次模拟调用的内存释放及 500 组随机参数边界。每次变更以当次测试输出为准，不用旧的本机验证记录代替验收。

## 边界

包查询与进程创建不是原子操作，最后检查后遇到卸载仍可能返回启动错误。隔离测试不证明真实商店更新、登录自启、静默效果或网络连接成功。
