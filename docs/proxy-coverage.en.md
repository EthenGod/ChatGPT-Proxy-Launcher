[简体中文](proxy-coverage.md) | [English](proxy-coverage.en.md) | [日本語](proxy-coverage.ja.md)

# Which connections use the proxy?

**If your network requires a proxy, the main ChatGPT window can work while Skydive and Meetings still fail to connect.** The launcher passes proxy arguments to ChatGPT and can configure some Codex connections. Separate applications can choose their own routes.

| Goal | What to do |
| --- | --- |
| Use a proxy for chat, files and cloud Codex | Follow [Quick start](../README.en.md#quick-start). For HTTP or HTTPS proxies, leave the cloud conversation fix on. Quit ChatGPT completely and reopen it from the launcher. |
| Skydive opens but keeps loading, or Meetings times out | Route these applications separately. In testing, their HTTPS requests received responses after TUN was enabled and the components were reopened. |
| Leave TUN and the Windows proxy off | Use per-application forwarding. Setup builds with [ChatRoute](chatroute.md) can route some Skydive and Meetings connections to a local SOCKS5 proxy. This requires WinDivert 2.2 to be running and administrator approval. For Mihomo, see the fixed destination option below. |
| Use voice or real-time media | Test UDP and a call separately. Text loading, an available proxy port or advertised UDP support cannot establish that media works. |

## Coverage by component

Testing covered Windows x64, launcher 1.3.0, desktop package 26.1215.5372.0 and Meetings plugin 0.8.106. Client updates, rules and the chosen outbound route can change the results.

- **Launcher only** means the proxy client is running with both Windows proxy and TUN disabled. The shortcut uses an HTTP proxy. The two Codex options were not tested independently.
- **Windows proxy only** assumes a manual proxy in Windows Settings, with no extra proxy arguments or environment variables. This column describes implementation and documentation. The actual system proxy was left unchanged.
- **TUN on** keeps the same launch arguments. Some connections still use the explicit proxy port. A TUN observation requires a matching tunnel entry in the proxy engine.
- **Observed** refers to sampled connections only. A response does not establish that sign-in, a conversation or a call completed. **Untested** means evidence is insufficient.

| Component | Launcher only | Windows proxy only | TUN on |
| --- | --- | --- | --- |
| ChatGPT pages and HTTPS | Observed via proxy | Chromium can use Windows settings | Observed via the original proxy |
| Images, files and page assets | Observed via proxy | Can follow Windows settings in Chromium | Some assets observed via the original proxy |
| Live updates and WebSockets | Related services observed via proxy | Can use Windows settings if the proxy supports WebSockets | Observed via the original proxy |
| Node connections for cloud Codex conversations | Observed via proxy with the cloud fix | Windows settings alone are insufficient to guarantee coverage | Observed via the original proxy |
| `codex.exe` service and cloud environment connections | Observed via proxy, subject to runtime settings and `.env` | Supported versions can use the Windows proxy when configured | Observed via the original proxy |
| Skydive HTTPS | Direct connections timed out | Native client support untested | Observed responses via TUN |
| `ChatGPT Meetings.exe` service requests | Some direct connections timed out | Native client support untested | Observed responses via TUN |
| Meetings Python helper | Direct connections observed | Can read Windows HTTP proxy settings under certain conditions | Observed via TUN, response unconfirmed |
| Other plugins, CLI tools and scripts | Each chooses its own settings | Depends on the network library | Depends on routes and exclusions, untested individually |
| Voice, screen sharing, WebRTC and QUIC | Proxy arguments do not guarantee UDP coverage | HTTP proxies do not guarantee UDP coverage | Requires suitable routing and outbound support. Actual media untested |
| DNS and IPv6 | Names can resolve locally or at the proxy. IPv6 untested | Depends on client and resolver | Verify DNS and IPv6 routes separately |
| External sign-in browser and links | Browser settings apply | Depends on the browser | Depends on browser and routing, untested |
| Companion programs and registered extensions | The launcher does not pass them the custom environment it builds for ChatGPT | Depends on each program | Depends on routing, untested |
| `setup.ps1` downloads for setup and WebView2 | PowerShell uses its own settings before deployment | Depends on PowerShell version and policy | Depends on routing, untested |
| Launcher, port detection, error details, logs and offline checks | Local operations require no connection to the chat service | No setting needed | No setting needed |

**Checking companion sources in Setup** uses the existing `HTTPS_PROXY` of the Setup process when it points to a local HTTP proxy without credentials and `NO_PROXY` is empty. Only `127.0.0.1` or `[::1]` with a port qualifies. Otherwise WinHTTP defaults apply. A failed proxy request does not switch to a direct connection. The launcher proxy field does not control this check.

### What the tests showed

- The main window and Codex received data through the proxy, including connections to `ws.chatgpt.com`, `files.openai.com` and `codex-cloud-backend.chatgpt.com`. Skydive timed out connecting directly to `chatgpt.com` and `ab.chatgpt.com`. Both destinations responded after Skydive reopened with TUN on.
- In an isolated test, the Meetings Python connection pool reached the public ChatGPT website through the proxy when `HTTPS_PROXY` pointed to an `http://` address. With only `ALL_PROXY` set, it connected directly. The plugin filters these variables when starting the native app.
- In a separate test with per-app forwarding, Skydive loaded. Meetings showed the calendar connection status but could not create notes. The launcher does not include this forwarding feature. See the [test details in Chinese](launcher-review.md#不开-tun-的分项验证).
- With TUN and the Windows proxy off, a test client reached the ChatGPT website through either an explicit HTTP or SOCKS5 proxy. SOCKS5 accepted UDP forwarding, but the STUN and DNS probes received no replies. The cause is unknown.

## What if forwarding by application still fails?

Tools such as ProxiFyre can pass a locally resolved IP address to the proxy. In a test, handing the proxy a domain name produced a response, but using the locally resolved IP failed. Even if a rule matches, check name resolution and return traffic. ProxiFyre DNS forwarding affects other programs. See the [test results and limitations in Chinese](launcher-review.md#proxifyre-按程序转发评估). The launcher does not install or enable this tool.

## Passing proxy settings to local MCP servers

Starting with 1.3.1, the setup tool can pass proxy variables to local MCP servers. You can opt in to Meetings Python requests separately. An isolated test reached a public page through the proxy with both a local Node server and the original Python connection pool. Signed-in meeting lists and native features still need separate checks.

Enabling Meetings gives a user entry precedence over the plugin and may affect the sidebar. Check the path after plugin updates. See [setup and restore instructions in Chinese](automation-usage.md#本地-mcp-代理).

## What can be forwarded without a driver?

If you already use Mihomo, it can listen on a separate local address for each destination and reach the original domain through a proxy. This [fixed port forwarding](https://wiki.metacubex.one/en/config/inbound/listeners/tunnel/) requires no TUN, Windows proxy or additional background program. The launcher does not configure it automatically.

In two isolated tests, direct connections to `chatgpt.com` and `ab.chatgpt.com` timed out or were reset. Changing only how the test client resolved these names to point at the local listeners allowed TLS checks to pass in both runs. The responses were HTTP 200 and 403 respectively. The latter request was denied. Loading Skydive content and using Meetings this way remain untested.

**Both apps must use the mapped addresses.** Editing the Windows `hosts` file affects other programs that use the same mappings. Leaving them in place when the proxy stops can break connectivity. Direct IP connections, other resolvers, new domains and real-time media may bypass this route. See the [configuration example and rollback steps in Chinese](launcher-review.md#固定域名转发).

## What the settings do

1. **Proxy** passes `--proxy-server` to ChatGPT. Chromium can use it for HTTP, HTTPS and WebSockets. Bypass rules exclude selected destinations. Other processes can open their own connections.
2. **Fix connection issues in cloud Codex conversations** sets `HTTPS_PROXY` and `NODE_USE_ENV_PROXY=1` for eligible new processes. It requires a single HTTP or HTTPS proxy without credentials. Existing `NO_PROXY` rules still apply. A nonempty bypass list or conflicting proxy switches leave the inherited environment intact.
3. **Apply to Codex environment variables** updates the Codex `.env` file on save. Turning it off stops updates and leaves existing entries in place. Check for stale values after switching proxies. Plugins can filter inherited variables.
4. **Use the app ID** preserves regular arguments. The launcher cannot pass a separate cloud proxy environment through this entry. Cloud conversations may fail if they need a proxy and no other route is available. **Run ChatGPT.exe directly** can pass the environment but may lose the package identity Skydive needs.

## How to check

Inspect the inbound connection, destination and final outbound route in your proxy client. Try chat, files, cloud conversations, Skydive and Meetings separately. Trigger fresh requests. Save work before reopening any component.

- A proxy rule can send a connection to `DIRECT` even if the app used the proxy port. A port or process name alone cannot establish the route.
- With TUN on, the application can still appear to connect to a remote address. Check both the tunnel route and the matching entry in the proxy engine.
- If a connection is missing, compare process, time and local port. Short connections can disappear between refreshes.

[Electron proxy switches](https://www.electronjs.org/docs/latest/api/command-line-switches#--proxy-serveraddressport) and [Node.js environment proxies](https://nodejs.org/learn/http/enterprise-network-configuration) cover different clients. [Managed configuration](https://learn.chatgpt.com/docs/enterprise/managed-configuration) explains system proxy support in the Codex runtime. [OpenAI network recommendations](https://help.openai.com/en/articles/9247338-network-recommendations-for-chatgpt-errors-on-web-and-apps) cover real-time connections and voice.
