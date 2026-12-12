# ARCHITECTURE — ESP32-Website V2.0 双 SoC AI 应用平台

本文件是 V2.0 的架构契约：**分层、模块边界、对外接口、数据契约、目录映射、失败模式**。
它和 `LEGACY_INVENTORY.md`（现状审计）配套：审计回答"现在有什么"，本文件回答"要变成什么、按什么接口拼"。
实现细节以代码为准；若代码与本文件冲突，先改本文件再改代码（本文件是唯一架构事实源）。

状态：Phase 0 产出。**未实现的部分一律标注「计划」**，不写成已完成。

---

## 0. 一句话架构

S3 负责**一切应用逻辑**（HTTP/Web、TLS、AI 会话、Agent、存储、Intelligent UI），
C5 负责**一条独立的上行射频**（5 GHz Wi-Fi STA + NAPT 转发），
两者之间走 **SDIO 上的 IP-over-SDIO 链路 + 控制协议**。
浏览器负责渲染与计算（**不做持久化主源**，见 §7 目标设备硬约束）。

```
                 ┌────────────────────── 浏览器 (Blackmi PAD / 手机 / PC) ──────────────────────┐
                 │ SPA 外壳 · 增量渲染 · Declarative UI 渲染器 · Artifact 沙箱 iframe · 图表/WASM │
                 └───────────────▲──────────────────────────────────▲──────────────────────────┘
                        HTTP/SSE │ (2.4 GHz AP, 无 TLS 也可)         │ (5 GHz, 经 C5 NAPT)
                                 │                                  │
   ┌─────────────────────────────┴──────────┐            ┌──────────┴───────────┐
   │ ESP32-S3  N16R8                        │   SDIO     │ ESP32-C5-12E-H4      │
   │  L4 Apps/Routes  (/ai /agent /studio)  │  4-bit     │  Wi-Fi STA 5 GHz     │
   │  L3 Engines  Provider/Chat/Agent/UI    │◄──────────►│  lwIP IP_FORWARD     │
   │  L2 Services HTTP/Storage/Sched/Bus    │  IP + ctrl │  + NAPT              │
   │  L1 Drivers  AP-STA · C5Link(SDIO)     │            │  SDIO Slave          │
   │  L0 HAL      NVS/LittleFS/Reset/Time   │            └──────────┬───────────┘
   └────────────────────────────────────────┘                       │
                                                                    ▼ Internet / 上游 API
```

关键取舍（每条都是排除过替代方案后的决定）：

| 决定 | 备选 | 为什么不用备选 |
|---|---|---|
| C5 只搬 IP 包（L3 转发 + NAPT），TLS/HTTP 全部留在 S3 | C5 跑完整 HTTP 客户端 / C5 当第二套 Web 服务器 | C5 无 PSRAM、内部 SRAM ~400 KB；mbedTLS 握手一次就要 30–45 KB，双份 TLS 会直接吃掉它的余量。GOAL §19 明确"C5 不应默认承担全部 TLS/HTTP"。 |
| SDIO 承载**原始 IPv4 包**（不是以太网帧、不是自定义 RPC） | Ethernet 帧 + ARP；或应用层 RPC | 裸 IP 省掉 ARP/DHCP 状态机，C5 侧只需 lwIP forward + NAPT，代码量最小；MTU 1500 可切成 2 个 1 KB 协议帧。 |
| 保留 S3 自己的 STA 与 AP（**双独立射频**，不是把 Wi-Fi 重定向到 C5） | 关闭 S3 射频，全部流量走 C5 | GOAL §4.3 明令禁止重定向式架构；且 AP 必须留在 S3（客户端连的是 S3 的热点）。 |
| S3 继续 Arduino + 少量 IDF 原生 API，不整体转 IDF | 全量迁移到 ESP-IDF 5.5 + Arduino-as-component | 现有 27.5 K 行业务代码、两套已验证 env、NAPT 补丁都绑定 Arduino 3.2 的预编译库；全量迁移是纯风险没有功能收益。GOAL §4.1 允许混合。 |
| C5 用**独立 ESP-IDF v5.5.x 工程**（自己的 sdkconfig / 自己的 IDF 树） | PlatformIO `esp32-c5-devkitc-1` 板级支持 | 实测：本机 6.9.0/6.12.0 平台的 `.pio/coreidf/platforms/espressif32/builder/main.py:239,260` 与 `.pio/coreidf/platforms/espressif32/builder/frameworks/espidf.py:69-73` 都把 riscv 工具链硬编码成 `("esp32c3","esp32c6")`，esp32c5 会掉到 `xtensa-esp32c5`；磁盘上也没有任何 `esp32-c5-devkitc-1.json`。改 builder 属于"强行绕过兼容性检查"，GOAL §4.2 禁止。 |
| 浏览器持久化主源放在**设备端 LittleFS + 云端**，浏览器只做缓存 | IndexedDB 作为一级存储（GOAL §13.3 原文） | 目标设备实测 `idb: SecurityError`、`BroadcastChannel: NotSupportedError`、无 OffscreenCanvas、剪贴板/摄像头/麦克风全部 NotAllowedError。IndexedDB 在这台设备上**不存在**，必须换方案（§7）。 |

---

## 1. 仓库目录映射（渐进式，旧结构继续可构建）

GOAL §23 的目标结构不要求在第一天全部落地。迁移节奏：

**阶段 A（Phase 1–2，现在）**：新增目录，不动 `src/`、`include/`、`platformio.ini` 的位置。

```
/platformio.ini            S3 固件（esp32-s3-n16r8 / esp32-s3-napt），保持现有路径不动
/src  /include             S3 业务代码（逐步按 L0–L4 分包，见 §2）
/protocol/                 ★新★ 线协议：proto_codec.h（唯一定义）+ proto_codec.c + proto_data.c，S3 与 C5 共同编译
/shared/                   ★新★ 两端共用的小工具（CRC、ring buffer、IP 头解析、JSON 切片）
/firmware/c5/              ★新★ 独立 ESP-IDF 工程（CMakeLists.txt, main/, components/, sdkconfig.defaults）
/web/                      ★新★ 新 SPA 源码 + 构建脚本 → 生成 include/WebAssets.h（仿 gen_builtin_games.py）
/server/                   ★新★ 云端后端（现有 esp32.zuoqirun.top 服务的源码 + SQLite 迁移）
/schemas/                  ★新★ ui-schema v1、message v1、artifact manifest、provider 配置 schema
/skills/                   ★新★ SKILL.md 静态包（编译期打包进固件或 LittleFS）
/games/  /tools/  /tests/  /docs/   沿用
```

**阶段 B（Phase 3 之后）**：当某个子系统真的稳定了，才 `git mv` 到 `firmware/s3/`，并同步修改 `platformio.ini` 的 `src_dir`/`build_src_filter`。**没有验证过的迁移一律不做**。

