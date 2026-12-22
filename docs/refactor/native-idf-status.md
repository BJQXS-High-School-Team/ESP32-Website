# 原生 ESP-IDF 移植状态

核对日期：2026-12-21（Asia/Shanghai）。工作区为 `D:/Github/ESP32-Website-ESP-IDF-refactor`，原项目 `D:/Github/ESP32-Website` 作为只读参考。本工作区没有 Git 元数据；被修改的既有文件在 `.implementation-backup-20261218/` 下保留了修改前副本。下面较早日期的构建/回归数字是历史记录，最新结果见“同源网页网关与域名白名单”节。

代码已组装为原生 S3/C5 应用，已完成本机编译、主机回归与部分协议内存检查。**实板全功能验收和硬件上限测量尚未完成，不能将当前状态标记为全部交付或性能达标。**

## 功能矩阵

| 功能 | 原生实现/入口 | 本轮核对与待验收 |
|---|---|---|
| AP 与 C5 上行 | S3 AP/NAPT（AP+STA）、可选 S3 STA 第二出口、DHCP DNS，C5 STA/NAPT，SDIO IP netif、配网、扫描与恢复 | 热点状态回归和实际 lwIP 包往返通过；无线 APSTA 共存、板上客户端 DNS/HTTPS、双出口与重连待验 |
| 账户与权限 | 首次管理员、Cookie 会话、角色、配额、审计 | 复用共享存储与授权核心；设备侧身份/会话交互待验 |
| 桌面与应用 | 桌面、窗口/任务栏、应用、工作区、应用数据、内置游戏 | 原生路由已接入；实际浏览器交互待验 |
| 聊天与事件 | 聊天室、SSE 事件、断线恢复 | 独立有界 worker；双客户端与长期断开回收待验 |
| AI 对话 | 证书验证 HTTPS、SSE、思考/文本、用量、退避与超时 | 修复任意 HTTP chunk/TLS 边界解码；实际模型端点待验 |
| Agent 与技能 | 工具循环、会话、知识/工作区/页面、技能与预算 | 使用原生传输适配；实际工具链与服务调用待验 |
| 知识/存储/备份 | 知识库、会话、工作区、备份、恢复与同步索引 | 共享核心回归通过；掉电、原机数据兼容与恢复待验 |
| 云与工作流 | 云页面、同步/冲突/备份，定时生成页面 | 独立任务与同步互斥；真实云令牌和定时运行待验 |
| 在线音乐 | `/music`，账号/二维码/Cookie、搜索、歌单、歌词、CDN 续传 | 本轮恢复完整业务模块；实际平台接口与浏览器播放待验 |
| 音频缓存 | PSRAM 单槽、Range 206/416、缓存代际与共享生命周期 | 5071 项 Range 检查；换歌/拖动/断网实播待验 |
| 本地音乐 | `/music/local`，浏览器文件与队列 | 与在线音乐入口并存；浏览器持久化待验 |
| 网页网关/改写代理 | 已登录桌面的“网页访问”或 `/web` 为同源网关入口（`/__ifly/web?u=` 等）；旧 `/web`/正文/原始/缓存路径与 `/api/c5/fetch` 保留 | 网关 HTML/CSS 改写、脚本兼容层、服务器 Cookie 罐、限长 POST/动态请求、媒体 Range/206 流式已编译；网页代理 buffered/预取/流式固定 C5 SDIO，不回退 STA；主机 43/43，真实浏览器兼容、出口抓包与播放待实板 |
| 捕获、DNS 与可选域名白名单 | `CaptureDns`、`TlsSniffer`、`RelayGateway`、`TlsPortal`、`CaptureLog`、`PortalHost`、`DomainPolicy` | 默认只劫持 `www.iflytek.com`；管理员可开关至多 32 个域名后缀 A→AP，并在旧 TLS 嗅探拥有 443 时按 SNI 放行原始中继/拒绝未列名。该 Host 与 AP `/24` 仍是同一鉴权门户；TLS 能力受 443 占用限制 |
| 多出口策略 | `/api/net/routes`、`/api/net/sta`、`/api/net/probe`、设置页卡片 | C5 为主，S3 STA 为第二真实出口；规则/凭据持久化、离线回退与按 socket 绑真实接口名列已编译。网页代理是显式固定 C5 的例外，不跟随规则；实际 STA 连通与网页代理实板抓包待验 |
| 监控与诊断 | `/api/status`、监控曲线、SDIO bench、C5/运行日志 | 指纹、P99、错误/复用/worker 数已加入；监控负值/溢出和快照竞争已修 |
| 本机 HTTPS | 离线 provision 的 cert/key、Secure Cookie、公开证书下载 | factory/A-B 均编译；实证书和客户端信任链待验 |
| 固件更新 | factory USB；A/B P-256 签名上传、摘要校验、启动回滚 | 两种 S3 镜像均编译；板上掉电和回滚待验 |

