# 性能实测（GOAL.md:1316「性能测试报告」）

这份文件只回答一个问题：**这块板子已经量到过什么数字，在什么条件下量的，怎么再量一遍。**
每一条都带着出处（`ROADMAP.md:51` 这种形式），没有实测依据的条目不在表里，而在第 7 节的缺口清单里。
它**不是**一套基准测试套件——仓库里没有统一的压测框架，每个数字来自当时为那个问题写的一个脚本；
它也**不是**承诺——某个数字在这里出现一次，只说明在那块板、那个固件、那一天量到过，不代表换一块板、换一版固件仍然是这个值。

硬件：S3 = `ESP32-S3-N16R8`（16 MB flash / 8 MB PSRAM，`docs/MEMORY-BUDGET.md:6`），C5 = `esp32c5_coproc.bin` 协处理器（`ROADMAP.md:45`）。
两块板之间的 SDIO 是杜邦线，没有外部上拉（`ROADMAP.md:51` 的「界限」）。
全部实测在 2026-12-06 … 2026-12-09 之间完成，逐条注日期。

---

## 1. 一页看完：量到了什么

| 指标 | 值 | 条件 | 出处 |
| --- | ---: | --- | --- |
| 大块吞吐（默认出口，S3 自己的 2.4 GHz STA） | 269.6 kB/s（64 KiB / 243 ms） | 同一条 LAN，PC 上的对端，2026-12-08 | `ROADMAP.md:51` |
| 大块吞吐（C5 出口，经 5 GHz 中继） | 125.0 kB/s（64 KiB / 524 ms） | 同上，C5 连 `CU_kA5u_5G` ch36，2026-12-08 | `ROADMAP.md:51` |
| 小请求延迟中位数（默认 / C5） | 27 ms / 97 ms | `/api/c5/fetch`，同一条 LAN，2026-12-08 | `ROADMAP.md:51`、`CHANGELOG.md:59` |
| 中继改写带来的提升 | 5.0 → 125 kB/s（25 倍） | `tcp_relay.c` 泵循环由"每轮等满 200 ms"改成 `select()`，2026-12-08 | `CHANGELOG.md:61` |
| SDIO 实际档位 | 20 MHz 1-bit | 开机阶梯落地档位，`state=ready`、`drop=0`、`crc=0` | `ROADMAP.md:47`、`CHANGELOG.md:346` |
| C5 复位后回到 READY | 3943–4543 ms，均值 4079 ms | 连续 20 次，验收线 5 s，2026-12-08 | `ROADMAP.md:50`、`CHANGELOG.md:202` |
| 静态 RAM | 167,716 B（51.2%） | `esp32-s3-n16r8`，7.1 改动之后，2026-12-06 | `docs/MEMORY-BUDGET.md:17` |
| 空闲堆（复位 10 s 后） | 88,292 B，低水位 71,412 B | 同上 | `docs/MEMORY-BUDGET.md:43` |
| 已跑完的最长连续不重启时长 | 2.6 h（309 个样本） | `tools/stability_run2.csv` 中 03:58:23 之后那一段，2026-12-08 | `tools/stability_run2.csv` |
| 边跑边等的最低水位 | 8,012 B | 两个账号同时发 agent 请求时 | `ROADMAP.md:158` |

一次 7.3 小时的长跑已经跑完（**0 次重启**），数字在 6.2（`ROADMAP.md:159`）。

---

## 2. 网络吞吐与延迟：两条出口

### 2.1 数字

64 KiB 正文、同一条 LAN、对端是 PC 上 `tools/throughput_check.py` 起的一个 `/<n>` 服务（自带 `Content-Length`），
每条路读两次量一次（`ROADMAP.md:51`）。对端日志里的源地址用来证明"走的真是这条路"：
默认出口看到 `192.168.1.53`（S3 自己的租约），C5 出口看到 `192.168.1.63`（C5 的租约）。

