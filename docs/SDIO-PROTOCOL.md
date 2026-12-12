# SDIO 线协议（S3 ↔ C5）

这份文档描述的是**今天代码里实际存在的**那一层线协议：两颗芯片之间每一帧的字节布局、每一条消息的方向与载荷、总线的速率规则、以及数据面把一个 IP 包搬过去的完整路径。它不是教程——不解释为什么要做双 SoC、不讲怎么烧固件、不重复 `ROADMAP.md` 的验收表；那些在 `ARCHITECTURE.md`、`docs/SDIO-DATAPATH-DEBUG.md`、`ROADMAP.md` 里。读者应当是正在改 `protocol/` 或 `firmware/c5/` 的人：需要精确到字节、需要在两端之间判断"这一帧是谁发的、谁该回、多久不回算死"。

文中每个数字都来自代码或某次记录的实测，并在括号里给出行号。凡是从代码里读不出来、只能靠猜的，一律写「未确认」并说明什么能把它定下来。写完这一版的代码状态是 `src/C5Link.cpp` 1577 行、`firmware/c5/main/` 五个 .c 文件。

## 1. 两侧各跑什么、谁先说话

| | S3（主机） | C5（从机） |
|---|---|---|
| 框架 | Arduino / PlatformIO（`src/`、`include/`、`protocol/`） | ESP-IDF 5.5（`firmware/c5/`） |
| SDIO 角色 | SDMMC **host**（`sdmmc_host_*` + vendored ESSL） | SDIO **slave**（`driver/sdio_slave`） |
| 链路策略 | `protocol/c5link_core.c`（无 Arduino/IDF 依赖，纯 C） | `firmware/c5/main/coproc_main.c` 的 `dispatch()` |
| 链路传输 | `src/C5Link.cpp`（ESSL 包边界、GPIO42、时钟阶梯） | `firmware/c5/main/sdio_link.c`（DMA 槽、帧队列） |
| 谁主动发起 | **S3**：复位 C5 → 建总线和 function 1 → 发 `HELLO` | 只回答，外加一条例外：上电后主动发心跳（见下） |

用**共享头文件**保证两侧逐字节一致：`protocol/proto_codec.{h,c}` 与 `protocol/proto_data.{h,c}` 被两边各自编进固件，结构体尺寸在编译期断言（`protocol/proto_codec.c:8-14`：`proto_ack_t 4`、`proto_sta_state_t 44`、`proto_scan_entry_t 42`、`proto_connect_req_t 104`、`proto_ipinfo_t 20`、`proto_link_stats_t 32` 字节，`PROTO_MAX_FRAME == 1034`）。C5 侧通过 `firmware/c5/main/CMakeLists.txt:21-25` 把这两个文件从仓库根目录编进自己的组件。

### 1.1 S3 开机做了什么

1. `C5Link::begin()` 先把 GPIO42 拉低（`src/C5Link.cpp:249-252`）；注释写明了理由：CAS host 还不存在时把线放开，C5 会对着一条没人采样的总线自我介绍。
2. `tryStart()` 内部再打一次复位脉冲：拉低 `kResetHoldMs = 20` ms，释放，**然后**才 `sdmmc_host_init()`（`src/C5Link.cpp:158`、`:460-465`）。顺序反了的话一次失败的 `host.init()` 会把 C5 一直按在复位里。
3. 第一级时钟建好之后 `delay(kBootWaitMs = 2200)` ms 等 C5 的 bootloader 跑完（`src/C5Link.cpp:162`、`:523-534`）。1200 ms 时第一级会回 `ESP_ERR_INVALID_RESPONSE`（`:159-161` 的注释记的就是这件事）。**`ARCHITECTURE.md:235` 仍写 1200，那份文档滞后于代码。**
4. `sdmmc_card_init` → `essl_sdio_init_dev` → `openFunction1()`（自己写 CCCR，见 §4.2）→ 读一次 `0x60`（PKT_LEN）作为"第一条 CMD53"→ 写探针 → 读 `0x44`（令牌）与 `0x60`。
5. `c5link_init()` 进 `IDLE`，`c5link_tick()` 到点发 `HELLO`（`protocol/c5link_core.c:274-276`、`:62-67`）。
6. 收到 `ACK{status=PROTO_OK}` 后进 `READY`，退避清零（`protocol/c5link_core.c:170-172`）。

### 1.2 C5 开机做了什么

`app_main()`（`firmware/c5/main/coproc_main.c:369-440`）的顺序是刻意的：nvs → **`link_init()` 最先**（`:384`，注释 `:383`：S3 释放复位后立刻就会轮询）→ `net_sta_init` → `uplink_netif_start` → 立刻按当前状态 `set_napt` → `tcp_relay_start` → 重组器初始化 → `net_sta_set_rx_cb` → dispatch 任务 → 主循环。

主循环每 `HEARTBEAT_MS = 500` ms 发一条 `PROTO_MSG_HEARTBEAT`（seq 0，载荷是 4 字节全零 `proto_ack_t`，`firmware/c5/main/coproc_main.c:31`、`:433-439`）。**这条心跳不能用 `link_host_ready()` 门住**——该 flag 的意思是"主机说过 hello"，而主机在 ESSL 侧看不到从机有未取走的发送缓冲时写不出第一帧，互相等就是死锁。`:426-432` 的注释记了 2026-12-07 那次的现场：主机永远读到 PKT_LEN = 0、第一包写失败、链路"up but silent"。所以**协议上 C5 是先说话的一方**，代价是 500 ms 一帧。

### 1.3 `seq` 的语义

- 请求/应答类：S3 每发一条命令取一个新 `seq`，从 1 起，回绕跳过 0（`protocol/c5link_core.c:24-28`）。
- **0 保留给非请求事件**：C5 主动发的事件（`EVT_*`、`RESET_NOTICE`、它自己的心跳）以及**所有 DATA 帧**都用 seq 0（`firmware/c5/main/coproc_main.c:58`、`:227`、`:435`；`src/C5Link.cpp:1554-1559` 出站编码同样写死 0）。
- `packet_id` 与 `seq` 是两套编号：数据分片用 `packet_id`（1..65535，0 表示"无包"，`firmware/c5/main/coproc_main.c:207-211`）。

### 1.4 C5 自己重启时

两件事同时发生，谁先到都行：

- C5 上电后会发 `RESET_NOTICE`（`PROTO_MSG_RESET_NOTICE 0x04`），但**每次上电只发一次**——紧接着 hello 的 ACK 之后（`firmware/c5/main/coproc_main.c:111-119`）。发多了会让主机刚进 `READY` 又回落 `HANDSHAKING`，实测 2026-12-07 每 1.5 s 一次握手、state 永不 ready。
- S3 侧如果 1.5 s 内一帧都没收到，`READY` → `DEGRADED`（`protocol/c5link_core.c:296-301`）；再 2 s 没救回来，拉复位并进入指数退避（`:313-317`）。

