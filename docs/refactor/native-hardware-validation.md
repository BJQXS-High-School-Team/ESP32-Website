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
| HTTP 改写代理 | 登录后的本地 `/web` 与公开 80 入口都能改写 HTML/CSS、取正文/原字节、`/fresh/` 绕缓存；重复访问命中缓存，PSRAM 满/并发时无空指针或二次释放；公开 Host 不能访问管理 API |
| TLS 嗅探/门户与中继 | 无 `portal_tls` 时测 443 的 `www.iflytek.com` 门户/CA、非目标 SNI 透传和 DoT 853 记录；有 `portal_tls` 时确认原生 HTTPS 不受扰、443 嗅探停用而 HTTP 代理/DoT 仍可用；443 明文不转发 |
| 多出口策略/第二 STA | 配置 S3 STA 后设置 `default` 规则，用 `/api/net/probe` 和实际连接确认源地址/接口属于 STA，C5 规则仍走 C5；STA 离线回退 C5 且 `fell_back` 为真，重启规则保留；测试 C5 DNS/NAPT 仍工作且删除/忘记 STA 不影响 C5 |
| C5 配网 | 扫描完成序号、连接/断开、换 AP、DHCP 更新、上行掉线恢复 |
| 存储 | 不同版本数据读取、异常重启/掉电恢复、挂载失败不误格式化 |
| A/B OTA | 合法签名、错签名、截断、同长度错内容、错误项目镜像、掉电与启动回滚 |
| 本机 TLS | 正确证书可用、过期/错 SAN 失败、密钥缺失不静默降级 |

最后进行至少 24 小时混合负载，交替执行页面请求、模型流、音乐、备份、C5 断网/重连。记录异常复位、栈最低余量、连接/worker 是否回收，以及热身后的堆趋势。每次故障都保留固件身份和触发过程，修复后复测相关路径。
