# 内存预算（Phase 7.1）

这块板子是 ESP32-S3-N16R8：内部 SRAM 512 KB（其中约 320 KB 给得了应用），PSRAM 8 MB。
下面的数字全部是**实测**，命令附在最后，任何人都能重新量一遍。

固件：`esp32-s3-n16r8`，2026-12-06，提交 `2ae6095` + 本节改动（RAM 167,716 B / 51.2%）。

## 1. 静态占用：编译期就固定下来的那部分

| 段 | 字节 | 说明 |
| --- | ---: | --- |
| `.dram0.data` | 96,956 | 有初值的全局 / 静态变量 |
| `.dram0.bss` | 86,120 | 无初值的全局 / 静态变量（含栈预留之外的大缓冲） |
| `.dram0.dummy` | 51,828 | 段间对齐留下的空洞，**不归任何人**，但确实占了 DRAM |
| 合计 | 183,076 | 这就是构建报告里那句 `RAM 55.9%`（327,680 B 的 55.9%） |

改完之后合计 **167,716 B（51.2%）**——省下的 15,360 B 是第 2 节第一行那个改动。

## 2. 静态占用里真正的大块

用 `nm -S --size-sort` 排序，只列 4 KB 以上的（地址以 `0x3fc…` 开头的是 RAM，
`0x3c…` 开头的是 flash 里的只读数据，不占 RAM——页面模板都在那里，这就是为什么
"十几个页面"没有把 RAM 吃光）：

| 符号 | 字节 | 是什么 | 能不能搬 |
| --- | ---: | --- | --- |
| `gLog` | 15,404 | `CaptureLog`：64 条抓包事件（每条 240 B） | 能，但它是所有日志的源头，先不动 |
| `gEvents` | 15,360 | `PortalPages` 的事件快照缓冲 | **已改**：原来是 `dashboard()` 与 `logJson()` 各自一块静态数组，两块 30,720 B；现在共用一块 |
| `c5netifInstance()::instance` | 13,868 | C5 的 `netif` 结构 | 不能：网络栈在中断/DMA 上下文里用它 |
| `gChat` | 13,072 | 聊天环形缓冲（`ChatMessage ring_[CHAT_CAPACITY]`） | 能，但每次追加消息都要访问，PSRAM 慢一档 |
| `ChatStore::restore()::replay` | 13,056 | 开机重放聊天记录用的临时数组 | 能：只在启动时用一次，最该搬但收益只在启动瞬间 |

这五块合计 70,760 B，占静态 RAM 的 42%。

## 3. 运行时的低水位：谁把空闲内存压下去的

`/api/status` 的 `heap.min` 是**开机以来**的最小值，所以只能"先复位，再逐个施加操作"
来归因。`tools/mem_probe.py` 做的就是这件事（复位 → 空闲 10 s → 云同步 → 备份导出）。

| 阶段 | 改前 free / min | 改后 free / min |
| --- | ---: | ---: |
| 开机 12 秒 | 75,228 / 61,800 | **90,576 / 79,012** |
| 空闲 10 秒（WiFi、HTTP 懒初始化） | 72,776 / 57,488 | **88,292 / 71,412** |
| 一轮云同步（47 个对象、39.5 s → 25.6 s） | 72,484 / **19,244** | **87,684 / 35,120** |
| 备份导出（47 项、12 s） | 72,500 / 19,244 | 87,680 / 35,120 |

结论：**空闲不涨内存、导出不再压低水位，唯一的深坑是一轮云同步**——它把低水位从
57 KB 压到 19 KB。原因不是泄漏（跑完 free 回到 72 KB），是第 4 节那条规则。

## 4. 一条硬规则：一次 HTTPS 握手 ≈ 38 KB 内部 RAM

`Cloud::apiGet()` 每次调用都新建一条 TLS 连接（`WiFiClientSecure` + mbedtls 会话），
一轮同步 47 个对象就是 47 次握手。每次握手要在**内部** RAM 里开 in/out 缓冲和会话状态，
峰值约 38 KB，做完就还回去——所以 `min` 掉下去、`free` 又回来。