约束：`/protocol` 与 `/shared` 是**纯 C/C++，不依赖 Arduino、不依赖 ESP-IDF**，必须能在 PC 上用 g++ 编译（现有 `tests/host/` 已经这样验证 `TlsHello` 与 proto 编解码）。这是双端一致性唯一可靠的保证手段。

---

## 2. S3 分层与模块边界

### L0 HAL（硬件抽象）

| 模块 | 现状 | 目标 | 接口要点 |
|---|---|---|---|
| Storage | 只有 Arduino `Preferences`（NVS），无文件系统 | `StorageService`：LittleFS 挂载 + 原子写 + 配额 + GC | `mount()`, `writeAtomic(path, buf, len)`, `append(path,...)`, `read/write/remove/list/stat/usage()`，所有调用必须在 1 个专用任务里串行执行 |
| Reset/IO | 无 | `C5Control`：GPIO42 硬件复位 C5，复位后等 HELLO | `powerCycle(ms)`, `waitHello(timeoutMs)`, `state()` |
| Time | `configTzTime("CST-8", ...)` | 不变 | — |
| Display | `TftUi`/`TouchInput` 599+315 行 | **删除**（GOAL §3 硬件变化） | 见 `LEGACY_INVENTORY.md` §2.6 的逐文件清单 |

### L1 驱动

- `WifiAp`（原 `NetManager`）：S3 原生 AP + STA。保留 `scanJson/sta*/ap*` 接口，去掉 TFT 相关耦合，把"上行选择"从它里面剥离给 L2 的 `UpstreamRouter`。
- `C5Link`（**1.3 已实现链接层，数据面待 1.4**）：SDIO host 侧。基于 IDF `esp_serial_slave_link`（ESSL）的 SDIO 后端 + 自有帧层（`protocol/`）。
  - 代码分两层，**策略与传输分离**，见 §3.6：`protocol/c5link_core.c` 是纯 C 的状态机（探测、握手、心跳、降级、退避、复位触发），`src/C5Link.cpp` 只搬字节和拉引脚。
  - 状态机：`IDLE → PROBING → HANDSHAKING → READY → DEGRADED → DEAD`（时序契约见 §3.6）。
  - 对外只暴露**消息**：`send(msg_type, payload, len, seq)`、`onFrame(cb)`、`stats()`。**任何上层模块不得直接触碰 SDIO 寄存器**（GOAL §4.4）。
  - 发送侧 16 个 slot + 接收侧 24 帧队列（C5 侧已按此实数写好，见 `firmware/c5/main/sdio_link.c` 的 `LINK_TX_SLOTS` / `LINK_RX_QUEUE_LEN`），信用式流控：`CREDIT` 字段随 `ACK` 回传。**`CREDIT` 属于协议 v2，尚未实现**；当前已实现的流控只有 `PROTO_CTRL_RESERVED_SLOTS`（见 `protocol/proto_codec.h`）与 C5 侧的定长发送队列。
  - 消费方目前是 `taskNet`（20 ms 轮询一次，见 §4），`C5Link` 不自建任务。
- `C5Netif`（**1.4 已实现**，`include/C5Netif.h` + `src/C5Netif.cpp`）：lwIP `netif`，另一侧是 C5 的 station 电台，见 §3.7。

### L2 服务

| 服务 | 取代 | 关键契约 |
|---|---|---|
| `HttpServer` | `HttpPortal`/`TlsPortal` 的裸 socket 循环 | **keep-alive 已落地**（2.2，`6ae0946`：单 socket 最多 16 个请求，复用空闲 200 ms、首请求 1200 ms；客户端要求、body 超出 1536 B 缓冲、处理器接管 socket 三种情况强制 close）；chunked + SSE 一等公民；路由表注册式与 `HTTP_MAX_CONN` **仍开放**——现状仍是一个 if 链，改它要动全部路由且无实物可验，故意后推 |
| `StorageService` | 无（`PageStore` 是 PSRAM 易失页表） | **已落地**（2.1，`971831a`）：LittleFS（`littlefs` 分区 7 MiB）+ 纯 C 策略层 `storage_core`（`.tmp`+rename 原子替换、写一半断掉能回退到最后一条完整记录、环形日志超 512 KB 丢最旧、CRC 错拒读）；真实消费者目前只有聊天记录（`8614e4d`），`PageStore` 与 Skills 尚未接 |
| `TaskScheduler` | `AI_MAX_RUNS` 一个全局计数 | **已落地**（2.3，`c7a8489`，`sched_core` 19 例 160 断言）：有界票据表 + 同 id 幂等占位 + 90 s 预算超时 + 2/4/8…60 s 退避 + 动态内存准入；**并发度由内存准入决定，不是固定起线程**（GOAL §8.4）；单用户配额不在调度器里（无用户维度），归 2.6 |
| `EventBus` | 无（三个页面各开一个 `setInterval` 轮询） | **已落地**（2.4，`5da5630`，87 条断言）：定长订阅表 6 槽 + 24 条编码事件环形；慢订阅者被告知落后（`restart`）而不是被静默重放；`publish` 拷贝进环形，**禁止在中断里发、禁止在 sink 里再发**；`/api/events` 带 `Last-Event-ID` 续传 |
| `SystemMonitor` | `/api/status` 若干字段 | **已落地**（2.5，`ec925ac`，62 条断言）：60 样本 × 1 Hz 定长环形 3,616 B（编译期断言 ≤ 4 KiB），对齐 GOAL §20 的 27 项；三项（S3 core0/core1、C5 CPU）**如实显示不可用**——本 SDK 未编译 FreeRTOS 运行时统计且 `libfreertos.a` 里没有 `uxTaskGetSystemState`；崩溃日志与 C5 SRAM 同样未接 |
| `UserService` | 无（单用户演示） | 令牌 + 角色 + 配额；**API Key 永不出设备、永不进日志/前端**（GOAL §16） |
| `ConfigService` | `Config.h` 全编译期常量 | 编译期默认值 + NVS 运行期覆盖，两级读写，带版本号与迁移函数 |
| `UpstreamRouter` | 无 | 按目标域名/端口/解析结果选择出口：`S3_STA` 或 `C5_STA`；策略表来自配置；失败自动降级到另一条并记录原因 |

### L3 引擎

