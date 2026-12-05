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
| C5 用**独立 ESP-IDF v5.5.x 工程**（自己的 sdkconfig / 自己的 IDF 树） | PlatformIO `esp32-c5-devkitc-1` 板级支持 | 实测：本机 6.9.0/6.12.0 平台的 `builder/main.py:239,260` 与 `frameworks/espidf.py:69-73` 都把 riscv 工具链硬编码成 `("esp32c3","esp32c6")`，esp32c5 会掉到 `xtensa-esp32c5`；磁盘上也没有任何 `esp32-c5-devkitc-1.json`。改 builder 属于"强行绕过兼容性检查"，GOAL §4.2 禁止。 |
| 浏览器持久化主源放在**设备端 LittleFS + 云端**，浏览器只做缓存 | IndexedDB 作为一级存储（GOAL §13.3 原文） | 目标设备实测 `idb: SecurityError`、`BroadcastChannel: NotSupportedError`、无 OffscreenCanvas、剪贴板/摄像头/麦克风全部 NotAllowedError。IndexedDB 在这台设备上**不存在**，必须换方案（§7）。 |

---

## 1. 仓库目录映射（渐进式，旧结构继续可构建）

GOAL §23 的目标结构不要求在第一天全部落地。迁移节奏：

**阶段 A（Phase 1–2，现在）**：新增目录，不动 `src/`、`include/`、`platformio.ini` 的位置。

```
/platformio.ini            S3 固件（esp32-s3-n16r8 / esp32-s3-napt），保持现有路径不动
/src  /include             S3 业务代码（逐步按 L0–L4 分包，见 §2）
/protocol/                 ★新★ 线协议：proto.h（唯一定义）+ proto_codec.c，S3 与 C5 共同编译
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
- `C5Link`（新）：SDIO host 侧。基于 IDF `esp_serial_slave_link` 的 ESP32 目标实现 + 自有帧层。
  - 状态机：`IDLE → PROBING → HANDSHAKING → READY → DEGRADED → DEAD`。
  - 对外只暴露**消息**：`send(msg_type, payload, len, seq)`、`onFrame(cb)`、`stats()`。**任何上层模块不得直接触碰 SDIO 寄存器**（GOAL §4.4）。
  - 发送侧 16 个 slot + 接收侧 24 帧队列（C5 侧已按此实数写好），信用式流控：`CREDIT` 字段随 `ACK` 回传。
- `IpNetifOverSdio`（新）：把一个 lwIP `netif`（`NETIF_FLAG_LINK_UP`、MTU 1500、output 回调把包切成 ≤1024 B 的 `PROTO_MSG_DATA` 分片）挂到 C5Link 上。C5 侧 lwIP 收到后按 dst 走 NAPT 出 WAN。

### L2 服务

| 服务 | 取代 | 关键契约 |
|---|---|---|
| `HttpServer` | `HttpPortal`/`TlsPortal` 的裸 socket 循环 | 路由表注册式（不再是一个 849 行的 `resolve()` 巨函数）；**keep-alive**（现状是 `Connection: close` 一刀切）；chunked + SSE 一等公民；每连接 1 个 worker slot，全局上限 `HTTP_MAX_CONN` |
| `StorageService` | 无（`PageStore` 是 PSRAM 易失页表） | 见 L0；页面/工作区/会话/检查点/skills 统一走它 |
| `TaskScheduler` | `AI_MAX_RUNS` 一个全局计数 | 有界队列 + 优先级 + 配额 + 动态内存准入 + 超时 + 重试退避 + 检查点；**并发度由内存准入决定，不是固定起线程**（GOAL §8.4） |
| `EventBus` | 无（到处轮询全局） | 定长订阅表，`publish(topic, id, data, len)` 拷贝进发布者栈上的小 buf；禁止在中断里发 |
| `SystemMonitor` | `/api/status` 若干字段 | 有界环形缓冲（60 s × 1 Hz + 事件点），对齐 GOAL §20 的 27 项指标 |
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

### 3.3 Intelligent UI schema v1（摘要，完整见 `/schemas/ui.v1.json`）
```json
{"v":1,"root":{"type":"Card","props":{"title":"参数"},"children":[
  {"type":"Slider","props":{"label":"温度","min":0,"max":2,"step":0.1},"bind":"state.temp"},
  {"type":"Button","props":{"text":"开始"},"on":{"click":[{"emit":"start","with":{"t":"{{ state.temp }}"}}]}}]}}
