# 同源网页网关与可选域名白名单（2026-12-21）

**验证边界：**本页记录已编译、已通过主机测试的实现。2026-12-21 修正网页代理出口：`WebProxy` 在 buffered、预取与流式路径都显式固定到 C5 SDIO，不再跟随多出口规则改走 S3 STA。COM12 已实际烧录扩分区后的 factory 布局和新版 C5 协处理器；真实 HTTP 请求已在板上验证。2026-12-22 又修复百度首页脚本循环、GET 搜索字段和网易页面 `location.replace` 跳出网关，并为网关并发和外置 CAPTURE 栈补上有界资源处理；实板回归结果和仍有限制见下文。A/B 布局未在实板验证，视频拖动和出口实网路径仍待专项测试。

## 1. 入口与语义

- `http://www.iflytek.com/`、`http://192.168.4.1/` 和同一 AP `/24` 的到达地址仍是同一个鉴权门户；`/` 始终是桌面，不是代理输入页。会话、角色、Origin、路径和异步 worker 没有新增免登录旁路。
- 桌面的“网页访问”入口进入既有的 `/web` 页面；它现在是**同源网关**的输入页，含网址输入框和快捷站点。网关地址为 `/__ifly/web?u=<编码后的完整 URL>`；`/web/gateway?...` 和 `/__ifly/go?...` 也接受。页面内的表单导航使用 `/__ifly/web/...` 把目标编码在路径中；普通链接、资源、运行时导航和 `?u=` 也可用。浏览器追加的 GET 字段不能再被误当成网关的 `u` 控制参数，服务端会把它们合并到上游 URL 的查询串。三者都需登录。
- 旧显式代理入口继续保留：`/https://host/path`、`/text/...`、`/raw/...`、`/fresh/...`、`/web/r?u=...` 和 `/api/c5/fetch`。网关与这些入口共用 `WebProxy` 上游抓取、PSRAM 缓存和流式实现；**网页代理固定走 C5 SDIO**。网关文档不再主动排入后台预取（浏览器自己会并发拉取脚本、图片和媒体，额外投机抓取只会争抢内部堆和 TLS 资源）；旧显式代理保留预取。C5 离线时直接失败，不会回退到 S3 STA；`/api/net/routes` 的规则仍用于其他通用客户端和诊断，不改变网页代理出口。根路径没有被改为代理。
- `www.iflytek.com` 的别名规则、`PortalHost::sameOrigin` 写请求检查和 `CapturePortal::localRoute` 的登录门槛未回退。`/__ifly/web`、`/__ifly/go` 和 `/web/gateway` 已加入 member 路径清单，guest 仍只能访问登录/初始化等原有路径。

## 2. 第一版：HTML/CSS 改写与同源导航

`src/WebProxy.cpp` 的网关模式仍由服务器抓取上游，再输出经过改写的 HTML。页面不会被浏览器直接导航到原站：

| 页面元素 | 网关心智模型中的处理 |
|---|---|
| `<a>`/`<area>` 的 `href`、`<form>` 的 `action`/`formaction`、`<meta http-equiv=refresh>` | 绝对或根相对的可导航目标改写到 `/__ifly/web`；文档内的相对引用继续依托服务器插入的 `<base>` 和注入的 `window.__gwUp` |
| `img`、`script`、`link`、`iframe`/`frame`、`video`/`audio`/`source`、部分 `poster`/`data` | 改写到代理资源路径；CSS 的 `url()` 和 `srcset` 做对应改写 |
| 运行时 DOM 变化 | 一个注入的同源脚本用 `MutationObserver` 重新处理新增的链接、表单、元刷新及资源属性 |
| `fetch`、`XMLHttpRequest.open`、`navigator.sendBeacon`、`window.open` | 对能解析为上游的 URL 改写为同源代理目标；`fetch`/XHR 保留方法和 body，跨源请求经过板子而不是要求上游提供 CORS |
| `history.pushState`/`replaceState`，以及 `location.href` 赋值、`assign`、`replace` | 把上游页面导航留在网关地址空间；同文档 hash 路由只更新当前网关地址，不重新请求门户；真正的路径切换复用/创建一次同源网关 URL |