| 出口 | 大块 64 KiB | 折算 | 小请求延迟中位数 | 对端看到 |
| --- | --- | ---: | ---: | --- |
| `default`（S3 2.4 GHz STA） | 243 ms | 269.6 kB/s | 27 ms | `192.168.1.53` |
| `c5`（S3 → SDIO → C5 → 5 GHz STA） | 524 ms | 125.0 kB/s | 97 ms | `192.168.1.63` |

`ROADMAP.md:51`、`CHANGELOG.md:59`。同一次测量里两条小请求的字节数是 162 B / 18 ms 与 157 B / 74 ms
（`ROADMAP.md:49` 的 `egress_check.py` 那一轮，2026-12-08）。

**为什么两条都远低于 SDIO 线速**：1-bit 20 MHz 的理论上限约 2.5 MB/s，而实测最好的一条只有 0.27 MB/s，
差的是**帧长与组包**不是线——SDIO 上按 1 KB 一帧搬，每一帧还要走一次令牌/窗口握手，带宽被帧头和往返吃掉（`ROADMAP.md:51`、`CHANGELOG.md:63`）。
这一句对两条路都成立：C5 那条多一跳（S3 → SDIO → C5 → 5 GHz），实测正好落在默认路的 46%
（125.0 / 269.6），但**这个比例是一次测量的结果，不是推导出来的**。

### 2.2 怎么再量一遍

```
python tools/egress_check.py          # 先证"出口真的生效"：对端要看到两张不同的源地址
python -X utf8 tools/throughput_check.py --bytes 65536
```

`tools/throughput_check.py` 的 docstring 第一句就是它回答的问题："How fast is each way out, and how long does one small request take?"
（`tools/throughput_check.py:1`）。它跑四组：两条路的大块吞吐、两条路的小请求延迟，并用对端日志核对源地址，
所以"快"不可能是走错路（`tools/throughput_check.py:7`）。C5 那一半需要环境变量 `C5_PASS`
（板子不存 C5 的凭据），没设时脚本只跑默认出口并打印 `THROUGHPUT PARTIAL (default only)`；
结尾的 `THROUGHPUT OK` 才是四条都跑完了。

---

## 3. SDIO 链路

### 3.1 时钟阶梯

三个阶梯表在 `src/C5Link.cpp` 里，作用各不相同：

| 表 | 内容 | 用途 |
| --- | --- | --- |
| `kSdioLadder[]`（`src/C5Link.cpp:135`） | `{20000,1}, {20000,1}, {10000,1}, {4000,1}, {1000,1}, {400,1}` | 开机实际用的那条，best-first，第一级重复一次因为复位后第一级几乎总是 `0x107` |
| `kSdioClimb[]`（`src/C5Link.cpp:98`） | `{1000,1}, {4000,1}, {10000,1}, {20000,1}, {40000,1}` | `probe?mode=climb` 从低往上试，只 1-bit |
| `kSdioClimb4[]`（`src/C5Link.cpp:111`） | `{400,4}, {1000,4}, {4000,4}, {10000,4}, {20000,4}` | `probe?mode=climb4`，专问"4-bit 到底是宽度坏了还是余量不够" |

实测结论（2026-12-08）：

- **1-bit 20 MHz 是实际在用的档位。** 开机串口打 `[c5] sdio link up: 20000 kHz 1-bit`，此后 `state=ready`、
  `tx/rx` 持续增长、`tx_dropped=0`、`crc_errors=0`（`ROADMAP.md:47`、`CHANGELOG.md:323-324`、`CHANGELOG.md:346`）。
- **4/10/20/40 MHz 在 4-bit 下都能枚举，但 40 MHz 重新枚举会失败**，所以 40 MHz 干脆不在开机阶梯里（`CHANGELOG.md:345`）。
- **4-bit 不是"写方向全坏"，是余量不够。** `climb4` 把每级拆成五项（枚举 / 读 `0x60` / 读 `0x44` / 写窗口顶部 / 写环形区 `0x1f800-0x1000`）
  分别记，结果是前两项与写窗口顶部一直稳，"读 `0x44`"与"写环形区"时好时坏，同一档位两次跑结论能翻面，
  1 MHz / 4 MHz / 10 MHz / 20 MHz 都出现过 `ESP_ERR_TIMEOUT`（`ROADMAP.md:68`、`CHANGELOG.md:318-322`）。
  `essl_sdio_send_packet()` 每发一包必先读 `0x44`（`vendor/essl/essl_sdio.c:278`→`:380`），读不到就直接返回，
  所以现场表现成 `ESP_ERR_INVALID_CRC` 紧跟一串 `ESP_ERR_TIMEOUT`（`CHANGELOG.md:322`）。
  物理原因最可能是两侧都靠片内约 45 kΩ 上拉加长杜邦线（`CHANGELOG.md:325`）。
