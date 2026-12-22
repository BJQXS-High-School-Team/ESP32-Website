# 原生固件：性能与硬件验收

本文件给出可执行验收步骤。当前没有完成实板烧录和性能测量；参数优化的收益仍是假设。不要把 HTTP 字节回环称为裸 SDIO 带宽，也不要用单次最好值替代稳定性结果。

本轮传输实现、配对限制与最新本机验证见 [20 MHz / 4-bit 优化记录](sdio-20mhz-performance.md)。AP 本地 HTTP 测试不经过 SDIO；热点客户端的外网流量已接入 S3 NAPT → SDIO → C5 NAPT → STA，实板验收见 [热点共享上网](ap-internet-sharing.md)。

## 先固定硬件和固件身份

记录 S3/C5 型号、PCB 或杜邦线、供电、GPIO、上拉电阻、AP 客户端与 C5 上行的频段/信号。确认现有分区并离线备份 NVS、LittleFS 与可恢复的固件。两种 S3 布局见 `partitions_factory.csv` 和 `partitions_ab.csv`；A/B 布局的 LittleFS 从 `0x420000` 移到 `0x820000`，不可覆盖原文件系统后再尝试备份。

记录待刷镜像的 SHA-256；运行后保存 `/api/status` 的 `build.elf_sha256`、版本、链路速率与位宽。ELF 指纹用于对应运行固件，文件 SHA-256 用于核对发布产物，二者不是同一个摘要。

## 压测器

连接 S3 AP 并登录，将浏览器的完整 `sid=...` Cookie 放入本地环境变量 `ESP_BENCH_COOKIE`。不要把实际 Cookie 写入脚本、结果文件或命令历史。压测器只记录是否使用了鉴权。

```powershell
python tools/s3_http_bench.py http://192.168.4.1/api/status --output status-c1.jsonl --clients 1 --count 200 --rounds 3 --connection keepalive
python tools/s3_http_bench.py http://192.168.4.1/api/status --output status-c4.jsonl --clients 4 --count 200 --rounds 3 --connection keepalive
python tools/s3_http_bench.py http://192.168.4.1/api/echo --echo-bytes 65536 --output echo-c1.jsonl --clients 1 --count 200 --rounds 3 --connection keepalive --timeout 10
python tools/s3_http_bench.py http://192.168.4.1/api/echo --echo-bytes 65536 --output echo-c4.jsonl --clients 4 --count 200 --rounds 3 --connection keepalive --timeout 10
```

再使用 `--connection close` 重复请求，分开比较建连成本与复用成本。输出路径必须不存在，工具不会覆盖旧结果。

HTTPS 门户使用 `https://192.168.4.1/...`，本机证书由私有 CA 签发时添加 `--ca portal-ca.pem`；证书必须包含正确的 IP SAN。不能关闭证书验证来掩盖配置问题。下载 `/ca.crt` 得到的是 provision 的公开证书/证书链，实际信任锚取决于签发方式。

每轮输出成功数、错误类型、首字节与总耗时的 P1..P100、聚合响应正文 Mbps。echo 发送含零字节的确定性数据，并逐次验证返回长度和 SHA-256。它测的是上传加下载的应用回环，不能当成单向 Wi-Fi 或裸 SDIO 极限。受配额限制的并发过载可能返回 503，必须保留在结果里。

## 同板对照

按 A → B → B → A 刷同一块板，固定其他变量。每个阶段先热身，再跑相同 workload。SDIO RX 描述符可在 C5 `idf.py menuconfig` 的 `C5 SDIO transport` 中切换 128/512 字节，重新编译并记录镜像摘要；512 字节比 128 字节多占 6144 字节 DMA SRAM。只有收益可重复且没有增加丢包、复位、尾延迟和内存风险时，才保留该参数。

20 MHz/4-bit 是当前启动优先档位，运行时仍可能降档或尝试升档。40 MHz 必须额外通过持续下载、模型流与配网恢复测试；枚举成功不等于可持续传输。`POST /api/net/bench` 启动现有 SDIO IP 回环，`GET /api/net/bench` 查看结果；它也不是裸总线带宽。

负载期间每 5 秒采集 `/api/status`：internal free/min/largest、DMA free、PSRAM free/largest、HTTP P95/P99/errors/reused、workers、C5 tx/rx/drop/errors/resets/rtt。DMA 与 internal 能力集合有交集，不能把两者相加当总可用内存。

## AI 和 Agent 的内存回归