网关模式不沿用旧代理的“丢脚本、iframe、图片”瘦身规则；它保留文档结构、脚本和媒体标签，但输出缓冲有上限，文本响应超限仍可能截断。嵌入脚本的事实边界：这是**兼容层**，不是浏览器内核级透明代理。导航兼容通过隔离执行的初始化脚本和页面内事件处理实现，不修改浏览器 C++ 内核。网易云音乐等用 `location.replace(location.origin + '/#/...')` 做根 hash 路由的页面不应因此离开网关。仍不能可靠处理的情形包括 `document.cookie` 的页面内读写、Service Worker 缓存、WebSocket、SSE 长连接、WebRTC、新窗口/沙箱脚本中的导航、Worker 内的网络请求、跨源导航目标无法解析，以及要求原站可见浏览器 IP / 精确 `location.pathname` / Referer 的校验。它们可能导致页面跳出网关或功能失效；不能声称任意网站都能登录和交互。

服务器证书校验边界没有改变：AI/云客户端和本机 HTTPS 服务端保留校验；旧 `WebProxy` 的上游 `WiFiClientSecure::setInsecure()` 仍用于实验抓取，不适合承载敏感账户。网关的 Cookie 罐在该实验上游路径上也不构成对中间人的保护。

## 3. 第二版：Cookie、请求体、重定向和动态请求

- **Cookie 罐。**`include/GatewayCookies.h`/`src/GatewayCookies.cpp` 提供 48 槽、带互斥的服务器端罐。`fetchOnce` 读取上游 `Set-Cookie`，处理 `Domain`（仅自身或父域）、`Path`、`Secure`、`Max-Age`（不信任任意客户端时钟形式的过期信息）；后续 `fetchFollowing` 各跳按域名、路径和传输方式发回。条目以登录客户端 token 隔离，不把一个用户的 Cookie 发给另一个用户；门户自己的 `sid` 从不发给上游。`requestHeader` 先去掉请求目标的查询和片段再做路径匹配，避免带查询的页面丢失根路径 Cookie。
- **方法。**网关可接收 GET/POST/PUT/PATCH/DELETE，HEAD 由主 HTTP 服务和旧 TLS 门户支持。`fetchOnce` 可以为任意方法带请求体，不限于 `application/x-www-form-urlencoded`；浏览器传来的 `Content-Type`、`Accept`、`Authorization` 和条件范围头按需使用。链接的普通 POST 表单变为路径式网关地址，原始表单体原样交给上游。GET 表单由浏览器编码为查询字段，服务端把网关自身的 `u`（或路径式目标）与表单字段分开解析后合并；查询式网关 `?u=<目标>&<表单字段>` 和路径式 `/__ifly/web/<目标>?<表单字段>` 都必须成立，buffered 与流式共用这一规则。
- **重定向。**上游 3xx 由板子在服务器侧最多跟随 5 跳（网关 buffered 路径）；每一跳继续使用 Cookie 罐并固定从 C5 SDIO 出站，后续跳转为 GET。流式路径最多跟随 3 跳。浏览器因此通常只看到最终响应，未把上游临时 Location 直接暴露成同源跳转。
- **动态请求。**`fetch`/XHR 的 GET、带 body 的 POST、PUT、PATCH、DELETE 会落到同源控制器；文本、JSON、脚本、二进制响应仍受方法与大小上限约束。仅注入脚本能拦截的调用能留在网关内；`document.cookie` 不会显示服务器端罐中的上游 Cookie，因此依赖脚本读 Cookie 的登录/CSRF 流程可能失败。
- **有界资源。**原生 HTTP 网关请求体上限 256 KiB（`/api/image` 的 320 KiB 特例不属于网关）；旧同步 TLS 门户仍为 8 KiB。单次 buffered 上游抓取源码上限 320 KiB、资源/二进制上限 1 MiB；PSRAM 文本输出缓冲 192 KiB。所以大文件上传、超大页面和未命中流式条件的下载不能承诺完整。直接 `/raw/` 和普通二进制仍遵守旧代理边界。