`RESET_NOTICE` 到手的行为：状态非 `IDLE`/`PROBING`/`HANDSHAKING` 时转 `HANDSHAKING`，并把事件抛给上层（`protocol/c5link_core.c:195-204`）；上层只记一行 `C5 rebooted, renegotiating`（`src/C5Link.cpp:1477-1479`）。**S3 缓存的 STA 快照与 IP 信息不清空**——这是一个已知的不一致：`connect()` 会主动清（`src/C5Link.cpp:1527-1528`），但重启路径不会。

## 2. 帧布局

### 2.1 头

`PROTO_HEADER_LEN = 8`，`PROTO_CRC_LEN = 2`，`PROTO_MAX_PAYLOAD = 1024`，`PROTO_MAX_FRAME = 8 + 1024 + 2 = 1034`（`protocol/proto_codec.h:14-19`）。16 位字段**手工小端**写，不依赖结构体填充（`protocol/proto_codec.c:31-38`）。

| 偏移 | 长度 | 字段 | 内容 |
|---|---|---|---|
| 0 | 2 | magic | `PROTO_MAGIC = 0xE5D1`，小端，**线上两字节是 `D1 E5`** |
| 2 | 1 | version | `PROTO_VERSION = 1`，不等就整帧拒 |
| 3 | 1 | type | 消息 id，见 §3 |
| 4 | 2 | seq | 小端；0 = 非请求事件（§1.3） |
| 6 | 2 | payload_len | 小端，≤ 1024 |
| 8 | n | payload | `n = payload_len` |
| 8+n | 2 | crc | CRC-16/CCITT-FALSE（poly `0x1021`、init `0xFFFF`、不反射、无末异或），覆盖 **`[0, 8+n)` 全部字节**，小端 |

`proto_encode()` 在载荷超限或目标缓冲不够时返回 0，不写半帧（`protocol/proto_codec.c:40-57`）。`proto_decode()` 依次拒：长度 < 10、magic 不符、version 不符、`plen > 1024`、**`8+plen+2 != len`**、CRC 不符（`protocol/proto_codec.c:59-77`）。第五条是硬约束：传输层会把帧补到 4 字节对齐，接收端**必须先按头部声明裁掉填充**才能解。

### 2.2 载荷上限与两侧的裁剪

| 位置 | 动作 | 位置 |
|---|---|---|
| S3 发送 | 补齐到 4 的倍数后交给 ESSL | `src/C5Link.cpp:1397-1401` |
| C5 发送 | 补齐到 4 的倍数后进 DMA 槽 | `firmware/c5/main/sdio_link.c:161-163` |
| C5 接收 | `declared = 8 + payload_len + 2`，`if (declared <= total) total = declared` | `firmware/c5/main/sdio_link.c:200-203` |
| S3 接收 | core 里同样的裁剪（`trim_to_declared`），失败计入 `bad_frames` | `protocol/c5link_core.c:108-113` |

补零的理由在 S3 侧最具体：`essl_sdio_send_packet()` 从 `ESSL_CMD53_END_ADDR - len` 起写 `ceil(len/4)*4` 字节，一条 10 字节的 `HELLO`（8+0+2）会越界两字节，回 `ESP_ERR_INVALID_CRC` 或超时（`src/C5Link.cpp:1391-1396`，并记了 2026-12-07 每个 HELLO 都失败而读方向正常）。

### 2.3 分片

数据面单独一层头，`PROTO_DATA_HDR_LEN = 9`，贴在 `PROTO_MSG_DATA` 的载荷最前面（`protocol/proto_data.h:42`）：

| 偏移 | 类型 | 字段 | 范围 |
|---|---|---|---|
| 0 | u16 | `packet_id` | 1..65535，0 表示"无包" |
| 2 | u16 | `total_len` | 整帧以太长度 14..1518 |
| 4 | u16 | `offset` | 本片起始字节 |
| 6 | u16 | `frag_len` | 本片字节数 1..1015 |
| 8 | u8 | `flags` | bit0 `LAST 0x01`、bit1 `ABORT 0x02` |

`PROTO_DATA_MAX_ETH = 1518`，`PROTO_DATA_MAX_FRAG = 1024 - 9 = 1015`（`protocol/proto_data.h:54-55`）。所以一个满 1518 字节的以太帧是 **2 片**（1015 + 503），这也是 `frag_len` 用 16 位而不是 8 位的原因：用 u8 会压到 255 字节/片，一帧变 6 次 SDIO 事务（`protocol/proto_data.h:29-31`）。

重组器（两头同一份代码）：

- **8 个槽**（`PROTO_DATA_SLOTS = 8`），每槽 `buf[1518]` + `seen[(1518+31)/32]` 位图（`protocol/proto_data.h:86-89`）——位图是 192 B，换成 1518 个 `bool` 会要 12 KB。
- 只有"新置位的比特"才计入已收字节，重复片/重叠片不会把 `got` 抬成假完成（`protocol/proto_data.c:67-79`）。
- 同一个 `packet_id` 撞上不同 `total_len` 视为回绕，丢掉半成品重开（`protocol/proto_data.c:153-159`）。
- 槽满时丢**最老**的槽并计 `dropped_timeout`（`protocol/proto_data.c:88-113`）。
- 一片 1.5 s 内没后续就过期（`PROTO_DATA_TIMEOUT_MS = 1500`，`protocol/proto_data.h:63`），与链路自己的 1.5 s 降级门限对齐。
- 发送端 `emit` 失败时补一条 `frag_len = 0` 的 `ABORT` 片，免得接收端那个槽白占到超时（`protocol/proto_data.c:44-52`）。

到位上限：S3 侧 `C5Netif` 的 rx 队列 **6 槽**（`include/C5Netif.h:84`），C5 侧帧队列 **24 帧**（`firmware/c5/main/sdio_link.c:47`），DMA 收缓冲 **16 × 128 B**（`:43-44`），DMA 发送槽 **16**（`:46`，队列 12，`:45`）。

## 3. 消息表

只列在代码里能找到发送点和接收点的行。「等」是发送方在发送队列满时最多阻塞多久（不是协议超时）。

