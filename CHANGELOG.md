# CHANGELOG

格式：日期 + 版本 + 变更。每次让 flash/RAM 增长超过 3% 的提交必须写明前后数值。
「实测」= 有命令输出或仪器读数；「计划」= 尚未验证。

## 未发布 — V2.0 Phase 1（双 SoC 基础）

### 新增
- `GOAL.md`：V2.0 需求全文（双 SoC AI 应用平台）。
- `LEGACY_INVENTORY.md`：45 个头文件 / 43 个实现文件的逐模块审计（职责、API、依赖、硬件耦合、判定：保留/隔离/改造/重写/废弃），含 TFT 移除的逐文件清单与目标设备能力边界。
- `ARCHITECTURE.md`：分层与模块边界、五条关键取舍的理由、跨端数据契约（消息 v1 / SSE v2 / UI schema v1 / SDIO 线协议 v1）、Flash 分区提案、失败模式与恢复、多 Agent 文件所有权、与 GOAL 的差异登记。
- `ROADMAP.md`：七个阶段的逐条验收标准与证据要求。
- `tests/host/proto_codec_test.cpp`、`tests/host/proto_stream_test.cpp`、`tests/host/run_tests.bat`：主机侧三套单测（协议编解码、帧层重同步、TLS ClientHello 解析），一条命令跑完。
- C5 侧固件雏形（Phase 0 时在 `coprocessor/`，Phase 1 起在 `firmware/c5/`）：`protocol/proto_codec.c|h` 纯 C 帧编解码、`firmware/c5/main/sdio_link.c` SDIO slave 链路、`firmware/c5/main/net_sta.c` STA 状态机、`firmware/c5/main/coproc_main.c` 命令分发。

### 修复
- `protocol/proto_codec.h`：`proto_sta_state_t` 的枚举与结构体同名冲突（C 里 typedef 共用一个命名空间），导致任何编译都失败。枚举改名为 `proto_sta_phase_t`，同步 `net_sta.c` / `net_sta.h` / `coproc_main.c`。
- `protocol/proto_codec.h`：`proto_scan_entry_t` 实际 41 B（文档 42）、`proto_connect_req_t` 实际 102 B（文档 100）。按语义修正为 42 B / 104 B，并加编译期尺寸断言（C 用 `_Static_assert`，C++ 用 `static_assert`，由 `PROTO_STATIC_ASSERT` 宏分派）。
- `.gitignore`：忽略 `tests/host/proto_*_test[.exe]`。

### 实测记录（基线，冻结于 tag `pre-idf-migration` @ 2c9dbe2）
| env | flash | RAM | 构建耗时 |
|---|---|---|---|
| `esp32-s3-n16r8` | 1,879,713 B / 3,145,728 (59.8%) | 163,840 B / 327,680 (50.0%) | ~60 s |
| `esp32-s3-napt` | 1,794,629 B / 3,145,728 (57.0%) | 153,028 B / 327,680 (46.7%) | ~16 s |

主机侧单测：`cmd /c "tests\host\run_tests.bat"` → 3 套全 PASS。

### 工具链结论（实测）
- PlatformIO `espressif32@6.9.0` 带的 framework-espidf 是 **4.4.7**，`components/soc/` 里没有 `esp32c5`。
- `espressif32@8.0.0/9.0.0` 的 `builder/main.py:239,260` 与 `6.12.0` 的 `builder/frameworks/espidf.py:69-73` 都把 RISC-V 工具链硬编码为 `("esp32c3","esp32c6")`，esp32c5 会落到 `xtensa-esp32c5` 而失败；磁盘上也没有任何 `esp32-c5-devkitc-1.json`。→ **C5 走独立 ESP-IDF 工程**，不改平台 builder（GOAL §4.2 禁止强行绕过兼容性检查）。
- 已取得 ESP-IDF **v5.5.5** 源码树（`.pio/idf55/esp-idf`，gitignored），确认存在 `components/soc/esp32c5`、`SOC_SDIO_SLAVE_SUPPORTED=1`，且 `sdio_slave_pins.h` 的 CLK 9 / CMD 10 / D0 8 / D1 7 / D2 14 / D3 13 与 GOAL §3 的接线表一致。

## 未发布 — V2.0 Phase 1.1 / 1.2（移除 TFT；C5 工程真正编译）