`/api/ota/pull` 仍明确返回 410；原项目对应处理也已禁用，当前不提供自动拉取更新。GET `/ca.crt` 优先返回离线 provision 的本机证书，缺失时回退内嵌捕获门户 CA；不生成第三方站点证书。别名与本地 Host 使用同一账户、文件、Agent 和管理 API，不再有无需鉴权的独立代理落地站。

## 门户 Host/路径别名修正（2026-12-20）

- `PortalHost` 将 `www.iflytek.com`（当前传输的默认端口、大小写、尾点可归一化）标为 Alias；把到达地址、`192.168.4.1`–`192.168.4.254` 和 C5 LAN 到达租约标为 Local。未识别的 Host、伪造后缀、非默认端口和非法 Origin 拒绝。
- `main` 不再按别名提前进入公开 `CapturePortal::route`。Alias/Local 统一经过登录/角色/Origin 与 `PortalRoutes::resolve`，因此 `www.iflytek.com/` 与 `192.168.4.1/` 登录后都打开桌面；`/login`、`/chat`、`/monitor`、`/ai`、`/api/*` 同路径同响应，异步 worker 也总是校验身份。`CapturePortal::route` 和 `allowedHost` 已删除，显式 `/web` 等继续走需登录的 `localRoute`。
- 旧 `TlsPortal`（无 NVS `portal_tls` 时拥有 443）现在校验相同的主机、会话、角色和 Origin 后调用 `PortalRoutes::resolve`，普通页面、登录和小表单可用；请求体上限 8 KiB，AI/Agent 流、SSE、流式 OTA 等仍是原生 80/原生 HTTPS 的完整异步能力，不在旧同步 TLS 栈内。原生 HTTPS（有 NVS 凭据）则直接由 `main` 处理 Alias，具备完整原生路由。
- 保留 DNS 对精确 `www.iflytek.com` 的 A 劫持、非目标 SNI 中继、DoT 嗅探、WebProxy 改写/缓存/预取和 C5 主/S3 STA 第二出口策略，不回退上轮功能。
- 当时（2026-12-20）：`check.ps1` 成功生成 factory `website_s3_native.bin` 3,999,792 字节（`0x3d0830`），主机回归 **41/41 组**通过，`--sanitize portal_host route_policy parse ap_router` **4/4 组**通过；两块 COM12/COM13 板曾烧录这个版本。它不是 2026-12-21 的网关/扩容版。

## 捕获代理与多出口增补（2026-12-19，入口语义已由上一节修正）

- 恢复旧项目的 `CaptureDns`、`TlsSniffer`、`TlsPortal`、`RelayGateway`、`WebProxy`、`ProxyCache`、`Prefetch`、`CaptureLog` 使用路径，经 `NetCompat`/`native_radio` 接到原生 lwIP、esp_tls 和 mbedTLS。旧项目的 Arduino `HttpPortal` 未移植；443 上的明文请求不转发。
- `ap_router` 在捕获服务可用时把 DHCP DNS 设为 `192.168.4.1`，失败则撤销并恢复公共 DNS；捕获只劫持 `www.iflytek.com`，其余 DNS 转发。`main` 的 CAPTURE worker 仅处理已鉴权 `/web` 等显式代理路径，`TlsPortal::answer` 则走统一鉴权门户。
- **443 占用状态：**NVS 没有 `portal_tls` 时，旧 TLS 门户独占 443 并承接普通同步门户/代理请求；配置原生 HTTPS 后，443 由 `httpd_ssl` 独占，旧 TLS 门户和 443 嗅探停用，但原生 HTTPS 可用同一 Alias 路径，HTTP 门户/代理与 DoT 853 仍可用。详细状态机与能力差异见 [捕获、代理和多出口](capture-proxy-egress.md)。
- 多出口使用真实 S3 Wi-Fi STA 作为 C5 之外的第二出口，AP+STA 共存；C5 保持 AP NAPT、DNS 与默认路由。规则按最长 host 后缀匹配，`default` 选 S3 STA，离线回退 C5；其他通用/探测/中继上游 socket 都固定到所选接口和源地址，接口名包含 lwIP 数字后缀，绑定失败即失败。网页代理随后改为显式固定 C5，见下节。STA 凭据保存在 NVS，配置与规则经管理员 API 和设置页管理。
- 启用了旧代理 `setInsecure()` 所需的 esp_tls 构建选项；AI/云客户端和本机 HTTPS 服务端不因此关闭校验。代理自身响应用独立所有权缓冲；ProxyCache lookup/store 与 WebProxy 改写/预取加互斥，后台预取和二进制缓存路径修复了二次释放及 store 后二次分配失败可能导致空指针发送的问题。
- **2026-12-19 捕获/多出口增补证据：**factory `website_s3_native.bin` 3,992,224 字节（`0x3ceaa0`）、A/B `website_s3_ab.bin` 4,002,048 字节（`0x3d1100`）均通过，当时主机回归 40/40、ASan 重点 3/3。随后别名修正把主机回归增至 41/41。以下“本机证据”表保留这些历史基线；2026-12-21 新网关与分区结果以新增节为准。