## 4. 真正的流式媒体与 Range/206

`WebProxy::tryStream` 为能判定为媒体的请求绕开“整个响应放进 PSRAM 再发送”的旧路径，用 `StreamSink::begin/write/end` 边读边发：

1. 仅 GET/HEAD；`Range` 存在或目标路径/URL 带常见音频、视频、HLS 扩展名时考虑流式。支持的上游跳数最多 3，拒绝被拦主机和自环地址。
2. 上游明确返回 206，或 200 且 `Content-Type` 为音频/视频/`application/octet-stream`/PDF/ZIP/MPEGURL 等媒体类型，才进入流式；`text/html`、JS、JSON、XML 等仍走 buffered 改写。未知类型的二进制若不在这些媒体类型中，仍可能落入 1 MiB buffered 上限。
3. `Range` 和 `If-Range` 转给上游；返回 `206 Partial Content`、`Content-Range`、`Accept-Ranges`、`Content-Disposition`、`Content-Encoding`、媒体类型与私有缓存头。chunked 上游先在板子上解块，再向浏览器重新分块；固定长度也按块发送，不让上游的 `Content-Length` 与实际 chunked 帧冲突。
4. 原生 HTTP 适配器是 `firmware/s3/main/native_stream.cpp` 的 `GatewayChunks`，使用 `httpd_resp_send_chunk`；有 NVS `portal_tls` 时的原生 HTTPS 也走这套 worker。没有原生凭据时，旧 `TlsPortal` 的 `TlsStreamSink` 用 `mbedtls_ssl_write` 写 HTTP/1.1 chunked，不缓冲完整媒体文件。
5. 流任务沿用 CAPTURE 异步池（总并发仍为 6 的一类，CAPTURE 限 3），长时间播放会占用一个 worker；写失败或客户端断开即停止上游连接，空闲读超时约 20 秒。它不是独立无限并发媒体服务器。实板上的并发、拖动、断网、长时占用和真实吞吐没有测量，不能以本机编译代表“视频已可用”。

旧 buffered 路径的缓存隔离同时补强：`HandleGateway` 和直接代理在传入登录 token 时按 token 隔离缓存；有 `Authorization`、POST/非 GET、`/raw/` 或带 Set-Cookie 的响应不进入共享缓存。Cookie 罐和去重/生命周期由主机测试覆盖；首页和音乐站已用真实页面做浏览器验证，但完整第三方站点兼容性没有覆盖。

### 内存和多任务边界

- 原生 HTTP 保留 256 KiB 请求体上限、1 MiB 单资源上限、320 KiB 源码/192 KiB HTML 输出上限；请求目标 URI 上限从 IDF 默认 512 B 提到 1024 B，再为百度等带跟踪字段的 GET 表单留出余量提到 2048 B（`CONFIG_HTTPD_MAX_URI_LEN`，实际 HTTP 配置也随构建更新），超过仍合法拒绝，不意味着无限 URL。并发浏览器请求不会自动让每个请求拥有完整内部堆：ESP-IDF HTTP 接收行/头在内部 RAM，后台异步抓取/流式任务若显式外置栈则从 PSRAM 分配并回收，仍受异步 worker 限流约束。REQUEST URI 的固定字段属于 httpd 请求对象，放大到 2048 B 会增加少量内部内存，因此同时移除了网关文档的重复预取、将 CAPTURE 栈外置；实际并发余量仍需上板测。
- 网关保留的脚本、内联样式、CSS 反代和数据缓冲优先使用 PSRAM；这降低了连续内部 RAM 压力，但不把 TCP/TLS 协议栈或所有 ESP-IDF 全局分配都搬到 PSRAM。上游仍是实验性的 `WiFiClientSecure::setInsecure()`，所以这里的“可用”不等于可安全输入网银等敏感凭据。
- 资源不足时仍可能返回明确的 503/内存不足页，而不是把 8 MB PSRAM 当成一页的预算。判断是否泄漏需看请求结束后的 `heap_free/native_heap_min/max_alloc` 是否恢复，不能用单次首页成功替代并发与回收测试。