### 变更（1.1，commit `8533262`）
- 删除 `src/TftUi.cpp`（599 行）+ `include/TftUi.h`（68）+ `src/TouchInput.cpp`（315）+ `include/TouchInput.h`（88），以及 `platformio.ini` 的 `lib_deps` 三项（Adafruit ST7735/ST7789、ILI9341、BusIO）。板子成为无屏设备。
- `include/Config.h`：删掉 TFT / 触摸 / UI 几何三段（`PANEL_*`、`CAPTURE_PANEL`、`SCREEN_W/H`、`SCREEN_ROTATION`、`TFT_SPI_HZ`、`TFT_INVERT`、`TFT_BRIGHTNESS`、`PIN_TFT_*`、`PIN_TOUCH_*`、`TOUCH_*`、`UI_*`）。
- `src/main.cpp`：删 `gUi` / `gTouch` 两个全局、`loop()` 里的触摸分发与 `gUi.tick()`；`AgentTools::begin(&gLog, &gNet, &gUi)` → `AgentTools::begin(&gLog, &gNet)`。
- `src/AgentTools.cpp`：工具 `screen_text` 换成 `agent_note`——写进抓包环（`CAPTURE_LOG_CAPACITY` 环形），`/`、`/api/log`、`capture_recent` 都能看到；描述与参数改为 `{"text": ASCII, ≤120 字符}`。
- `include/Config.h` 的 `AI_SYSTEM_PROMPT` / `AI_AGENT_SYSTEM_PROMPT`：不再提"320x240 屏"，改为"板子本身没有屏幕"与"往板载事件日志里留一行 note"。
- `tests/host/run_tests.bat`：`-I coprocessor/protocol` → `-I protocol`（上一阶段目录已迁移，旧路径会让 codec 套件编不过）。

### 变更（1.2，C5 工程）
- `coprocessor/` 迁到 `firmware/c5/` + `protocol/`（与 `ARCHITECTURE.md` §1 的阶段 A 一致）。
- `firmware/c5/sdkconfig.defaults` 新增：USB-Serial-JTAG 控制台、`FREERTOS_HZ=1000`、`ESP_MAIN_TASK_STACK_SIZE=6144`、Wi-Fi 静态/动态缓冲、`CONFIG_LWIP_IP_FORWARD=y` + `CONFIG_LWIP_IPV4_NAPT=y`、`LWIP_MAX_SOCKETS=8`、TCP 收发窗口 11680、`SINGLE_APP_LARGE` 分区。
- `firmware/c5/README.md`：完整可复现的构建配方（IDF_PATH / IDF_TOOLS_PATH / ESP_ROM_ELF_DIR / PATH）与版本矩阵。
- `firmware/c5/main/CMakeLists.txt`：把 `protocol/proto_codec.c` 作为本组件的源文件编进来，`INCLUDE_DIRS` 指到 `protocol/`——两端与 PC 单测共用同一份编解码器，格式不可能漂移。

### 实测记录（1.1 之后，2026-12-05）
| env | flash | RAM |
|---|---|---|
| `esp32-s3-n16r8` | 1,796,397 B / 3,145,728 (57.1%) | 132,400 B / 327,680 (40.4%) |
| `esp32-s3-napt` | 1,716,405 B / 3,145,728 (54.6%) | 121,612 B / 327,680 (37.1%) |

相对 Phase 0 基线：n16r8 **−83,316 B flash / −31,440 B RAM**，napt **−78,224 B / −31,416 B**。
主机侧 `cmd /c "tests\host\run_tests.bat"` → 3 套全 PASS。

### 实测记录（1.2，C5 镜像）
| 产物 | 大小 | 说明 |
|---|---|---|
| `firmware/c5/build/esp32c5_coproc.bin` | 910,864 B | app 分区 0x177000，41% 空闲 |
| `firmware/c5/build/esp32c5_coproc.elf` | 9,982,960 B | 含调试信息 |
| `firmware/c5/build/bootloader/bootloader.bin` | 0x5670 B | 10% 空闲 |