- `ProviderEngine`（重写 `AiProvider`）：provider 描述 + 用途（chat/agent/code/compress/summarize/plan/review）→ 模型选择；统一错误分类、超时、限流、指数退避；usage/cache 统计；连通性测试。配置 schema 在 `/schemas/provider.v1.json`。
- `ChatRuntime`（改造 `AiClient`+`AiServer`+`ChatStore`）：多会话、持久化、分支、增量事件、`Last-Event-ID` 续传。
- `AgentHarness`（改造 `AgentLoop`/`AgentSession`/`AgentTools`/`AgentServer`）：Session 化（**废除设备级唯一全局会话**）、Context Engine（预算/压缩/摘要/工具结果去重/引用化）、Scheduler 接入、Subagent、六种模式。
- `ToolRegistry` / `SkillRegistry`：工具以 `{name, schema, 权限, 预算, handler}` 注册；statically compiled（GOAL §12 要求静态编译插件）。
- `IntelligentUi`：schema 校验器（服务端）+ 渲染器（浏览器）。**服务端只校验不执行**；表达式用自有的受限 AST，禁 `eval`/`Function`。
- `ArtifactRuntime` + `WorkspaceManager`：`workspace_*`/`file_*`/snapshot/rollback/publish 工具族；文件落 LittleFS，配额隔离。
- `KnowledgeBase`：分块 + BM25 倒排（浏览器或 S3 侧任选，先 S3）+ 引用回链。

### L4 应用/路由

`/`（SPA 外壳）、`/ai`、`/agent`、`/studio`、`/monitor`、`/config`、`/ota`、`/play`、`/chat`、`/cloud` 保持路径兼容（GOAL §18：别无故破坏书签）；内部改为同一 SPA 的路由视图，旧 URL 301/302 到新视图或直接渲染同一视图。

---

## 3. 数据契约（跨端唯一事实源）

### 3.1 聊天消息 v1
```json
{"v":1,"id":"<uuid>","session":"<id>","role":"user|assistant|tool|system","ts":1690000000,
 "parts":[{"t":"text","v":"..."},{"t":"thinking","v":"..."},
          {"t":"tool_call","id":"c1","name":"page_write","args":{}},
          {"t":"tool_result","id":"c1","ok":true,"ref":"blob://<id>"},
          {"t":"ui","schema":{...}},{"t":"artifact","id":"w1","path":"index.html"},
          {"t":"image","id":"img1","mime":"image/jpeg","bytes":12345}],
 "usage":{"in":0,"out":0,"cache_read":0,"model":"..."}}
```
大于 512 B 的工具结果**不入消息体**，落 `blob://` 引用（对应 GOAL §8.2 的"大型结果的引用机制"，防止上下文与 PSRAM 同时爆掉）。

### 3.2 SSE v2（流式）
```
id: 17
event: delta
data: {"t":"text","v":"…","run":"r-42"}

```
- 每个 run 在 PSRAM 里留 32 KB 环形事件缓冲（超出只保留最近 8 KB + 丢弃计数）。
- 客户端断线后带 `Last-Event-ID` 重连 → 服务端从缓冲补发 `seq > lastId`，再续流；缓冲已淘汰则发 `event: restart` 让客户端整段重取。
- 结束：`event: end` + `data:{"ok":true,"steps":3,"usage":{...}}`；错误：`event: err`。
- 多会话隔离靠 `run` 字段，**不共用一条广播通道**。

### 3.3 Intelligent UI schema v1（完整见 [`docs/UI-SCHEMA.md`](docs/UI-SCHEMA.md)）
```json
{"v":1,"title":"参数","root":{"t":"card","id":"root","children":[
  {"t":"slider","id":"temp","props":{"label":"温度","min":0,"max":2,"step":0.1}},
  {"t":"button","id":"go","props":{"text":"开始"},"when":"temp > 0"}]}}
```
- 节点只认 `t/id/props/children/when`；组件白名单 **27 个**（容器 8、文本 5、数据 5、输入 9），名字匹配忽略 `-`/`_` 并折叠大小写（`protocol/ui_core.c:41-54`）。
- 上限：总序列化 ≤ 32 KB、节点 ≤ 128、深度 ≤ 6、单字符串 ≤ 512 B（`series`/`labels` 8192）、props ≤ 16 键、每节点子节点 ≤ 32（`protocol/ui_core.h:49-63`；浏览器侧 `src/UiRuntime.cpp:23` 用同一组值再挡一次）。
- 绑定只有 `{"bind":"名字"}`，状态只在浏览器内存与 `localStorage`（键 `uir:<会话 id>:<文档 hash>`）；交互靠三个冒泡事件 `uir-change`/`uir-action`/`uir-submit`。**板子不存 schema、没有 `/ui` 路由**。
- **这段原来写的是 2026-11 的草案**（`"type"`、`props.on.click`、`/schemas/ui.v1.json`、`/src/uiengine/**`、上限 12/200/4 KB/24 KB），从未落地；与实现不一致处以 `docs/UI-SCHEMA.md` 为准。

### 3.4 SDIO 线协议 v1（已有实现，见 `/protocol`）
- 帧：`magic 0xE5D1 | ver 1 | type | seq u16 | payload_len u16 | payload | CRC16-CCITT-FALSE`，`PROTO_MAX_PAYLOAD 1024`，`PROTO_MAX_FRAME 1034`。
- 结构体尺寸（**编译期断言，C 与 C++ 都检查**）：`proto_ack_t 4`、`proto_sta_state_t 44`、`proto_scan_entry_t 42`、`proto_connect_req_t 104`、`proto_ipinfo_t 20`、`proto_link_stats_t 32`。
- 消息类型：`HELLO 0x01 / HEARTBEAT 0x02 / ACK 0x03 / RESET_NOTICE 0x04 / EVT_STATE 0x10 / EVT_SCAN 0x11 / EVT_LOG 0x12 / CMD_SCAN 0x20 / CMD_CONNECT 0x21 / CMD_DISCONNECT 0x22 / CMD_STATE 0x23 / CMD_IPINFO 0x24 / CMD_STATS 0x25 / DATA 0x30 / ACK 0x40`。
- **v2 计划新增**：`CREDIT 0x05`（流控）、`OTA_BEGIN/OTA_CHUNK/OTA_END 0x60-0x62`（C5 固件下发）。
- `PROTO_MSG_DATA 0x30` 的载荷在 v1 里已定义为 `proto_data_hdr_t`（9 B）+ 分片字节，见 §3.7；§3.4 早期版本设想的 `DATA_FRAG 0x31` 已并入它，不再单独存在。
- 版本不匹配时：HELLO 交换 `min_ver/max_ver`，取交集；交集为空则两端都进 `DEGRADED`（只保活，不做数据转发），**不自动升级**（GOAL §21：协议兼容路径确认前不得自动执行会让两端失联的更新）。