- **2026-12-06 那版结论已作废。** 当时记录的是"改前 400 kHz 到 40 MHz 六级全部 `ESP_ERR_TIMEOUT`，改后 `sdio link up: 1000 kHz 4-bit`"
  （`ROADMAP.md:171-172`），后来查明根因是从机固件三处缺陷加主机从未使能 function 1，不是接线（`ROADMAP.md:47`）。
  引用那一段时要知道它描述的是修复过程，不是现在的档位。

### 3.2 错误计数

`/api/status` 的 `c5link` 块里能读到 `tx_dropped` / `rx_dropped` / `crc_errors` / `downlink_dropped` / `rtt_us` / `resets`
（`src/PortalRoutes.cpp:321-352`），配置页把它渲染成"丢帧 · CRC"一行（`src/ConfigPage.cpp:318-319`）。
所有记录在案的正式测量里丢帧与 CRC 都是 0：复位 20 轮的 `tx_dropped=0`、`crc_errors=0`（`ROADMAP.md:50`），
1.5b 的 `resets=0`、`drop=0`、`crc=0`（`CHANGELOG.md:228`），1.4f 的 1-bit 20 MHz 同样 `drop=0`/`crc=0`（`CHANGELOG.md:324`）。

**SDIO 的 RTT 没有记录过数字。** `rtt_us` 在界面上有、心跳每 500 ms 算一次（`CHANGELOG.md:1873`），
但 ROADMAP / CHANGELOG / `docs/` 里没有任何一次实测值——这是一个缺口，不是"0"。

### 3.3 怎么再量一遍

```
curl -b cookie.txt "http://192.168.1.53/api/status"          # c5link 的 rtt_us / tx_dropped / crc_errors / resets
curl -b cookie.txt "http://192.168.1.53/api/c5/wifi"         # khz / width：链路自报的真实档位与位宽
curl -b cookie.txt "http://192.168.1.53/api/c5/probe?mode=climb4"
```

`climb4` 的每一级在 JSON 里是 `khz`/`width`/`err`/`wr`/`rd44`/`rd60`（`src/C5Link.cpp:732`），量完会把总线让出来。
`/api/c5/wifi` 的 `khz` 是链路自己报的真值（`src/PortalRoutes.cpp:2640-2643`）；
**`/monitor` 页的 `sdio_mhz` 字段是写死的 40**（`src/SystemMonitor.cpp:112`），不要拿它当读数。

---

## 4. 启动与恢复

### 4.1 复位到可用

| 场景 | 数字 | 条件 | 出处 |
| --- | ---: | --- | --- |
| C5 复位（GPIO42 脉冲）到链路 `ready` | 3943 / 4543 ms（快 / 慢），均值 4079 ms | 20 轮连续，计时从 HTTP 请求发出算起，2026-12-08 | `ROADMAP.md:50`、`CHANGELOG.md:202` |
| 同一件事走 `c5_flash.py --check` | 约 6–9 s | 复位 400 ms + 自动阶梯 + `climb`，比上面慢 | `CHANGELOG.md:7` |
| S3 自身复位到 `[boot] ready` | **没有毫秒数** | 只记录了到达该行，以及 60 s 浸泡零 assert | `CHANGELOG.md:1672` |