## 同源网页网关与域名白名单（2026-12-21）

- **实现范围：**`/web` 从阅读器变成登录可见的网关输入页，根 `/` 仍是桌面；同源 `/__ifly/web?u=`、`/__ifly/web/<encoded>`、`/__ifly/go` 与 `/web/gateway` 复用 WebProxy。HTML/CSS 改写和注入脚本把导航、表单、meta 刷新及可拦截的 `fetch`/XHR/History 留在网关；服务器端 48 槽 Cookie 罐、更完整方法/请求体/重定向、按登录 token 隔离的缓存已加入。GET 表单字段与网关目标分离后合并到上游查询；注入脚本的页面导航守卫处理根相对 hash 的 `location.replace/assign/href`，避免跳回本机桌面。
- **真正流式：**`WebProxy::tryStream` 从上游边读边发，保留 `Range`/206、`Content-Range` 等头；原生 HTTP 由 CAPTURE worker 的 `GatewayChunks` 发 HTTP chunk，旧 TLS 门户有独立 `TlsStreamSink`。只对 GET/HEAD、Range 或可识别媒体生效，仍限 CAPTURE 3 并发/总 6；非媒体大文件、上传、WebSocket/SSE、Service Worker、页面脚本直接读写 `document.cookie`、无 SNI/QUIC 等不保证兼容或未实现。注入脚本已用真实 Chrome 验证百度首页和网易页面初始加载，不等于所有站点均已兼容。
- **域名策略：**`DomainPolicy` 默认关闭，管理员在本机/别名设置页或 `/api/net/domain` 开关，最多 32 条后缀持久化 NVS。开启时捕获 DNS 将命中且非 quiet 的 A 记录指向 `192.168.4.1`，未命中仍转发；旧 `TlsSniffer` 拥有 443 时才按其 SNI 原样放行/断开非 `www.iflytek.com` 流量，不做上游重签。原生 `portal_tls` 占用 443 时网页 HTTPS 的 SNI 策略不生效（DoT 853 独立嗅探、HTTP 网关主动 HTTPS 抓取仍可用）；443 占用状态与普通透明代理的完整能力仍须实板验证。
- **分区与网关基线证据：**factory app 增至 `0x500000`，LittleFS 搬到 `0x520000/0xa80000`；A/B 两槽各 `0x500000`（`0x20000`/`0x520000`），LittleFS `0xa20000/0x580000`。网关基线 factory 镜像 **4,048,576 字节（`0x3dc6c0`）**，A/B **4,056,192 字节（`0x3de480`）**；两目录 `check_radio.py` PASS。此基线建立时全量主机 **43/43**、重点 sanitizer **6/6**；后续最新数字见下节，不把旧构建与新测试混写为同一次结果。
- **网页代理出口纠正（2026-12-21 晚）：**`WebProxy` 的 buffered、流式连接固定 `connectPinned(..., RouteEgress::C5)`，不查 `RouteTable`、不回退 STA；网关文档不再排后台预取，旧显式代理保留。`C5Netif::deviceName` 生成 lwIP 实际接口名 `c5N`，STA 通过 `esp_netif_get_netif_impl_name` 取 `stN`。该轮构建 factory **4,048,896 字节（`0x3dc800`）**、A/B **4,056,496 字节（`0x3de5b0`）**，主机 **43/43**。尚未通过抓包证明实网源接口。
- **实板迁移与 2026-12-22 浏览器修复：**COM12 的 factory 新布局已实刷，启动报告 LittleFS 在 `0x520000/0xa80000`；为新分区擦除并重新初始化后，旧会话/页面未自动迁移。COM12 板 C5 仍为旧镜像导致上游 TCP 80 拒绝；备份 4 MiB C5 flash 后升级到 `firmware/c5/build/esp32c5_coproc.bin`（984,144 B），上游 `192.168.1.64` 恢复 HTTP 303 `/login`。新版 S3 曾实板验证登录、百度首页和 HTTP 抓取；后续浏览器测试又暴露百度搜索 414、网易页面脚本跳出网关及并发连续内存不足。修复落在 WebProxy/native_stream/sdkconfig：区分网关控制参数与 GET 表单字段，页面导航守卫保留根 hash 路由，网关文档不排后台预取，CAPTURE 外置任务栈改用 PSRAM，HTTP URI 上限扩到 2048 B。最新 factory **4,050,432 字节（`0x3dce00`，余 1,192,448 B / 约 22.74%）**；2026-12-22 全量 **45/45**（`host-navigation-memory-tests.log`）、重点 sanitizer **6/6**（`host-navigation-sanitize.log`）；本地真实无头 Chrome 验证百度首页正常、网易保留 hash 路由不离开网关及一次跨文档导航。测试结束时 S3 与 C5 USB 均离线且 `192.168.1.64` 不响应，**本轮最终镜像尚未烧录到 COM12，实板百度搜索、网易并发/内存恢复仍未验收**。A/B 未重建最新修复。分区变化不能由 OTA 重写；COM12 factory 已按要求备份整片、擦新 FS 区后重初始化，详见 [网关与域名白名单](gateway-domain-whitelist.md) 和 [分区扩容与迁移](../FLASH-AND-OTA.md)。其他布局、保留数据的自动迁移仍未实板验证。