| id | 名称 | 方向 | 载荷 | 回复 | 备注 |
|---|---|---|---|---|---|
| `0x01` | `HELLO` | S3→C5 | 空 | `ACK`（wait 100 ms） | 握手；`ACK.detail` 低 8 位 = C5 的 `PROTO_VERSION`，`ACK.status != PROTO_OK` → 链路停 `DEGRADED`（`protocol/c5link_core.c:155-177`） |
| `0x02` | `HEARTBEAT` | 双向 | 4 B `proto_ack_t`（S3 全零，C5 全零） | `HEARTBEAT_ACK` 原 seq | S3 在 `READY` 且 500 ms 内没有更晚的发送时发（`protocol/c5link_core.c:303-310`）；C5 每 500 ms 无条件发、seq 0（`firmware/c5/main/coproc_main.c:433-439`） |
| `0x03` | `HEARTBEAT_ACK` | 双向 | 4 B `proto_ack_t` | 无 | S3 收 C5 的心跳时**原样回同样的载荷**（`protocol/c5link_core.c:145-149`）；C5 收 S3 的心跳固定回 `{OK,0,0}`，等 20 ms（`firmware/c5/main/coproc_main.c:323-327`） |
| `0x04` | `RESET_NOTICE` | C5→S3 | 空 | 无 | 每次 C5 上电只发一次（§1.4） |
| `0x10` | `EVT_STATE` | C5→S3 | 44 B `proto_sta_state_t` | 无 | 关联状态变化时发，以及每次 hello 之后（`firmware/c5/main/coproc_main.c:80-85`、`:120`） |
| `0x11` | `EVT_SCAN` | C5→S3 | 42 B `proto_scan_entry_t` | 无 | 一条一个 AP；S3 存最多 16 条，第 17 条起只记一条日志（`src/C5Link.cpp:1484-1493`） |
| `0x12` | `EVT_LOG` | C5→S3 | 无终止符 UTF-8 文本（≤120 B） | 无 | C5 用自己的日志钩子发：`firmware/c5/main/coproc_main.c` 的 `log_forward_vprintf()` 在 `link_init()` 之后装上 `esp_log_set_vprintf()`；**只有 W/E 级别**（I 级留在 UART）、**每秒最多 2 行**、发送期间重入直接丢，S3 侧抄进抓包日志（host `c5`，`src/C5Link.cpp:1465-1476`）。产品上这颗芯片没有控制台：COM9 一打开就按 DTR/RTS 把它复位，所以这些行走链路 |
| `0x13` | `EVT_BTN` | C5→S3 | 1 B：`0` 短按、`1` 长按 | 无 | C5 自己的 BOOT 键（`BTN_GPIO 28`，20 ms 轮询，`firmware/c5/main/coproc_main.c` 的 `button_task()`）。**不是日志行**：日志钩子只转发 W/E 且每秒最多 2 行，按键会丢。S3 收到后做的事和它自己的 BOOT 键一样（短按切运行模式、长按擦存储后重启，`src/C5Link.cpp`）。引脚号是 Espressif devkit 的约定，仓库里没有该板子的原理图；接错脚只会一直读到高电平，功能不出现，不会误触发 |
| `0x20` | `CMD_SCAN` | S3→C5 | 空 | **两个 `ACK`**，同 seq | 第一个 `{OK, 0}` 表示已受理，扫完再发 `{OK, count}`（`firmware/c5/main/coproc_main.c:123-129`） |
| `0x21` | `CMD_CONNECT` | S3→C5 | 104 B `proto_connect_req_t` | `ACK{status, detail=esp_err}` | 主机侧只在 `READY` 发；**三处共用同一组上限**（`protocol/proto_codec.h:1-11` 的 `PROTO_SSID_MAX 32` / `PROTO_PASS_MIN 8` / `PROTO_PASS_MAX 63`）：`protocol/c5link_core.c:234-252`、`firmware/c5/main/coproc_main.c:132-146`、`firmware/c5/main/net_sta.c:243-249`。上限不对称是 2026-12-09 之前的事。`ssid_len == 0` 是"用 NVS 里存着的那一组重连"（`POST /api/c5/reconnect` → `c5link_send_reconnect()`），联动 `firmware/c5/main/net_sta.c` 的 `net_sta_autostart()` |
| `0x22` | `CMD_DISCONNECT` | S3→C5 | 空 | `ACK` | `firmware/c5/main/coproc_main.c:151-154` |
| `0x23` | `CMD_STATE` | S3→C5 | 空 | **用同一个 id、同一个 seq 回 44 B 状态** | 即"回包不是 ACK，是把请求 id 当响应 id 用"（`firmware/c5/main/coproc_main.c:156-161`） |
| `0x24` | `CMD_IPINFO` | S3→C5 | 空 | 同 id 回 20 B `proto_ipinfo_t` | 地址字段**网络序**，无租约时全零（`firmware/c5/main/net_sta.c:318-337`） |
| `0x25` | `CMD_STATS` | S3→C5 | 空 | 同 id 回 32 B `proto_link_stats_t` | `link_errors = bad_frames + 数据面解码失败 + 重组 bad + 重组超时`（`firmware/c5/main/coproc_main.c:170-191`） |
| `0x30` | `DATA` | 双向 | 9 B 分片头 + 片体，总 ≤ 1024 | **无协议层 ACK** | 丢片靠上层 TCP 重传 + 1.5 s 重组超时兜底 |
| `0x40` | `ACK` | C5→S3 | 4 B `proto_ack_t{status, reserved, detail}` | 无 | `status` 取值见 `protocol/proto_codec.h:50-63`；未知 id 统一回 `PROTO_ERR_UNSUPPORTED`（`firmware/c5/main/coproc_main.c:354-356`） |

`proto_ack_t.detail` 有语义复用的三个地方：`HELLO` 的 ACK 里是版本号；`CMD_CONNECT` 的 ACK 里是 `esp_err_t`；`CMD_SCAN` 的第二个 ACK 里是扫到的个数。

### 3.1 时间常量（唯一定义处 `protocol/c5link_core.h:25-34`）

| 宏 | 值 | 含义 |
|---|---|---|
| `C5LINK_HEARTBEAT_MS` | 500 | `READY` 下空闲时的心跳周期 |
| `C5LINK_HEARTBEAT_GAP_MS` | 1500 | 这么久没收到任何帧 → `DEGRADED` |
| `C5LINK_PROBE_TIMEOUT_MS` | 2000 | `HELLO` 无人应答上限；`DEGRADED` 停同样时长后拉复位 |
| `C5LINK_BACKOFF_MIN_MS` / `MAX_MS` | 1000 / 60000 | 退避：1→2→4→…→60 s |
| `C5LINK_BAD_FRAME_LIMIT` | 32 | 连续解不出来的帧数 → 判半连接 → 复位 + 退避 |
| `C5LINK_HB_RING` | 8 | 心跳 RTT 的环形表槽数 |

`DEGRADED` 不是死：它保留协议、拒绝数据面（`c5link_send_cmd` 在 `DEGRADED` 仍可用，`c5link_send_connect` 不可用），所以 `/api/c5/wifi` 在这个状态还能问到状态，`/api/c5/connect` 会被 409 挡在路由层。

## 4. SDIO 传输规则

### 4.1 宽度与三张时钟表