### 工具链结论补充（承接上一节的实测结论）
- IDF v5.5.5 的 `tools/cmake/tool_version_check.cmake:36` 只接受 `esp-14.2.0_20260121`；`platformio/toolchain-riscv32-esp@14.2.0+20241119` 会被拒（旧的 8.4.0 更不行）。装上 `@14.2.0+20260121` 后 `riscv32-esp-elf-gcc` 报 `crosstool-NG esp-14.2.0_20260121`。
- `ESP_ROM_ELF_DIR` 未定义时 `components/esp_rom/gen_gdbinit.py:72` 报错且 `build.ninja` 根本不会生成；补 `esp-rom-elfs-20241011` 后恢复。
- PlatformIO 自带的 `tool-cmake` 是 3.16.4，会在 `build/component_requires.temp.cmake:556` 的 `file(COPY_FILE)` 上失败；换 `platformio/tool-cmake@3.30.2` 解决。
- 还需要 `pip install esp-idf-kconfig idf-component-manager esptool`（系统只有 `C:\Python313`，IDF 默认去找的 `idf5.5_py3.13_env` 不存在，故 configure 时传 `-DPYTHON_DEPS_CHECKED=1 -DPYTHON=C:/Python313/python.exe`）。
- IDF v5.5 **没有** `esp_serial_slave_link` 组件（已移除）；C5 只有 `SOC_SDIO_SLAVE_SUPPORTED`，没有 `SOC_SDMMC_HOST_SUPPORTED` —— 所以 C5 只能当 slave，S3 侧 host 得自己写（`esp_driver_sdmmc` + 自有帧层）。
- IDF v5.5 的 `wifi_scan_config_t` 已无 `max_scan_ap_num` 字段，`net_sta.c` 里那行赋值删除，改由调用方的 32 条上限约束突发量。

### 已知问题 / 阻塞（更新）
- `coproc_main.c` 里 `PROTO_MSG_DATA` 仍回 `PROTO_ERR_UNSUPPORTED`，IP 转发未实现（Phase 1.4）。
- S3 侧链路层已落地（见下一节 1.3），但**至今没有任何硬件被接上**：C5 镜像尚未上板烧录验证，SDIO 总线一次都没有真实跑过。
- C5 镜像的 `--flash_size` 目前按 2 MB 传，要和 S3 的 16 MB 方案一起定。
- 目标设备（Blackmi PAD）不支持 IndexedDB / BroadcastChannel / OffscreenCanvas / 剪贴板 / 摄像头 / 麦克风，触摸仅 2 点 → GOAL §13.3 的浏览器 IndexedDB 层需按 `ARCHITECTURE.md` §7 改方案。
- `README.md` 里"38% / 1.2 MB"一类过期的尺寸描述已在 1.1 一并改成实测值。

## 未发布 — V2.0 Phase 1.3（S3 侧 C5 链路层）

### 变更（1.3，commit `2464bb3`）
- `protocol/c5link_core.{h,c}`（新增，152 + 343 行）：链路**全部策略**，纯 C，不依赖 Arduino、不依赖 ESP-IDF，PC 上可编可跑。探测、带版本校验的握手、500 ms 心跳与 RTT、1.5 s 静默判降级、1 s→60 s 指数退避、连续 32 帧解码失败判半连接总线、复位触发、以及按 wire 形状导出的计数器。
- `src/C5Link.cpp` + `include/C5Link.h`（新增，360 + 161 行）：只有**传输**。SDMMC host 4-bit @ 40 MHz、ESSL SDIO 包边界、GPIO42 复位脉冲（拉低 20 ms、释放后等 1200 ms bootloader）、`poll()` 先排空接收队列再推进状态机。`begin()` 失败不是静默无操作：返回 `kHostInitFailed/kCardInitFailed/kEsslInitFailed` 之一并每 5 s 重试，所以没装 C5 的板子照样启动。
- `vendor/essl/`（新增 8 个文件）：ESSL SDIO **host** 驱动，来自 IDF v5.5.5 测试应用目录。必须 vendored 的理由：Arduino 包里的 `libesp_serial_slave_link.a` 其 `essl_sdio.c.obj` 是空的（55 KB 调试信息、零字节 `.text`），而 IDF 4.4.7 把整个 `essl_sdio.c` 包在 `#if SOC_SDIO_SLAVE_SUPPORTED` 里，S3 只有 `SOC_SDMMC_HOST_SUPPORTED`。来源、唯一一处本地补丁（`PRIx8 → x`）与两套 env 的接入方式记在 `vendor/README.md`。
- `platformio.ini` + `src/CMakeLists.txt`：`protocol/` 的两个 `.c` 与 `vendor/essl/` 的三个 `.c` 进入两套 env；napt env 由 `src/CMakeLists.txt` 承接（不能走 `-I`，PlatformIO 会把 build_flags 套到 IDF 自带组件上并编崩）。
- `src/main.cpp`：`C5Link::instance().begin(&gLog)` 在 setup 里、开店面前调用（失败要落在浏览器能读到的抓包环里，而不是没人接的串口）；`taskNet` 改为 20 ms 轮询 `C5Link::poll()`，原 250 ms 的射频例程保留原节奏。
- `include/Config.h`：`C5LINK_ENABLED` / `C5LINK_TASK_CORE` / `C5LINK_TASK_STACK` / `C5LINK_TASK_PRIO` / `C5LINK_POLL_MS`。开关与引脚表分开，是为了让没装协处理器的板子照常启动。
- `tests/host/c5link_core_test.cpp`（新增，475 行，12 个用例）：假时钟 + 假传输。覆盖握手、版本不匹配停在 DEGRADED、探测超时拉复位并退避、心跳与降级、应答 C5 发起的心跳、坏帧触发退避、4 字节填充裁剪、数据与 ACK 事件透传、命令的 READY 门控、主动重启后重新协商、计数器、C5 重启通知后重协商。`tests/host/run_tests.bat` 增加 `link` 选择子。

