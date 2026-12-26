[简体中文](proxy-coverage.md) | [English](proxy-coverage.en.md) | [日本語](proxy-coverage.ja.md)

# 哪些连接会走代理

**需要代理才能联网时，ChatGPT 主窗口能用，Skydive 和 Meetings 仍可能连不上。** 启动器可以给主程序传代理参数，也可以配置部分 Codex 请求。独立程序可以自行选择网络路径。

| 想做什么 | 建议 |
| --- | --- |
| 只让聊天、文件和云端 Codex 请求走代理 | 按[快速开始](../README.md#快速开始)配置代理。使用 HTTP 或 HTTPS 代理时，保留云端对话修复选项。完全退出 ChatGPT 后从启动器重开。 |
| Skydive 能打开但一直加载，或 Meetings 请求超时 | 需要让网络工具另外接管这两个程序。测试中，开启 TUN 并重新打开组件后，相关 HTTPS 请求收到了返回。 |
| 不开 TUN，不改系统代理 | 可用按程序转发工具。带 [ChatRoute](chatroute.md) 的配置器可将 Skydive 和 Meetings 的部分连接交给本机 SOCKS5 代理，需要已运行的 WinDivert 2.2 和管理员授权。使用 Mihomo 时也可考虑下文的固定域名转发。 |
| 需要语音或实时媒体 | 单独验证 UDP 和通话。文字加载成功、代理端口可用、节点标注支持 UDP，都不足以证明媒体可用。 |

## 分项对照

适用范围为 Windows x64、启动器 1.3.0、桌面包 26.1215.5372.0 和 Meetings 插件 0.8.106。客户端更新、网络规则和所选线路都可能改变结果。

- **仅启动器**指已运行代理软件，Windows 系统代理和 TUN 均关闭。使用启动器配置的 HTTP 代理。没有逐一关闭两个 Codex 选项做对照。
- **仅系统代理**指 Windows 设置中的普通代理，假设没有额外启动参数和代理环境变量。这一列依据程序实现和官方文档，没有改动真实系统代理做整机验证。
- **开启 TUN**时保留原启动参数。已走显式代理的请求可能继续走原端口。只有在代理内核中匹配到隧道入口，才写“实测 TUN”。
- **实测**只描述采样时观察到的连接。“收到返回”不代表登录、对话或通话完成。“待测”表示证据不足。

| 部分 | 仅启动器 | 仅系统代理 | 开启 TUN |
| --- | --- | --- | --- |
| ChatGPT 页面和普通 HTTPS 请求 | 实测走代理 | Chromium 可跟随系统 | 实测仍走原代理 |
| 图片、文件、页面资源 | 实测走代理 | 通过 Chromium 时可跟随系统 | 实测部分资源仍走原代理 |
| 网页实时更新和 WebSocket | 实测相关服务走代理 | 可跟随系统，代理需支持 WebSocket | 实测仍走原代理 |
| 云端 Codex 对话的 Node 连接 | 实测走代理，受云端修复开关影响 | 不能只靠系统开关保证 | 实测仍走原代理 |
| `codex.exe` 的服务请求和云环境连接 | 实测走代理，受运行时设置和 `.env` 影响 | 支持的版本可按配置读取系统代理 | 实测仍走原代理 |
| Skydive 窗口的 HTTPS 请求 | 实测直连超时 | 原生客户端是否跟随系统待测 | 实测 TUN 收到返回 |
| `ChatGPT Meetings.exe` 的服务请求 | 实测有直连超时 | 原生客户端是否跟随系统待测 | 实测 TUN 收到返回 |
| Meetings 的 Python 辅助程序 | 实测有直连 | 部分请求支持 Windows 的 HTTP 代理，见下文 | 实测进入 TUN，未确认对应请求收到返回 |
| 其他插件、命令行工具和脚本 | 各自决定，不能假定继承 | 取决于所用网络库 | 取决于路由和排除规则，逐项待测 |
| 语音、屏幕共享、WebRTC、QUIC | 普通代理参数不能保证覆盖 UDP | 普通 HTTP 代理不能保证覆盖 UDP | 需要路由和出口支持，实际媒体待测 |
| DNS 和 IPv6 | 域名可能在本机或代理端解析，IPv6 待测 | 取决于客户端和解析器 | 需分别核对 DNS 与 IPv6 路由 |
| 登录时打开的外部浏览器、外部链接 | 沿用浏览器设置 | 取决于浏览器 | 取决于浏览器和路由，待测 |
| 附加程序、注册扩展 | 启动器不会把为 ChatGPT 新建的代理环境传给它们 | 取决于各程序 | 取决于路由，待测 |
| `setup.ps1` 下载配置器和 WebView2 | 下载发生在部署前，使用 PowerShell 自己的网络设置 | 取决于 PowerShell 版本和策略 | 取决于路由，待测 |
| 启动器本体、端口检测、错误详情、日志、离线校验 | 本地操作，无需访问聊天服务 | 无需设置 | 无需设置 |

**配置器核对附加程序来源**时，如果当前进程的 `HTTPS_PROXY` 是无凭据的本机 HTTP 代理，且 `NO_PROXY` 为空，会用它访问 GitHub。只接受 `127.0.0.1` 或 `[::1]` 加端口。其他情况沿用 WinHTTP 默认设置。代理不可用时不会改走直连。启动器的代理输入框不控制这项检查。

### 这次测到了什么

- 主窗口和 Codex 有经代理返回数据的连接，包括 `ws.chatgpt.com`、`files.openai.com` 和 `codex-cloud-backend.chatgpt.com`。Skydive 直连 `chatgpt.com` 和 `ab.chatgpt.com` 时超时。开启 TUN 后重开 Skydive，两个目标都收到了返回。
- 在隔离测试中，给 Meetings 的 Python 连接池传入以 `http://` 开头的 `HTTPS_PROXY` 后，能经代理访问 ChatGPT 公开网页。只设 `ALL_PROXY` 时仍然直连。插件启动原生程序时会过滤这些变量。
- 单独测试按程序转发后，Skydive 能加载。Meetings 能显示日历连接状态，但仍无法新建笔记。启动器没有内置这项转发。详见[分项验证](launcher-review.md#不开-tun-的分项验证)。
- 在关闭 TUN 和系统代理时，测试程序指定 HTTP 或 SOCKS5 代理都能访问 ChatGPT 网站。SOCKS5 接受了 UDP 转发请求，但测试的 STUN 和 DNS 报文都没有收到回包。原因尚未定位。

## 按程序转发后仍然连不上

ProxiFyre 等工具可能把本机解析出来的 IP 交给代理。测试时，把域名交给代理能收到响应，改用本机解析的 IP 后却连接失败。代理软件显示命中规则时，还要检查域名解析和回包。ProxiFyre 的 DNS 转发会影响其他程序，建议先看[测试结果和使用限制](launcher-review.md#proxifyre-按程序转发评估)。启动器没有安装或启用该工具。

## 给本地 MCP 传入代理

从 1.3.1 起，配置器可按需给本地 MCP 传入代理变量。可单独选择是否包含 Meetings 的 Python 请求。隔离测试中，本地 Node 服务和原版 Python 连接池均通过代理访问了公开网页。登录后的会议列表和原生功能仍需单独验证。

启用 Meetings 会让同名用户配置优先，可能影响侧栏。插件升级后需复查路径。详见[启用和撤销方法](automation-usage.md#本地-mcp-代理)。

## 不安装驱动，能转发哪些请求

已有 Mihomo 时，可以让它在本机为每个目标分别监听一个地址，再通过代理访问原域名。这种[固定端口转发](https://wiki.metacubex.one/en/config/inbound/listeners/tunnel/)不需要 TUN、系统代理或额外常驻程序。启动器不会自动配置它。

两轮隔离测试中，测试程序直连 `chatgpt.com` 和 `ab.chatgpt.com` 时均超时或被重置。只把测试程序对这两个域名的解析改到本机转发地址后，两轮证书校验都通过，两个域名分别返回 HTTP 200 和 403。403 表示请求被拒绝。还没有验证 Skydive 能加载内容或 Meetings 能正常使用。

**实际使用有代价。** 两个应用都要使用这套域名解析。修改 Windows 的 `hosts` 会影响同机访问这些域名的其他程序。代理停用后，残留的映射还会导致断连。直接访问 IP、使用其他解析方式、新增域名和实时音视频都可能绕过这条路径。详见[配置示例和回退方法](launcher-review.md#固定域名转发)。

## 设置有什么区别

1. **代理**将 `--proxy-server` 传给 ChatGPT。Chromium 的 HTTP、HTTPS 和 WebSocket 请求可以使用它。绕过列表会跳过指定目标。它不强制所有进程的网络连接。
2. **修复云端 Codex 对话无法连接**对符合条件的新进程设置 `HTTPS_PROXY` 和 `NODE_USE_ENV_PROXY=1`。仅支持单个无凭据的 HTTP 或 HTTPS 代理。已有的 `NO_PROXY` 仍生效。设置非空绕过列表或有冲突的代理参数时，启动器保留原环境。
3. **应用于 Codex 环境变量**在保存时更新 Codex 的 `.env`。关闭后只停止更新，已写入的值仍在。切换代理后要核对旧值。插件可以过滤继承的环境变量。
4. **按应用 ID 启动**保留普通启动参数。该入口不能单独传入云端代理环境。需要代理且没有其他转发路径时，云端对话可能加载失败。**直接启动 ChatGPT.exe** 可以传入环境变量，但可能缺少 Skydive 需要的程序包身份。

## 如何核对

在代理软件的连接页查看入口、目标和最终出口。依次打开聊天、文件、云端对话、Skydive 和 Meetings。用新请求测试，必要时保存工作后重开相应组件。

- 连接进入代理端口后，还可能被规则分配到 `DIRECT`。只看端口或进程名不够。
- 开启 TUN 后，应用看起来仍可能在连接外网地址。要核对隧道路由和代理内核的对应记录。
- 若代理软件完全看不到某条连接，先核对进程、时间和本地端口。短连接可能在刷新前就已结束。

[Electron 代理参数](https://www.electronjs.org/docs/latest/api/command-line-switches#--proxy-serveraddressport) 和 [Node.js 环境代理](https://nodejs.org/learn/http/enterprise-network-configuration) 分别说明两类请求的设置。[Codex 托管配置](https://learn.chatgpt.com/docs/enterprise/managed-configuration) 说明原生运行时的系统代理支持范围。[OpenAI 网络建议](https://help.openai.com/en/articles/9247338-network-recommendations-for-chatgpt-errors-on-web-and-apps) 另列实时连接和语音要求。