### 3.5 Flash 分区（已落地：`partitions_ota.csv`）
下表就是每次烧写实际生效的那张表（`partitions_ota.csv:31-38`，两份 `.pio/build/*/partitions.bin` 解码后逐项一致）：
| 名称 | 类型 | 偏移 | 大小 | 说明 |
|---|---|---|---|---|
| nvs | data/nvs | 0x9000 | 0x4000 (16 K) | 配置、密钥引用 |
| phy_init | data/phy | 0xd000 | 0x1000 (4 K) | RF 校准 |
| otadata | data/ota | 0xe000 | 0x2000 (8 K) | 记「下次从哪个槽启动」 |
| app0 | app/ota_0 | 0x20000 | 0x400000 (4 M) | 当前约 2.4 M，余量一倍多 |
| app1 | app/ota_1 | 0x420000 | 0x400000 (4 M) | 同上 |
| littlefs | data/spiffs | 0x820000 | 0x700000 (7 M) | 会话、工作区、skills、检查点、日志、C5 镜像 |
| coredump | data/coredump | 0xf20000 | 0x60000 (384 K) | |
| （未分配） | — | 0x10000 | 0x10000 (64 K) | `otadata` 与 `app0` 之间，与 ESP-IDF 默认 16 MB 表一致 |
| （未分配） | — | 0xf80000 | 0x80000 (512 K) | 表尾到 16 MB 之间，没有任何分区在用它 |

对齐检查：app 分区均 64 KB 对齐；最后一行的表尾停在 `0xf80000`，总量 `0x1000000` = 16 MB，多出来的 512 KB 没有分区声明（不是「预留」，只是没分配）。**不照抄 GOAL §13.2 的"约 4+4+7+1"，而是给出可烧的具体值**。落地后的 `partitions_ota.csv` 就是两个 **4 MiB** app 槽（`app0 0x20000`、`app1 0x420000`，各 `0x400000`）+ `littlefs 0x820000/7 MiB` + `coredump 0xf20000/384 KiB`；固件现在约 2.4 MB，余量一倍多。"缩到 3 MB 槽"这个提案不再有意义——分区表只能离线写，为省 1 MiB 换一次 USB 烧录不划算（`docs/FLASH-AND-OTA.md` §1）。

### 3.6 SDIO 链路的实现（1.3 落地，这一节记录的是代码，不是计划）

§3.4 定义线格式，这一节定义**谁负责哪一半、按什么时序动作**。链路本身已随 commit `2464bb3` 落地；数据面（`PROTO_MSG_DATA` 真正转发 IP）不在其中，仍是 Phase 1.4。

**策略与传输分离。** 链路里真正难的不是读写 SDMMC 寄存器，而是状态机：什么时候探测、什么时候放弃、退避多久、"对方芯片死了"和"线束在抖"怎么区分。这些都是策略，策略可以在 PC 上用假时钟和假传输在毫秒内跑完三个月的病态场景，在两块板子加示波器上则几乎不可能复现。所以：

| 文件 | 职责 | 依赖 | 规模 |
|---|---|---|---|
| `protocol/c5link_core.{h,c}` | 全部策略：探测、带版本校验的握手、心跳与 RTT、降级判定、指数退避、复位触发、计数器 | **无 Arduino、无 ESP-IDF**，只用 `stdint.h`/`string.h` 与 `proto_codec` | 152 + 343 行 |
| `src/C5Link.cpp` | 只做传输：SDMMC host（成品 PCB 实测档 **4-bit 20 MHz**，20 分钟量级的长跑还没做；1-bit 同样通）、ESSL 包边界、GPIO42 复位脉冲、把事件转给上层 | Arduino + IDF `sdmmc`/`gpio` + `vendor/essl` | 360 行 |

接口是函数指针表 `c5link_ops_t`（`send` / `reset` / `on_state` / `on_event` + `ctx`），所以 PC 测试可以在不链接任何固件的情况下伪造整块 C5。`include/C5Link.h` 里两者都藏在一个 `void*` 后面，只问"上行通不通"的翻译单元不会被迫拖进 SDMMC 头文件。

**时序契约**（`protocol/c5link_core.h` 是唯一定义处，适配层和测试都不许另写一份）：

| 宏 | 值 | 含义 |
|---|---|---|
| `C5LINK_HEARTBEAT_MS` | 500 | READY 状态下的心跳周期 |
| `C5LINK_HEARTBEAT_GAP_MS` | 1500 | 3 个心跳周期收不到任何东西 → 判降级 |
| `C5LINK_PROBE_TIMEOUT_MS` | 2000 | HELLO 无人应答的上限；DEGRADED 停留同样时长后拉复位 |
| `C5LINK_BACKOFF_MIN_MS` | 1000 | 退避起点 |
| `C5LINK_BACKOFF_MAX_MS` | 60000 | 退避上限（1→2→4→…→60 s） |
| `C5LINK_BAD_FRAME_LIMIT` | 32 | 连续 32 帧解不出来 → 判为半连接总线 → 复位 + 退避 |

状态迁移按代码逐条：

- `IDLE` → 到点即发 HELLO 进 `PROBING`。C5 回 `ACK` 后核对 `proto_ack_t.status`，通过则 `READY` 并把退避清零、`backoffs` 归零。
- `PROBING` → 2 s 内无应答，**先拉一次复位线**再退避。顺序有讲究：芯片可能只是启动到了错误模式，复位比重新探测更可能救回来；而且"只探测不复位"会让一个死透的芯片被永远礼貌地轮询下去。
- `READY` → 每 500 ms 在**本端没有更晚的发送**时发一个心跳（带 `proto_ack_t` 载荷、序号进 8 槽环形表用于算 RTT），1.5 s 内一帧都没收到转 `DEGRADED`。注意这里量的是 `last_tx_ms` 与 `last_rx_ms`，不是"心跳定时器"：任何出站/入站流量都会自然推迟心跳，链路闲下来时才靠心跳保活。降级不立即复位：先给一次机会，因为这个状态最常见的成因是 C5 自己重启了。
- `DEGRADED` → 2 s 内仍未恢复才复位 + 退避。**版本不匹配也停在这里，但永不离开**（见下）。
- `DEAD` → 退避到期回到 `IDLE` 重新探测。
- `HANDSHAKING` → C5 主动发 `RESET_NOTICE`（它重启了）时进入，本端此前缓存的凭据/IP 全部作废，必须重新协商；1.5 s 内没走完就重新探测。

**退避只在握手成功时归零，不在单次心跳成功时归零。** 这是整套状态机里最容易写错的一条：如果心跳一回来就清零退避，两块陷入"复位—启动—再复位"循环的板子会以完全相同的节奏互相等待、同时重试、再次相撞，永远撞在同一相位上。只有把"完整握手成功"作为清零条件，节奏才会散开。代码里这一条写在 `enter_backoff()` 与 `PROTO_MSG_ACK` 分支的两处注释上，测试 `test_probe_timeout_resets_and_backs_off` 覆盖。