运行 `python tests/host/run_tests.py ai_memory sched_core`。当 mbedTLS 使用外部内存且 PSRAM 最大连续块至少 128 KiB 时，模型任务创建后的准入要求为 28,672 B 内部堆和 8,192 B 连续块。两个接口和调度器共用 `include/AiMemory.h`。回归用例覆盖了原先因 39,935 B 小于 40,000 B 而被拒绝的请求，也检查了连续块不足、外部内存不足及流式缓冲复用。

板上验收时先确认运行中固件的 ELF 摘要。保持两个事件订阅，依次向 `/api/ai` 发普通对话请求、向 `/api/agent` 发只读工具请求。每轮核对 HTTP 状态、正文、工具事件、错误事件和结束事件，并在任务退出后检查 `workers.model` 归零。空提示词只覆盖参数校验，无法验证模型准入。记录推理期间的堆和最大连续块，区分任务创建前的拒绝与任务内返回的内存不足。

## 功能与故障恢复

| 场景 | 验收要求 |
|---|---|
| 首次配置/账户 | 首次管理员创建、登录/退出、普通用户权限、会话过期均符合页面提示 |
| 桌面/工作区/知识库 | 创建、修改、搜索、重启读取、导入导出与配额错误可重复 |
| 聊天/事件 | 两客户端收发、事件重连、跨用户隔离、断开后 worker 回收 |
| AI/Agent | 中文与 emoji、长推理、工具调用、上游断流/限流、浏览器退出；失败不能保存成完整答案 |
| 工作流 | 手动/定时执行、模型忙、失败记录、重启后调度配置保持 |
| 云同步/备份 | 同步、冲突解决、备份预检、恢复、断网与空间不足；不损坏本地数据 |
| 在线音乐 | 实际账号登录/二维码、搜索/歌单/歌词、Range 206/416、拖动进度、换歌、断流续传、PSRAM 不足 |
| 本地音乐 | 选择浏览器文件、队列、循环与结束切歌，不能依赖板上持久化音频 |
| 热点共享上网 | C5 已联网后，热点客户端可解析域名并访问真实 HTTPS；关闭 C5 上行后本地门户仍可用，恢复/换网后重试可上网；监控 c5link.ap_internet、丢包与堆余量 |
| DNS 劫持/转发与捕获日志 | 捕获服务启动后 DHCP 下发 192.168.4.1；`www.iflytek.com` A 返回热点地址，其他域名正常解析；停止/失败路径恢复公共 DNS；`/api/log`、`/api/monitor` 出现 DNS/TLS/HTTP 记录且日志有界 |
| 门户 Host/路径别名 | 分别用 `192.168.4.1`、同一 `/24` 内的 `192.168.4.x` 和 `www.iflytek.com` 访问同一路径：未登录 `/` 都跳 `/login`，登录后 `/` 都是桌面而非 `/web` 代理落地页，`/login`、`/chat`、`/monitor`、`/ai`、`/api/*` 的页面/响应一致；伪造后缀、非默认端口和跨 Host/scheme Origin 的写请求被拒绝；Cookie 不跨 Host 泄漏 |
| HTTP 改写代理 | 登录后的 `/web` 等显式代理路径能改写 HTML/CSS、取正文/原字节、`/fresh/` 绕缓存，与别名 Host 无关；重复访问命中缓存，PSRAM 满/并发时无空指针或二次释放；别名访问本地 `/api/*` 仍受同一账户/角色门禁约束 |
| TLS 嗅探/门户与中继 | 无 `portal_tls` 时测 443 的 `www.iflytek.com` 登录、桌面、同步页面/API 和 CA 下载，验证 8 KiB 表单上限及异步流转 HTTP；非目标 SNI 透传和 DoT 853 记录。有 `portal_tls` 时测原生 HTTPS 的 Alias/Local 相同路径和完整异步能力，旧 443 嗅探停用而 HTTP 门户/DoT 仍可用；443 明文不转发 |
| 多出口策略/第二 STA | 配置 S3 STA 后设置 `default` 规则，用 `/api/net/probe` 和实际连接确认源地址/接口属于 STA，C5 规则仍走 C5；STA 离线回退 C5 且 `fell_back` 为真，重启规则保留；测试 C5 DNS/NAPT 仍工作且删除/忘记 STA 不影响 C5。另确认同一规则不会把网页代理改走 STA（见 2026-12-21 清单） |
| C5 配网 | 扫描完成序号、连接/断开、换 AP、DHCP 更新、上行掉线恢复 |
| 存储 | 不同版本数据读取、异常重启/掉电恢复、挂载失败不误格式化 |
| A/B OTA | 合法签名、错签名、截断、同长度错内容、错误项目镜像、掉电与启动回滚 |
| 本机 TLS | 正确证书可用、过期/错 SAN 失败、密钥缺失不静默降级 |