静态路由报告 [native-route-audit.json](native-route-audit.json)：原项目 128 个精确入口在原生侧均有对应，原生侧共 131 个。前缀权限差异另列。报告不证明 HTTP 方法、权限、请求/响应语义或错误恢复一致。

## 本轮性能与稳定性修改

- 将模型、事件、云、音乐、音频和已鉴权请求体放入有界异步任务，异步总数最多 6；事件/音频各最多 2，其他类别各最多 1。启动前同时检查 internal 总空闲与最大连续块，过载返回 503。
- 后台任务读取有长度上限的正文，主 HTTP 不再等待慢上传；请求完成后记录真实耗时。401、接收失败与发送失败关闭连接，避免复用未读正文。
- TLS 验证握手后启用非阻塞读取，使用 4096 字节 PSRAM 缓冲；新增无分配 HTTP chunk 状态机，覆盖任意切分、UTF-8、扩展、trailer 与原地解码。
- SDIO TX 环使用 acquire/release 发布，发送重试检查微秒预算并限制错误日志频率。C5 RX DMA 默认从 128 调整为 512 字节，可在 `C5 SDIO transport` menuconfig 中调整；增加 6144 字节 DMA 占用，收益尚未实测。
- 音乐音频放在 PSRAM，保留至少 512 KiB 余量；Range 单次最多 128 KiB。缓存替换不释放正在发送的音频视图。
- 运行日志有界，存放 PSRAM；每个请求持有独立日志快照。监控 API 使用一致历史快照，采样防重入。云同步、状态读取与会话回收使用相应互斥。
- 保留 240 MHz S3、80 MHz Octal PSRAM、Core 0 网络/SDIO、Core 1 HTTP/应用，以及 SDIO 降档恢复；没有用未经验证的 40 MHz 启动配置替代稳定档位。

本轮新增能力协商、4096B 批量、信用背压、C5 整包 DMA 与收发调度优化，并将 S3 TCP 窗口设为 65535B、Wi-Fi TX BA 窗口设为 9。AP 本地流量不经过 SDIO；后续修复已启用 AP 客户端 IPv4/NAPT 转发与 DHCP DNS，见 [热点共享上网](ap-internet-sharing.md)；详见 [20 MHz 性能记录](sdio-20mhz-performance.md)。

以上是实现与资源约束，不是实测加速百分比。

## 本机证据

