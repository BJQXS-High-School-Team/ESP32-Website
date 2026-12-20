# 捕获与改写代理、多出口路由：原生移植记录

核对日期：2026-12-19（Asia/Shanghai）。本记录对应 `D:/Github/ESP32-Website-ESP-IDF-refactor`；旧项目 `D:/Github/ESP32-Website` 的捕获、改写和路由源码作为移植参考。

**状态边界：**本机固件编译和主机回归已通过，尚未烧录，也没有在 S3/C5 实板上验证无线抓包、DNS、Temporary TLS Portal 或双出口数据面。下面描述的是当前代码的接线与限制，不是实板验收结论。

## 恢复范围

| 能力 | 原生实现与入口 |
|---|---|
| DNS 劫持与转发 | `CaptureDns` 监听 UDP 53；仅对 `www.iflytek.com` 的 A 查询返回 `192.168.4.1`，其他名字转发给 C5 学到的 DNS，失败回退 `223.5.5.5` |
| TLS ClientHello 嗅探 | `TlsSniffer` 解析 SNI、TLS 版本、首个密码套件、ALPN 和 JA3；事件写 `CaptureLog`，在 `/api/log` 与 `/api/monitor` 可见 |
| 请求抓包 | 明文 80 的公开代理入口和 TLS 门户内的 HTTP 请求写 `CAP_HTTP` 事件，带解密标记；中继事件标记 relayed |
| 网页改写/缓存 | `WebProxy` + `ProxyCache` + `Prefetch`：HTML/CSS 引用改写、内联资源、正文提取、PSRAM 缓存和后台预取 |
| 域名级多出口策略 | `RoutePolicy` 保存最多 8 条 host 后缀规则；`c5` 为默认，`default` 显式选择 S3 STA |
| 第二真实出口 | S3 自身 Wi-Fi STA（AP+STA 共存）；配置、连接状态和凭据管理独立于 C5 上行 |

旧项目的 Arduino 网络客户端由 `NetCompat.h`、`native_radio.cpp` 和 `NativeText.h` 适配到 lwIP/esp_tls；旧捕获与代理实现并非只提供空路由。

## 入口和公开面

- 本地门户：普通用户登录后可用 `/web`、`/web/r?u=`、`/web/` 和改写代理路径；公开网页读写仍走原生异步 CAPTURE worker，原 `/api/c5/fetch` 阅读服务保留。
- 被劫持的公开面：只接受 `Host: www.iflytek.com`（可带 `:80` 或 `:443`），不进入本地账户、文件、Agent 或管理 API。`CapturePortal::route` 只提供：
  - `GET /`、`GET /web`、`GET /web/`、`GET /web/r?u=`：落地页或规范化重定向；
  - `GET /ca.crt`：内嵌 TLS 门户 CA；
  - `WebProxy::matches` 命中的改写、原始、正文、绕过缓存路径；
  - 其余 404；非 GET/POST 405。TLS 门户的 `answer` 只调用这个公开入口。
- `TlsSniffer` 把非 `iflytek.com` 的 SNI 交给 `RelayGateway` 原样转发；`www.iflytek.com` 由内嵌证书的 `TlsPortal` 终止后进入公开面。443 上的明文请求不转发。DoT 853 只做嗅探/中继，不冒充 DoT 服务。
- 公开面不能被浏览器用来访问 `192.168.4.1` 的管理 API：Host 为 `www.iflytek.com` 时直接走捕获路由，不调用 `PortalRoutes::resolve`。

## DHCP DNS 与 443 端口的状态机

1. HTTP 服务在 80 上始终启动。若 NVS `portal_tls` 存有离线 provision 的证书和私钥，原生 HTTPS 服务另外占用 443；否则原生 HTTPS 不启动。
2. 捕获服务启动成功且 DNS 监听可用时，`ap_router` 通过 DHCP 通告自己的地址 `192.168.4.1` 为 DNS，客户端查询才到 `CaptureDns`。DNS 或 TLS 任务创建失败，或日志不可用，会撤销通告、恢复公共 DNS。
3. **没有任何原生 `portal_tls` 凭据时**：旧 `TlsPortal` 绑定 443，`TlsSniffer` 可嗅探并终止 `www.iflytek.com`，HTTP/HTTPS 代理路径都可用。
4. **已 provision 原生 HTTPS 时**：HTTP 公开代理仍在 80 工作，但 443 由原生 `httpd_ssl` 独占。为不降级管理服务，捕获服务不启动旧 TLS Portal，也不启用 443 TLS 嗅探；DoT 853 仍会独立尝试绑定。对被劫持 Host 的 HTTPS 请求不由原生管理服务处理，因为其 Host 白名单不包含第三方域名。客户端如果直连 `192.168.4.1` 的原生 HTTPS 不受影响。

