# 捕获与改写代理、多出口路由：原生移植记录

核对日期：2026-12-21（Asia/Shanghai）。本记录对应 `D:/Github/ESP32-Website-ESP-IDF-refactor`；旧项目 `D:/Github/ESP32-Website` 的捕获、改写、门户和路由源码作为移植参考。2026-12-21 又加入了同源网页网关、Cookie 罐、媒体流式和可选域名白名单，见 [网关与域名白名单](gateway-domain-whitelist.md)；下面的 12-19/20 数字是历史验证，最新构建与测试以该页为准。

**状态边界：**最新门户别名修正已通过本机固件编译和主机回归，本文的无线抓包、DNS、TLS 门户与双出口仍按实板验收清单逐项验证，不以主机结果代替。下面描述的是当前代码的接线与限制。

## 恢复范围

| 能力 | 原生实现与入口 |
|---|---|
| DNS 劫持与转发 | `CaptureDns` 监听 UDP 53；默认仅对 `www.iflytek.com` 的 A 查询返回 `192.168.4.1`。管理员也可开启 `DomainPolicy`，此时命中白名单且非 quiet 的名字同样返回 AP 地址；其他名字转发给 C5 学到的 DNS，失败回退 `223.5.5.5` |
| TLS ClientHello 嗅探 | `TlsSniffer` 解析 SNI、TLS 版本、首个密码套件、ALPN 和 JA3；事件写 `CaptureLog`，在 `/api/log` 与 `/api/monitor` 可见 |
| 请求抓包 | 明文 80 的门户请求和 TLS 门户内的 HTTP 请求写 `CAP_HTTP` 事件，带解密标记；中继事件标记 relayed |
| 网页改写/缓存 | `WebProxy` + `ProxyCache` + `Prefetch`：HTML/CSS 引用改写、内联资源、正文提取、PSRAM 缓存和后台预取；网页代理的上游连接显式固定 C5 SDIO |
| 域名级多出口策略 | `RoutePolicy` 保存最多 8 条 host 后缀规则；`c5` 为默认，`default` 显式选择 S3 STA。该策略供其他通用客户端和诊断使用，不改变已固定 C5 的网页代理 |
| 第二真实出口 | S3 自身 Wi-Fi STA（AP+STA 共存）；配置、连接状态和凭据管理独立于 C5 上行 |

旧项目的 Arduino 网络客户端由 `NetCompat.h`、`native_radio.cpp` 和 `NativeText.h` 适配到 lwIP/esp_tls；旧捕获与代理实现并非只提供空路由。

## 主机名、路径和鉴权（2026-12-20 修正）