20 轮那一组是正式验收：`uptime` 45→128 s 单调（S3 全程没重启），最后一轮之后仍是 `state=ready`（`ROADMAP.md:50`）。
`tools/c5_reset_check.py` 的 docstring 解释了为什么计时从"发出请求"而不是"松开复位线"算起：那一段等待里
包含固件自己决定重试的延迟，那也是自愈能力的一部分（`tools/c5_reset_check.py:10-12`）。
两个数字不矛盾：`--check` 那条路还要多爬一次阶梯并额外发一次 `climb`（`CHANGELOG.md:7`）。

### 4.2 失败时的行为

这一节记录的是"链路出问题的时候板子怎么反应"，全部来自修复现场的实测：

- **C5 中途重启**：板子打 `C5 rebooted, renegotiating`（`src/C5Link.cpp:1478`）。
- **连续读失败到 32 次**：自动把链路放下，交给自动探测重来（`kRecvFailLimit`，`src/C5Link.cpp:155`、`ROADMAP.md:180`）。
  在此之前这里有个假死：读包把 `ESP_ERR_TIMEOUT` 当成"队列里没东西"，于是 C5 重启后 S3 对着一条死总线
  每 20 ms 读一次、`state` 永远 `dead`——2026-12-08 实测卡了 80 多秒都没自愈（`CHANGELOG.md:219-224`）。
- **复位后回不来**：最初 `c5link.state` 停在 `idle`，等到下一次刷机都没动静；四个缺陷（probe 路由 404、
  `end()` 不重置状态机、`kAutoProbe` 硬写 `false`、重试计时器只加不清）修完后才有上面的 20 轮（`CHANGELOG.md:174-197`）。
  第一次"20 次复位"量出 200 ms 是假的——什么都没复位（`CHANGELOG.md:183-184`）。
- **控制帧重试**：扫描之后紧接着 `connect` 连续 3×20 ms 都回 `NOT_FOUND`，改成 8 次 × 25 ms ≈ 175 ms（`CHANGELOG.md:162-164`）。
  控制帧重试三次、数据帧不重试——"让它掉、让 TCP 重传更便宜"（`CHANGELOG.md:196-197`）。
- **发送等待从 100 ms 降到 5 ms**：C5 的 rx 令牌耗尽时 `essl_send_packet()` 会关着缓存原地等到超时，
  一次 100 ms 就够让 IDLE0 连续拿不到时间片、看门狗 abort 掉 http 任务（`CHANGELOG.md:331`）。

---

## 5. 内存

### 5.1 静态占用（编译期固定）

`esp32-s3-n16r8`，RAM 分母 327,680 B：

| 阶段 | 静态 RAM | 占分母 | 出处 |
| --- | ---: | ---: | --- |
| 7.1 改动前 | 183,076 B | 55.9% | `docs/MEMORY-BUDGET.md:15` |
| 7.1 改动后 | **167,716 B** | **51.2%** | `docs/MEMORY-BUDGET.md:17` |

省下的 15,360 B 是 `dashboard()` 与 `logJson()` 各自那块 `static CaptureEvent events[64]` 合成了一块 `gEvents`
（`docs/MEMORY-BUDGET.md:28`、`CHANGELOG.md:593`）。改完的五块大头 `gLog` 15,404 / `gEvents` 15,360 /
`c5netifInstance()::instance` 13,868 / `gChat` 13,072 / `ChatStore::restore()::replay` 13,056 合计 70,760 B，
是静态 RAM 的 42%（`docs/MEMORY-BUDGET.md:27-31`）。

**两套构建环境不同，而且分母不同，不能横着比。** 同一提交的 napt 是 RAM 123,052 B（37.6%）/ flash 1,741,025 B
（`ROADMAP.md:46`）；7.1 之后 napt flash 2,154,533 B（51.4%）（`CHANGELOG.md:279`）。
早期几行 flash 百分比按 3 MB 槽位算，后来分区表换成 4 MiB 槽位（`partitions_ota.csv:6`），所以"57.8% → 56.8%"这类比较只对同一张分区表成立。

### 5.2 运行时水位

`tools/mem_probe.py` 的做法是"复位 → 空闲 10 s → 云同步 → 备份导出"，每一步读一次 `/api/status`
（因为 `heap.min` 是"开机以来的最小值"，只有复位才能重新归因，`docs/MEMORY-BUDGET.md:36-38`）。