**版本协商与 DEGRADED 的语义。** HELLO 的应答里 `proto_ack_t.status` 若不是 `PROTO_OK`，链接直接进 `DEGRADED` 并**停在那里**。理由是不能靠重试解决：线格式不一致是两边的代码决定的，复位 C5 一万次也还是同一份固件、同一个 `PROTO_VERSION`。此时正确行为是**保持链路活着、把原因报出来**（`peerVersion()` / `versionOk()` 供状态面读取），而不是让协处理器无限重启。这一点与 §5 的"协议版本不匹配 → DEGRADED，拒绝数据面，不自动升级"是同一条规则的两个落点。§3.4 描述的 `min_ver/max_ver` 交集协商尚未实现，当前只有单字节 `detail & 0xFF` 携带对端版本。

**为什么 ESSL 后端是 vendored 的。** 两块可用的成品在这块板子上都用不了：Arduino 包的 `libesp_serial_slave_link.a` 里 `essl_sdio.c.obj` 是**空**的（55 KB 调试信息、零字节 `.text`），`essl_sdio_init_dev/send_packet/get_packet` 三个符号根本不存在；ESP-IDF 4.4.7 则把整个 `essl_sdio.c` 包在 `#if SOC_SDIO_SLAVE_SUPPORTED` 里，而 S3 只有 `SOC_SDMMC_HOST_SUPPORTED`（它是 host，永远不会有 slave 宏）。所以 SDIO 后端只能从源码编。来源、唯一一处 `PRIx8 → x` 的可移植性补丁、以及两套 env 各自怎么找到这份副本（napt env **不能**把路径放进 `-I`，否则 PlatformIO 会把 build_flags 也套到 IDF 自带的 4.4.7 组件上并把它编崩）都记在 `vendor/README.md`，不在这里重复。

**引脚。** C5 的 SDIO slave 焊盘是硅片固定的（`components/soc/esp32c5/include/soc/sdio_slave_pins.h`：CLK 9 / CMD 10 / D0 8 / D1 7 / D2 14 / D3 13），S3 侧只能迁就，这是链路里唯一不可协商的部分：

**S3 侧的数字是 2026-12-12 在成品 PCB 上量出来的，不是 IOMUX 默认值，也不是设计稿。** 早先这里写的是 slot 1 的 IOMUX 默认脚（14/15/2/4/12/13），后来按 WT0132C5 排列写成 11/12/10/9/13/14——两种都与这块板子的走线不一致，表现都是 400 kHz 起每一级时钟都停在识别阶段（`sdmmc_init_ocr` 返回 0x107），而从机串口上 `sdio_link: slave up` 明明已经打印。实板走的是 DOIT ESPC5-12E-H4 的焊盘排列；换成下表后 1-bit 与 4-bit 各一次就通过。S3 允许把 SDMMC 走 GPIO matrix（`soc/esp32s3/include/soc/sdmmc_pins.h` 原话是 "configurable through GPIO matrix ... kept for compatibility only"），所以"哪六个脚"由接线决定。

| 信号 | S3 | 宏 | 说明 |
|---|---|---|---|
| CLK | GPIO12 | `PIN_SDIO_CLK` | |
| CMD | GPIO11 | `PIN_SDIO_CMD` | |
| D0 | GPIO13 | `PIN_SDIO_D0` | |
| D1 | GPIO14 | `PIN_SDIO_D1` | |
| D2 | GPIO9 | `PIN_SDIO_D2` | |
| D3 | GPIO10 | `PIN_SDIO_D3` | |
| C5 EN (RESET) | GPIO42 | `PIN_C5_RESET` | 高有效；负值表示未接复位线 |

`include/C5Link.h` 的默认值仍是旧表（11/12/10/9/13/14），因为 PC 侧测试不关心真实接线；成品板一律由 `platformio.ini` 里 `esp32-s3-pcb`／`esp32-s3-pcb-1bit` 的 `-D PIN_SDIO_*` 覆盖。

这七个脚正是 V2.0 去掉 TFT 与其触摸控制器后腾出来的，这也是 1.1 必须先做的原因（GOAL §3）。复位时序：拉低 20 ms（`kResetHoldMs`，够 C5 的复位监控看到）→ 释放 → 等 2200 ms（`kBootWaitMs`，bootloader 跑完；1200 ms 时第一级必失败，看着像接线故障）→ 再开始 SDIO 事务。上电时 S3 先把 C5 按在复位里，等 SDMMC host 建好才释放，否则 C5 会往一条没人采样的总线上自我介绍。GPIO42 未接（`PIN_C5_RESET < 0`）时状态机照常工作，只是死掉的协处理器只能靠断电恢复——这一点在代码里是显式分支，不是遗漏。

**传输侧的三个常数。** 时钟不是常量而是阶梯：开机表 `kSdioLadder` 从 20 MHz 往下降，`C5_SDIO_PCB` 打开后第一级就是 4-bit，实测落在 **4-bit 20 MHz**（2026-12-12，`[c5] SDIO ready 20000 kHz 4-bit tx=39 rx=78 tx_drop=0 rx_drop=0 errors=0`）；1-bit 同样通。40 MHz 能枚举，数据面没验过。`kSendWaitMs` 是 **5 ms** 有界等待（`essl_send_packet()` 自己会把超过 slave 接收缓冲的内容拆包；早期 100 ms 会把 HTTP 一起拖慢）。`kRecvWaitMs` 为 0——接收只轮询不阻塞，任何阻塞都会让心跳的收发时序失真。

**接收顺序不是随意的。** `poll()` 先把 C5 排队的包全部取空（最多 16 轮），再调一次 `c5link_tick()`。反过来的话，一个躺在队列里没读的心跳应答会白白把一条健康的链路推进 `DEGRADED`。

### 3.7 数据面（1.4 落地）

链路只搬字节，数据面才决定这些字节是 IP。拓扑是三条腿，容易记反，先写清楚：

```
AP 客户端 --(2.4 GHz softAP)--> S3 lwIP --(本 netif)--> SDIO --> C5 --> station --> 上游路由
```

S3 自己的 softAP 和 lwIP 照旧存在，中间没有以太网网卡，所以 `C5Netif` 自己挂一个 netif。lwIP 路由向上游的包落进 `output`，切片，搭 `PROTO_MSG_DATA` 到 C5；C5 从电台取到的帧切片送回来，重组后当作"从这个 netif 收到"注入。

**分片格式**（`protocol/proto_data.h`，收发两侧唯一来源）：

| 字段 | 类型 | 含义 |
|---|---|---|
| `packet_id` | `u16` | 一次完整帧的编号，0 保留（与帧 seq 的约定一致），回绕后复用 |
| `total_len` | `u16` | 完整以太帧长度，14 ≤ n ≤ 1518 |
| `offset` | `u16` | 本片在帧内的字节偏移 |
| `frag_len` | `u16` | 本片字节数；**不是 `u8`**——1015 字节放不下 |
| `flags` | `u8` | bit0 `LAST`，bit1 `ABORT` |