### 实测记录（1.3 之后）
| env | flash | RAM |
|---|---|---|
| `esp32-s3-n16r8` | 1,819,781 B / 3,145,728 (57.8%) | 133,856 B / 327,680 (40.8%) |
| `esp32-s3-napt` | 1,741,025 B / 3,145,728 (55.3%) | 123,052 B / 327,680 (37.6%) |

相对 1.1：n16r8 **+23,384 B flash / +1,456 B RAM**，napt **+24,620 B / +1,440 B**（都在 3% 以内，但按本文件开头的规定照样记账）。
主机侧 `cmd /c "tests\host\run_tests.bat"` → 4 套全 PASS（`proto_codec`、`proto_stream`、`c5link_core`、TLS ClientHello 解析）。

### 未验证（1.3 只做到链路层，且没有实物）
- **没有任何硬件被接上。** 上述 12 个用例证明的是状态机对"假 C5"的行为，不是 SDIO 电气层的行为；`sdmmc_card_init()` 与 `essl_sdio_init_dev()` 在真实总线上能否成功，一次都没跑过。
- 真实 HELLO 交换、双向 1 Hz 心跳连续 30 min 无丢帧（1.3 自己的验收条件）→ 未通过，留给 1.4 与实物一起做。
- 三射频 1 小时长跑（1.5）、C5 掉线回落（1.6）、GPIO42 连续 20 次复位（1.7）、SDIO 时钟档位扫描（1.8）→ 均未开始。
- 40 MHz 是 SDIO high-speed 的天花板，也是 C5 侧声明的速度；它不是本板实测出来的最优值。
- 协议 v2 的 `CREDIT` 流控与 `DATA_FRAG` 分片尚未实现；当前只有 `PROTO_CTRL_RESERVED_SLOTS` 与 C5 侧定长发送队列。

## 未发布 — V2.0 Phase 1.4（SDIO 数据面）

### 变更（1.4）