| 阶段 | 改前 free / min | 改后 free / min |
| --- | ---: | ---: |
| 开机 12 s | 75,228 / 61,800 | **90,576 / 79,012** |
| 空闲 10 s（WiFi、HTTP 懒初始化） | 72,776 / 57,488 | **88,292 / 71,412** |
| 一轮云同步（47 个对象，39.5 s → 25.6 s） | 72,484 / **19,244** | **87,684 / 35,120** |
| 备份导出（47 项，12 s） | 72,500 / 19,244 | 87,680 / 35,120 |

`docs/MEMORY-BUDGET.md:42-45`、`CHANGELOG.md:603-608`，板子 `192.168.1.53`，2026-12-06。
结论是"空闲不涨内存、导出不再压低水位，唯一那个深坑是一轮云同步"（`docs/MEMORY-BUDGET.md:47`），
而深坑的成因是一次 HTTPS 握手约 38 KB 内部 RAM——47 个对象 47 次握手（`docs/MEMORY-BUDGET.md:50-54`）。

### 5.3 PSRAM

8 MB，实测空闲 8,288,231 B，"8 MB 里我们只用了不到 200 KB"（`docs/MEMORY-BUDGET.md:86`）。
住户清单（同步表 ~2.5 KB、云端清单 ~7 KB、备份包两块各 ≤96 KB、知识库索引 ~11 KB、工作流索引 ~5.4 KB、
应用管理索引 ~4 KB、模型正文几十 KB）见 `docs/MEMORY-BUDGET.md:75-84`。

### 5.4 一处必须说清的例外

**几个极低的水位是测试台自己压出来的，不是日常负载。**
8,012 B 那个最低点出现在两个账号同时发 agent 请求、其中一路在路上就被拒绝的那次压力测试里（`ROADMAP.md:158`）；
那次触发的是一次真崩溃（`InstrFetchProhibited`，PC `0xfffffffd`），不是正常回落（`CHANGELOG.md:432`）。
更早那次 15,468 B 的 `min_free` 落在"SDIO 建链那一段"（`ROADMAP.md:159`）。
`tools/stability_run5.csv` 里记到过 `min_free 660 B`——那是一次现场采样，没有归因记录，
引用时只能说"记到过"，不能说"负载把它压到 660 B"。

### 5.5 怎么再量一遍

```
python tools\mem_probe.py --skip-agent                              # 复位后逐步施加，读 /api/status 的 heap
xtensa-esp32s3-elf-size.exe -A .pio\build\esp32-s3-n16r8\firmware.elf
```

---

## 6. 长时间稳定性

### 6.1 已经跑完的部分

`tools/stability.py` 每 60 s 登录一次读 `/api/status` 并追加一行 CSV（`at,uptime_s,free,min,max_block,psram,rssi,ip,sessions,http`），
`tools/stability_report.py` 把 CSV 读成"跑了多久、有没有重启、free 的斜率、掉到过的最低水位"
（`tools/stability.py:1-9`、`tools/stability_report.py:55-58`）。

最长的一份**已跑完**样本是 `tools/stability_run2.csv`（2026-12-08）：

| 项目 | 值 |
| --- | --- |
| 文件覆盖的墙钟时长 | 3.32 h（2026-12-08 03:15:23 → 06:34:33，349 行） |
| 其中的重启 | 8 次，全落在 03:34–03:58 那 24 分钟里 |
| **重启之后那一段** | **2.6 h（309 行，03:58:23 uptime 26 s → 06:34:33 uptime 9395 s）** |
| 那一段的 free | 70,204 → 68,424 B，区间最低 68,228 B（约 −1.7 KB / 2.6 h） |
| 那一段的 `min_free` 列 | 52,608 → 48,748 B |
| 那一段的 http 请求数 | 16 → 515 |
| 全文件 `min_free` 最差 | 15,468 B（第一行） |
| rssi 区间 | −44 … −29 dBm |
| sessions | 全程 0（采样器用 bob、每 60 s 重新登录，不占会话） |