`PROTO_DATA_HDR_LEN` 是 9，`PROTO_DATA_MAX_FRAG = PROTO_MAX_PAYLOAD - 9 = 1015`，所以一个 1500 MTU 的帧是 2 片而不是 6 片。`frag_len` 若留在 `u8` 上会把每片压到 255 字节，同样一帧要 6 次 SDIO 事务——这正是把它加宽的原因，不是排版失误。

**重组器**（`proto_data_reasm_*`，8 个槽，1.5 s 超时）。几个决定值得记：

- 覆盖位图而不是逐字节 `bool` 数组：1518 个 `bool` × 8 槽会把 PSRAM 吃掉 12 KB，位图是 192 B × 8。
- 只有"新置位的比特"才计入已收字节数，所以重复分片和重叠分片都不会把 `got` 抬到 `total_len` 之上——否则一个恶意或故障的发送端可以让重组器在缺口还在时就宣布完成。
- 同一个 `packet_id` 撞上不同 `total_len` 视为 id 回绕：丢掉半成品重开，计 `dropped_bad`。不这样做的话，旧包的后半截会拼进新包的前半截，得到一个长度正确、内容错误的帧——这种错误最难查。
- 槽位耗尽时丢**最老**的槽，计 `dropped_timeout`。丢新的会让一个持续的重载把已经在拼的包全部作废。
- 发送端在 `emit` 失败时补发一个零长度 `ABORT` 片。只停手不通知的话，接收端那个槽会一直占到超时。

**两侧各自的接法。**

| | C5 (`firmware/c5/`) | S3 (`src/`) |
|---|---|---|
| 上行 | `esp_wifi_internal_reg_rxcb` → 4 槽暂存环 → `net_rx_fwd` 任务 → `proto_data_fragment` → `link_send_msg` | `netif->output` → `proto_data_fragment` → `C5Link::sendData` |
| 下行 | `handle_data` → `proto_data_reasm_feed` → `uplink_netif_input` | `C5Link::onIpPacket` → `C5Netif::onFragment` → 重组 → 队列 → `inputTask` → lwIP |

C5 的 RX 回调运行在 Wi-Fi 任务上下文里，驱动给的缓冲区只在回调期间有效，所以在回调里只做一次 memcpy 进暂存环再通知转发任务。环满时**丢帧并计数**，不阻塞——阻塞会直接伤到 beacon 时序，而丢掉的帧有 TCP 重传兜底。

`link_send_msg()` 会先把 `proto_encode` 的结果写进调用者提供的 scratch，所以两处调用不能共用一个 scratch。心跳循环用 `s_evt_scratch`/`s_tx_scratch`，Wi-Fi RX 任务用 `s_down_scratch`——这不是保守，是数据竞争。

**S3 侧 netif 的两个非教科书决定**（都在 `src/C5Netif.cpp` 的注释里）：

1. `NETIF_FLAG_ETHERNET` 而**不是** `NETIF_FLAG_ETHARP`。两个 flag 都告诉 lwIP "IP 包前面有 14 字节以太头"，这一点是真的；只有 `ETHARP` 还额外让 lwIP 把 `output` 换成 `etharp_output` 并要求解析邻居——这里没有邻居可解析。没有 `ETHERNET` 的话，`pbuf` 会被当成裸 IP 交给 IP 层，帧头变成 IP 头的一部分。
2. 注入走 `netif->input`（即 `tcpip_input`）**而不是** `netif_input`。后者在本任务里直接跑整个 IP 栈，等于从一个 lwIP 不认识的 FreeRTOS 任务里改它的状态；这种破坏不会当场报错，只会在之后以随机崩溃的形式出现。

输入路径上还有一条 6 槽队列和一个独立任务（`c5netif`，4 KB，优先级 4）。原因和链路本身无关：如果在 SDIO 泵里直接注入，lwIP 的整条接收路径（含 TCP 唤醒）就落在链路心跳的关键路径上。

**地址是真的，而且只有一跳。** netif 是 `10.7.0.2/255.255.255.252`、网关 `10.7.0.1` —— C5 那边的私有 netif 拿着 `10.7.0.1`，它同时也是 **TCP 中继**的监听地址（`10.7.0.1:1080`）。S3 不是把 IP 包交给 C5 转发，而是拨中继、报目的地，之后当哑管道用；目的端看到的是 C5 自己的租约（`192.168.1.63` 这类），这就是"经协处理器出去"的意思。MAC `02:C5:00:00:00:01` 两侧写死同一对，帧头由各自的自定义 `output` 拼，ARP 永远不需要真的解析（但两侧都必须挂 `NETIF_FLAG_ETHARP`，否则 `ethernet_input()` 会把每个 IPv4 帧默默丢掉）。**为什么不是转发**：这份 lwIP 没有 `LWIP_HOOK_IP4_ROUTE_SRC`，S3 侧唯一的杠杆是临时换 `netif_default`，实测会让板子重启；细节见 `docs/SDIO-DATAPATH-DEBUG.md` §14。

---

### 3.8 系统服务（Phase 2 落地，记录的是代码不是计划）

五件事在这一阶段落地，共同点是"策略放纯 C、适配器留在 Arduino 侧"：策略层能被 PC 上的 host 测试逐条打，适配器只负责搬字节和加锁。五套测试共 24 + 19 + 19 + 15 + 19 个用例（存档、调度、事件、监控、账号），全部在 `tests/host` 里。

**存储（2.1，`protocol/storage_core.*` + `src/StorageService.cpp`）。** 落盘格式是 `u32 LE 长度 | payload | u32 LE CRC32`，每读一条都验 CRC：断电中断的写入只能是"尾部不完整"，不可能是"中间篡改"，所以 `scan_end()` 从尾部回退到最后一条完整记录就够了。设置项写 `/cfg/<name>.tmp` 再 rename（原子替换）；流式日志写 `/log/<stream>.log`，超 512 KB 时**丢最旧**——追加式日志无法通过重写变短，只能这样压缩。名字白名单（
`STORAGE_NAME_MAX 48`、禁 `/ \ ..` 与控制字符）不是为了安全，是因为名字来自 HTTP 路径和 JSON key，窄字符集意味着文件系统名永远不需要转义。