- `PortalHost::classify` 把 `www.iflytek.com`（忽略大小写与尾点，可带当前传输的默认端口）归为 **Alias**；把当前到达地址、AP `/24` 内的 `192.168.4.1`–`192.168.4.254`，以及 C5 LAN 到达本 socket 的租约地址归为 **Local**。其他主机名、显式非默认端口、`.0`/`.255`、带路径或用户信息的 Host 都拒绝。`PortalHost::sameOrigin` 对写请求校验 scheme、Host 与非默认端口，不接受 `path`、`userinfo` 或 `null`。
- `main.cpp` 不再为别名建立未鉴权的代理专属入口，也不再在主机鉴别后跳过账户策略。Alias 和 Local 进入同一套 `storageReady`、Cookie/会话、Origin、guest/member/admin 与 `PortalRoutes::resolve` 流程；异步处理也始终检查登录身份。因而 `www.iflytek.com/` 登录后是 `DesktopPage`，不是 WebProxy 输入页；`/login`、`/chat`、`/monitor`、`/ai`、`/api/*` 等同一路径由同一个原生处理器响应，不按 Host 改写路径。
- 别名不是额外权限：未登录访问非 guest 路径跳转 `/login`，越权 API 的 401/403、管理 API 的角色要求、CSRF Origin 检查和 Secure Cookie 规则均与本地 Host 相同。`/ca.crt` 在 guest 清单内；本地下载优先返回 NVS provision 的原生证书，没有时回退内嵌实验 CA。
- `/web`、`/web/`、`/web/r?u=` 和 `WebProxy::matches` 路径仍是显式代理入口：登录后由有界 CAPTURE worker 调 `CapturePortal::localRoute`；`/web` 现已改为同源网关的输入页，并增加 `/__ifly/web?u=`、路径式 `/__ifly/web/<encoded>`、`/__ifly/go` 和 `/web/gateway` 作为网关导航。继续复用改写、正文、原始字节、缓存和预取；`/api/c5/fetch` 的已鉴权阅读服务保留。旧公开 `CapturePortal::route` 与“只允许 iflytek 代理落地页”的规则已删除。
- `TlsSniffer` 在默认白名单关闭时把非目标 SNI 交给 `RelayGateway` 原样转发；白名单开启后只放行列名 SNI、拒绝未列名（见网关页的 443/原生 HTTPS 占用边界）。无原生 `portal_tls` 凭据时，`www.iflytek.com` 由内嵌证书的 `TlsPortal` 终止。`TlsPortal::answer` 执行同一套主机、Cookie/会话、Origin、guest/member/admin 与角色检查，再按路径交给 `CapturePortal::localRoute`（网关、显式代理）或 `PortalRoutes::resolve`。在网关所限长度内，普通页面、Cookie、POST、改写及媒体流可用；它仍是旧同步 TLS 服务：请求体上限 8 KiB（超限明确返回 413），不提供原生异步 worker 的 AI/Agent SSE/模型流、流式 OTA 等长连接。443 上的明文请求不转发，DoT 853 只做嗅探/中继。

## DHCP DNS 与 443 端口的状态机

1. HTTP 服务在 80 上始终启动。若 NVS `portal_tls` 存有离线 provision 的证书和私钥，原生 HTTPS 服务另外占用 443；否则原生 HTTPS 不启动。
2. 捕获服务启动成功且 DNS 监听可用时，`ap_router` 通过 DHCP 通告自己的地址 `192.168.4.1` 为 DNS，客户端查询才到 `CaptureDns`。DNS 或 TLS 任务创建失败，或日志不可用，会撤销通告、恢复公共 DNS。
3. **没有任何原生 `portal_tls` 凭据时**：旧 `TlsPortal` 绑定 443，`TlsSniffer` 可嗅探并终止 `www.iflytek.com`，HTTP/HTTPS 代理路径都可用。
4. **已 provision 原生 HTTPS 时**：443 由原生 `httpd_ssl` 独占，旧 TLS Portal 不启动，443 TLS 嗅探不启用，DoT 853 仍独立尝试绑定。`main` 的原生 HTTPS listener 现在接受 Alias 与 Local，并进入同一鉴权门户；前提是客户端信任该 NVS 证书且 TLS 握手成功。HTTP 80 的别名门户与显式 `/web` 代理仍可用；原生 `httpd.ctrl_port` 监听是内部控制面，不是额外网页端口。

两种状态的路由语义一致，但传输栈不同：第 3 种状态由内嵌证书的旧 TLS 门户提供普通同步页面/API；第 4 种状态由原生 HTTP 服务器处理完整门户和异步能力，旧 TLS 嗅探停用。切换 NVS 凭据后要重启捕获/固件。DNS 劫持本身仍只影响 `www.iflytek.com`。

## 多出口路由