## 5. 可选域名白名单：DNS 与 TLS SNI

这一层与网页网关相互独立。它只由管理员在本机/别名的设置页或管理 API 打开，默认关闭，不改变“根 `/` 是桌面”和默认仅劫持 `www.iflytek.com` 的行为。

- **域名表。**`DomainPolicy` 持久化到 NVS `capture_policy`（`en`、`domains`），最多 32 条，主机名按小写、尾点和字符/标签规则规范化，按标签边界的后缀匹配；拒绝空条目、非法标签和 IP 字面量。`example.com` 匹配其子域但不匹配 `badexample.com`。页面用 `textContent` 展示。
- **DNS。**白名单开启后，`CaptureDns` 对命中白名单的非 quiet 主机名（以及固定 `www.iflytek.com`）回答 A 记录为 AP 地址 `192.168.4.1`，TTL 60；未命中仍由原有 DNS 转发器发往 C5 学到的 DNS（失败回退 `223.5.5.5`）。quiet/连通性检测名单优先，避免把所有探测流量打到板上。DHCP 仍需要成功把 AP 自己通告为 DNS；捕获服务未启动时恢复公共 DNS，不会留下失效的劫持。DoH、客户端自定义 DNS 或直接使用外部解析器不受拦截。
- **TLS。**仅当旧 `TlsSniffer`/`TlsPortal` 占有 443（即 NVS 没有 `portal_tls` 原生 HTTPS 凭据）时才可能在 443 读取 ClientHello：`www.iflytek.com` 仍由实验本地门户终止；开启白名单时，其他 SNI 必须在表内且不是 IP 字面量，才交 `RelayGateway` 端到端转发原始 TLS（读取首条记录用于决定路由/日志，不能访问其内层请求内容），不在表内直接断开。放行连接保留上游真实证书，浏览器直接与上游做 TLS；不做中间人重签，也不把这种连接放进 WebProxy 的 Cookie 罐或改写页面。
- **443 冲突的诚实边界。**一旦 provision 了原生 `portal_tls` 证书，443 由 `httpd_ssl` 独占，TLS 嗅探和 SNI 放行/阻断对网页 HTTPS 不生效；此时只余 HTTP 80 的 **HTML/网关抓取**（由板子主动出站 HTTPS，仍可打开 https 目标）和独立的 DoT 853 嗅探。DoT 853 不是浏览器网页 HTTPS。要让“浏览器直连 HTTPS 的 SNI 放行”生效，需处于未配置原生 TLS 门户的捕获模式；不能一边宣称原生 HTTPS 门户独占 443、一边宣称任意 HTTPS SNI 透明中继。
- **HTTP 及能力范围。**白名单命中的普通 HTTP Host（不是本机/别名）在主 HTTP 入口收到 302，跳到 `http://www.iflytek.com` 下的网关地址；未命中或本机 Host 不因此得到权限绕行。QUIC/HTTP3 没有实现，若客户端尝试到板上 UDP 443，会失败或回退 TCP；这不是完整的透明代理。AP 的普通上网仍走 C5 的 NAPT/NAPT DNS 数据面；S3 STA 是其他通用客户端可用的可选第二真实接口（规则最长后缀，离线回退 C5），不是 Windows PC 中继，也不能在 C5 无 DNS 时独立为 AP 提供域名解析。**网页代理不是这些通用客户端之一：它始终固定 C5 SDIO。**

## 6. 管理 API、页面与实现位置

设置页的管理员卡片“网页访问网关和域名白名单”提供域名开关、添加/删除、清空；所有网络控制 API 仍是管理员而非普通 member 权限，并沿用手机会话和 Origin 检查。接口同时接受 JSON 或表单值：