C5 的 SDIO 焊盘是硅片固定的：CLK 9 / CMD 10 / D0 8 / D1 7 / D2 14 / D3 13，`firmware/c5/main/sdio_link.c:33-38` 用编译期断言钉住。S3 侧走 GPIO matrix，**成品 PCB 实测是 CLK 12 / CMD 11 / D0 13 / D1 14 / D2 9 / D3 10**（`GOAL.md` §3 的表、`platformio.ini` 的 `esp32-s3-pcb`／`esp32-s3-pcb-1bit` 环境都按这个写）；`include/C5Link.h:36-53` 里的 11/12/10/9/13/14 是早期 WT0132C5 接线表的默认值，按它接线的后果是六档时钟全 `ESP_ERR_TIMEOUT`、CMD5 永不应答。宽度由主机决定（`slot.width`），从机跟随；**4-bit @ 20 MHz 已在实板验过**（`[c5] SDIO ready 20000 kHz 4-bit tx=39 rx=78 tx_drop=0 rx_drop=0 errors=0`，2026-12-12），1-bit 同样通。

| 表 | 内容 | 用途 | 位置 |
|---|---|---|---|
| `kSdioLadder` | `20000,20000,10000,4000,1000,400`，全 1-bit，**降序** | 开机自动爬 | `src/C5Link.cpp:135-151` |
| `kSdioClimb` | `1000,4000,10000,20000,40000`，全 1-bit，**升序** | `probe?mode=climb` | `src/C5Link.cpp:98-105` |
| `kSdioClimb4` | `400,1000,4000,10000,20000`，全 4-bit，升序 | `probe?mode=climb4` | `src/C5Link.cpp:111-114` |

开机表里 20 MHz 出现两次，因为复位后第一级几乎必败（1 MHz 实测 `ESP_ERR_TIMEOUT`，`src/C5Link.cpp:136-149`）。**40 MHz 故意不在开机表里**：`climb` 每次都能把它列出来，但"爬完重新枚举"必败，而开机恰好就是一次重新枚举（同段注释，实测见 `docs/SDIO-DATAPATH-DEBUG.md:392-402`）。

某一级失败时：卡初始化失败只记一行并把该级结果留在 `rung_*_[]` 里继续下一级（`src/C5Link.cpp:543-564`）；`host.init()` 或 `init_slot` 失败直接回 `kHostInitFailed`（`:502-521`）；ESSL 初始化或 `openFunction1` 失败回 `kEsslInitFailed`（`:586-597`）；整轮失败则 `retry_ms_` 从 1000 ms 翻倍、上限 600 s，连续 3 轮（`kLadderTries`）后改成每 10 分钟一次（`src/C5Link.cpp:165`、`:286-303`）。

爬梯结束后**不会**停在最快那级：它回到 `kSdioLadder` 里找完全相同的 (kHz, width) 重新建一次，找不到就退到"同宽度且不高于实测"的第一项并打 `climb: %d kHz is not in the boot ladder, staying at %d kHz`（`src/C5Link.cpp:678-693`）。

实测落点：`[c5] sdio link up: 20000 kHz 4-bit`（成品 PCB，2026-12-12；1-bit 同样通，见 `docs/SDIO-DATAPATH-DEBUG.md` 开头的更正说明）。

### 4.2 function 1 必须由主机自己打开

`sdmmc_card_init()` 的最后一次总线动作是切 4-bit 的那条 CMD52，**一条 CMD53 都没发过**（`src/C5Link.cpp:349-352` 的注释，引 `.pio/idf55/esp-idf/components/sdmmc/sdmmc_init.c:151`）。所以 `openFunction1()` 手工做 ESSL 该做的事（`src/C5Link.cpp:366-442`）：

1. 读 CCCR `0x02`/`0x03`；
2. `0x02 |= bit1`（使能 function 1）；
3. 最多 `kFnReadyTries(50) × kFnReadyStepMs(10)` = 500 ms 等 `0x03` 的 bit1——C5 在 `sdio_slave_start()` 就把它置起来（`firmware/c5/main/sdio_link.c:315`）；
4. `0x04 |= 0x01|bit1`（总线宽度控制）；
5. `0x07 |= 0x40`（ECSI）；
6. function 0 与 function 1 的块大小都写 512（`kFn1BlockSize`，ESSL 自己也是写死 512）。

没有直接调 `essl_init()` 的原因：它等 FN_READY 是无上限 `while`（`vendor/essl/essl_sdio.c:175-181`），块大小又包在 `ESP_ERROR_CHECK` 里（`:220-245`），在链路上任意一步失败都会 abort 而不是返回。

### 4.3 主机侧的三个寄存器

| 名称 | 地址 | 用途 |
|---|---|---|
| TX 窗口顶 | `0x1f800` | 主机写帧的窗口上界；`rawSend` 先补零到 4 的倍数就是为了不越界 |
| TX 环形区 | `0x1e800`（`0x1f800 - 0x1000`） | 真正发送用的区域；探针会单独写它 |
| 令牌计数 | `0x44` | 每次发送前必读 |
| 已排队长度 | `0x60` | 每次接收前必读 |

常量在 `src/C5Link.cpp:115-125`，注释标了它们在 ESSL 里的出处（`vendor/essl/essl_sdio.c:33`、`:35`、`:22`、`:25`）。

### 4.4 `probe?mode=…` 各模式对身体做了什么

路由是 `GET /api/c5/probe?mode=…`（管理员门，`src/PortalRoutes.cpp:2458-2499`）。链路已经起来时返回 409，除非 `mode` 属于 `float`/`release`/`climb`/`climb4`/`reset`——它们本来就要动链路（`src/PortalRoutes.cpp:2471-2478`）。进入 `probe()` 前会 `end()` 收回总线（`:2479`），所以**探针跑完链路是断的**，且 `c5link_restart()` 会把状态清回 `IDLE`（`src/C5Link.cpp:1320`）。`hold`/`wait` 上限 10000 ms，0 表示用默认值（`src/PortalRoutes.cpp:2483-2486`）。

GPIO42 的语义：**高 = 运行，低 = 复位**（`include/C5Link.h:57-59`；`ARCHITECTURE.md:233` 记"高有效"）。