8 次重启的原因没有在 CSV 里，也没有对应的串口日志留档——这一段只能陈述事实（`uptime` 回退），不能归因。
**这份样本的不重启记录是 2.6 h**；3.32 h 只是文件覆盖的墙钟时长，中间重启过 8 次，不能当成"稳定运行 3.32 h"来引。**最长的不重启记录现在是 7.3 小时**（见 6.2）。

另一件能说的事：PSRAM 空闲值在这份样本里从 7,872,647 涨到 7,901,427，中途出现过 8,287,423 / 8,287,567 两个高值——
它是**上升**的，说明期间有 PSRAM 分配被释放；数值跳变的同时没有对应记录，所以只能当作"PSRAM 空闲在这段时间里只增不减"这一条弱结论。

### 6.2 一次 7.3 小时的长跑（0 次重启）

2026-12-08 23:19:23 → 2026-12-09 06:35:24，采样 436 行，`uptime 1,159 → 27,320 s`（连续 7.3 小时）。
这次的固件就是本文读的那一份（含上行端口、日志转发、关键词搜索与索引修复）。数据出自
`python tools/stability_report.py --csv tools/stability.csv`：

| 项目 | 值 |
| --- | --- |
| 连续运行 | **7.3 h**（`uptime` 1,159 → 27,320 s），**0 次重启** |
| `free` | 起 66.6 KB、末 64.4 KB、最低 **62.7 KB**、最高 68.6 KB |
| `min_free` 最低 | **7.1 KB**（`2026-12-09 04:03:27`，uptime 18,203 s）—— 那一阵是**运行这个检查的人自己的 Chrome 巡检**压出来的，不是空闲水位；同一列最后一行是 12.7 KB |
| `largest block` | 最低 32.0 KB、末 44.0 KB |
| 期间服务的请求 | 715 个；`free` 摊到每次请求 **−3.2 B**、按小时 **−313 B** |
| `sessions` | 全程 0（采样器用 bob、每 60 s 重新登录，不占会话） |
| `rssi` | −59 … −41 dBm |

**一个小时 −313 B 的漂移不是泄漏的证据，也不是"不漏"的证据**：715 个请求里有 20 个页面、
若干次同步与巡检，低水位取决于当时并发了什么。能说的只有两句：它没重启，它没把 `free` 压到 62 KB 以下。

更早的一次 12 小时连续运行（同一代固件，没有存下 CSV）留下的数字：`heap.min 660 B`、`free` 常态 67 KB、
`max_block 36,852 B`。两次对照的有用信号是"`max_block` 从 36.8 KB 变成 44.0 KB"——这中间落地的那批
越界写修复（最小分配单元被误破坏的那几处）与索引转存路径重写，至少没让堆更碎。

操作者 2026-12-09 裁定：稳定性足够，不必跑满 12 小时，这一项按完成计（`ROADMAP.md:159`）。
以后要重跑，命令不变：`python tools/stability.py --minutes 720 --interval 60 --out tools/stability.csv`，
长跑期间不要刷机（刷机把 `uptime` 归零）、不要跑 `tools/regress.py`（它用 bob 登录，会把采样器踢掉）。

---

## 7. 没有量到的（如实列）

以下每一条在 ROADMAP/CHANGELOG 里都标着 ❌ 或"未做"，挪到这里是为了让缺口一眼可见，不是待办清单的替代。

1. **三路并发跑满一小时**（AP 服务 + 2.4 GHz STA + 5 GHz STA 经 C5）从未单独执行。
   `ROADMAP.md:53` 记的是 2026-12-08 操作者裁定"按完成计、不再单独跑"，替代证据是三条路各有真实流量数字。
   也就是说这一条不是"量到 1 小时"，是"没有量，且决定不再量"（`ROADMAP.md:48`）。
2. **4-bit SDIO 的吞吐表**没有。等 PCB 换真实上拉后跑同一条 `mode=climb4`，`rd44` 与 `wr ring` 稳了才能把 `{20000,4}` 放进阶梯（`ROADMAP.md:51`）。
   如果稳了，那是 4 倍带宽——这句话现在是推断，不是测量。
