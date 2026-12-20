# 20 MHz / 4-bit SDIO 优化记录

日期：2026-12-19（Asia/Shanghai）。本轮完成代码与本机验证，未烧录、未重分区、未擦除。没有实板吞吐或 24 小时稳定性结论。

## 流量路径与性能边界

- AP 客户端访问 S3 本地页面、文件或 `/api/echo`：主要经过 S3 Wi-Fi、lwIP、HTTP 与存储，不经过 SDIO。
- S3 应用访问外部 AI、音乐或云服务：经过 S3 lwIP → SDIO → C5 lwIP/NAPT → C5 STA，批量与信用优化作用在这里。
- 现有 SDIO bench：经过协议与 IP 回环，不能称为裸 SDIO 带宽。

后续热点联网修复已启用 IPv4 转发：AP 客户端 → S3 NAPT → SDIO → C5 NAPT → STA。实现与本机验证见 [热点共享上网](ap-internet-sharing.md)。本地页面仍不经过 SDIO，其结果不能全部归因于 SDIO。

20 MHz × 4 数据位 = 80 Mbit/s，即 10 MB/s 原始数据位率；它未扣除命令、CRC、方向切换、描述符回收、协议封装、TCP ACK、Wi-Fi 和应用处理。总线的读写共享这个预算，不能把它作为单向应用吞吐承诺。保持 20 MHz/4-bit 启动优先和失败降档，没有启用未经本板负载验收的 40 MHz。

## 实现

| 路径 | 改动 | 意义与限制 |
|---|---|---|
| 协商 | C5 发布带版本和校验的 8 字节能力记录；S3 显式确认批量模式 | 使用真实 RX DMA 大小计算信用，修复 host 128B / slave 512B 的失配 |
| S3 → C5 | 整个以太网包先完整编码，再按待发队列合并为最多 4096B 批次 | 多个旧协议帧复用一次 ESSL 提交，保持 MTU 和版本 1 帧格式 |
| C5 → S3 | 单个以太网包的两个片段共用一个 1560B DMA 槽，一次入驱动队列 | 不会因为第二片抢不到槽而只发送前半包；保留两槽供控制消息 |
| 信用与背压 | DATA 始终保留两个 RX 信用，沿用 ESSL 缓存计数，仅不足时刷新 | 信用不足返回 Busy，S3 保留待发数据，不把正常背压计为丢包 |
| DMA 与解析 | C5 每个 RX descriptor 喂完立即归还；两端流式解析任意切分、padding、多帧 | 保留每帧 CRC 校验；C5 dispatcher 使用队列中已经验证的帧，不重复扫描 CRC |
| 调度 | S3 RX/TX 各约 2ms 服务预算；接收入栈任务高于搬运任务；忙时及时继续 | 避免每轮固定休眠 1ms；S3/C5 满载每约 20ms 允许 idle 运行 |
| 恢复 | 启动探针经过 ESSL 记账，每次换档重新复位 C5；DATA 半包总线失败停止继续发送并重建链路 | 不能在已消耗信用未知时盲目重发 |
| C5 重组 | feed、过期清理同属 dispatcher；正常分片不再周期打印 UART | 降低竞态风险和持续吞吐的日志开销 |
| S3 AP/TCP | TCP 发送/接收窗口 17520 → 65535B，Wi-Fi TX BA 窗口 6 → 9 | 也作用于 AP 本地 TCP；高并发内存与收益仍需实板核对 |

C5 的 16 个 TX 槽由每槽 1034B 数据区扩大为 1560B，结构对齐后新增约 8.4KiB 静态 DMA SRAM。RX 仍默认 16 × 512B。大窗口按活动连接消耗更多内存；需同时观察 internal 最大连续块、DMA 和 PSRAM，不能只看总 free heap。

批量缓冲无动态分配；S3 排队内容在 PSRAM 环内，只有出队前完成发送或明确计入失败。有效协议帧即使下游队列拒收，也不误报成 CRC 错误。

