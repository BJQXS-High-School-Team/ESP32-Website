# 原生 ESP-IDF 移植状态

核对日期：2026-12-19（Asia/Shanghai）。工作区为 `D:/Github/ESP32-Website-ESP-IDF-refactor`，原项目 `D:/Github/ESP32-Website` 作为只读参考。本工作区没有 Git 元数据；被修改的既有文件在 `.implementation-backup-20261218/` 下保留了修改前副本。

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
| 网页阅读/改写代理 | `/web`、`/web/r?u=`、改写/原始/正文代理路径；`/api/c5/fetch` 阅读服务保留 | WebProxy/ProxyCache/Prefetch 已编译接入；真实网页、缓存与并发待实板验收 |
| 捕获与 DNS 劫持 | `CaptureDns`、`TlsSniffer`、`RelayGateway`、`TlsPortal`、`CaptureLog` | 仅 `www.iflytek.com` 劫持；HTTP/HTTPS 捕获取决于 443 是否被原生 HTTPS 占用，见下节 |
| 多出口策略 | `/api/net/routes`、`/api/net/sta`、`/api/net/probe`、设置页卡片 | C5 为主，S3 STA 为第二真实出口；规则/凭据持久化、离线回退与按 socket 绑接口已编译，实际 STA 连通待验 |
| 监控与诊断 | `/api/status`、监控曲线、SDIO bench、C5/运行日志 | 指纹、P99、错误/复用/worker 数已加入；监控负值/溢出和快照竞争已修 |
| 本机 HTTPS | 离线 provision 的 cert/key、Secure Cookie、公开证书下载 | factory/A-B 均编译；实证书和客户端信任链待验 |
| 固件更新 | factory USB；A/B P-256 签名上传、摘要校验、启动回滚 | 两种 S3 镜像均编译；板上掉电和回滚待验 |

`/api/ota/pull` 仍明确返回 410；原项目对应处理也已禁用，当前不提供自动拉取更新。本地 `/ca.crt` 返回离线 provision 的本机证书；被劫持公开面返回旧捕获门户的内嵌 CA，不生成第三方站点证书。本机账户、文件、Agent 和管理 API 不经过捕获入口；公开捕获面只能访问捕获落地页、公开代理路径和 CA。

## 捕获代理与多出口增补（2026-12-19）

- 恢复旧项目的 `CaptureDns`、`TlsSniffer`、`TlsPortal`、`RelayGateway`、`WebProxy`、`ProxyCache`、`Prefetch`、`CaptureLog` 使用路径，经 `NetCompat`/`native_radio` 接到原生 lwIP、esp_tls 和 mbedTLS。旧项目的 Arduino `HttpPortal` 未移植；443 上的明文请求不转发。
- `ap_router` 在捕获服务可用时把 DHCP DNS 设为 `192.168.4.1`，失败则撤销并恢复公共 DNS；捕获只劫持 `www.iflytek.com`，其余 DNS 转发。`main` 在异步 CAPTURE worker 中隔离公开捕获入口，本地 `/web` 仍需登录；`TlsPortal::answer` 也只走公开捕获入口。
- **443 占用限制：**NVS 没有 `portal_tls` 时，旧 TLS 门户拥有点 443，HTTP/HTTPS 代理可用；配置原生 HTTPS 后，443 由 `httpd_ssl` 独占，旧 TLS 门户和 443 嗅探停用，HTTP 代理仍在，DoT 853 可独立嗅探。原生管理 HTTPS 不会被降级。详细状态机与安全边界见 [捕获、代理和多出口](capture-proxy-egress.md)。
- 多出口使用真实 S3 Wi-Fi STA 作为 C5 之外的第二出口，AP+STA 共存；C5 保持 AP NAPT、DNS 与默认路由。规则按最长 host 后缀匹配，`default` 选 S3 STA，离线回退 C5；普通/TLS/探测/中继上游 socket 都固定到所选接口和源地址。STA 凭据保存在 NVS，配置与规则经管理员 API 和设置页管理。
- 启用了旧代理 `setInsecure()` 所需的 esp_tls 构建选项；AI/云客户端和本机 HTTPS 服务端不因此关闭校验。代理自身响应用独立所有权缓冲；ProxyCache lookup/store 与 WebProxy 改写/预取加互斥，后台预取和二进制缓存路径修复了二次释放及 store 后二次分配失败可能导致空指针发送的问题。
- **当前本机验证：**native factory 与 A/B 构建均通过；factory `website_s3_native.bin` 为 3,992,224 字节（`0x3ceaa0`），app 分区 `0x400000` 余 `0x31560`（5% 警告）；A/B `website_s3_ab.bin` 为 4,002,048 字节（`0x3d1100`），余 `0x2ef00`。更新后的 `check_radio.py` 要求 S3 为 `WIFI_MODE_APSTA` 且捕获/双出口模块实际链接，C5 策略不变。主机回归 **40/40 组**通过；新增纯主机测试覆盖规则表、归一化、容量、DNS 通告状态机和 CLI-TLS 解析。C5 未在本轮重构建；未烧录或实板验收，镜像大小、内部 RAM、栈和实际吞吐不能由主机测试推出。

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
| c5（此前基线，本轮未重构建） | 958,352 | 577,648 |