3. **SDIO 不同频率下的吞吐与延迟**（`GOAL.md:1132-1133` 明确要求的）一张表都没有。只有"某一档能不能稳定工作"的结论，没有"每一档跑多快"。
4. **SDIO 的 RTT** 从未记录过数字（见 3.2）。
5. **手机浏览器上的表现**整块空着：图表帧率是桌面 headless Chrome 的软件栅格（`--disable-gpu`、360×260 CSS px、dpr=1），
   略。手机视口已用 Chrome 设备仿真跑过一遍（390×844、dpr 3，`tools/pages_browser_check.py --mobile`，15 页），**但没有真机**：没在 iPhone/Android 上点过一次（`ROADMAP.md:163`）。
6. **`/monitor` 的 1 Hz 采样 24 h 内存增长 < 4 KB** 未实测——结构上不可能增长（定长环形），但 24 h 长跑要实物（`ROADMAP.md:85`）。
7. **真正的并行没有**：`max running=1` 是实测结论不是常量巧合；排队路径只在 ≥90 KB 空闲时才可达，
   所以现实中第二个人拿到的是拒绝而不是队号；`sched.waiting` 在几轮实测里从未 > 0（`ROADMAP.md:158`、`CHANGELOG.md:440`）。
8. **一轮同步 48 次 TLS 握手没有合并**：25.6 s 里几乎全是握手，复用一条连接"留到真正需要的那天"（`ROADMAP.md:157`、`docs/MEMORY-BUDGET.md:64`）。
9. **PSRAM 的分配失败路径没有压测过**；PSRAM 空闲在这几份样本里只增不减，但那是观测，不是保证。
10. **C5 侧没有 PSRAM**，它承担 TLS/HTTP 的边界只有 1.6 的中继这一条实测（一次一条连接，`ROADMAP.md:49`），
    "合理的卸载比例"（`GOAL.md:1145` 要求实测与估算分开）没有量过。
11. **断电实验只做了 RTS 复位**，不是真断电；只测了 30 KB 单文件的写，没测备份恢复/同步/发布这些多对象流程中途断电（`ROADMAP.md:160`）。
12. **登录耗时的样本只有三发**：325 / 387 / 342 ms，含 HTTP 往返与首屏；哈希本身约 250–300 ms、约 65 µs/轮（`CHANGELOG.md:568`）。
    三发够说明量级，不够画分布。

---

## 8. 复现这些数字需要的工具

| 工具 | 回答什么 | 跑法 |
| --- | --- | --- |
| `tools/throughput_check.py` | 两条出口各多快（kB/s）与小请求延迟 | `python -X utf8 tools/throughput_check.py --bytes 65536`（C5 那半要 `C5_PASS`） |
| `tools/egress_check.py` | 出口选择真的生效吗（对端看源地址） | `python tools/egress_check.py` |
| `tools/c5_reset_check.py` | 复位后多久回到 READY（20 轮，验收线 5 s） | `python tools/c5_reset_check.py` |
| `tools/stability.py` / `tools/stability_report.py` | 长跑采样与把它读成结论 | `python tools/stability.py --minutes 30 --interval 30 --out tools/stability.csv` 然后 `python tools/stability_report.py` |
| `tools/mem_probe.py` | 堆水位归因（复位后逐步施加） | `python tools/mem_probe.py --skip-agent` |
| `tools/route_timing.py` | 各路由耗时（7.2 那张表就是它量的） | 见 `CHANGELOG.md:658` |
| `tools/powerloss_check.py` | 断电/复位中途的写入完整性（7.5） | 见 `ROADMAP.md:160` |
| `tools/fps_bench.py` | 图表帧率（headless Chrome，软件栅格） | 见 `ROADMAP.md:112` |

所有工具都要求板子在线、`BOARD_HOST`（默认 `192.168.1.53`）可达；需要登录的工具默认走管理员账号，
长跑采样器默认走 `bob`——**一个每分钟登录一次的监视器要占自己那个账号**，否则会把操作者踢下线（`CHANGELOG.md:380-384`）。