最后进行至少 24 小时混合负载，交替执行页面请求、模型流、音乐、备份、C5 断网/重连。记录异常复位、栈最低余量、连接/worker 是否回收，以及热身后的堆趋势。每次故障都保留固件身份和触发过程，修复后复测相关路径。

## 2026-12-21 网关、流式与白名单实板清单（未执行）

以下项目针对新的分区/网关版本；主机 43/43 与构建通过不代替本节。当前没有带目标 USB 端口的板连接，旧板也已不在可访问网络。

| 项目 | 实板验收要求 |
|---|---|
| 分区扩容迁移 | 先用旧固件备份可读回的数据；核对目标板与布局，写匹配的新 bootloader/分区表/app 和初始化文件系统；启动后串口确认 LittleFS 挂载，恢复数据逐类检查。验证 factory→新布局及旧 A/B→新布局都需 USB，不做未经备份的擦写；检查剩余分区与 NVS 保留项 |
| 网关入口与导航 | 登录后 `/` 仍为桌面，桌面“网页访问”/`/web` 显示网址输入和快捷站点；`/__ifly/web?u=`、路径式 URL、`/web/gateway`、`/__ifly/go` 对 GET 生效；未登录/普通 member 访问受同一门禁。测试静态页、图片/CSS/脚本、查询参数、相对链接、表单 GET/POST/multipart、meta 刷新、302 上游跳转、JS `fetch`/XHR/History 页面；记录被 SPA 逃出、脚本读 `document.cookie` 或 WebSocket/Service Worker 失败的站点，不把它们标为全兼容 |
| Cookie 与缓存边界 | 两个登录账户访问同一站点时 Cookie 不互串、不把门户 sid 发给上游；上游 Set-Cookie 后跳/再次访问生效，退出/过期清理；带 Authorization 或 POST 的响应不进入共享缓存；PSRAM 压力下无空指针、二次释放或截断后的错误 status/Length |
| 流式 Range/206 | 用会发 Range 的视频/音频播放器及 curl 字节范围请求，分别走 `/__ifly/web` 和直连原始媒体：对照上游 206/200、Content-Range/Content-Length 与 chunked 完整性；播放中取消、重新拖动、断流、上游重定向，观察 CAPTURE worker 回收、内存与连接关闭；旧 TLS 门户和原生 HTTPS 两种栈各测一遍。播放 20 秒空闲以上确认超时/恢复，记录长视频是否占满并发与吞吐 |
| 域名白名单 DNS/HTTP | 管理员设置页和 `/api/net/domain` 验证增/删/禁用/清空在重启后保持；命中与未命中、子域/伪造后缀、quiet 域名和 `www.iflytek.com` 的 A 响应；普通 HTTP 命中 Host 正确 302 到别名网关，未命中不越权；捕获停止/失败恢复 DHCP 公共 DNS |
| 白名单 HTTPS/443 状态 | 无 `portal_tls` 时，对表内域名直连 HTTPS 应为上游真实证书并完成握手，对表外域名连接应被断开，`www.iflytek.com` 仍进本地实验门户且不误放行；有 `portal_tls` 时确认 443 由原生 HTTPS 独占、网页 SNI 放行不生效，DoT 853 和 HTTP 网关主动 HTTPS 抓取分别记录。确认没有把 SNI 嗅探结果或旧实验 CA 说成可信公共 CA |
| 网页代理固定 C5 与回归 | 在 S3 STA 在线且存在匹配 `default` 规则时，分别用 HTTP、HTTPS buffered 和媒体 Range/206 请求网页代理；在 C5 侧抓包/转发统计确认流量经 SDIO，S3 STA 侧不应出现这些代理上游连接。临时断开 C5，网页代理应失败而不是改走 STA；`/api/net/probe` 的显式 `default` 仍应走 STA（此对照用于证明修的是 WebProxy 而不是全局废掉多出口）。不影响 AP C5 NAPT/DNS；重新跑别名根桌面、捕获日志、AI/云校验、升级签名与回滚基线，记录固件 SHA-256、串口日志、真实结果与未解决站点 |