| mode | 对 GPIO42 | 对 D3 / 总线 | 会不会自己建链 |
|---|---|---|---|
| `high` | 输出高（释放） | 之后 `senseBus("up")`+`senseBus("down")` 读六脚，再跑**一级** 400 kHz 1-bit `sdmmc_card_init` | 只探一级，不爬梯 |
| `low` | 输出低（按住复位） | 同上 | 否 |
| `float` | 切成 `INPUT`（高阻），复位线交回外部 | 同上。若这时 C5 开始说话，说明一直是 S3 按着它 | 否 |
| `pulse` | 低 `hold` 毫秒 → 高，然后 `delay(wait)` | 同上 | 否（复位后交给自动阶梯） |
| `release` | 输出高，**不等** | 不探总线 | 否 |
| `reset` | 低 `hold` → 高 | 不回读总线，只回 `hold_ms` 与"复位已发出，链路由自动阶梯重来" | 否（刻意不建，量的是自愈） |
| `trace` | 先打一次复位脉冲 | D3 设 `INPUT_PULLDOWN`，每 100 ms 采一次，默认 8000 ms；回 `shape`/`firstHighMs`/`lastHighMs`/`verdict` | 否 |
| `climb` | 同 `reset` 的脉冲 | 跑 `kSdioClimb`（1-bit，1→40 MHz），每级分别记 `err/wr/rd44/rd60` | 跑完后按 §4.1 重建 |
| `climb4` | 同上 | 跑 `kSdioClimb4`（4-bit，400 kHz→20 MHz），同上四项 | 跑完 **`leaveDown`**，让出总线不重建 |
| `opwalk` | 先复位 | 只跑一级 400 kHz，做 3 次 CMD52 读 FN_READY + 5 次 CMD53 读 PKT_LEN，逐步打印 | 否 |
| `opwalksend` | 同上 | 同上，另外 `requestState()` 之后每 200 ms 读一次、共 10 次 | 否 |
| `pinmap` / `pinmap2` | 先复位 | 400 kHz 1-bit 下穷举 S3 六个脚（`pinmap` = `{9,10,11,12,13,14}` 的 120 组全排列，`pinmap2` = 20 个候选脚、d0 固定），默认 40/60 段、上限 60/80 段 | 否 |

`trace` 的三句结论是有判别力的：`D3` 全程没高 → C5 的应用没走到 `sdio_slave_start`（`src/C5Link.cpp:1172`）；起来后一直高 → 从机在跑，问题在数据面（`:1174`）；起来过又掉了 → 跑起来后死过一次（`:1176`）。物理依据是 SD 模式下从机会把 D3 拉高来声明自己用 SD 而不是 SPI，所以 D3 是唯一能证明 C5 的 CPU 在跑的线；CMD 与 D0–D2 在从机侧没有上拉，读低不说明没接，CLK 是纯输入（`src/C5Link.cpp:1219-1240`）。

`probe()` 的最后一步永远是**一级 400 kHz 1-bit 的 `sdmmc_card_init`**，回 `"init": <esp_err_to_name>`（`src/C5Link.cpp:1245-1292`）。这是唯一能判"接线对不对"的东西。

### 4.5 从机侧的两个时序/对齐事实

- `.timing = SDIO_SLAVE_TIMING_NSEND_PSAMPLE`（`firmware/c5/main/sdio_link.c:280`）。`PSEND_PSAMPLE`（HS 默认值）下主机读从机的帧一切正常、每个 host→slave 的写都回 `ESP_ERR_INVALID_CRC` 或 `ESP_ERR_TIMEOUT`，10 MHz 4-bit 与 1 MHz 4-bit 都复现——所以它是采样沿不匹配，不是速度也不是接线（`:273-279`）。
- `.flags = SDIO_SLAVE_FLAG_HIGH_SPEED | SDIO_SLAVE_FLAG_INTERNAL_PULLUP`（`:294`）。没有外部电阻时总线浮空、从机干脆不应答，实测 S3 停在 `sdmmc_init_ocr: send_op_cond (1) returned 0x107`（`:285-293`）。`TODO(PCB)`：成板后要关掉，内拉是 ~45 kΩ，与 PCB 上的串阻/上拉并联会吃掉 40 MHz 的余量。
- 发送槽的 `data[]` 必须 4 字节对齐：`link_tx_slot_t` 的步长要能被 4 整除，否则除第 0 槽外全部错位，驱动回 `buffer to send should be in DMA capable memory and aligned to 4 bytes`（`firmware/c5/main/sdio_link.c:55-67`，实测 `docs/SDIO-DATAPATH-DEBUG.md:351-356`：C5 串口每 15 s 30 条）。

### 4.6 主机侧的读失败判据

`poll()` 最多轮 16 次 `essl_get_packet(..., kRecvWaitMs = 0)`（`src/C5Link.cpp:1354-1357`、`:182`）。三种返回必须分开：

- `ESP_ERR_NOT_FOUND` = 队列空，正常（`vendor/essl/essl_sdio.c:332`）；
- `ESP_ERR_TIMEOUT`（`0x107`）= 总线故障，那条读长度的 CMD53 没回来（`vendor/essl/essl_sdio.c:328-331`）——把它当"队列空"会让一块自己重启的卡被永远轮询下去；
- 其余错误同样按故障计。

连续 `kRecvFailLimit = 32` 次故障 → 记一行 `sdio: %u reads in a row failed - link dropped, probe to retry`、`started_ = false`、`sdio_khz_ = 0`（`src/C5Link.cpp:155`、`:1365-1378`）。32 这个数是按"20 ms 轮询 + 每条 120 ms 驱动超时 ≈ 4 秒活着但不说话"算出来的（`:153-154`）。

## 5. 数据面

### 5.1 一个出站包从 S3 到空中的全部变形

```
AP 客户端 --2.4 GHz--> S3 lwIP --(c5 netif)--> SDIO --> C5 lwIP --NAPT--> STA --> AP
```

1. **路由**：`C5Netif` 故意**不是** `netif_default`（`src/C5Netif.cpp:210-215`），所以只有被它的地址/掩码选中的流量才走 SDIO；板子自己的 NTP/DNS/OTA 不受影响。
2. **`output()`**（`src/C5Netif.cpp:256-292`）：自己拼 14 字节以太头（目的 `FF:FF:FF:FF:FF:FF`、源 `02:C5:00:00:00:01`、type `0x0800`），拷进文件级 `gTxFrame[1518]`。缓冲不能放栈上：这条路跑在 lwIP tcpip 线程（栈 2560 B），1024 B 放栈上实测 `A stack overflow in task tiT`（`:40-50`）。
3. **分片**：`proto_data_fragment(packet_id, ...)`，每片 ≤ 1015 字节，片头 9 字节，拼进 `gFragPayload` 后 `link_->sendData()`。
4. **编码与补零**：`proto_encode(..., seq = 0, ...)` → `rawSend()` 补到 4 的倍数 → `essl_send_packet`（`src/C5Link.cpp:1406-1416`）。控制帧重试 8 次 × 25 ms ≈ 175 ms，**数据帧只发一次**——丢了让 TCP 重传更便宜。
5. **从机侧**：`link_rx_task` 收包 → `deliver_packet` 裁填充 + 解码 → 24 帧队列 → `dispatch()` → `handle_data()` → 重组 → `uplink_netif_input()`（`firmware/c5/main/coproc_main.c:249-310`）。
6. **注入**：`pbuf_alloc(PBUF_RAW, len, PBUF_POOL)` → `pbuf_take` → `tcpip_input(p, &s_netif)`（`firmware/c5/main/uplink_netif.c:182-191`）。整帧含以太头进去，所以 `ethernet_input()` 会替 `10.7.0.1` 答 ARP，并把 IPv4 交给 `ip4_input()`——转发与 NAPT 就在那里。
7. **出去**：NAPT 把源地址换成 C5 自己的 STA 地址，走 `WIFI_IF_STA` 出去。对端看到的是 **C5 的 IP**，不是 S3 的。