- S3 factory、S3 A/B 在捕获/多出口增补后均构建成功；更新后的无线策略门禁要求 APSTA 并核对模块链接与 C5 主路径，两者通过。C5 沿用此前构建结果，本轮未重构建。
- 主机 C++ 回归 **40/40 组**（捕获增补后；此前 39/39），包含 context_core、music_json、新 chunk/Range/权限、路由政策测试；失败或编译跳过不会计为通过。
- ASan/UBSan 捕获相关回归 **3/3 组**：route_policy、parse、ap_router（85 checks）；此前全量重点回归 6/6 组（ap_router、sdio_transport、proto_codec、c5link_core、proto_data、essl_credit），更早 HTTP chunk/Range 与监控检查保留在原日志中。新增 native_radio/WebProxy/Relay 等实网络路径不在主机 ASan 覆盖内。
- 压测器本地协议测试 **6/6**，覆盖 Cookie/查询参数、连接复用、二进制 echo、内容错误、慢滴流截止时间、HTTPS 验证和结果凭据保护。
- 三处迁移页面内联脚本语法检查通过。该检查不替代浏览器视觉或行为验收。
- C5 完整重构建仍有既有 `wiretest.c` 的未使用 `kNames` 警告；没有以该警告作为成功或失败的替代指标。

镜像 SHA-256、大小和日志清单见 [native-validation.json](native-validation.json)。构建日志在工作区根目录：`s3-sdio-perf.log`、`s3-ab-sdio-perf.log`、`c5-sdio-perf.log`；测试日志为 `host-sdio-full.log` 与 `host-sdio-sanitize.log`。

## 存储与部署

默认 factory 保留 app `0x20000 / 4 MiB`，LittleFS `0x420000 / 11.5 MiB`；挂载失败不会无条件格式化。A/B 使用两槽并移动 LittleFS，切换前必须完成离线备份/恢复方案，不能直接覆盖分区表。

构建/配置入口见 [S3 使用说明](../../firmware/s3/README-native.md)。[性能与硬件验收](native-hardware-validation.md) 给出鉴权 HTTP/HTTPS 压测、同板 A/B/B/A、逐功能故障矩阵和 24 小时混合负载步骤。

本轮发现 COM12 有 Espressif USB 串口活动，仅做了被动读取；尚未把端口和当前固件指纹对应。电脑不在 S3 AP 网段，未执行设备 HTTP 压测、烧录、重分区或擦除。下一阶段需在确认的目标板上完成上述验收，才能判断实际瓶颈、参数收益和长期稳定性。

热点修复新增主机证据：`s3-ap-router.log`、`s3-ab-ap-router.log`、`c5-ap-router.log`、`host-ap-router-full.log`、`host-ap-router-sanitize.log`、`host-ap-lwip.log`。热点路由/DHCP 测试 75 项；实际 IDF lwIP 在独立 S3/C5 进程中验证 TCP/UDP/ICMP 两跳 NAT 往返与校验和，324 项通过。它不验证 Wi-Fi、SDIO 和设备实际联网。