因此不能把“恢复 HTTPS 捕获”说成两种 provision 状态下都可用。需要 HTTPS 捕获时，测试板只能处在第 3 种状态；需要原生管理 HTTPS 时，使用第 4 种状态。切换 NVS 凭据后要重启捕获/固件。DNS 劫持本身仍只影响 `www.iflytek.com`。

## 多出口路由

- AP 客户端上网继续走 `AP → S3 NAPT → SDIO → C5 NAPT → C5 STA`。C5 仍是 AP NAPT、DNS 转发和默认路由的数据面；S3 STA 只是板上应用主动出站的可选第二出口，不接管 AP 客户端的 NAT 转发。
- `C5Netif::refreshRoute` 保持 C5 为 lwIP 默认路由；S3 STA 拿到地址或断开时 `claimDefaultRoute` 再把默认路由归还 C5。STA 出站不依赖抢默认路由：普通 TCP socket 先 `SO_BINDTODEVICE("st")` 再绑定 STA 源地址；C5 socket 绑定 `"c5"` 与 C5 源地址；HTTPS 通过 `esp_tls_cfg_t.if_name` 固定接口。
- `RoutePolicy::egressFor` 先按最长后缀、标签边界选规则。命中 `default` 而 S3 STA 未就绪时回退 C5，并报告 `fell_back`。`default` 是第二出口的旧名字，不是“跟随当前默认路由”。
- S3 STA 凭据保存在 NVS `sta_egress`（明文，设备本地）；规则保存在 NVS `capture_route/rules`。写入失败回滚内存表。
- C5 DNS 仍由 C5 上行学习；C5 完全离线时，即使 S3 STA 已连接，主机名解析通常也不可用，此时只能以 IPv4 字面量验证 STA 数据面。此次没有实现按 STA 独立 DNS 解析，也没有实现按来源的动态 NAT 多出口。

## Web 改写与缓存

- 入口沿用旧路径语义：`/https://host/path` 等同改写页面，`/text/` 为正文，`/raw/` 为原始字节，`/fresh/` 跳过缓存查询；`/web/r?u=` 先规范化到对应代理路径。代理不获取自身地址（AP、C5、S3 STA、回环）。
- 缓存位于 PSRAM 优先分配区，条目/上限见 `Config.h` 的 `WEB_PROXY_*`；`ProxyCache` 的查、存、固定和替换加互斥。`WebProxy::handle` 与后台预取串行占用改写/预取状态，响应拥有独立字节缓冲（`Response::ownedRaw`），不再把共享静态 staging 指针交给异步发送。
- 原生 HTTPS 作为代理上游时，旧 `WebProxy` 的 `WiFiClientSecure::setInsecure()` 仅在构建明确启用 `CONFIG_ESP_TLS_INSECURE` 与 `CONFIG_ESP_TLS_SKIP_SERVER_CERT_VERIFY` 时可行，且仍发送 SNI。它不用于本机 HTTPS 服务端，也不用于 AI/云客户端；这些客户端保留证书和主机名校验。该选择恢复了旧项目代理的可用性，但访问带敏感凭据的 HTTPS 目标时不应依赖这条实验代理路径。
- 旧固件已内置的 TLS 门户证书/私钥来自 `PortalCerts.h`，CA、有效期与目标名与本项目旧板相同；私钥随镜像分发，只适合作为隔离热点上的实验门户，不应被视为可信公共 CA。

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

- 最终 `./build.ps1 s3`：成功生成 `website_s3_native.bin`，3,992,224 字节（`0x3ceaa0`），最小 app 分区 `0x400000`，余 `0x31560`（5%）近满警告；`./build.ps1 s3-ab`：成功生成 `website_s3_ab.bin`，4,002,048 字节（`0x3d1100`），余 `0x2ef00`（5%）。两者均通过更新后的 `tools/check_radio.py`：S3 必须为 `WIFI_MODE_APSTA`，保留 AP、NAPT、C5 主路径，并实际链接捕获/代理/双出口及接口绑定代码；C5 的目标策略未放宽。屏幕不是内存余量结论。
- `python tests/host/run_tests.py` 全量 40/40 组通过；新增/改写的纯主机用例覆盖路由后缀、优先级、8 条上限、持久化行格式、标签边界、归一化删除以及 DNS 通告状态机。它们不执行真实无线、esp_tls 或代理 socket。
- 实板待验：DNS 查询劫持及非目标转发、DHCP 下发新 DNS、Http80 改写页面/二进制/正文/缓存、TLS 443 门户与 CA、非目标 SNI 中继、DoT 日志、STA 第二出口连通与 C5 回退、并发下 PSRAM/内部堆和任务栈、portal_tls 两种状态的切换。
- 当前未进行 24 小时稳定性、A/B 镜像重构建后的实测、或第三方站点全量兼容性验收；不能把主机回归当成实板交付完成。