反方向（下行）就是镜像：STA 收帧 → `esp_wifi_internal_reg_rxcb` 回调只做一次 memcpy 进 **4 槽 × 1518 B** 的暂存环（`firmware/c5/main/net_sta.c:423-459`；环满丢帧并计数，阻塞会伤 beacon 时序）→ `net_rx_fwd` 任务（栈 4096、优先级 7，`:463-501`）→ `c5_send_uplink_frame()` → 分片 → `PROTO_MSG_DATA` → S3 的 `C5Link::handleEvent` → `onFragment` 重组 → 6 槽队列 → `inputTask` → `netif->input`（即 `tcpip_input`）（`src/C5Netif.cpp:296-338`、`:418-452`）。

### 5.2 `NETIF_FLAG_ETHARP` 必须挂，两侧都是

这条 flag 在这个工程里被误读过一次，值得写进线级文档：

- 缺 flag 的后果不是"发不出去"，而是**每个 IPv4 帧都被默默丢掉**：这份 lwIP 的 `ethernet_input()` 对 `ETHTYPE_IP` 先判 `if (!(netif->flags & NETIF_FLAG_ETHARP)) goto free_and_return;`（`firmware/c5/main/uplink_netif.c:121-132` 的注释、`src/C5Netif.cpp:89-93`）。
- 但出方向**不需要真的解析邻居**：C5 的 `uplink_output()` 直接把自己的以太头写到 S3 的 MAC（`firmware/c5/main/uplink_netif.c:92-101`），S3 的 `netifOutput()` 直接发广播 MAC（`src/C5Netif.cpp:141`）。
- 所以两侧现在的 flags 都同时含 `NETIF_FLAG_ETHARP` 与 `NETIF_FLAG_ETHERNET`（`src/C5Netif.cpp:94`、`firmware/c5/main/uplink_netif.c:133`）。`ARCHITECTURE.md:284` 那条"用了 ETHERNET 而不是 ETHARP"的结论已被代码推翻。

### 5.3 `10.7.0.2/30` ↔ `10.7.0.1/30`

| | 地址 | 掩码 | MAC | 位置 |
|---|---|---|---|---|
| S3 的 c5 netif | `10.7.0.2` | `255.255.255.252` | `02:C5:00:00:00:01` | `src/C5Netif.cpp:100`、`:201-203` |
| C5 的私有 netif | `10.7.0.1`（`kOurAddr = 0x0100070A`） | `0xFFFFFFFC` | `02:C5:00:00:00:02` | `firmware/c5/main/uplink_netif.c:28-29`、`:38` |

/30 是能用的最小子网，**留不下第三条可误路由的地址**：`.1` 是本机、`.2` 是 S3、`.3` 是广播（`firmware/c5/main/uplink_netif.c:23-27`）。

这两个常量写错过一次，值得记住形式：lwIP 的地址字段是**网络序的 u32**，`10.7.0.1` 必须写 `0x0100070A`；写成看起来"顺着念"的 `0x0A070001`，线上就是 `1.0.7.10`（`src/UpstreamRouter.cpp:292-295`、`firmware/c5/main/uplink_netif.c:27`）。现场是靠一行 `c5net: ip v4 proto 6 dst 1.0.7.10 src 10.7.0.2` 揪出来的（`docs/SDIO-DATAPATH-DEBUG.md:629-634`）。

S3 侧**不再采纳 C5 的 DHCP 租约**：地址是固定的 `10.7.0.2/30`，网关 `10.7.0.1`（`src/C5Netif.cpp:349-353` 注释、`:201-203`）。`ARCHITECTURE.md:289` 写的 `192.0.2.1/30` 是旧值。

### 5.4 为什么是 `10.7.0.1:1080` 的 TCP 中继，而不是直接转发

因为**转发做不到**，不是没做。理由只在一处写全（`firmware/c5/main/tcp_relay.h:1-11`）：

- 要让 S3 的 lwIP 把一个**不在 10.7.0.0/30 里**的目的地址塞进这个 netif，需要一个"源地址路由"钩子；这个构建里没有 `LWIP_HOOK_IP4_ROUTE_SRC`（`docs/SDIO-DATAPATH-DEBUG.md:615-617`）。
- 唯一的杠杆是 `netif_default`，而那正是 S3 自己上网用的；实测把默认路由临时换成 c5 netif 会直接重启（同段，`Backtrace … |<-CORRUPTED`）。
- 所以改成"把每个包留在直连子网里"：S3 拨 `10.7.0.1:1080`（永远命中 c5 netif），由 C5 用自己的栈（已有租约、ARP、DNS）去拨真正的目的地。对端看到的是 C5 的地址，正是"从协处理器出去"要的效果。

协议本身是一行文本：

```
S3 → C5:  CONNECT 192.168.1.50:8099\r\n
C5 → S3:  OK\r\n            拨通了
          ERR request\r\n   这一行不是 CONNECT ip:port
          ERR socket\r\n    本地 socket 建不出来
          ERR <errno>\r\n   拨号失败（errno 由 C5 打）
```

之后是哑管道，直到任一侧关闭或空闲超过 `kPumpIdleMs = 20000` ms（`firmware/c5/main/tcp_relay.c:26`、`:181-186`）。

| 参数 | 值 | 位置 |
|---|---|---|
| 监听 | `10.7.0.1:1080`，`listen(..., 2)`，非阻塞 | `firmware/c5/main/tcp_relay.c:23-24`、`:208-221` |
| 连接目的地超时 | 4000 ms | `:25`、`:104` |
| 行缓冲 | 64 B；host 段 24 B | `:83`、`:57-74` |
| 泵缓冲 | 1024 B，`select()` 每轮 20 ms | `:126`、`:28`、`:141` |
| 空闲上限 | 20 s | `:26` |
| 任务 | `relay`，6144 B 栈，优先级 4，core 0 | `:235` |

S3 侧是 `src/UpstreamRouter.cpp:265-369`：C5 不可用就回落到默认出口并置 `fell_back`；拨号前**必须** `bind(10.7.0.2:0)`，否则 ESP-IDF 的 `ip4_route_src_hook()` 在源地址 `0.0.0.0` 时返回 NULL，`tcp_connect()` 在产生第一帧之前就以 `ERR_RTE`／errno 113 退出（`src/UpstreamRouter.cpp:320-334`、`docs/SDIO-DATAPATH-DEBUG.md:644-647`）；然后发一行 `CONNECT a.b.c.d:port\r\n`，读回一行，前两字节必须是 `OK`（`src/UpstreamRouter.cpp:347-368`）。

**中继一次只服务一条连接**：`accept()` 之后同步调 `serve()`（`firmware/c5/main/tcp_relay.c:223-230`），第二条在 listen 队列里等。这是当前的实现状态，不是参数（`docs/SDIO-DATAPATH-DEBUG.md:678-684` 把它列为已知边界）。