- AP 客户端上网继续走 `AP → S3 NAPT → SDIO → C5 NAPT → C5 STA`。C5 仍是 AP NAPT、DNS 转发和默认路由的数据面；S3 STA 只是板上应用主动出站的可选第二出口，不接管 AP 客户端的 NAT 转发。
- `C5Netif::refreshRoute` 保持 C5 为 lwIP 默认路由；S3 STA 拿到地址或断开时 `claimDefaultRoute` 再把默认路由归还 C5。STA/C5 出站不依赖抢默认路由：普通 TCP socket 先 `SO_BINDTODEVICE` 再绑定对应源地址，HTTPS 通过 `esp_tls_cfg_t.if_name` 固定接口。绑定名必须包含 lwIP 的数字后缀，例如 C5 自定义 netif 的 `c5N`（由其 `netif->num` 生成）或 Wi-Fi STA 的 `st0`/`st1`；仅两字符前缀会让 `netif_find()` 返回空并以 `ENODEV` 拒绝绑定。STA 名由 `esp_netif_get_netif_impl_name` 读取，C5 名由 `C5Netif::deviceName` 格式化；失败时连接直接失败，不退回默认路由。
- `RoutePolicy::egressFor` 先按最长后缀、标签边界选规则。命中 `default` 而 S3 STA 未就绪时回退 C5，并报告 `fell_back`。`default` 是第二出口的旧名字，不是“跟随当前默认路由”。
- **网页代理例外（2026-12-21 修复）：**`WebProxy` 的 buffered/预取连接和流式媒体连接调用 `connectPinned(..., RouteEgress::C5)`；普通 TCP 在 socket 层绑定 C5 netif 与 C5 源地址，TLS 用 C5 的真实接口名作为 `esp_tls_cfg_t.if_name`。该路径不查 `RouteTable`、不回退 S3 STA；即使存在 `default` 规则且 STA 在线也一样。代理上游失败不会自动改走 STA。
- S3 STA 凭据保存在 NVS `sta_egress`（明文，设备本地）；规则保存在 NVS `capture_route/rules`。写入失败回滚内存表。
- C5 DNS 仍由 C5 上行学习；C5 完全离线时，即使 S3 STA 已连接，主机名解析通常也不可用，此时只能以 IPv4 字面量验证 STA 数据面。此次没有实现按 STA 独立 DNS 解析，也没有实现按来源的动态 NAT 多出口。

## Web 改写与缓存

- 入口沿用旧路径语义：`/https://host/path` 等同改写页面，`/text/` 为正文，`/raw/` 为原始字节，`/fresh/` 跳过缓存查询；`/web/r?u=` 先规范化到对应代理路径。代理不获取自身地址（AP、C5、S3 STA、回环）。
- 缓存位于 PSRAM 优先分配区，条目/上限见 `Config.h` 的 `WEB_PROXY_*`；`ProxyCache` 的查、存、固定和替换加互斥。`WebProxy::handle` 与后台预取串行占用改写/预取状态，响应拥有独立字节缓冲（`Response::ownedRaw`），不再把共享静态 staging 指针交给异步发送。
- 原生 HTTPS 作为代理上游时，旧 `WebProxy` 的 `WiFiClientSecure::setInsecure()` 仅在构建明确启用 `CONFIG_ESP_TLS_INSECURE` 与 `CONFIG_ESP_TLS_SKIP_SERVER_CERT_VERIFY` 时可行，且仍发送 SNI。它不用于本机 HTTPS 服务端，也不用于 AI/云客户端；这些客户端保留证书和主机名校验。该选择恢复了旧项目代理的可用性，但访问带敏感凭据的 HTTPS 目标时不应依赖这条实验代理路径。
- 旧固件已内置的 TLS 门户证书/私钥来自 `PortalCerts.h`，CA、有效期与目标名与本项目旧板相同；私钥随镜像分发，只适合作为隔离热点上的实验门户，不应被视为可信公共 CA。
- 网页代理仍保留旧实现的 TLS 上游“不校验证书”实验边界；出口修复只改变网络接口选择，不提高对中间人的安全性，也不把 `Authorization` 或服务器 Cookie 罐变成可信登录保护。

## 管理 API 与页面

以下均为本地管理面（需要管理员会话，位于 `device_routes.cpp`，受 `main.cpp` 的统一鉴权保护）：