- `protocol/proto_data.{h,c}`（新增，`frag_len` 为 `u16` 而非 `u8`，`PROTO_DATA_HDR_LEN = 9`）：`PROTO_MSG_DATA` 的载荷格式与分片/重组器。8 槽、1.5 s 超时、覆盖位图（192 B/槽，不是 1518 个 `bool`）。只有新置位的比特才计入已收字节，所以重复片与重叠片不能把 `got` 抬到 `total_len` 之上；同 `packet_id` 撞上不同 `total_len` 判为回绕，丢半成品重开——否则旧包后半截会拼进新包前半截，得到一个长度对、内容错的帧。发送端 `emit` 失败时补发零长度 `ABORT` 片，不然接收端那个槽要占到超时。
- `include/C5Netif.h` + `src/C5Netif.cpp`（新增，110 + 357 行）：lwIP netif，另一侧是 C5 的 station 电台。两个非教科书决定：用 `NETIF_FLAG_ETHERNET` 而不是 `NETIF_FLAG_ETHARP`（后者会让 lwIP 换成 `etharp_output` 并要求解析邻居，这里没有邻居；缺 `ETHERNET` 则帧头会被当成 IP 头）；注入走 `netif->input`（`tcpip_input`）而不是 `netif_input`（后者在本任务里直接跑 IP 栈，等于从 lwIP 不认识的任务里改它的状态，破坏会在之后以随机崩溃出现）。输入侧另有 6 槽队列 + 独立任务，避免 lwIP 接收路径落在链路心跳的关键路径上。
- `C5Link::sendIpPacket` → `C5Link::sendData`：它现在搬的是一片 `PROTO_MSG_DATA`（分片头 + 字节），不是 IP 包；分片由知道 MTU 的那一层做。
- C5 侧 `firmware/c5/main/net_sta.c`：新增 `esp_wifi_internal_reg_rxcb` 接收路径。回调在 Wi-Fi 任务上下文里跑，驱动缓冲区只在回调期间有效，所以只做一次 memcpy 进 4 槽暂存环再通知转发任务；环满时丢帧并计数，不阻塞（阻塞会伤 beacon 时序，丢掉的帧有 TCP 重传兜底）。
- C5 侧 `firmware/c5/main/coproc_main.c`：`PROTO_MSG_DATA` 从 `PROTO_ERR_UNSUPPORTED` 占位改成真转发——上行 `proto_data_fragment` + `link_send_msg`，下行 `proto_data_reasm_feed` + `net_sta_transmit_frame`。`link_send_msg()` 会把 `proto_encode` 结果写进调用者提供的 scratch，所以心跳循环与 Wi-Fi RX 任务各用一份 `s_tx_scratch` / `s_down_scratch`——这不是保守，是数据竞争。数据面失败计入 `link_errors` 上报。
- `src/main.cpp`：数据面在 `C5Link::begin()` 之后立即启动，即使尚未握手——netif 的 output 在链路 READY 前拒绝发包，于是“协处理器缺失”是上行降级而不是启动失败。`taskNet` 20 ms 循环里增加 `c5netifInstance().poll()`。
- 删除 `protocol/proto.h`：只做文档的同一份 spec 副本，缺 `PROTO_ERR_VERSION`，且带着不存在的 `PROTO_STA_DISCONNECTED`。`proto_codec.h` 成为唯一来源。这一条关闭了 `LEGACY_INVENTORY.md` §5.5 的“双真相”。
- `src/CMakeLists.txt`：`foreach` 里 `${ESSL_BACKEND}` 未展开，循环实际在检查一个分号拼接串（`EXISTS()` 恒假）；改为逐条列出，并加入 `proto_data.c`。
- `tests/host/proto_data_test.cpp`（新增，15 个用例）+ `run_tests.bat` 的 `data` 选择子：单片、两片、恰好一片、越界拒绝、发送失败补 ABORT、乱序、重复、重叠、6 种畸形头、id 回绕、超时、槽耗尽、14→1518 全扫一遍逐字节比对。

### 实测记录（1.4 之后）

| env | flash | RAM |
|---|---|---|
| `esp32-s3-n16r8` | 1,843,121 B / 3,145,728 (58.6%) | 147,768 B / 327,680 (45.1%) |
| `esp32-s3-napt` | 1,762,597 B / 3,145,728 (56.0%) | 136,964 B / 327,680 (41.8%) |

相对 1.3：n16r8 **+23,340 B flash / +13,912 B RAM**，napt **+21,572 B / +13,912 B**。RAM 的 +13,912 B 主要是 netif 结构体 + 6 槽 × 1520 B 接收队列（约 9.1 KB）——这块按设计是必需的，已在 `ARCHITECTURE.md` §3.7 记账。

主机侧 `cmd /c "tests\host\run_tests.bat"` → **5 套全 PASS**（`proto_codec`、`proto_stream`、`c5link_core`、`proto_data`、TLS ClientHello 解析）。

### 未验证（1.4）

- **仍然没有任何硬件被接上。** 分片/重组器有 PC 单测，但 `essl_sdio_init_dev()`、真实 SDIO 总线、C5 的 `esp_wifi_internal_reg_rxcb` 回调一次都没在实物上跑过。
- 真正的端到端（AP 客户端 → S3 → SDIO → C5 → 上游）从未打通。
- 吞吐量/延迟没有数值；1.8 的时钟扫描仍需硬件。