对外的三个入口：`GET /api/c5/fetch?url=…&egress=c5|default|auto`（`src/PortalRoutes.cpp:2881-2945`，`auto` 按规则表选）、`GET /api/net/route?ip=`（在 tcpip 线程里真跑一次 `ip4_route`，`:2709-2739`）、`GET|POST|PUT /api/net/routes`（按域名后缀给出口，最多 8 条，`:2741-2796`）。

### 5.5 两侧的缓冲账

| 位置 | 大小 | 位置 |
|---|---|---|
| S3 发送帧 | `gTxFrame[1518]` + `gFragPayload[1024]`，都是文件级 | `src/C5Netif.cpp:46`、`:50` |
| S3 接收队列 | 6 × `{u16 len; u8 data[1518]}` | `include/C5Netif.h:84`、`src/C5Netif.cpp:34-37` |
| S3 注入任务 | `c5netif`，4096 B，优先级 4 | `src/C5Netif.cpp:227` |
| C5 帧队列 | 24 × `link_frame_t`（含 1034 B 的 `data`） | `firmware/c5/main/sdio_link.c:47`、`firmware/c5/main/sdio_link.h:21-26` |
| C5 DMA 收 | 16 × 128 B | `firmware/c5/main/sdio_link.c:43-44` |
| C5 DMA 发 | 16 槽 × 1034 B，队列 12 | `firmware/c5/main/sdio_link.c:45-46` |
| C5 重组 | 8 槽 × (1518 + 192) B | `protocol/proto_data.h:86-89` |
| C5 RX 暂存环 | 4 × 1518 B | `firmware/c5/main/net_sta.c:423-424` |

三个 DMA scratch（`s_tx_scratch`、`s_evt_scratch`、`s_down_scratch`）不能共用：`link_send_msg()` 先把 `proto_encode` 的结果写进调用者给的 scratch，心跳循环与 Wi-Fi RX 任务各用一份不是保守，是数据竞争（`firmware/c5/main/coproc_main.c:35-54`、`ARCHITECTURE.md:280`）。

## 6. 实践中的失败模式与恢复

### 6.1 ROM 下载模式：烧完 C5 之后一片静默

签名：`/api/status` 里 `c5link.state: idle`、`ready: false`，C5 串口一个字节都没有，`/api/c5/probe?mode=high` 回 `init: ESP_ERR_TIMEOUT`。原因是 esptool 走 ROM 下载模式把芯片留在了那里，应用根本没跑。

恢复：打一次复位脉冲把芯片从 ROM 里踢出来，`GET /api/c5/probe?mode=pulse&hold=400&wait=3000`（`docs/SDIO-DATAPATH-DEBUG.md:693-695`）。`tools/c5_flash.py` 现在把这一整套自动化了：烧之前 `float` 让出复位线、烧完 `release` 再 `reset`（400 ms），然后轮询 `/api/status` 直到 `c5link.ready`，45 s 不成就补一次 `climb`，最后打 `C5 READY`（`CHANGELOG.md:6`）。

### 6.2 读路径上 `ESP_ERR_TIMEOUT` 与 `ESP_ERR_NOT_FOUND` 不是一回事

| 返回 | 含义 | 修法方向 |
|---|---|---|
| `ESP_ERR_NOT_FOUND` | 驱动**没碰硬件**就拒了：队列空，或发送令牌不够 | 等一等／重试；控制帧已经在 `rawSend` 里重试 8 次 × 25 ms |
| `ESP_ERR_TIMEOUT`（`0x107`） | 硬件超时：读长度的 CMD53 没回来 | 降时钟、查线、复位；重试没有意义 |

`0x107` 这一个码还能细分：RTO（无响应，`.pio/idf55/esp-idf/components/esp_driver_sdmmc/src/sdmmc_transaction.c:301-309`）、DTO（数据相没数据，`:321-333`）、软件等事件（`:218-225`）。数据相的硬件超时写死 100 ms（`.pio/idf55/esp-idf/components/esp_driver_sdmmc/src/sdmmc_host.c:295-298`），软件等事件 1000 ms（`.pio/idf55/esp-idf/components/sdmmc/include/esp_private/sdmmc_common.h:48`）；现场约 120 ms 一条，更像 100 ms DTO + 20 ms 轮询节拍（`docs/SDIO-DATAPATH-DEBUG.md:134-142`，标注为 HYPOTHESIS）。

同一段代码里两句话必须分清：`src/C5Link.cpp:1419-1421` 的注释写的就是"`NOT_FOUND` 是驱动在碰硬件之前拒的，`0x107` 是硬件自己超时，它们需要相反的修法"。

### 6.3 40 MHz 不在开机表里

爬梯每次都能把 40 MHz 列出来（`climb` 末级 OK），但"爬完重新枚举"必败；开机恰好就是一次重新枚举，所以它从来不会被选上（`src/C5Link.cpp:136-149`、`docs/SDIO-DATAPATH-DEBUG.md:392-402`）。同理 4-bit 也不在开机表：`climb4` 把"枚举 / 读 0x60 / 读 0x44 / 写环形区"分开量之后，结论不是"写方向全坏"，而是**写 `0x1e800` 与读 `0x44` 这两项时好时坏**，而 `essl_sdio_send_packet()` 每发一包都要先读 `0x44`（`docs/SDIO-DATAPATH-DEBUG.md:452-500`）。物理原因是两侧只有片内 ~45 kΩ 上拉加杜邦线。PCB 回来第一件事是重跑 `climb4`；如果那时稳定，`kSdioLadder` 前面加一级 `{20000, 4}` 就够了（同段）。

`climb4` 跑完是 `leaveDown`，把总线让出去、不重建——之后要么 `mode=pulse` 要么复位板子才能回去（`docs/SDIO-DATAPATH-DEBUG.md:495-500`）。

### 6.4 C5 侧 DHCP 租约没拿到

签名：`/api/c5/wifi` 里 `ip.seen: false`（或五项全零）、`sta.phase` 停在 1 或 3、`remote.link_errors` 不涨。协议层一切正常——链路是 READY 的，只有空中那一段没通。

代码里的连锁是明确的：`CMD_IPINFO` 在非 `CONNECTED` 时回**全零**（`firmware/c5/main/net_sta.c:318-337`）；NAPT 只在 `on_sta_change()` 看到 `PROTO_STA_PHASE_CONNECTED` 时打开（`firmware/c5/main/coproc_main.c:80-85`），`app_main` 里对暖启动再补一次判断（`:402-407`）。所以没有租约时私有 netif 仍然是 up 的、ARP 照答，但包出不去。