| 方法与路径 | 作用 |
|---|---|
| `GET /api/net/routes` | 顶层返回 C5/STA 就绪状态、规则条目、S3 STA 状态 |
| `POST`/`PUT` `/api/net/routes` | 参数 `host`、`egress=c5|default`；保存或更新并持久化 |
| `DELETE /api/net/routes` | 参数 `host`（`egress` 为空或 `clear` 也可）；删除规则 |
| `GET /api/net/sta` | 返回 S3 STA 的配置/连接状态与 IP，不返回密码 |
| `POST`/`PUT` `/api/net/sta` | 表单 `ssid`、`password`（开放网络留空）；保存后异步重连，返回 202 |
| `DELETE /api/net/sta` 或 `POST` `action=forget` | 忘记 STA 凭据，不影响 C5 |
| `GET`/`POST` `/api/net/probe` | `url` 只支持 `http://IPv4[:port]/path`，`egress=auto|c5|default`，`bytes` 上限 4096；`full=1` 读正文，否则只取状态行；返回实际 used/源地址/状态/首行/字节/耗时 |
| `GET /api/net/route` | 旧路由兼容响应，含 mode/egress/wifi 与 `routes` 完整状态 |
| `GET /api/mode` | 返回 `mode=ap`、`egress=c5` 与 C5 wifi 状态；兼容原前端 |

“设置 → 网络”页新增多出口与路由策略卡，支持规则增删和 STA 配置；`/api/status` 的 `radio_mode` 为 `ap+sta`、`sta_enabled=true`，并带 `s3sta` 子对象；`sta` 仍表示 C5 上行 Wi-Fi 状态以兼容既有界面。捕获统计继续显示在监控/诊断页，`CaptureLog` 满后按原有容量复用。

## 本机验证与待验收

- 门户别名修正后的 `check.ps1`（factory）成功：`website_s3_native.bin` 为 3,999,792 字节（`0x3d0830`），最小 app 分区 `0x400000`，余 `0x2f7d0`（5%）近满警告。此前捕获/多出口增补的 factory 与 A/B 构建均通过；A/B 镜像为 4,002,048 字节（`0x3d1100`）。`tools/check_radio.py` 要求 S3 为 `WIFI_MODE_APSTA`，保留 AP、NAPT、C5 主路径，并实际链接捕获/代理/双出口及接口绑定代码；C5 的目标策略未放宽。屏幕不是内存余量结论。
- `python tests/host/run_tests.py` 全量 **41/41 组**通过；新增 `portal_host` 覆盖别名/本地 Host、默认与非默认端口、伪造后缀和 Origin 跨 scheme/端口/路径拒绝。`--sanitize portal_host route_policy parse ap_router` **4/4 组**通过。纯主机用例不执行真实无线、esp_tls 或代理 socket。
- 实板待验：DNS 查询劫持及非目标转发、DHCP 下发新 DNS、Http80 改写页面/二进制/正文/缓存、TLS 443 门户与 CA、非目标 SNI 中继、DoT 日志、STA 第二出口连通与 C5 回退、并发下 PSRAM/内部堆和任务栈、portal_tls 两种状态的切换。
- **2026-12-21 网页代理固定 C5 的复核：**factory `website_s3_native.bin` 4,048,896 字节（`0x3dc800`）、A/B `website_s3_ab.bin` 4,056,496 字节（`0x3de5b0`）均重建成功，`check_radio.py` 两目录 PASS；全量主机 **43/43**（`host-egress-tests.log`）、`--sanitize route_policy` **1/1**（`host-egress-sanitize.log`）。改变的是 ESP-IDF `native_radio`/`C5Netif`/`sta_egress` 与 WebProxy 接线，主机套件不执行真实 lwIP socket，也不读取无线抓包；仍需实板确认。
- 当前未进行 24 小时稳定性、A/B 镜像重构建后的实测、或第三方站点全量兼容性验收；不能把主机回归当成实板交付完成。