## 固件配对

本轮 S3 与 C5 应作为匹配的一组升级，升级间隔不进行网络负载。新 S3 可对没有能力记录、RX=128B 的原版 Arduino 配套 C5 使用单帧兼容路径。早期原生 C5 若已改成 512B 却没有能力记录，不能假定与自动回退 128B 的 S3 正确配对；旧 S3 同样不理解新 C5 的 512B 信用。能力寄存器读取出错或带有本协议签名但校验失败时，拒绝以猜测的缓冲大小开启链路。

维持现有 factory app 和 LittleFS 偏移。A/B 镜像只用于已经完成相应布局迁移的设备；本轮未执行布局迁移。产物大小和 SHA-256 见 [native-validation.json](native-validation.json)。

## 可重复验证

本机命令（从仓库根目录执行）：

```powershell
./build.ps1 s3
./build.ps1 s3-ab
./build.ps1 c5
python tests/host/run_tests.py
python tests/host/run_tests.py --sanitize sdio_transport proto_codec c5link_core proto_data essl_credit
python -m unittest discover -s tests/host -p test_s3_http_bench.py
```

结果：三镜像构建成功；38/38 主机 suites；5/5 ASan/UBSan suites；6/6 HTTP 压测器协议测试。新 stream/packing suite 包含 93304 检查，覆盖所有 14..1518B 帧长、代表尺寸的全部切分点、1..8192B 读取块、连续不同内容的 200 包、控制消息穿插和损坏恢复。实际 vendored ESSL 驱动的 26 项模型检查验证缓存信用复用、控制预留、无信用不写 FIFO、4096 计数回绕、寄存器错误和中途写失败；模型测试不验证真实 SDIO 时序。

日志：`s3-sdio-perf.log`、`s3-ab-sdio-perf.log`、`c5-sdio-perf.log`、`host-sdio-full.log`、`host-sdio-sanitize.log`、`bench-sdio-protocol.log`。

## 板上测速

连接 S3 AP 并登录，将已有会话放入本地 `ESP_BENCH_COOKIE` 环境变量。以下使用已部署的鉴权二进制 echo；不把 Cookie 写进命令或报告：

```powershell
python tools/s3_http_bench.py http://192.168.4.1/api/echo --echo-bytes 65536 --clients 1 --count 200 --rounds 3 --connection keepalive --output ap-echo-c1.jsonl
python tools/s3_http_bench.py http://192.168.4.1/api/echo --echo-bytes 65536 --clients 4 --count 200 --rounds 3 --connection keepalive --output ap-echo-c4.jsonl
```

HTTPS 部署使用实际 HTTPS 地址及正确 CA 文件；保留证书校验。输出文件必须不存在。报告的 `body_mbps` 是成功响应正文位数除以整轮总时长；echo 整轮包含上传、服务器处理和下载，不能当作单向 AP 速率，更不经过 SDIO。每次响应均核对 SHA-256。

用相同板、供电、客户端位置、信道与固件配对执行 A/B/B/A。外部服务场景另固定 C5 的信道/RSSI、内容、服务端和 TLS 复用情况；并分别保存 SDIO bench 与真实应用结果。监测 `/api/status` 的 `c5link`：

- `khz=20000`、`width=4`、`batch_enabled=true`、`peer_rx_buffer=512`、`batch_limit=4096`。
- `tx_batches`、`tx_frames`、`tx_queue_depth`、`tx_queue_peak` 和 `tx_deferred` 的增量；deferred 是背压次数，可大于数据包数。
- tx/rx dropped、errors、resets、RTT 和 HTTP P95/P99；持续负载后队列应能排空。
- internal free/min/largest、DMA 和 PSRAM；多客户端、模型流、音乐 Range、配网恢复并行时仍能工作。

实际收益必须依据这些测量，当前不宣称已跑到硬件上限或提升特定百分比。完整故障与长期验收步骤见 [native-hardware-validation.md](native-hardware-validation.md)。