```
- 组件白名单：`Card Row Column Grid Tabs Text Title Markdown Table Metric Progress Badge Accordion Timeline CodeBlock Button Slider Input Textarea Select Checkbox RadioGroup SegmentedControl Form DatePicker Chart Line Bar Pie Scatter Svg Math`。
- 上限：深度 ≤ 12，节点 ≤ 200，单字符串 ≤ 4 KB，总序列化 ≤ 24 KB（超限服务端直接降级为 Markdown 文本 + 提示）。
- 表达式语言：`state.x`、`item`、`index`、四则/比较/布尔、白名单函数（`len round min max abs`）。**无函数定义、无赋值、无成员访问链超过 3 层**。

### 3.4 SDIO 线协议 v1（已有实现，见 `/protocol`）
- 帧：`magic 0xE5D1 | ver 1 | type | seq u16 | payload_len u16 | payload | CRC16-CCITT-FALSE`，`PROTO_MAX_PAYLOAD 1024`，`PROTO_MAX_FRAME 1034`。
- 结构体尺寸（**编译期断言，C 与 C++ 都检查**）：`proto_ack_t 4`、`proto_sta_state_t 44`、`proto_scan_entry_t 42`、`proto_connect_req_t 104`、`proto_ipinfo_t 20`、`proto_link_stats_t 32`。
- 消息类型：`HELLO 0x01 / HEARTBEAT 0x02 / ACK 0x03 / RESET_NOTICE 0x04 / EVT_STATE 0x10 / EVT_SCAN 0x11 / EVT_LOG 0x12 / CMD_SCAN 0x20 / CMD_CONNECT 0x21 / CMD_DISCONNECT 0x22 / CMD_STATE 0x23 / CMD_IPINFO 0x24 / CMD_STATS 0x25 / DATA 0x30 / ACK 0x40`。
- **v2 计划新增**：`CREDIT 0x05`（流控）、`DATA_FRAG 0x31`（带 `ip_id/offset/flags` 的 IP 分片封装）、`OTA_BEGIN/OTA_CHUNK/OTA_END 0x60-0x62`（C5 固件下发）。
- 版本不匹配时：HELLO 交换 `min_ver/max_ver`，取交集；交集为空则两端都进 `DEGRADED`（只保活，不做数据转发），**不自动升级**（GOAL §21：协议兼容路径确认前不得自动执行会让两端失联的更新）。

### 3.5 Flash 分区（提案，Phase 1 落实并实测）
| 名称 | 类型 | 偏移 | 大小 | 说明 |
|---|---|---|---|---|
| nvs | data/nvs | 0x009000 | 0x005000 (20 K) | 配置、密钥引用 |
| otadata | data/ota | 0x00E000 | 0x002000 (8 K) | |
| phy_init | data/phy | 0x010000 | 0x001000 (4 K) | 保留 |
| app0 | app/ota_0 | 0x020000 | 0x400000 (4 M) | 当前 1.88 M，留足 Intelligent UI/Web 资产增长 |
| app1 | app/ota_1 | 0x420000 | 0x400000 (4 M) | |
| littlefs | data/spiffs | 0x820000 | 0x700000 (7 M) | 会话、工作区、skills、检查点、日志、C5 镜像 |
| coredump | data/coredump | 0xF20000 | 0x060000 (384 K) | |
| (spare) | — | 0xF80000 | 0x080000 (512 K) | 预留给第二个 coredump 或 A/B 配置备份 |

对齐检查：app 分区均 64 KB 对齐；总量 `0x1000000` = 16 MB。**不照抄 GOAL §13.2 的"约 4+4+7+1"，而是给出可烧的具体值**——但要用实测固件尺寸再确认一次 4 MB 是否过宽（若 Phase 3 后固件仍 <2.4 MB，可考虑 3 MB 槽、给 LittleFS 9 MB）。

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
| §13.2 分区 4+4+7+1 MiB | 当前固件仅 1.88 MB | 按 §3.5 给可烧表，Phase 3 末按实测尺寸复核是否缩到 3 MB 槽 |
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