| 请求 | 行为 |
|---|---|
| `GET /api/net/domain` | 返回 `enabled/mode/max/count/domains/behavior` 的原始状态 |
| `POST /api/net/domain`，`{"enabled":true}` 或 `action=enable/disable` | 开关捕获白名单；成功返回 `ok/message/policy` |
| `POST /api/net/domain`，`{"domain":"example.com"}` 或 `action=add` | 新增/更新规则，最多 32 条；非法条目返回 400 |
| `DELETE /api/net/domain`，`{"domain":"example.com"}`/`action=remove` | 删除该后缀；不存在返回 404 |
| `DELETE /api/net/domain`，`action=clear` | 清空所有白名单条目，不自动关闭开关 |

主要文件：`include/PortalHost.h`、`include/WebProxy.h`、`include/GatewayCookies.h`、`include/DomainPolicy.h`、`src/WebProxy.cpp`、`src/GatewayCookies.cpp`、`src/DomainPolicy.cpp`、`src/CapturePortal.cpp`、`src/CaptureDns.cpp`、`src/TlsSniffer.cpp`、`src/TlsPortal.cpp`、`firmware/s3/main/main.cpp`、`native_stream.cpp`、`capture_service.cpp`、`device_routes.cpp`、`policy.h`、`src/ConfigPage.cpp`、`partitions_factory.csv`、`partitions_ab.csv`。`TlsPortal` 仍是旧同步栈：普通页面、Cookie、限长 POST、网关改写和小段流可走；AI/Agent 事件流、SSE、流式 OTA 等原有原生异步能力未承诺在旧 TLS 栈中等价。

## 7. 分区扩大与迁移

分区表已为 app 增加 1 MiB，现有应用镜像仍小于新分区很多；**分区表变化是破坏性部署变更**。COM12 的 factory 新布局已实板刷写并启动，未保留数据、重初始化 LittleFS 后门户/抓取可用；A/B 布局和保留旧数据迁移仍未实板验证。

| 布局 | 应用/OTA 槽 | LittleFS | 其余 |
|---|---|---|---|
| factory 旧 → 新 | `0x20000/0x400000` → `0x20000/0x500000` | `0x420000/0xb80000` → `0x520000/0xa80000` | NVS/PHY 偏移不变；coredump `0xfa0000/0x60000` |
| A/B 旧 → 新 | `ota_0 0x20000/0x400000`、`ota_1 0x420000/0x400000` → 两槽各 `0x500000`，起点 `0x20000`/`0x520000` | `0x820000/0x780000` → `0xa20000/0x580000` | NVS/PHY/otadata 偏移不变；coredump `0xfa0000/0x60000` |

factory 净增应用 1 MiB、文件系统净减 1 MiB；A/B 的两个 OTA 槽都增大 1 MiB，所以文件系统净减 2 MiB。NVS 在相同偏移不会因刷 app 自动丢失，但 LittleFS 已经搬家，旧分区的数据不能假设还被挂载。OTA 不能重写分区表，旧板不能仅靠 OTA 吃到扩容。迁移步骤与限制见 [分区扩大与部署迁移](../FLASH-AND-OTA.md)：先通过现有备份/页面导出等接口离线保存需要保留的内容，再在明确不保留数据或已完成恢复方案后写入新 bootloader/分区表/应用与初始化文件系统并恢复。没有自动迁移器、没有擦除或写入此工作区外的设备；不要把未经验证的整段原始 LittleFS 镜像搬到较小分区当作受支持恢复。

## 8. 本机证据与实板验收