此时中继仍然 `accept()`，因为监听在 `10.7.0.1` 上，与 STA 无关；**先 `OK` 后无声**不会发生——`connect()` 到目的地会失败，回 `ERR <errno>`（`firmware/c5/main/tcp_relay.c:109-119`）。这是一个好用的判别点：`/api/c5/fetch?egress=c5` 拿到 `ERR 113` 一类，说明问题在 C5 的上游，不在 SDIO。

恢复：`POST /api/c5/connect` 重新关联（会先 `esp_wifi_disconnect()` + 50 ms 再连，`firmware/c5/main/net_sta.c:276-283`），或者等 `STA_MAX_RETRY = 5` 次自动重试走完。S3 侧每次 `connect()` 都会把 `ipinfo_seen_` 清掉，避免界面把上一张网的地址当成本次结果（`src/C5Link.cpp:1524-1529`）；`/api/c5/wifi` 在没有快照时会补发 `requestState`/`requestIpInfo`/`requestStats`（`src/PortalRoutes.cpp:2630-2635`）。

### 6.5 三次"活着但不说话"，各自的指纹

| 现象 | 指纹 | 根因 |
|---|---|---|
| 总线起来了、帧读不到 | 每 20 ms 一次 `0x107`，日志 `[c5] sdio link up` 之后没有任何 `host handshake` | function 1 没使能（EEP 前的旧版本没有 `openFunction1`），或从机在等主机先说话 |
| 握手能过、数据不动 | `host handshake, seq N` 每 1.5 s 一条、`state` 永不 ready | `RESET_NOTICE` 每次握手都发，主机刚 READY 就回落 `HANDSHAKING` |
| 链路 READY、数据面全丢 | C5 日志有 `data frame #…`，S3 的 `c5netif.tx_frames` 涨而电台计数不涨 | 以太头缺 `NETIF_FLAG_ETHARP`，或目的 MAC 用了广播/自造单播（AP 不转发） |

### 6.6 未确认

以下几条从代码里读不出来，写在这里而不是猜：

1. ~~`PROTO_CTRL_RESERVED_SLOTS = 2`~~（`protocol/proto_codec.h:23`）全仓没有引用点：本固件的下行发送走自己的 `slot_acquire()`（FreeRTOS 队列，`firmware/c5/main/sdio_link.c`），**不经过 ESSL**，所以这个常量谁也没有遵守。留着它只会让人以为有个配额在起作用——2026-12-09 的结论是「它描述的是一个不存在的机制」。暂不删，先把注释改成实话：它不是本固件的行为。
2. ~~`EVT_LOG 0x12` 由谁发~~ —— **已接上（2026-12-09）**：`firmware/c5/main/coproc_main.c` 装了一个`esp_log_set_vprintf()` 钩子，把 W/E 级日志按 `EVT_LOG` 发给 S3（每秒最多 2 行、单行 ≤120 B、发送中重入丢弃）。C5 在产品上没有控制台，这一条让「C5 说了什么」不必插 COM9（插上就复位它）。**尚未在硬件上验证**：12 小时长稳占着板子，烧写排在长稳之后。
3. ~~密码长度上限两侧不一致~~ —— **已确认并统一（2026-12-09）**：原来是 S3 拒 `>63`、C5 收 64、`net_sta_connect()` 又拒 `1..7`，一个 8 字符以下的密码会被 S3 放行、被 C5 拒，看起来像「链路坏了」。现在三条路共用 `protocol/proto_codec.h` 的 `PROTO_SSID_MAX`/`PROTO_PASS_MIN`/`PROTO_PASS_MAX`，规则是 **SSID 1..32 B、密码要么空（开放网络）要么 8..63 B**；63 是线缆字段宽度，64 位十六进制 PSK 放不进去，`POST /api/c5/connect` 直接回一句中文说明，而不是发出去再失败。
4. ~~`STA_CONNECT_TIMEOUT_MS = 15000` 无引用点~~ —— **已删除（2026-12-09）**：实际生效的超时来自 IDF 自己的连接过程，留一个没人读的超时值只会成为第二个、也是错的那个真相来源。
5. ~~`net_sta_transmit_frame()` 已无调用者~~ —— **已删除（2026-12-09）**：它连同只服务于它的`s_peer_mac`/`ensure_peer_mac()`/`s_sta_mac`/`ensure_sta_mac()` 一起拿掉了。留着它的代价是下一个读代码的人会以为「站台能替别人发帧」——那正是 2026-12-08 花掉一整天的那个假设。想找回来看 git 历史即可；`ARCHITECTURE.md` 的接法表也改成 `uplink_netif_input()`。
6. ~~`SDIO_SLAVE_FLAG_HIGH_SPEED` 宏值为 0~~ —— **已核实并写进注释（2026-12-09）**：本 IDF（`.pio/idf55/esp-idf/components/esp_driver_sdio/include/driver/sdio_slave.h:53`）里它确实定义为 0，所以放进 `.flags` 是空操作。现在它留在表达式里只作为「本意如此」的记号，旁边的注释说明它不生效，免得下次有人以为自己打开了高速模式。
7. ~~`sdio_link.c` 的启动日志写死 `4-bit`~~ —— **已改（2026-12-09）**：那行现在只报自己被分到的引脚与接收缓冲，不再声称位宽；位宽是主机侧 climb 的结果，看 `c5link` 的 `khz`/`width` 才准。
8. **40 MHz 现在是否还是"climb 通、重新枚举失败"**：只有注释与 2026-12-08 的日志，硬件被 12 小时长稳占用，这一轮没有复测。
9. **中继串行一次一条连接** —— **是有意的，不是没写完（2026-12-09 定论）**：`relay_task()` 就是 `for(;;){ accept(); serve(client); }`（`firmware/c5/main/tcp_relay.c:223-230`），`serve()` 里两条 socket 共用**一个** 1 KiB 栈外静态缓冲（`firmware/c5/main/tcp_relay.c:126`）与一个 `select()` 泵（`firmware/c5/main/tcp_relay.c:136-141`，20 ms 一轮），空闲 20 s 就断（`kPumpIdleMs = 20000`，`firmware/c5/main/tcp_relay.c:26`）。要多条并发连接就得多一份缓冲与一张连接表，而这块板子（C5）上真正需要并发的场景还不存在：S3 侧的 `UpstreamRouter` 一次只走一个请求。**已知后果写清楚**：`listen(fd, 2)`（`firmware/c5/main/tcp_relay.c:213`）意味着第二个连接在 backlog 里等、第三个会被 lwIP 直接拒——表现出来是"偶发连接重置"，不是"变慢"。`docs/SDIO-DATAPATH-DEBUG.md:678-684` 把同一件事列在"已知边界"里，两处现在说法一致。

`ARCHITECTURE.md` 原先与该代码有三处数字冲突（§3.6 的 1200 ms、§3.6 的 40 MHz / 100 ms、§3.7 的 `192.0.2.1/30`），2026-12-09 已按代码改掉（2200 ms、实测 1-bit 20 MHz、`10.7.0.2/30`），现在两份文档对得上。
