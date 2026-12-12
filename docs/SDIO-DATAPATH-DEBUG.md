# SDIO 数据面 0x107 超时排查（S3 主机 ↔ C5 从机）

## 正式 PCB 初次上电 · 2026-12-12

两颗芯片分别通过原生 USB `COM12` 和 CH340 `COM9` 烧录并启动。S3 用仓库原始映射时，连 400 kHz、1-bit 也停在 CMD5 超时。C5 串口已经输出 `slave up`，S3 在 C5 复位期间加弱下拉后六根线仍读高。实物测得 R9、R10、R11 各自导通。

仓库 [`ESP32S3C5-48x42.epro`](../hardware/ESP32S3C5-48x42.epro) 按 WT0132C5 布线。DOIT ESPC5-12E-H4 的 EN、UART 和电源位置相同，SDIO 焊盘排列不同。C5 固件使用芯片固定 SDIO GPIO，S3 通过 GPIO Matrix 补偿焊盘排列。 [DOIT 引脚表](https://esp32s.com/wp-content/uploads/2026/11/datasheet-ESPC5-12E_User_Manual.pdf#page=8) · [WT0132C5-S5 引脚表](https://img03.71360.com/w3/77q677/20250908/fe7cd565ecde7539fbe4f3d2dde65c1b.pdf#page=9)

| 信号 | 原工程 U1 焊盘 | DOIT 对应焊盘 | DOIT 环境所用 S3 GPIO |
| --- | ---: | ---: | ---: |
| CLK | 12 | 11 | 12 |
| CMD | 11 | 12 | 11 |
| DAT0 | 13 | 10 | 13 |
| DAT1 | 14 | 9 | 14 |
| DAT2 | 10 | 14 | 9 |
| DAT3 | 9 | 13 | 10 |

`esp32-s3-pcb-doit` 实测在 20 MHz、4-bit 下通过枚举、Function 1 和 CMD53 读写探针，C5 串口收到应用握手。S3 在第二次握手后保持 READY 至最后一次采样，约 64 秒，累计发送 149 帧、接收 285 帧，收发丢帧和错误计数均为 0。该轮 C5 没有上行租约，主要覆盖控制帧、心跳和状态同步。带负载吞吐、误码和组合长跑继续按 `ROADMAP.md` 验收。

该轮 S3 应用镜像 SHA-256 `dd5a4970e2d0234d3a916afd62498e6956c73a6671076e88029356edd2348b32`，C5 应用镜像 SHA-256 `0d3f178fd2a1a1d610a02c8e836944fb6f3730883c94127faf35258ec81741d3`。

## 早期开发板排查

> 状态：**已在 S3 侧实施修复补丁**（`src/C5Link.cpp` + `include/C5Link.h`），S3 固件编译通过。
> C5 侧**未改动**（理由见 §9.3），未提交 git，未烧写。
> 结论分成两类写法：**VERIFIED** = 有 file:line 或日志行直接支撑；**HYPOTHESIS** = 由前者的推理，尚未用日志/示波器证明。
> 行号以本次改动后的文件为准。本文件只描述诊断与补丁，未触及 Wi-Fi / 门户相关代码。

---

## 1. 现象

| 观测 | 位置 |
| --- | --- |
| `[c5] sdio link up: 1000 kHz 4-bit` | S3 串口，`src/C5Link.cpp:437-438` 的 `tryStart()` 成功路径 |
| `I sdio_link: slave up: 4-bit, CLK=9 CMD=10 D0=8 D1=7 D2=14 D3=13` | C5 串口，`firmware/c5/main/sdio_link.c:300` |
| `E (...) sdmmc_io: sdmmc_io_rw_extended: sdmmc_send_cmd returned 0x107`，约每 120 ms 一条 | S3 串口，`C5Link::poll()` → `essl_get_packet()` |

关键点：**枚举成功只覆盖 function 0**。`sdmmc_card_init()` 的流程是 CMD5(IO_SEND_OP_COND) / CMD3 / CMD7 / CMD52 读写 CCCR，最后一步是切 4-bit 的那条 CMD52 写（`.pio/idf55/esp-idf/components/sdmmc/sdmmc_init.c:151` 的 `sdmmc_init_io_bus_width` 步）。整个 `sdmmc_init.c` 里没有任何 CIS/数据窗口访问 —— **枚举阶段一条 CMD53 都没发过**（VERIFIED：`sdmmc_init.c` 内 grep `cis` 无命中）。所以 "link up" 的语义只是"卡在 function 0 上认出来了"。

---

## 2. 问题 1：vendored ESSL 的初始化到底做了什么

### 2.1 `essl_sdio_init_dev()` 不发任何 SDIO 事务（VERIFIED）

`vendor/essl/essl_sdio.c:104-129`：只做三件事 —— 分配 context、`calloc` dev、填函数表：

- `vendor/essl/essl_sdio.c:112` `ctx->card = config->card;`
- `:113` `ctx->recv_buffer_size = config->recv_buffer_size;`
- `:116` `ctx->block_size = 0x200;`（写死 512，不来自配置）
- `:118` `dev->init = &essl_sdio_init;` 等

它是纯内存函数，一个 CMD52/CMD53 都不发。**所以"链路 up"之后主机侧一条 CMD53 都还没打过**，除非别处另外调用。

### 2.2 真正碰 CCCR/FBR 的是 `essl_sdio_init()`，由 `essl_init()` 调起（VERIFIED）

- `vendor/essl/essl.c:45-48` `essl_init()` 的全部内容就是 `return handle->init(handle->args, wait_ms);`
- `vendor/essl/essl_sdio.c:146-252 essl_sdio_init()` 依次：
  1. `:153` CMD52 读 CCCR `SD_IO_CCCR_FN_ENABLE`(0x02)、`:156` 读 `SD_IO_CCCR_FN_READY`(0x03)；
  2. `:167-168` `ioe |= FUNC1_EN_MASK;` 然后 **CMD52 写 0x02 = ioe**（`FUNC1_EN_MASK` = `BIT(1)`，见 `:40`）—— **这就是"打开 function 1"**；
  3. `:175-181` `while ((ior & FUNC1_EN_MASK) == 0) { 读 0x03 }` —— 等从机举 FN_READY，**没有超时上限，且忽略传入的 `wait_ms`**；
  4. `:192-193` CMD52 读改写 `SD_IO_CCCR_INT_ENABLE`(0x04) |= `BIT(0)|FUNC1_EN_MASK`；
  5. `:208` CMD52 读改写 `SD_IO_CCCR_BUS_WIDTH` |= `CCCR_BUS_WIDTH_ECSI`；
  6. `:220-228` 设 **function 0** 块大小 512（`SD_IO_FBR_START*0 + 0x10/0x11`）；
  7. `:231-250` 设 **function 1** 块大小 = `ctx->block_size`（=512），地址 `SD_IO_FBR_START*1 + 0x10/0x11`，写后读回，不一致只 `ESP_LOGW` 并以读回值为准。

### 2.3 第一条 function-1 CMD53 是哪一条（VERIFIED）

`vendor/essl/essl_sdio.c:390-411` `essl_sdio_update_rx_data_size()` → `essl_sdio_read_bytes(ctx, 4, HOST_SLCHOST_PKT_LEN_REG, &len)`；`HOST_SLCHOST_PKT_LEN_REG = DR_REG_SLCHOST_BASE + 0x60`（`:25`）。跳板在 `:88-102`：`sdmmc_io_read_bytes(card, /*function=*/1, addr & 0x3FF, ...)` → `sdmmc_io_rw_extended()` → 报错文本就是现场看到的那一条（`.pio/idf55/esp-idf/components/sdmmc/sdmmc_io.c:377-379`）。

C5 侧的寄存器映射与 vendored ESSL 一致（VERIFIED）：`.pio/idf55/esp-idf/components/soc/esp32c5/register/soc/sdio_slc_host_reg.h` 里 PKT_LEN 仍是 0x60、FUNC1_INT_ENA 仍是 0xdc。**寄存器映射不是本次问题的原因。**

### 2.4 工程里从来没调用过 `essl_init()`（VERIFIED）

grep `essl_init|essl_wait_for_ready|essl_set_intr_ena|essl_get_intr` 全仓，命中只有 `vendor/essl/` 自身与一个无关的 `tools/essl.txt`（源码片段转储，不参与编译）。`src/C5Link.cpp` 里实际调用的 `essl_*` 只有 `essl_sdio_init_dev`、`essl_get_packet`、`essl_send_packet`、`essl_sdio_deinit_dev`。

**结论：CCCR 里 function 1 的使能位从来没有被写过 → 从机的 function 1 数据窗口对主机是关闭的**（HYPOTHESIS，见 §7 排序）。

---

## 3. 问题 2：C5 从机配置 vs ESSL 主机的期望

C5 配置：`firmware/c5/main/sdio_link.c:262-269`

```c
sdio_slave_config_t config = {
    .timing = SDIO_SLAVE_TIMING_PSEND_PSAMPLE,
    .sending_mode = SDIO_SLAVE_SEND_PACKET,
    .send_queue_size = LINK_SEND_QUEUE,          // 12   (sdio_link.c:46)
    .recv_buffer_size = LINK_RECV_BUF_SIZE,      // 128  (sdio_link.c:43)
    .flags = SDIO_SLAVE_FLAG_HIGH_SPEED,
};
```

| 项 | C5 取值 | 主机/ESSL 期望 | 判定 |
| --- | --- | --- | --- |
| 使能位（CCCR 0x02 bit1） | 由主机写；从机硬件 `ioenable1` 只是 RO 镜像 | ESSL `essl_sdio_init()` 会写 | **不一致：本工程主机从未写**（VERIFIED 缺失 + §2.4） |
| function 1 块大小（FBR 0x110/0x111） | 从机不参与 | ESSL 设为 512（`essl_sdio.c:231-250`） | **从机无此概念，缺的仍是主机那一步** |
| `recv_buffer_size` 128 vs `C5_SDIO_RECV_BUF` | 两侧都是 128（`firmware/c5/main/sdio_link.c:43`、`include/C5Link.h:62-63`） | ESSL 的 `recv_buffer_size` 只用于**发送**切块上限；收包按 512 字节块写（`vendor/essl/essl_sdio.c:340` `const int block_size = 512; //currently our driver don't support block size other than 512`） | 一致（128 = 128）。一帧最长 `PROTO_MAX_FRAME` = 8+1024+2 = **1034 B**（`protocol/proto_codec.h:16-19`），主机侧会拆成 2×512 块写 + 10 B 字节模式；从机 rx 任务用 `sdio_slave_recv_packet()` + `ESP_ERR_NOT_FINISHED` 链式收（`firmware/c5/main/sdio_link.c:220-253`，链长上限 16×128 = 2048 B），够用但余量小 → **不是 0x107 的原因，是可优化项** |
| 块大小 512 vs 128 | 从机缓冲 128 | 主机块 512 | 不冲突：SDIO 从机 SLC 用 DMA 把多个 128 B 缓冲串成一包，与主机块大小无关 |
| `sending_mode = SDIO_SLAVE_SEND_PACKET` | 包模式 | ESSL 按 `PKT_LEN`(0x60) 读包 | **必须**是包模式，已正确 |
| `flags = SDIO_SLAVE_FLAG_HIGH_SPEED` | 宏值就是 `0`（`.pio/idf55/esp-idf/components/esp_driver_sdio/include/driver/sdio_slave.h:53` `#define SDIO_SLAVE_FLAG_HIGH_SPEED 0`）即默认开 HS | 1 MHz 下 HS 位无意义 | 一致，不影响 |
| `timing = PSEND_PSAMPLE` | 上升沿发/上升沿采 | `components/hal/include/hal/sdio_slave_types.h:31` 注明 "Default value for HS mode" | 与 HS 配套、自洽；**但在杜邦线上是可疑项**（后备候选，见 §7 #3） |
| `sdio_slave_set_host_intena(SEND_NEW_PACKET)` | 只开了"新包"这一个主机可读中断源 | S3 侧是**纯轮询**（`C5Link::poll()`），从不用 DAT1 中断 | 一致，不影响；改用中断才需要 `sdmmc_io_enable_int()` 与更多源 |

**要点：C5 侧没有任何配置项能弥补"主机没写 CCCR FN_ENABLE"** —— 该位在 SDIO 规范里只能由主机（CMD52 to function 0）置位，从机硬件只负责把它镜像到 `HINF_CFG_DATA1` 的 RO 位 `ioenable1`（bit11，`.pio/idf55/esp-idf/components/soc/esp32c5/register/soc/sdio_hinf_reg.h` 里的 `HINF_IOENABLE1`）。这就是补丁落在 S3 侧、而不是 C5 侧的原因。

---

## 4. 问题 3：C5 的初始化顺序（不是原因）

`firmware/c5/main/coproc_main.c`（VERIFIED）：

| 行 | 调用 | 说明 |
| --- | --- | --- |
| 305 | `nvs_flash_init()` | 链接之前唯一的阻塞步骤 |
| **313** | **`link_init()`** | 首次 `sdio_slave_initialize/start()` 都在里面 |
| 318 | `net_sta_init(on_sta_change)` | WiFi STA，**在链接之后** |
| 326-329 | `proto_data_reasm_init()` / rx 回调 / 派发任务 | |
| 333-341 | 500 ms 心跳循环 | |

`link_init()` 内部顺序（`firmware/c5/main/sdio_link.c:258-305`）：`sdio_slave_initialize`(271) → 注册并 load 16 个 128 B 收缓冲(277-282) → `sdio_slave_set_host_intena`(287) → `sdio_slave_start`(289) → 起 rx 任务(295) → 打印引脚(300-304)。

**结论：从机在 WiFi 之前就把 SDIO 从机部分完整启动，不存在"枚举完成时 function 1 数据口还没服务"的时序问题**（VERIFIED，代码顺序）。S3 侧还额外等了 `kBootWaitMs = 2200 ms`（`src/C5Link.cpp:92`），比 C5 从复位到 `sdio_slave_start` 长一个量级。

补充：`sdio_slave_start()` 会置 `sdio_ioready1`（VERIFIED：`.pio/idf55/esp-idf/components/esp_driver_sdio/src/sdio_slave.c:438 sdio_slave_hal_set_ioready(context.hal, true)` → `components/hal/esp32c5/include/hal/sdio_slave_ll.h:190-192 hinf->cfg_data1.sdio_ioready1 = ready ? 1 : 0`）。所以只要主机肯写 FN_ENABLE，FN_READY 的 bit1 必然已经是 1，主机侧的等待一次读就能过。

---

## 5. 问题 4：S3 侧缺了什么（VERIFIED）

`src/C5Link.cpp` 原 `tryStart()` 成功路径只有：`sdmmc_card_init` → `essl_sdio_init_dev` → 打印 "link up"。对照官方初始化顺序（VERIFIED）：

- `.pio/idf55/esp-idf/docs/en/api-reference/protocols/esp_serial_slave_link.rst:97-100`：① init host ② `sdmmc_card_init` ③ `essl_sdio_init_dev` ④ **`essl_init`（"do initialization of the SDIO part"）** ⑤ `essl_wait_for_ready`。
- 同仓库的参考主机实现 `.pio/idf55/esp-idf/components/esp_driver_sdio/test_apps/sdio/sdio_common_tests/host_sdmmc/main/test_sdio_sdhost.c:56-113`：`s_master_init()` 在 `essl_sdio_init_dev` 之后**紧接着** `:108 TEST_ESP_OK(essl_init(*out_handle, TEST_TIMEOUT_MAX));` 才开始收发包。
- 协议文档 `.pio/idf55/esp-idf/docs/en/api-reference/protocols/esp_sdio_slave_protocol.rst` 的 `_esp_slave_init` 步骤 8：**"Enable func1: CMD52 (Write 0x02 = 0x02)"**。

缺失项清单（补丁前）：

| 应有步骤 | 补丁前状态 |
| --- | --- |
| CMD52 写 CCCR 0x02 \|= bit1（使能 function 1） | **缺**（本次补） |
| 等 FN_READY bit1 | **缺**（本次补，带上限） |
| CMD52 写 FBR 0x110/0x111 = 512（function 1 块大小） | **缺**（本次补） |
| `essl_init()` 整包调用 | **故意不调**：`vendor/essl/essl_sdio.c:175-181` 无超时死等 + `:220-245` `ESP_ERROR_CHECK` 会 abort，见 §9.2 |
| DAT1 中断处理 | 不需要：本设计纯轮询 |
| `essl_get_packet(..., wait_ms)` 的等待值 | **合理**：`kRecvWaitMs = 0`（`src/C5Link.cpp:105`），且 `vendor/essl/essl.c:104-133` 一旦发现 `data_available > 0` 就跳出循环，`len = min(available, size)` 有钳位，0 不会导致丢包 |
| 4-bit + 1 MHz | 从机配置支持（从机上限 40 MHz，HS 位默认开），1 MHz 只是"很慢"，本身不是问题 |

---

## 6. 0x107 究竟是什么（为什么不能只靠 errno 判断）

- `0x107` = `ESP_ERR_TIMEOUT`（VERIFIED）。
- `.pio/idf55/esp-idf/components/esp_driver_sdmmc/src/sdmmc_transaction.c` 里，**同一个 0x107 至少对应三种情况**：
  - `:301-309 process_command_response()`：RTO（无响应）→ `ESP_ERR_TIMEOUT`；
  - `:321-333 process_data_status()`：DTO（数据相超时）→ `ESP_ERR_TIMEOUT`；写方向 EBE 也是 `ESP_ERR_TIMEOUT`；
  - `:218-225 handle_event()`：等不到主机事件（软件超时，`cmd->timeout_ms`）。
- 时间尺度可以区分（HYPOTHESIS，依据是 VERIFIED 的常量）：
  - 数据相硬件超时写死 **100 ms**：`.pio/idf55/esp-idf/components/esp_driver_sdmmc/src/sdmmc_host.c:295-298 sdmmc_host_set_data_timeout()`，`data_timeout_ms = 100; data_timeout_cycles = 100 * freq_khz`；
  - 软件等事件超时是 `SDMMC_DEFAULT_CMD_TIMEOUT_MS = 1000`（`.pio/idf55/esp-idf/components/sdmmc/sdmmc_common.h:48`）；
  - 现场约 **120 ms 一条**，而 `C5LINK_POLL_MS = 20`（`include/Config.h:147`）。代码里还有独立旁证：`src/C5Link.cpp:598` 的注释写着 "stop paying 120 ms per poll for it" —— 作者已经量到单条失败读 ≈ 120 ms。120 ms ≈ 100 ms 数据超时 + 20 ms 轮询节拍 ⇒ **更像 DTO：卡回了 R5，但数据相没有数据**；若完全无响应（RTO）或软件等事件，节拍应接近 1 s 级。
  - 这一条是本次新日志要去证实/证伪的重点（见 §10.2）。

---

## 7. 根因候选（排序）

| # | 候选 | 证据 | 类型 |
| --- | --- | --- | --- |
| 1 | **主机从未写 CCCR FN_ENABLE 的 bit1**，function 1 数据窗口关闭，CMD53 拿不到数据 | §2.4 全仓无 `essl_init` 调用；§2.2 该步在此函数内；文档步骤 8；120 ms ≈ 100 ms DTO | VERIFIED（缺失事实）+ HYPOTHESIS（因果链） |
| 2 | FBR function 1 块大小未设（512） | `vendor/essl/essl_sdio.c:231-250` 是唯一设置点 | VERIFIED（缺失）+ HYPOTHESIS（影响切块/对齐，可能表现为数据错或超时） |
| 3 | 杜邦线 + `PSEND_PSAMPLE` 在 4-bit 下的采样余量 | 阶梯第 0 级 `{1000,1}` 似乎没过（现场日志直接在 4-bit 成功）→ 见 §11 第 4 条；`components/hal/include/hal/sdio_slave_types.h:31-40` 另有 `NSEND_PSAMPLE`（DS 模式默认）可选 | HYPOTHESIS |
| 4 | 从机收缓冲 128 B < 主机 512 B 块 | §3 表格；`sdio_link.c:220-253` 已用链式收，理论够用 | VERIFIED（配置）+ HYPOTHESIS（余量小，非本次原因） |
| 5 | 寄存器映射不匹配 | C5 `sdio_slc_host_reg.h` 与 ESSL 期望一致（PKT_LEN 0x60 / FUNC1_INT_ENA 0xdc） | 已排除（VERIFIED） |
| 6 | C5 初始化顺序 / 从机未就绪 | `coproc_main.c:313` 在 WiFi 之前 | 已排除（VERIFIED） |

---

## 8. 证据表

| # | 结论 | 类型 | 证据 |
| --- | --- | --- | --- |
| E1 | `essl_sdio_init_dev()` 只分配内存、不发 SDIO 事务 | VERIFIED | `vendor/essl/essl_sdio.c:104-129` |
| E2 | `essl_init()` 只是 `handle->init()` 的跳板 | VERIFIED | `vendor/essl/essl.c:45-48` |
| E3 | CCCR 0x02 \|= BIT(1) 的 CMD52 写，只在 `essl_sdio_init()` 里 | VERIFIED | `vendor/essl/essl_sdio.c:167-168`（`FUNC1_EN_MASK` 定义于 `:40`） |
| E4 | 等 FN_READY 是无上限 while，忽略 `wait_ms` | VERIFIED | `vendor/essl/essl_sdio.c:175-181` |
| E5 | 块大小两步用 `ESP_ERROR_CHECK` 包裹 | VERIFIED | `vendor/essl/essl_sdio.c:220-228`、`:231-250` |
| E6 | 第一条 function-1 CMD53 = 读 0x60 PKT_LEN 4 字节 | VERIFIED | `vendor/essl/essl_sdio.c:390-411`、`:88-102`、`:25` |
| E7 | 报错文本出处 | VERIFIED | `.pio/idf55/esp-idf/components/sdmmc/sdmmc_io.c:377-379` |
| E8 | 全仓无 `essl_init` / `essl_wait_for_ready` 调用 | VERIFIED | grep（仅 `vendor/essl/` 与 `tools/essl.txt` 命中） |
| E9 | 枚举阶段无 CMD53；最后一步是 4-bit CMD52 | VERIFIED | `.pio/idf55/esp-idf/components/sdmmc/sdmmc_init.c:84,151,153` |
| E10 | 官方初始化第 4 步是 `essl_init` | VERIFIED | `.pio/idf55/esp-idf/docs/en/api-reference/protocols/esp_serial_slave_link.rst:97-100` |
| E11 | 协议文档步骤 8 = "Enable func1 CMD52 (0x02 = 0x02)" | VERIFIED | `.pio/idf55/esp-idf/docs/en/api-reference/protocols/esp_sdio_slave_protocol.rst` |
| E12 | 参考主机实现在 `essl_sdio_init_dev` 后立刻 `essl_init(..., TEST_TIMEOUT_MAX)` | VERIFIED | `.../test_apps/sdio/sdio_common_tests/host_sdmmc/main/test_sdio_sdhost.c:108` |
| E13 | 从机 `sdio_slave_start()` 置 `sdio_ioready1` | VERIFIED | `.pio/idf55/esp-idf/components/esp_driver_sdio/src/sdio_slave.c:438`；`components/hal/esp32c5/include/hal/sdio_slave_ll.h:190-192` |
| E14 | `SDIO_SLAVE_FLAG_HIGH_SPEED` 宏值 = 0（默认开 HS） | VERIFIED | `components/esp_driver_sdio/include/driver/sdio_slave.h:52-53` |
| E15 | `PSEND_PSAMPLE` 是 HS 模式默认值 | VERIFIED | `components/hal/include/hal/sdio_slave_types.h:31-40` |
| E16 | 数据相硬件超时 100 ms | VERIFIED | `components/esp_driver_sdmmc/src/sdmmc_host.c:295-298` |
| E17 | 软件等事件超时 1000 ms | VERIFIED | `components/sdmmc/sdmmc_common.h:48`、`components/esp_driver_sdmmc/src/sdmmc_transaction.c:218` |
| E18 | RTO / DTO 都映射成 `ESP_ERR_TIMEOUT` | VERIFIED | `components/esp_driver_sdmmc/src/sdmmc_transaction.c:301-309`、`:321-333` |
| E19 | C5 寄存器映射与 ESSL 一致 | VERIFIED | `components/soc/esp32c5/register/soc/sdio_slc_host_reg.h`（0x60 / 0xdc） |
| E20 | C5 `link_init()` 早于 WiFi | VERIFIED | `firmware/c5/main/coproc_main.c:313` vs `:318` |
| E21 | 从机收包链式处理 `ESP_ERR_NOT_FINISHED` | VERIFIED | `firmware/c5/main/sdio_link.c:220-253` |
| E22 | 一帧最大 1034 B > 从机 128 B 缓冲 | VERIFIED | `protocol/proto_codec.h:16-19`、`firmware/c5/main/sdio_link.c:43` |
| E23 | 轮询节拍 20 ms | VERIFIED | `include/Config.h:147 C5LINK_POLL_MS 20` |
| E24 | 120 ms ≈ 100 ms DTO，故更像数据相而非无响应 | HYPOTHESIS | 由 E16/E17/E23 推理 |
| E25 | 单条失败读实测 ≈ 120 ms（作者注释） | VERIFIED | `src/C5Link.cpp:598` "stop paying 120 ms per poll for it" |
| E26 | 未使能 function 1 ⇒ CMD53 数据相不给数据 | HYPOTHESIS | 由 E3/E8/E24 推理；待 §10.2 日志证实 |

---

## 9. 补丁（最小改动，仅 S3 侧，2 个文件）

### 9.1 改了什么

**`include/C5Link.h`**（1 处声明，加在 `tryStart()` 之后）

```cpp
  BeginResult tryStart();
  // 打开 SDIO function 1（CCCR FN_ENABLE 的 bit1 + FBR 块大小）。枚举和
  // essl_sdio_init_dev() 都不碰这一步，缺了它第一条 CMD53 就回 0x107。
  bool openFunction1(void* card);
```

**`src/C5Link.cpp`**（4 处）

1. 头文件：新增 `#include <driver/sdmmc_defs.h>`（CCCR 寄存器号只在这里，`sdmmc_cmd.h` 只带类型）、`<freertos/FreeRTOS.h>`、`<freertos/task.h>`。
2. 匿名 namespace 新增常量 `kCccrFn1Bit = 1u << 1`、`kFnReadyTries = 50`、`kFnReadyStepMs = 10`、`kFn1BlockSize = 512`。
3. 新增 `C5Link::openFunction1(void* card)`（`src/C5Link.cpp:248-321`）：读 CCCR 0x02/0x03 → 写 0x02 \|= bit1 → 有上限地等 0x03 bit1（最多 50×10 ms）→ 写 FBR 0x110/0x111 = 512 并读回 → 记一行 `sdio fn1: CCCR 0x02=.. 0x03=.. block=..`。任何一步失败只 `return false`：不 abort，不死等。
4. `tryStart()` 成功路径（`src/C5Link.cpp:415-435`）：`essl_sdio_init_dev` 之后立刻 `openFunction1()`；失败则 `essl_sdio_deinit_dev` + `free(card)` + `host.deinit()` + `essl_/card_ = nullptr` + `return kEsslInitFailed`（交给既有重试阶梯，其他行为不变）；成功则立刻补一条验证性 CMD53：`essl_get_rx_data_size(handle, &pkt_len, 0)`，日志 `sdio fn1: first CMD53 -> %s, pkt_len=%u`。

没有改动：`essl_get_packet(..., kRecvWaitMs=0)` 的调用方式、时钟/位宽阶梯、复位时序、`poll()` 的失败计数逻辑、C5 侧任何文件。

### 9.2 为什么不直接调 `essl_init()`

`vendor/essl/essl_sdio.c:175-181` 是**没有超时的 while**（忽略传入的 `wait_ms`），`:220-228`/`:231-250` 又用 `ESP_ERROR_CHECK` 包住。从机若没举 FN_READY，前者把网络任务永久挂死（比现在每 120 ms 一条错误日志糟得多），后者直接 abort 整块板子。重写这几步的代价约 70 行，换来的是可见的失败原因。

### 9.3 为什么不是 C5 侧改动

用户希望优先改 C5（迭代快），但 **CCCR FN_ENABLE 只能由主机写**：C5 侧的 `ioenable1` 是只读镜像（`sdio_hinf_reg.h` 的 `HINF_IOENABLE1`，bit11，RO）。C5 侧唯一有价值的是"体检"，见 §10.3。

---

## 10. 构建与验证

### 10.1 构建命令

- **S3（本次补丁唯一涉及的一侧）**：`platformio.ini` 里只有 `[env:esp32-s3-n16r8]` 与 `[env:esp32-s3-napt]` 两个环境，**没有 c5 环境**。

  ```powershell
  cd D:\Github\ESP32-Website
  pio run -e esp32-s3-n16r8
  ```

  本次已执行：**SUCCESS，11.82 s**，`RAM 51.8% / Flash 55.6%`。未烧写。

- **C5（本次未改，命令照抄 `firmware/c5/README.md:22-42`，需要时用）**：ESP-IDF v5.5.5 在 `D:\Github\ESP32-Website\.pio\idf55\esp-idf`，`IDF_TARGET=esp32c5`，RISC-V 工具链在 `%USERPROFILE%\.platformio\packages\toolchain-riscv32-esp@14.2.0+20241119\bin`：

  ```powershell
  $env:IDF_PATH = "D:\Github\ESP32-Website\.pio\idf55\esp-idf"
  $env:IDF_TOOLS_PATH = "$env:USERPROFILE\.espressif"
  $env:PATH = "$env:USERPROFILE\.platformio\packages\toolchain-riscv32-esp@14.2.0+20241119\bin;$env:PATH"
  python "$env:IDF_PATH\tools\idf.py" -C firmware\c5 -DIDF_TARGET=esp32c5 build
  ```

### 10.2 串口日志判据（烧写后）

按顺序看到这些即可逐步定位：

1. `sdio link up: 1000 kHz, 4-bit` —— 枚举仍 OK（与以前一致）。
2. **新增** `sdio fn1: CCCR 0x02=0x02 0x03=0x02 block=512` —— FN_ENABLE 写进去了、从机 FN_READY 已举旗、块大小回读正确。**这一行是本补丁的核心证据**；若 0x03 的 bit1 为 0，会打印 `sdio fn1: FN_READY stayed 0x..`（此时故障在从机侧启动，不在主机 CCCR 写）。
3. **新增** `sdio fn1: first CMD53 -> ESP_OK, pkt_len=N` —— 数据面已通（`pkt_len` 是从机当前排队字节数，空闲时应为 0，S3 发出握手帧后应变成帧长）。
4. 原来约每 120 ms 一条的 `sdmmc_io_rw_extended ... 0x107` **消失**。
5. 随后出现协议层握手/心跳的正常日志，`poll()` 不再累计 `recv_fails_`，不会打印 `sdio: N reads in a row failed - link dropped`。

**若第 2 步通过、第 3 步仍是 0x107**：说明 CCCR 已打开但数据窗口仍不通，转 §7 候选 3（时序）—— 把 C5 的 `.timing` 改成 `SDIO_SLAVE_TIMING_NSEND_PSAMPLE`，或在 S3 侧单独验第 0 级 `{1000, 1}`（1-bit），并确认 C5 日志里阶梯是否从 1-bit 掉到了 4-bit。注意 0x107 在 RTO/DTO 之间无法从 errno 区分（E18），这时需要示波器或 §10.3 的寄存器体检。

### 10.3 （可选）C5 侧寄存器体检

C5 硬件把主机的 FN_ENABLE bit1 镜像到 `HINF_CFG_DATA1.bit11`（RO，`sdio_hinf_reg.h` 的 `HINF_IOENABLE1`）。若要在不信任主机日志的前提下确认"主机到底有没有写那一位"，可在 `link_init()` 结束后（或心跳循环里）加一行只读诊断 —— **本次未实施、未编译验证**：

```c
#include "soc/soc.h"
#include "soc/sdio_hinf_reg.h"
uint32_t d1 = REG_READ(HINF_CFG_DATA1_REG);
ESP_LOGI(TAG, "hinf cfg_data1=0x%08x ioready1=%d ioenable1=%d",
         (unsigned)d1,
         (int)((d1 & HINF_SDIO_IOREADY1) != 0),
         (int)((d1 & HINF_IOENABLE1) != 0));
```

`ioenable1=1` 即证明主机写入了 CCCR 0x02 bit1。

---

## 11. 遗留问题（不在本次改动范围）

1. `poll()` 把 `essl_get_packet()` 返回的 `ESP_ERR_NOT_FINISHED` 当成"读失败"：数据其实已经读出来了，却被丢弃并 `c5link_on_packet(&core_, nullptr, 0, now)` 计一次失败（`src/C5Link.cpp:594-608`）。只有从机排队 > 2 KB 才会触发（`sizeof(buf) = PROTO_MAX_FRAME * 2`，`src/C5Link.cpp:588`），当前 `PROTO_MAX_FRAME = 1034`，属潜伏问题。
2. 从机收缓冲 128 B 偏小（一帧 1034 B 要链 9 个缓冲）；`LINK_RECV_BUF_SIZE` 提到 512/1024 可少切很多次，`LINK_RECV_NUM` 需相应重算总占用。
3. `sdio_link.c:300` 的 "4-bit" 是**写死的字符串**，不是检测结果；若将来出现 1-bit 回落，日志会撒谎。建议按实际配置值打印。
4. `tryStart()` 的阶梯从 `{1000,1}` 开始（`src/C5Link.cpp:79-81`），但现场日志直接是 4-bit 成功，说明第 0 级（1-bit）没过或没跑到。值得单独确认：若 1 MHz 1-bit 都过不了，那是接线/复位时序问题，会掩盖后面的所有结论。

---

## 9. 补丁烧上板之后：从机先死了，所以补丁还没被验证（2026-12-07 00:20 之后）

上面 §1–§8 是**只读分析 + 补丁**。补丁实现完、编译过、烧进板子之后，第二件事发生了：
C5 不再响应任何 SDIO 命令，而且**不是**补丁引起的。

### 9.1 现场

| 观测 | 命令 | 结果 |
| --- | --- | --- |
| 卡初始化（探测模式，400 kHz 1-bit） | `GET /api/c5/probe?mode=high` | `init: ESP_ERR_TIMEOUT`（此前同一探测在同一块板上曾回 `ESP_ERR_INVALID_RESPONSE` 并最终建链成功） |
| D3 从机上拉 | 同上，`down` 字段 | `000110` —— **D3（第 6 位）是 0**。今天 22:5x 建链成功时这里是 `000001`（D3 高） |
| 复位脉冲能不能救 | `GET /api/c5/probe?mode=pulse&hold=300&wait=6000` | 不能：D3 仍然 0，`init` 仍然 `ESP_ERR_TIMEOUT` |
| 复位线放开（高阻） | `GET /api/c5/probe?mode=float` | 同上 |
| D3 的时序形状 | `GET /api/c5/probe?mode=trace&hold=300&wait=8000` | `shape` 是 80 个 0（`firstHighMs: -1`） |

`trace` 是这次新加的模式（`src/C5Link.cpp`）：释放复位之后每 100 ms 采一次 D3，采满一个窗口
回一个字符序列。它要区分的正是两种完全不同的坏法：

- **一直低** → 从机的应用没走到 `sdio_slave_start()`（没启动、卡在 bootloader、一直复位）；
- **先高后低** → 走到了，然后 panic/复位。

实测是**一直低**。所以现在不是"数据面读不出来"，而是从机的 SDIO 从机根本没起来；`FN1` 补丁
（§5–§7）连第一步（读 `PKT_LEN`）都还没机会跑。

### 9.2 时间线（这条最值得记）

| 时间 | 事件 |
| --- | --- |
| 22:5x | 引脚按 `GOAL.md` §3 改正后建链成功：`[c5] sdio link up: 1000 kHz 4-bit` |
| 23:0x–23:2x | 链路一直 up，但每条 `essl_get_packet()` 都回 `sdmmc_io_rw_extended ... 0x107`（§1），主机持续按 20 ms 节拍打 |
| 23:3x 起 | `C5LINK_AUTOSTART 0`，从机不再被访问；S3 多次刷机、复位 |
| 00:20 之后 | C5 的 D3 变成 0，`sdmmc_card_init` 一律 `ESP_ERR_TIMEOUT` |

也就是说：**从机是在"链路 up 但每条 CMD53 都超时"的那段时间里失去的**。最像的解释是它在
`sdio_slave` 的错误路径上 panic 了（从机侧的缓冲被主机反复读空/写满之后 abort），而 panic 之后
它再也起不来——S3 能做的只有拉复位线，而这条线**要么没接到 C5 的 EN，要么接到了但 C5 的
bootloader 也没能重新跑起来**。

### 9.3 现在卡在哪、需要什么

- **S3 这一侧已经做完了**：功能 1 使能 + 块大小 + 有上限的 FN_READY 等待 + 第一条 CMD53 的验证
  日志都在代码里（`include/C5Link.h:193-195`、`src/C5Link.cpp` 的 `openFunction1()`），编译通过。
- **验证它需要 C5 先活过来**。S3 做不到：300 ms + 6 s 的复位脉冲、高阻、20 ms 默认脉冲都试过，
  D3 一次都没高过。
- 下一步只有两条：① 给板子断电重插（两个芯片一起复位，从机会重新跑它的固件）；② 把 C5 的 UART
  接出来（`COM9` 那个 CH340 现在 0 字节，`--reset` 也是 0 字节，所以要确认它到底是不是 C5 的
  串口），这样 panic 的原因能直接读出来，而不是靠推。

修好之后按 §5 的三行验收：`sdio fn1: CCCR 0x02=0x02 0x03=0x02 block=512`、
`sdio fn1: first CMD53 -> ESP_OK, pkt_len=0`、以及每 120 ms 的 `0x107` 消失。

## 10. 数据面通了：链路站住 20 MHz 1-bit（2026-12-07/08 实测）

这一节记的是"从能枚举到能收发"之间真正挡住路的五件事，以及最后留下的一个已知问题。

### 10.1 从机侧：心跳被主机门住了

`firmware/c5/main/coproc_main.c` 的主循环原来是"主机说过 HELLO 才发心跳"，而主机的 HELLO
又要先发出去才能收到 ACK —— 两边互相等。加上 vendor ESSL 的 `essl_sdio_send_packet()` 在
发送缓冲不足时回 `ESP_ERR_NOT_FOUND`，主机连 HELLO 都发不出，整个握手就没有起点。

改法：心跳开机就发（500 ms 一帧，代价很小），不再以 `link_host_ready()` 为前提。

### 10.2 从机侧：发送槽位不满足 DMA 对齐

C5 串口每 15 s 报 30 条 `sdio_slave_send_queue(618): buffer to send should be in DMA capable
memory and aligned to 4 bytes`。根因是 `link_tx_slot_t { uint8_t data[1034]; bool in_use; }`
的步长是 1035 字节，除第 0 个槽位外全部不对齐。

改法：`data[]` 放前面并加 `__attribute__((aligned(4)))`，结构体和数组都对齐，另加
`_Static_assert(sizeof(link_tx_slot_t) % 4 == 0, ...)` 把这个约束钉在编译期。

### 10.3 主机侧：function 1 从来没有被使能

`essl_sdio_init_dev()` 是纯内存函数，真正写 CCCR 的 `essl_sdio_init()` 全仓无人调用。
补上 `C5Link::openFunction1()`：读 CCCR 0x02/0x03 → 写 `0x02 |= BIT(1)` → 有上限地等
FN_READY → 写 function 1 的块大小 512 并读回。**不**直接调 `essl_init()` 的原因写在
`vendor/essl/essl_sdio.c:175-181`（等 FN_READY 是无超时 `while`）与 `:220-245`（用
`ESP_ERROR_CHECK`，会 abort 整块板子）。

### 10.4 主机侧：复位线要先放开，控制器要先收回

`tryStart()` 原来先 `host.init()` 再释放复位，host 初始化一失败 C5 就被永久按在复位里；
上一次探针失败后 SDMMC 控制器没释放，后续 `sdmmc_host_init()` 一直 `ESP_ERR_INVALID_STATE`。
改法：进来先 `sdmmc_host_deinit()`（若曾初始化），**先**打复位脉冲再 `host.init()`，`end()`
不再因为 `started_ == false` 就直接返回。

顺带：帧长 10 字节（8+0+2）交给 ESSL 时会写 12 字节到 `0x1f800 - 10`，越过窗口尾两字节，
所以 `rawSend()` 先把帧补零到 4 的倍数；从机侧本来就是按 4 字节补齐的。

### 10.5 双方：RESET_NOTICE 的乒乓

从机在**每个** HELLO 的回包里都带一条 `PROTO_MSG_RESET_NOTICE`。主机收到就回
`HANDSHAKING`，于是下一 tick 又探一次，永远握不完 —— 实测 C5 串口每 1.5 s 一条
`host handshake, seq N`，主机侧 `state=handshaking`、`rx/tx` 一直在涨但永远到不了 `ready`。
改法：RESET_NOTICE 每次开机只发一次。

### 10.6 4-bit 写不通，1-bit 全通

同一根总线、同一个时钟：读一路 `ESP_OK`，写一律 `ESP_ERR_INVALID_CRC`（首包）之后
`ESP_ERR_TIMEOUT`。把从机采样沿从 `PSEND_PSAMPLE` 换成 `NSEND_PSAMPLE`、把帧补到 4 字节，
症状都不变；换成 1-bit 立刻双向全通（`rx`/`tx` 持续增长、`drop=0`、`crc=0`）。
两块板现在是杜邦线，4-bit 的写方向余量不够是最合理的解释，等 PCB 再说。

### 10.7 实测（1-bit，`/api/c5/probe?mode=climb`）

| 级别 | 结果 |
| --- | --- |
| 1 MHz 1-bit | `ESP_ERR_TIMEOUT`（复位后第一级几乎必败，每次都是 `send_op_cond -> 0x107`） |
| 4 MHz 1-bit | `ESP_OK` |
| 10 MHz 1-bit | `ESP_OK` |
| 20 MHz 1-bit | `ESP_OK` |
| 40 MHz 1-bit | 爬梯时 `ESP_OK`，但爬完重新枚举会失败 |

所以开机表按"最好优先"排，并把最快的一级写两遍（第一遍交学费），实测开机稳定落在
`[c5] sdio link up: 20000 kHz 1-bit`，`/api/status` 的 `c5link` 是
`state=ready, ready=true, tx_dropped=0, crc_errors=0`，`rx/tx` 持续增长。

### 10.8 还留着一个问题：上行 netif 一起来，备份导出会挂住

`C5LINK_AUTOSTART 1` 时日志会出现 `uplink netif up, mtu 1500`，之后
`GET /api/backup/export` 会一直不返回（实测 >90 s 无响应，紧接着会话也 401）。
把 `C5LINK_AUTOSTART` 设回 0 之后同一条导出 **19.4 s、89 项、`X-Backup-Left-Out: 0`**，
`tools/regress.py` 87 项全绿。也就是说：**链路本身是通的，卡的是 netif 接上之后的相互作用**，
在查清之前 `C5LINK_AUTOSTART` 保持 0，链路用 `/api/c5/probe` 手动拉起。

## 11. 链路起来之后，备份导出跑不完（2026-12-08）

链路 ready 之后把 `C5LINK_AUTOSTART` 打开，`GET /api/backup/export` 从 18.4 s 变成**跑不完**，而板子本身还活着。这一节把测到的东西写清楚，因为结论不是"哪一行写错了"，而是"两条总线在抢同一段时间"。

### 11.1 实测（同一块板、同一份固件，只切一个宏）

| 条件 | `/api/backup/export` | 之后 |
| --- | --- | --- |
| `C5LINK_AUTOSTART 0` | 18.4–18.9 s，10,747 B，头是 `iflytek-backup/1` | 一切正常，`c5link idle` |
| `C5LINK_AUTOSTART 1`（链路 ready） | 30 s / 45 s / 120 s / 200 s **全部超时**，一个字节都没回来 | 板子仍能服务 `/login`（6,078 B）与 `/favicon.ico`，但会话已经没了 |

"会话没了"是复位造成的：同一个探测脚本里 `uptime` 从 50 掉到 35，说明板子在导出过程中重启过一次，RAM 里的会话随重启消失，于是后续请求全是 401 —— 一开始我把它读成"http 任务被卡死"，是错的。

### 11.2 复现出看门狗 abort（4 秒内）

用裸 socket 发 `GET /api/backup/export`，4 s 后关掉连接，串口立刻给出：

```
abort() was called at PC 0x42076a68 on core 0
Backtrace: ... 0x40382921:abort 0x42076a68:task_wdt_isr 0x4207341b:esp_partition_read
           0x4209dc46:littlefs_esp_part_read 0x4209f57b:lfs_dir_find 0x420a14d7:lfs_getattr_
           0x420f7d05:stat 0x42051a6d:(anonymous namespace)::fs_size at src/StorageService.cpp:111
           0x4202232e:BackupStore::exportBundle at src/BackupStore.cpp:212
           0x42043b83:PortalRoutes::resolve at src/PortalRoutes.cpp:2025 ...
rst:0xc (RTC_SW_CPU_RST)
```

`addr2line` 的读法：`task_wdt_isr` 是**任务看门狗**（IDLE0 长时间拿不到时间片就 abort），而它抓到的时候 http 任务正卡在 LittleFS 的一次 `stat` 里 —— 也就是**一次 flash 读等了超过看门狗时限**。SDMMC 的传输入里是关缓存跑的，链路 ready 之后 `C5Link::poll()` 每 20 ms 进一次 SDIO，每个失败的 `essl_send_packet` 还会在 `kSendWaitMs` 里原地等；flash 读要等一个"缓存重新打开"的窗口，窗口不给够，时间就都花在等上。

### 11.3 做过的两处改动

1. `src/C5Link.cpp` 的 `kSendWaitMs` 100 → **5**。理由写在常量旁边：C5 的 rx 令牌耗尽时 `essl_send_packet` 会原地等到超时，而这段时间是关缓存跑的；丢一帧让 TCP 重传比整机重启便宜。改完同一条"导出 120 s"的测试不再复位（`uptime` 持续增长）。
2. 试过把 `C5LINK_POLL_MS` 20 → 200（更少的 SDIO 抢占），**没有用**：导出仍然跑不完。已回退成 20 ms —— 这条不是参数问题。
3. **真正解决它的改动**：导出/扫描期间把链路静默（`C5Link::quiet(true)`，`poll()` 直接返回不碰总线）。`src/BackupStore.cpp` 的 `exportBundle()`/`apply()` 与 `src/SyncStore.cpp` 的 `exportBundle()`/`scanLocked()` 各持一个 `LinkQuiet` 守卫，析构时恢复。计数而不是布尔：`SyncStore::exportBundle()` 内部还会调 `scanLocked()`，内层退出不能把外层的静默撤掉。实测（上行开着、`C5LINK_AUTOSTART 1`）：`/api/sync/export` 18.19/18.04 s（12,114 B）、`/api/backup/export` 25.30/26.40 s（11,450 B），`uptime` 66 → 110 一路增长、没有重启，`tools/regress.py` **87 项全绿**。代价只是上行晚十几秒，那段窗口内 C5 的发送缓冲会堆着，恢复后照常读走。

### 11.4 还没解决的（明确记成 ❌）

- ~~导出与 SDIO 抢 flash 窗口~~：已用"导出期间静默链路"解决（见 §11.3 第 3 条）。仍然没做的是更根本的那一层：把 `C5Link::poll()` 挪到低优先级并主动让出、或把 SDIO 传输改成中断驱动，那样普通路由（聊天、工作区）在链路满载时也不必静默。
- ~~4-bit 写方向仍然不通~~：已量到具体位置（§12）——不是写方向全坏，而是"写环形区"与"读 0x44 令牌计数"这两项时好时坏，1-bit 稳定，等 PCB 换真实上拉再验。

## 12. 4-bit 到底坏在哪一步：量到了，而且结论和原来的判断不一样

原来那句"4-bit 读全对、写全不通"是错的。`GET /api/c5/probe?mode=climb4` 把每一级的四件事分开量
（`include/C5Link.h` 的 `rung_write_` / `rung_rd44_` / `rung_rd60_`，JSON 字段 `err` / `wr` / `rd44` / `rd60`）：

1. `sdmmc_card_init` —— 枚举（function 0）；
2. 读 fn1 `0x60`（`PKT_LEN`，接收前必读）；
3. 读 fn1 `0x44`（令牌计数，**发送前必读**，`vendor/essl/essl_sdio.c:278` → `:380`）；
4. CMD53 写 12 字节，两个地址各一次：窗口顶部 `0x1f7f4`（探针用，谁都不看）与环形区
   `0x1e800`（`essl_sdio_send_packet()` 真正会写的那个地址）。

### 12.1 一次 climb4 的结果（2026-12-08 01:47，dev board + 杜邦线，C5 内部上拉打开）

| kHz | 枚举 | 读 0x60 | 读 0x44 | 写窗口顶部 |
| --- | --- | --- | --- | --- |
| 400 | `ESP_ERR_TIMEOUT` | n/a | n/a | n/a |
| 1000 | OK | OK | **`ESP_ERR_TIMEOUT`** | OK |
| 4000 | OK | OK | **`ESP_ERR_TIMEOUT`** | OK |
| 10000 | OK | OK | **`ESP_ERR_TIMEOUT`** | OK |
| 20000 | OK | OK | OK | OK |

400 kHz 那行是"复位后第一级几乎必败"的老毛病，不是结论。

### 12.2 同一台设备上 20 MHz 4-bit 开机的实测（同一分钟）

```
[c5] sdmmc_card_init @20000 kHz 4-bit: ESP_ERR_TIMEOUT     ← 第一级，老毛病
[c5] fn1 first CMD53 -> ESP_OK, pkt_len=16                 ← 读 0x60 通
[c5] fn1 probe @20000 kHz 4-bit -> wr top ESP_OK, wr ring ESP_ERR_TIMEOUT, rd 0x44 ESP_OK, rd 0x60 ESP_OK
[c5] sdio link up: 20000 kHz 4-bit
[c5] send type=209 len=12 -> ESP_ERR_INVALID_CRC
[c5] send type=209 len=12 -> ESP_ERR_TIMEOUT
```

### 12.3 结论

- **4-bit 不是"写方向全坏"，是"协议需要的那两个操作时好时坏"**：写环形区与读 `0x44`
  在同一台设备、同一个时钟上，有的初始化里 `ESP_OK`，有的 `ESP_ERR_TIMEOUT`；
  窗口顶部的写反而一直成功。两次 climb4 之间这两项的结论就翻过面（见 §12.1 与 §12.2）。
- `essl_sdio_send_packet()` 每发一包都要先读 `0x44`，读不到就直接返回；所以"坏一次"就等于
  "这一包发不出去"，表现成 `INVALID_CRC` 紧跟一串 `TIMEOUT`。
- 1-bit 在 20 MHz 上完全稳定（`state=ready`、`tx/rx` 持续增长、`drop=0`、`crc=0`、
  `tools/regress.py` 87 项全绿），所以开机阶梯**保持 1-bit**，理由写进
  `src/C5Link.cpp` 的 `kSdioLadder` 注释。
- 最可能的物理原因是余量：C5 与 S3 现在都靠片内约 45 kΩ 上拉顶着，杜邦线又长。
  **PCB 回来后第一件事就是跑 `GET /api/c5/probe?mode=climb4`**：如果那时 1/4/10 MHz 的
  `rd44` 与 `wr ring` 都稳定 OK，把 `kSdioLadder` 前面加一行 `{20000, 4}` 就能拿回 4 倍带宽。
- `climb4` 量完会把总线让出来（`tryStart(0, true, true)` 的 `leaveDown`），测完用
  `GET /api/c5/probe?mode=pulse` 重新建链，或者直接复位板子。

## 13. Phase 1.6：出口选择（`UpstreamRouter`）——钉住出口做到了，C5 那条路还差一层 L3

### 13.1 为什么需要它

C5 连上 5 GHz 之后，S3 自己那条 STA 和 C5 的 STA **在同一个 /24 里**
（`192.168.1.53` 与 `192.168.1.63`）。lwIP 的 `ip4_route()` 只看目的地址，
两条路对它没有区别，所以"这个域名走 C5"没法用路由表表达。

### 13.2 钉法：绑源地址，不是加路由

`ip4_route_src()` 会先按**源地址**找 netif：源地址属于哪个 netif，就从哪个
netif 出去。所以 `UpstreamRouter::fetch()` 在 `tcp_connect()` 之前
`tcp_bind()` 到上行租约，出口就被钉死了。规则表按域名后缀给出
`c5`/`default`，存 flash 对象 `uroute`（一行 `host=c5`），接口是
`GET|POST|PUT /api/net/routes`；实测入口是
`GET /api/c5/fetch?url=http://…&egress=c5|default`。

### 13.3 证据（对端在 PC 上，日志记来访源地址）

| 请求 | 结果 | 对端看到的源地址 |
| --- | --- | --- |
| `egress=default`，C5 未连 | 200 / 36 ms / 138 B | `192.168.1.53`（S3 的 STA） |
| `egress=default`，C5 已连（`/32` 修好之后） | 200 / 13–45 ms / 138 B | `192.168.1.53` |
| `egress=c5` | 502「4000 ms 内没有回应」 | 对端日志里**没有这一条** |

第三行的上半段是通的：C5 串口打出
`I (100704) c5data: uplink data: 58 B handed to the radio (ok #4)`，
说明 S3 → SDIO → C5 的分片重组完成、帧交给了射频。

### 13.4 为什么到不了对端（两次否定结果）

S3 这个 netif **没有 ARP**（`netifOutput()` 的注释解释了为什么），以太网头
是它自己编的。两次尝试：

1. 自编单播目的地址 `02:C5:00:00:00:02` —— 那不是任何人的 MAC，AP 丢掉；
2. 广播目的地址 `ff:ff:ff:ff:ff:ff` + C5 在 `net_sta_transmit_frame()` 里
   把源地址改成自己的 STA MAC —— 仍然到不了。

站台接口把"别人的帧"发出去，AP 不会当它是这个站台的流量来投递。
**结论：这一层缺的是 L3**——要让 C5 有一个接收 SDIO 帧的 netif，打开
`CONFIG_LWIP_IP_FORWARD` + NAPT，由它自己的协议栈写以太网头、自己 ARP。
这才是 1.6 剩下的全部工作。

### 13.5 顺带修掉的两个真缺陷

1. **tcpip 线程栈溢出**（会让整机重启）
   `C5Netif::output()` 的 lambda 在 tcpip 线程的栈上开了
   `uint8_t payload[PROTO_MAX_PAYLOAD]`（1024 B），而
   `CONFIG_LWIP_TCPIP_TASK_STACK_SIZE = 2560`。第一次真的经 C5 发包就
   `***ERROR*** A stack overflow in task tiT has been detected.` +
   `|<-CORRUPTED` 的 backtrace。缓冲挪到文件级 `gFragPayload`
   （只有 tcpip 线程跑这条路，一个缓冲够用）。
2. **路由被上行 netif 抢走**（会让本机断网）
   上行地址原来按 DHCP 给的 `/24` 装到 c5 netif 上，于是
   `ip4_route()` 对 `192.168.1.50` 先命中 c5 netif，本机自己的请求被它
   吞掉：同一条 `egress=default` 从 18 ms 变成 4 秒超时。改成 **`/32`
   主机路由**（`setUplinkAddr()` 里忽略 mask、网关留 0）：`ip4_route_src()`
   仍然按源地址精确命中它，其他主机依旧归 STA。
3. 还有一处不是缺陷但值得记：`fetch()` 超时路径原来"先删信号量、再抛
   `tcpip_callback` 去 abort"，tcpip 线程可能在删除的同一刻 `xSemaphoreGive`
   同一个句柄。现在信号量只创建一次、每次开始前排空，超时用
   `tcpip_callback_with_block(abortCallback, &gJob, 1)` 等 abort 真的做完。


### 13.6 第三次尝试：目的地址换成 BSSID（2026-12-08 第二轮）

13.4 的两条否定结果都发生在 C5 侧还没法给出"这帧到底交给射频没有"的时候。
这一轮先把**可观测性**补上，再试第三个目的地址：

- `/api/status` 新增 `c5netif` 块（`tx_frames / tx_dropped / rx_frames /
  rx_dropped / reassembly_ok / reassembly_timeout`）。在这之前只有
  `c5link` 的方向可见，"lwIP 有没有把这帧交给上行"完全没有数字。
- C5 侧把 `net_sta_transmit_frame()` 的**目的地址改成 BSSID**
  （`esp_wifi_sta_get_ap_info()` 拿 `bssid`，`esp_wifi_get_bssid()` 在
  v5.5 的 C5 头里不存在），源地址仍写自己的 STA MAC；断开时清缓存。
  理由：BSSID 是"存在且确实能为这帧负责"的唯一地址，AP 收到当作
  发给自己的流量。
- C5 的 `handle_data()` 新增三条计数日志：`data frame #N: N B`（帧到了）、
  `fragment did not complete a frame`（到了但没拼完）、
  `uplink data: N B handed to the radio (ok #N)`（真的交给射频）。

**实测（关键）**：S3 的 `c5netif.tx_frames` 每次都随抓取增长（21→27→33…，
`tx_dropped` 始终 0），C5 串口同步打出

```
I (47415) c5data: data frame #1: 77 B
I (47416) c5data: uplink data: 58 B handed to the radio (ok #1)
I (51415) c5data: data frame #3: 73 B
I (51416) c5data: uplink data: 54 B handed to the radio (ok #3)
```

也就是说：**SDIO 数据面、分片重组、`esp_wifi_internal_tx()` 全部成功**，
帧确实交给了 C5 的射频；而对端日志里依旧一条都没有（`tools/egress_check.py`
打出 `peer saw: [('192.168.1.53', '/probe-default')]`）。三个目的地址
（自编单播、广播、BSSID）都不行。

**结论不变，而且更硬**：站台接口不能替别人发帧，AP 侧的桥不会把
"目的 MAC 是自己的单播、目的 IP 却是别的主机"的帧转出去。缺的就是 L3：
C5 需要一个接收 SDIO 帧的 netif（`esp_netif_receive()` 注入 IP 包），
打开 `CONFIG_LWIP_IP_FORWARD`（`firmware/c5/sdkconfig` 里已经是 `=y`）
配合 `CONFIG_LWIP_IPV4_NAPT`，由 `esp_netif_napt_enable(sta_netif)` 把
S3 的私有源地址 NAT 成 `.63`；S3 侧改用 `10.7.0.2/30`、网关 `10.7.0.1`
绑源。这样 C5 用的是**自己协议的驱动路径**（DHCP 已证明它通），
不再是"手编以太网头 + 借用站台身份"。

复现命令：`python -X utf8 tools/egress_check.py`（自带对端 HTTP 服务，
打印对端看到的源地址与两侧的 netif 计数；`C5_PASS` 环境变量给 C5 的
Wi-Fi 密码）。

## 14. 第五次尝试：C5 自己拨号（2026-12-08 第四轮，通了）

§13 的路线（S3 造以太网头、C5 原样交给射频）在三种目的地址上全数失败，结论是
站台接口不能替别人发帧。§14 的头两版想"把 IP 包交给 C5 的 lwIP 再由它 NAT 出去"，
走到一半发现两个死结：Arduino 核那份 lwIP 没有 `LWIP_HOOK_IP4_ROUTE_SRC`，S3 侧
**没有办法按源地址选路**；而临时换 `netif_default` 的写法（`DefaultGuard`）实测会
让板子直接重启（`Backtrace ... |<-CORRUPTED`）。

所以最终的样子是**中继**，不是转发：

```
S3 ──SDIO──> C5 的私有 netif 10.7.0.1/30 ──> C5 上的 TCP 中继 10.7.0.1:1080 ──5 GHz──> 目的地
（10.7.0.2/30）                              报一行 CONNECT ip:port，然后当哑管道
```

出口规则表仍按域名后缀给 `c5`/`default`；`egress=auto` 时命中的是 `c5` 就走中继，
谁也不需要碰默认路由。

### 14.1 三个真缺陷（每一个都花了时间，每一个都有日志）

1. **字节序**。lwIP 的 `ip4_addr_t.addr` 与 `sin_addr.s_addr` 都是**网络序**：
   u32 里存的是内存里那四个字节。所以 `10.7.0.1` 必须写 `0x0100070A`，写成
   "点分十六进制"的 `0x0A070001` 在线上是 `1.0.7.10`。是 C5 的一句
   `c5net: ip v4 proto 6 dst 1.0.7.10 src 10.7.0.2` 把它揪出来的。
2. **两侧都必须有 `NETIF_FLAG_ETHARP`**。这份 lwIP 的 `ethernet_input()` 对
   `PP_HTONS(ETHTYPE_IP)` 先判 `if (!(netif->flags & NETIF_FLAG_ETHARP)) goto
   free_and_return;`——没有这个标志就把**每一个 IPv4 帧默默丢掉**。表现是
   "对端没回应"，一帧日志都没有。出方向走的是各自的自定义 `output`（C5 补头后
   直接交给 SDIO，S3 补头后直接交给 C5），所以 ARP 永远不需要真的解析，但 flag
   必须挂。
3. **S3 的路由 hook 只在源地址已属于某个 netif 时才给路由**。
   `.pio/idf55/esp-idf/components/lwip/port/hooks/lwip_default_hooks.c` 的
   `ip4_route_src_hook()` 在 `src == 0.0.0.0` 时返回 NULL，`tcp_connect()`
   （`.pio/idf55/esp-idf/components/lwip/lwip/src/core/tcp.c:1104` 的
   `if (netif == NULL) return ERR_RTE;`）于是立刻 `ERR_RTE` → `connect()` 返回
   -1、`errno 113`（EHOSTUNREACH），**一帧都没到 `C5Netif::output()`**。修法是
   在拨号前 `bind(fd, 10.7.0.2:0)`。

### 14.2 实测（`python tools/egress_check.py`，`C5_PASS=…`）

```
link ready, board address 192.168.1.53
fetch default -> 200, 162 B, 18 ms
c5 wifi {"band":"5","channel":36,"ip":"192.168.1.63"}
fetch c5 via relay -> 200, 157 B, 74 ms      c5netif tx_frames 7 -> 13
fetch c5 http://1.1.1.1/ -> 200, 301, 381 B, 661 ms
EGRESS OK
peer saw: [('192.168.1.53', '/probe-default'), ('192.168.1.63', '/probe-c5')]
```

同一时刻 C5 的串口说了一遍完整的话：

```
c5net: in #1 58 B type 0x0800
c5net: default netif st
c5net: out #1 58 B            <- SYN-ACK
c5relay: pipe open -> 192.168.1.50:8099 (#1)
c5net: out #3 192 B
c5relay: pipe closed: 88 B up, 150 B down
```

也就是说：`egress=default` 的对端看到 S3 自己的 `192.168.1.53`，`egress=c5` 的对端
看到 C5 的 `192.168.1.63`。这就是"经协处理器出去"这件事唯一的证据形式。

规则表也验过：`POST /api/net/routes {"host":"192.168.1.50","egress":"c5"}` 之后
`egress=auto` 走中继；`{"host":"…","clear":1}` 之后同一请求回默认出口。

### 14.3 已知边界

- 同 /24 的目的地址在**默认出口**下永远走直连（`ip4_route()` 先按子网匹配）。
  想让某个同网段主机走 C5，只能用规则表 + `egress=auto`，不能靠改默认路由。
- 中继是"连上就双向泵"的哑管道，没有并发上限守卫；`TcpRelay` 一次只服务一条
  连接，第二条会在 `listen` 队列里等第一条结束。
- `ipport` 规则还没做（现在只按主机后缀匹配）。

### 14.4 怎么复现

```
# PC 上开一个对端（会记下来访的源地址）
python tools/egress_check.py          # 需要 C5_PASS 环境变量
```

C5 固件改完要**两条**命令：`python tools\c5_build.py`、`python tools\c5_flash.py`。
烧完 C5 常常停在 ROM 下载模式，得从 S3 打一次复位：
`GET /api/c5/probe?mode=pulse&hold=400&wait=3000`。