- factory `./check.ps1` 成功（2026-12-21 07:18）：`firmware/s3/build/website_s3_native.bin` 为 **4,048,576 字节（`0x3dc6c0`）**，新 app 分区 `0x500000`，余 1,194,304 字节（约 23%）。
- A/B `./build.ps1 s3-ab` 成功（07:19）：`firmware/s3/build-ab/website_s3_ab.bin` 为 **4,056,192 字节（`0x3de480`）**，新每槽/最小 OTA 分区 `0x500000`，余 1,186,688 字节（约 23%）。`tools/check_radio.py` 对两目录均 PASS，factory 116 个应用源文件，保留 APSTA/NAPT/C5 主路径并检查捕获/多出口模块链接。
- `python tests/host/run_tests.py` 全量 **43/43 组通过**（日志 `host-gateway-full.log`）；`--sanitize domain_policy gateway_cookies portal_host route_policy parse ap_router` **6/6 组通过**（`host-gateway-sanitize.log`）。新增 `domain_policy` 覆盖规范化、标签边界、容量、删除和往返；`gateway_cookies` 覆盖客户端/域/路径/Secure/host-only、覆盖、过期、清除、超长/非法值。
- 2026-12-22 修复首页脚本递归后，用真实无头 Chrome 经 COM12 登录并打开百度首页，标题、输入框、Logo、18 个链接正常，未有主线程锁死；随后复现了搜索 GET 的 HTTP 414 与音乐站跳回门户，因此这次首页通过不能外推为全站可用。最新脚本先做 `node --check`，再在本地 mock 用保存的网易页面替换为从当前源码提取的完整 shim；真实 Chrome 中初始标题/内容正常，`location.hash` 与根相对 `location.replace(origin + '/#/...')` 保持同一网关 URL、文档探测标记未丢失，跨文档路径导航只进入一次网关。此本地 mock 不等同于板上真实网络/并发测试。`WebProxy`/`TlsPortal`/ESP 堆与任务栈不在主机 ASan 覆盖内。
- 2026-12-21 出口修复重新构建：factory `website_s3_native.bin` **4,048,896 字节（`0x3dc800`）**、A/B `website_s3_ab.bin` **4,056,496 字节（`0x3de5b0`）**，均使用 `0x500000` app/OTA 槽；`check_radio.py` PASS。全量主机 **43/43**（`host-egress-tests.log`），`--sanitize route_policy` **1/1**（`host-egress-sanitize.log`）。这些是纯组件/策略检查和真实 IDF 编译，不验证 Wi-Fi、SDIO 或 STA 线上的真实源地址。
- 2026-12-22 导航、表单、内存和 2048 B URI 配置修复后，factory `website_s3_native.bin` **4,050,432 字节（`0x3dce00`）**，新 app 分区余 **1,192,448 字节（约 22.74%）**；构建配置确认为 `CONFIG_HTTPD_MAX_URI_LEN=2048`，`check_radio.py` PASS。全量主机 **45/45**（`host-navigation-memory-tests.log`），相关 sanitizer **6/6**（`host-navigation-sanitize.log`）。A/B 未重建本轮最新修复。
- 本轮实板状态：COM12 上次运行的是修复首页循环后的版本，真实浏览器重放百度搜索得到 414，直接访问音乐站只得到一次 HTTP 200/109,227 字节响应（约 1.44 秒；结束后内部堆约 68 KiB、无活跃 worker），没有在 curl 路径复现连续内存不足。新固件尚未烧录最终版；板卡随后离线（无目标 USB 串口，LAN `192.168.1.64` ping 失败）。因此百度 GET 提交、网易浏览器并发请求及内存回收仍需重新上电、烧录后验收，不能标记为实板通过。
- 待实板做：用新分区安全备份后刷板；登录后从三种本机 Host 打开 `web` 网关，比较普通静态页、表单登录、Cookie 后跳、重定向、JS `fetch`/History 页面、错误页；用支持 Range 的播放器检查 200/206、取消与重新拖动、长时占用、断流；开启白名单后检查 DHCP DNS、A 答案、未放行 TLS 断开、放行证书仍为上游原证书、原生 `portal_tls` 占 443 时的限制，以及电源恢复后 NVS 保持。另在 S3 STA **在线且存在 `default` 规则**时，分别测试 HTTP、HTTPS buffered 和媒体 Range/206：抓包或 C5 侧转发统计应显示网页代理流量经 C5 SDIO；临时断开 C5 后网页代理应失败，不能悄悄从 STA 发出。没有实板结果之前，本页只能是实现与本机验证记录。