| 构建 | app 字节数 | app 分区剩余字节 |
|---|---:|---:|
| s3_factory（捕获增补前） | 3,867,360 | 326,944 |
| s3_factory（捕获/多出口增补后） | 3,992,224 | 202,080 |
| s3_ab（捕获增补前） | 3,877,216 | 317,088 |
| s3_ab（捕获/多出口增补后） | 4,002,048 | 192,256 |
| s3_factory（2026-12-21 网关、新 `0x500000` 分区，出口修复前） | 4,048,576 | 1,194,304 |
| s3_ab（2026-12-21 网关、新 `0x500000` 分区，出口修复前） | 4,056,192 | 1,186,688 |
| s3_factory（2026-12-21 出口修复后） | 4,048,896 | 1,193,984 |
| s3_ab（2026-12-21 出口修复后） | 4,056,496 | 1,186,384 |
| s3_factory（2026-12-22 导航、表单、内存和 URI 上限修复后） | 4,050,432 | 1,192,448 |
| c5（此前基线，本轮未重构建） | 958,352 | 577,648 |

- S3 factory 与 S3 A/B 在 2026-12-21 网关/新分区版本均构建成功；出口修复后两目录再次构建并 PASS `check_radio.py`（要求 APSTA 并核对模块链接与 C5 主路径）。C5 沿用此前结果，本轮未重构建。
- 主机 C++ 回归 2026-12-22 最新 **45/45 组**（`host-navigation-memory-tests.log`）；2026-12-21 出口修复为 43/43，更早别名 41/41、捕获增补 40/40。失败或编译跳过不计为通过。
- ASan/UBSan 最新新增重点 **6/6 组**：domain_policy、gateway_cookies、portal_host、route_policy、parse、ap_router；更早捕获重点 3/3 和全量重点 6/6 保留在历史日志。native_radio/WebProxy/Relay/TlsPortal 等真实网络/堆栈路径不在主机 ASan 覆盖内。
- 压测器本地协议测试 **6/6**，覆盖 Cookie/查询参数、连接复用、二进制 echo、内容错误、慢滴流截止时间、HTTPS 验证和结果凭据保护。
- 三处迁移页面内联脚本语法检查通过。该检查不替代浏览器视觉或行为验收。
- C5 完整重构建仍有既有 `wiretest.c` 的未使用 `kNames` 警告；没有以该警告作为成功或失败的替代指标。

镜像 SHA-256、大小和日志清单见 [native-validation.json](native-validation.json)。构建日志在工作区根目录：`s3-sdio-perf.log`、`s3-ab-sdio-perf.log`、`c5-sdio-perf.log`；测试日志为 `host-sdio-full.log` 与 `host-sdio-sanitize.log`。

## 存储与部署

2026-12-21 起工厂/ A/B 默认表改为 app/每 OTA 槽 `0x500000`：factory LittleFS `0x520000 / 10.5 MiB`，A/B LittleFS `0xa20000 / 5.5 MiB`；挂载失败不会无条件格式化。旧板 LittleFS 位置不同，必须先离线备份、重新初始化/恢复，不能只覆盖 app 或直接换表。当前没有自动迁移器，迁移步骤见 [分区扩容与迁移](../FLASH-AND-OTA.md)。

构建/配置入口见 [S3 使用说明](../../firmware/s3/README-native.md)。[性能与硬件验收](native-hardware-validation.md) 给出鉴权 HTTP/HTTPS 压测、同板 A/B/B/A、逐功能故障矩阵和 24 小时混合负载步骤。

2026-12-19/20 的两块板先烧录了别名版本；2026-12-21 晚再将 COM12（MAC 尾号 f4e350）整片备份、擦除新 LittleFS 区并刷入网关 factory 与 C5 协处理器，随后实板登录/首页测试成功。2026-12-22 复现用户报告的百度搜索和网易页面故障后，板卡离线；最新修复产物已构建但尚未实板验证。主机与本地 Chrome 结果不能替代实际并发、长时间内存回收和吞吐验收。

热点修复新增主机证据：`s3-ap-router.log`、`s3-ab-ap-router.log`、`c5-ap-router.log`、`host-ap-router-full.log`、`host-ap-router-sanitize.log`、`host-ap-lwip.log`。热点路由/DHCP 测试 75 项；实际 IDF lwIP 在独立 S3/C5 进程中验证 TCP/UDP/ICMP 两跳 NAT 往返与校验和，324 项通过。它不验证 Wi-Fi、SDIO 和设备实际联网。