`STORAGE_FLASH_ENABLED`：napt env 不编译文件系统。原因实测过——`framework-arduinoespressif32` 的 `LittleFS.cpp` 整份包在 `#ifdef CONFIG_LITTLEFS_PAGE_SIZE` 里，而该宏由 `esp_littlefs` 组件提供，4.4.7 的 `framework-espidf` 没有这个组件，于是 `libLittleFS.a` 里一个符号都没有。那个 env 的唯一职责是验证 lwIP NAPT，为它维护一份文件系统组件不划算；它拿到同一个 `storage_core`，但 transport 为空，每个调用都返回 `STORAGE_ERR_NOT_MOUNTED`——与策略层已经被测过的行为一致，不假装持久化。

**调度（2.3，`protocol/sched_core.*`）。** 票据表 6 槽 / 票据号 8 个 / 退避表 8 条。三个决定值得记住：

1. 同 id 幂等占位。浏览器重试一个请求时应该回到自己的位置，而不是排第二次队。
2. 超时后的退避按 id 记，**且比票据活得久**。票据在持有者读走结论后就被回收，而同一个会话可能几分钟后才回来。
3. `sched_tick` 里回收 DONE 的循环必须跑在超时判定**之前**。反过来写的话，持有者在同一 tick 里既被判超时又被回收，读到的永远是 `UNUSED`，它永远不知道自己为什么丢了槽位。

**事件（2.4，`protocol/eventbus_core.*` + `EventServer`）。** 环形里存的是**已编码事件**，所有订阅者共用一份，所以内存不随打开的标签页增长；慢订阅者被告知"你落后了"（`restart`）而不是被静默重放。两条禁令写在头文件里：sink 回调里不许再 publish（派发循环正让环形保持稳定），中断里不许 publish（适配器要拿锁）。

SSE 到这里是**门铃而不是数据通道**：事件只说"这个主题变了，顺便带上那个小事实"，页面收到后调它本来就有的那个 refresh。按 payload 直接渲染会让板子在每次变化时序列化全量状态，那正是轮询已经在付的代价。好处是漏事件也不影响正确性——page 的 fetch 本来就是全量快照——`restart` 只是让它别等下一次变化。

**监控（2.5，`protocol/monitor_core.*` + `SystemMonitor` + `MonitorPage`）。** 60 样本 × 1 Hz 定长环形 3,616 B，编译期用负数数组长度断言 ≤ 4 KiB（ROADMAP 2.5 的预算）。两个细节：`monitor_due()` 卡顿后**只前进一个周期、不补采**，否则一次 OTA 或一次阻塞写之后，环形里会塞满 60 份"现在的过去"，看起来像一分钟历史其实不是；数值进 int16 时**饱和而不是回绕**，400 KB 回绕成负数会被当成一次测量读出去。

三项指标（S3 core0/core1、C5 CPU）**如实显示"不可用"**：CPU 份额需要 FreeRTOS 运行时统计，而本 SDK 的 `sdkconfig` 是 `# CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS is not set`、`# CONFIG_FREERTOS_USE_TRACE_FACILITY is not set`，`libfreertos.a` 里也没有 `uxTaskGetSystemState`（用 nm 查的，不是猜的）。只有 `uxTaskGetStackHighWaterMark` 可用，所以任务栈余量是真实数字。一个会编出合理 12% 的监控页，比一个承认自己看不见的监控页更糟——前者的可信度是假的，而监控页存在的全部意义就是"它说有问题时你信"。

**账号（2.6，`protocol/auth_core.*` + `UserService` + `LoginPage`）。** 4 账号 / 6 会话 / 每账号同一时刻一个会话（再次登录会挤掉前一个，"注销"才有意义）/ 12 h 滑动过期 / 5 次失败锁 60 s / 角色 / 每日 Token 预算 / 并发上限 / 24 条审计环。

三个决定：

1. **SHA-256 写在文件里，不借平台实现。** 摘要必须在 S3、C5 和 PC 上逐字节相同，而"平台自带的那份"没法用已知答案钉住。测试钉的是 FIPS 180-2 向量，其中一条（`salt="ab"` + `plain="c"`）恰好证明哈希的输入是 `salt||plain` 的拼接边界。比较是常量时间的——短路比较会泄露"猜对了几位"。
2. **关卡放在所有 handler 之前，包括直接读 socket 的那几个。** OTA、图片上传、云存档不走缓冲路由，所以检查写进 `route()` 就等于对它们敞开。管理员专属清单收在一个函数里（配置、Wi-Fi、OTA、擦除、API Key、用户与审计），读代码时能一眼看完策略。
3. **未知账号与密码错误返回同一结果。** 未登录的调用者不该能枚举用户名。同理，改密与删号立刻释放该账号全部会话——否则"改密码"的理由依然成立。

Cookie 是 `HttpOnly`：页面没有理由读 token，而读不到的脚本也就没法把它交给 agent 发布的页面。账号表存 `/cfg/users` 纯文本，走 `storage_core` 的原子 rename，断电只会留下旧表而不是半张新表；最后一名管理员不能被删（那和把 setup 焊死是同一种故障，只是设备还会正常开机，看着没事）。

配额在执行前拦：额度耗尽或已有任务在跑时 `/api/ai`、`/api/agent` 直接 429，不占用一个排队名额去告诉浏览器"你在排队"。释放放在 `AiClient::runEnd()` 的**每条**退出路径上——槽位是 HTTP 层在起任务之前预留的，只在实际跑通的那条路上释放会漏。扣费按输出字符估：配额的单位就是字符，而且这一层的每条路径（重试、网关、断流）都必须能扣。**监控页上的 token 数字另算**——官方端点带 `stream_options.include_usage` 时会随流回报 `usage`，`protocol/usage_core.c` 解析出来后 `tok_in` / `tok_out` / `cache_pm` 就是上游自己的数，只有它没报时才回落到字符估算。

---

## 4. 启动与任务模型（目标）

| 任务 | 核 | 栈 | 优先级 | 职责 |
|---|---|---|---|---|
| `app_main`/`loop` | 1 | 8 K | 1 | Arduino 兼容层、生命期、看门狗喂狗 |
| `http` | 0 | 20 K | 3 | HTTP/SSE 收请求、路由、写回 |
| `tls` | 0 | 20 K | 3 | TLS 侧（保留现有 mbedTLS 直用实现） |
| `net` | 0 | 6 K | 2 | AP/STA 状态机、重连退避 |
| `sched` | 0 | 6 K | 4 | 任务调度/配额/检查点（**不执行 AI**，只派发） |
| `ai` | 1 | 16 K | 3 | 实际模型调用（串行化 TLS 客户端，受内存准入） |
| `sdio_rx` / `sdio_tx` | 0 | 4 K ×2 | 9 / 8 | C5 链路收/发 |
| `storage` | 1 | 6 K | 2 | 所有 LittleFS 写入串行化（避免并发写损坏） |
| `monitor` | 1 | 4 K | 1 | 1 Hz 采样、环形缓冲 |