这条规则推出两个后果，都已经写进代码：

1. **同步前有两道闸**（`src/CloudSync.cpp` `run()` 开头）：
   - `ESP.getFreeHeap() < 45000` → 回"内存不够了（一个 HTTPS 请求要 ~38 KB），这次不同步"；
   - `AiClient::runBusy()` → 回"模型正在跑，等这一轮结束再同步"（两条 TLS 会话同时要内存，
     而且工作区可能正被改写）。
   宁可这一轮不动，也不要在握手途中失败——失败会在同步表里留下"这一条动过"的假记录，
   下一轮就变成冲突。
2. **任何"一个 HTTPS 请求"都要按 38 KB 预算**，不是按改动的字节数。所以同步 48 个对象
   之所以要 25.6 秒，不是网络慢（服务器在同一台机器上，回环 200 µs），是 48 次握手。
   下一步该做的是**复用一条 TLS 连接**（keep-alive），能把这段时间压到几秒，也把峰值次数
   从 48 次降到 1 次——这次没做，因为它要重写 `Cloud::request()` 的响应读取（按
   `Content-Length` 定界）。

## 5. PSRAM 里都放了什么

内部 RAM 只有 320 KB 可用，所以所有"几 KB 到几十 KB 的缓冲"都显式搬到 PSRAM
（`heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)`，失败才回落 `malloc`）：

| 谁 | 大小 | 位置 |
| --- | ---: | --- |
| 同步表 `sync_state_t`（96 条记录） | ~2.5 KB | `src/SyncStore.cpp` `syncState()` |
| 云端清单 `cl_list_t`（96 条） | ~7 KB | `src/CloudSync.cpp` `cloudList()` |
| 备份包导出缓冲 ×2（两块轮换） | 各 ≤96 KB | `src/BackupStore.cpp` `gBundle[2]` |
| 备份上传缓冲 | ≤96 KB | 同上 `gUpload` |
| 知识库索引 `kb_state_t` | ~11 KB | `src/KnowledgeStore.cpp` |
| 工作流索引 `wf_state_t` | ~5.4 KB | `src/WorkflowStore.cpp` |
| 应用管理索引 `apmgr_state_t` | ~4 KB | `src/AppManager.cpp` |
| 模型回合的请求/响应正文 | 几十 KB | `PsramString` |

实测 PSRAM：空闲 8,288,231 B（8 MB 里我们只用了不到 200 KB）。

## 6. 还能搬走、但没搬的

- `gChat`（13 KB）+ `ChatStore::restore()::replay`（13 KB）：聊天记录是热数据，搬去 PSRAM
  每次追加都要跨总线；而它现在是静态分配、永不失败。
- `CAPTURE_LOG_CAPACITY` 64 → 32：省 7,680 B，代价是抓包历史只剩一半。
- `c5netifInstance`（13.9 KB）：不能搬，网络栈在中断上下文里用。
- 页面模板已经在 flash（`.d` 段），不占 RAM——这是这套代码最省的一处设计。

## 7. 怎么复现

```powershell
# 静态布局
& "C:\Users\zuoqirun\.platformio\packages\toolchain-xtensa-esp32s3\bin\xtensa-esp32s3-elf-size.exe" `
    -A .pio\build\esp32-s3-n16r8\firmware.elf

# 静态占用里的大块（0x3fc… 开头的是 RAM）
& "C:\Users\zuoqirun\.platformio\packages\toolchain-xtensa-esp32s3\bin\xtensa-esp32s3-elf-nm.exe" `
    -S --size-sort -C .pio\build\esp32-s3-n16r8\firmware.elf

# 运行时归因（先复位，否则 heap.min 是开机以来的最小值）
python tools\serial_capture.py COM8 6 tools\reboot.bin 115200 --reset
python tools\mem_probe.py --skip-agent
```