规则：AI 调用**不跑在 http 任务里**（现状 `http` 任务同时跑 `/api/ai`，一个慢请求会占满 20 K 栈）；所有跨任务共享结构必须有明确 owner，用队列传递所有权。

---

## 5. 失败模式与恢复（先写下来，再实现）

| 故障 | 检测 | 动作 |
|---|---|---|
| C5 无响应/摘除 | HEARTBEAT 3 次超时（1.5 s） | `UpstreamRouter` 把 C5 出口标 `DEAD` → 全部流量回落 S3 STA；C5 侧 GPIO42 硬件复位；指数退避（1s→2s→4s→…→60s 上限） |
| SDIO 帧错/CRC 错 | CRC 校验失败计数 | 丢帧 + 计数 + 上报 `/api/monitor`；连续 32 次错判链路坏 → 复位 C5 |
| PSRAM 不足 | `getMaxAllocHeap() < gate` | 拒绝新 AI 任务（返回 503 + 原因），不排队堆积；先回收可用会话/blob |
| LittleFS 写满 | 配额/水位 | 按 LRU 淘汰日志/缓存/快照；保留最近 N 条会话；向 `/api/monitor` 报警 |
| 断电 | 挂载时 journal 校验 | 使用 append-only 日志 + 原子 rename；未完成事务丢弃，不阻断启动 |
| OTA 变砖 | 双槽 + 回滚 | 新固件启动后 30 s 内未写 `otadata` 确认 → 回滚旧槽 |
| 协议版本不匹配 | HELLO 交集为空 | `DEGRADED` 状态，拒绝数据面，提示升级；**不自动升级** |

---

## 6. 多 Agent 并行开发的接口与文件所有权（GOAL §25）

Phase 3 之后按此切分，避免两个 Agent 同改一个核心文件：

| 分支 | 独占写入范围 | 只能读、不能写 |
|---|---|---|
| `refactor/system` | `/src/http*`, `/src/storage*`, `/include/*Service.h` | 其它全部 |
| `hardware/dual-soc` | `/firmware/c5/**`, `/protocol/**`, `/src/C5Link*`, `/src/IpNetif*` | `/src/http*` |
| `feature/storage` | `/src/storage/**`, `partitions*.csv` | `/protocol/**` |
| `feature/agent-harness` | `/src/agent/**`, `/src/ai/**`, `/schemas/message.v1.json` | `/protocol/**` |
| `feature/intelligent-ui` | `/web/ui/**`, `/schemas/ui.v1.json`, `/src/uiengine/**` | `/src/http*` |
| `feature/artifact-studio` | `/web/studio/**`, `/src/workspace/**` | `/schemas/ui.v1.json` |
| `feature/web-platform` | `/web/shell/**`, `/tools/gen_web_assets.py` | `/src/**` |
| `feature/cloud-backend` | `/server/**` | 固件全部 |
| `test/performance` | `/tests/**`, `/tools/bench_*.py` | 只读全部 |

**这张表是 Phase 0 的计划，不是后来发生的事。** 实际执行走的是单分支 `refactor/phase0-goal-migration`，按阶段提交；下表里的目录规划（`/src/http*`、`/web/ui/**`、`/schemas/*.json`、`/src/uiengine/**`）最终没有按这个样子铺开——代码是 `src/*.cpp` 平铺、协议层在 `protocol/`、页面在 `src/*Page.cpp`，没有任何 `schemas/` 或 `web/` 目录。保留此表只为记录当初为什么打算并行开发，别照着它找文件。

共享契约（`/protocol/**`、`/schemas/**`）的修改**必须先合进主线**再各自 rebase。

---

## 7. 目标设备（Blackmi PAD）硬约束 —— 影响架构，不是提示

实测（`LEGACY_INVENTORY.md` §6 有完整表）：`IndexedDB → SecurityError`、`BroadcastChannel → NotSupportedError`、`OffscreenCanvas → ReferenceError`、剪贴板/摄像头/麦克风 → `NotAllowedError`、触摸最多 2 点、IME 不改变 viewport、localStorage 跨退出不保。

架构后果：
1. **不做 IndexedDB 一级存储**。浏览器侧只用 `Cache Storage`（可选）+ 内存 `Map`；草稿在 `beforeunload`/每 5 s 用 `fetch(keepalive)` 回写设备。GOAL §13.3 这一节需要重写为"浏览器缓存层（可选，尽力而为）"。
2. **不做多标签页同步**（无 BroadcastChannel），跨标签靠轮询 `/api/events?since=`。
3. **渲染器不上 OffscreenCanvas**，图表/CSS 动画全部主线程；单帧任务预算 8 ms，超过就切片（文档里 DOM 3000 节点 = 48.8 ms 是红线）。
4. **不做双指缩放手势**（2 点上限留给滚动+点击）；Artifact 预览用工具栏按钮缩放。
5. **不做 WebRTC 音视频**（ICE 停在 checking，原因未知）；语音输入功能不列入范围。

---

## 8. 与 GOAL 的差异登记（必须显式记录，不静默偏离）

| GOAL 条目 | 现状约束 | 本架构的处理 |
|---|---|---|
| §13.3 浏览器 IndexedDB | 目标设备不支持 | 降级为 Cache Storage + 设备端写入（§7.1） |
| §4.4 "参考 esp_serial_slave_link" | IDF 4.4.7 无 esp32c5 目标；S3 侧该组件在 Arduino 框架下不可直接用 | S3 侧用 IDF 头文件 + 自有帧层；C5 侧用 IDF 5.5 的 `driver/sdio_slave`（Phase 1 验证） |
| §23 目标目录 | 现有 `platformio.ini`/`src` 位置被工具链和 `tools/*.py` 依赖 | 阶段 A 只加不改；阶段 B 逐个子系统 `git mv`（§1） |
| §13.2 分区 4+4+7+1 MiB | 固件 2.4 MB | 已按 §3.5 落地为两个 4 MiB 槽（`partitions_ota.csv:31-38`），不缩 |
| §9.4 科学可视化 | 目标设备 Canvas 60 FPS @ ≤500 对象 | 图表用 Canvas + 增量重绘，不做每帧全量；数学曲线采样 ≤ 2000 点/帧 |

---

## 9. 质量门（每个 Phase 结束必须全绿）

```powershell
# 1) 主机侧单测（协议编解码、TLS ClientHello 解析、后续的 schema 校验器）
cmd /c "tests\host\run_tests.bat"

# 2) 两套 S3 固件都要能构建（含新增模块）
pio run -e esp32-s3-n16r8
pio run -e esp32-s3-napt

# 3) C5 独立工程（Phase 1 之后）
#    idf.py -C firmware/c5 -DIDF_TARGET=esp32c5 build

# 4) 尺寸记账：任何让 flash/RAM 增长 >3% 的提交必须在 CHANGELOG 写明数值
```
