# ROADMAP — ESP32-Website V2.0

对齐 `GOAL.md` §24 的七个阶段。本文件把每个阶段变成**可验收的交付物**：
每条都有"怎么算完成"和"用什么命令/实测证明"。没有实测证据的条目不得标完成。

图例：`[ ]` 未开始 · `[~]` 进行中 · `[x]` 完成且有证据 · `[!]` 被阻塞（写明阻塞原因）

---

## Phase 0 — 代码审计与兼容性基线  `[x] 完成（0.7 待实物）`

| # | 交付物 | 证据 | 状态 |
|---|---|---|---|
| 0.1 | 全量模块审计 `LEGACY_INVENTORY.md` | 45 个头 + 43 个 cpp 逐条：职责/API/依赖/硬件/判定 | `[x]` |
| 0.2 | 架构契约 `ARCHITECTURE.md` | 分层、数据契约、分区表、失败模式、文件所有权 | `[x]` |
| 0.3 | 冻结可构建版本 | tag `pre-idf-migration` @ 2c9dbe2；两套 env 实测 1,879,713 B / 1,794,629 B | `[x]` |
| 0.4 | 主机侧基准测试骨架 | `tests/host/run_tests.bat` 三套全绿（proto 编解码 / 帧解析 / TLS hello） | `[x]` |
| 0.5 | 双 SoC 工具链可行性 | IDF v5.5.5 树已就位，`soc/esp32c5` 存在，`SOC_SDIO_SLAVE_SUPPORTED=1`，C5 SDIO 引脚宏与 GOAL §3 表一致 | `[x]` |
| 0.6 | 迁移路线 | 本文件 | `[x]` |
| 0.7 | 最终硬件连接确认 | SDIO 12 线 + 3.3V + C5 EN(GPIO42 复位) 的接线表与上电时序 | `[ ]` 需实物 |
| 0.8 | 提交 Phase 0 产出 | 分支 `refactor/phase0-goal-migration`，commit `4418123`（21 文件：GOAL / LEGACY_INVENTORY / ARCHITECTURE / ROADMAP / CHANGELOG、`protocol/`、`firmware/c5/`、`tests/host/`、`.gitignore`） | `[x]` |

**Phase 0 结论（重要）**：
1. 现有两套固件都能构建，已有 tag 作为回退点，**不需要「先重写再迁移」**。
2. C5 在当前 PlatformIO 平台里**建不出来**（builder 把 riscv 工具链硬编码为 c3/c6），必须走独立 IDF 工程。IDF v5.5.5 已在 `.pio/idf55/esp-idf`，`components/soc/esp32c5/` 完整，`sdio_slave_pins.h` 的值（CLK 9 / CMD 10 / D0 8 / D1 7 / D2 14 / D3 13）与 GOAL §3 完全一致。
3. 目标设备不支持 IndexedDB/BroadcastChannel/OffscreenCanvas，GOAL §13.3 需按 `ARCHITECTURE.md` §7 改方案。
4. 固件里**没有任何文件系统**，`PageStore` 是 PSRAM 易失表；这是 V2.0 存储体系的第一块硬骨头。

**工具链实测结论（Phase 1.2 之前踩完的坑，完整复现步骤见 `firmware/c5/README.md`）**：
- PlatformIO 的 `espressif32` 平台（6.9.0 / 6.12.0 / 8.0.0 / 9.0.0）都建不出 C5：`builder/main.py:239,260` 与 `builder/frameworks/espidf.py:69-73` 把 riscv 三元组硬编码成 `esp32c3/esp32c6`。Registry 里也没有 `3.50505.0`，而且禁止直接下载 tarball（HTTP 403）。
- 走通的路径：`git clone --depth 1 --branch v5.5.5 --recurse-submodules --shallow-submodules` 到 `.pio/idf55/esp-idf`（164 s，约 234 MB）；工具链用 `platformio/toolchain-riscv32-esp@14.2.0+20260121`（IDF 的 `tool_version_check.cmake` 只认 `esp-14.2.0_20260121`，旧的 8.4.0 与 14.2.0+20241119 都会被拒）。
- 另外三处必须补：`pip install esp-idf-kconfig idf-component-manager esptool`；`ESP_ROM_ELF_DIR` 指向 `esp-rom-elfs-20241011`（否则 `components/esp_rom/gen_gdbinit.py:72` 报错且不生成 `build.ninja`）；CMake 要 ≥3.20（PlatformIO 自带的 `tool-cmake` 是 3.16.4，会在 `COPY_FILE` 子命令上失败）。

---

## Phase 1 — 双 SoC 基础  `[~] 1.1–1.4 已落地（1.3/1.4 只到代码层，无实物）`

目标：S3 与 C5 能各自独立编译、上电互通、C5 提供一条可用的 5 GHz 上行。

| # | 任务 | 验收标准 | 依赖 |
|---|---|---|---|
| 1.1 | 移除 TFT/触摸 | **完成**（commit `8533262`）：`lib_deps` 去 3 个显示库；`TftUi/TouchInput` 四个文件删除；`AgentTools::begin(log,net)` 无 TftUi 参数；两套 env 构建通过 —— n16r8 flash 1,796,397 B / RAM 132,400 B、napt 1,716,405 B / 121,612 B（对比 1,879,713/163,840 与 1,794,629/153,028：−83,316/−31,440 与 −78,224/−31,416）；`screen_text` 换成 `agent_note`（写进抓包环），工具目录仍能解析 | 无 |
| 1.2 | C5 独立工程可编译 | **编译通过**：`cmake -S firmware/c5 -B firmware/c5/build -G Ninja -DIDF_TARGET=esp32c5` + `cmake --build` → `esp32c5_coproc.bin` 910,864 B（app 分区 41% 空闲）、bootloader 0x5670 B；`proto_codec.h` 的尺寸断言（ack 4 / state 44 / scan 42 / connect 104 / ipinfo 20 / stats 32）全部通过。**待办**：烧录验证，并把当前按 2 MB 假定的 `--flash_size` 并进 S3 的 16 MB 分区方案 | 0.5 |
| 1.3 | SDIO 链路层 | **代码落地**（commit `2464bb3`）。S3 侧 `protocol/c5link_core.c` 状态机 + `src/C5Link.cpp` SDMMC host。PC 侧 12 个用例（握手/版本不匹配/探测超时/退避/坏帧/判定门控/重启重协商）全 PASS。n16r8 flash **1,819,781 B (57.8%)** / RAM **133,856 B (40.8%)**，napt **1,741,025 B (55.3%)** / **123,052 B (37.6%)**。| 1.2 |
| 1.4 | 数据面（IP over SDIO） | **代码落地，待实物。** `protocol/proto_data.{h,c}`（分片/重组，15 个 PC 用例）+ `C5Netif`（lwIP netif）。C5 侧 `esp_wifi_internal_reg_rxcb` 接收 + `PROTO_MSG_DATA` 双向转发。验收仍未达成：从 S3 `ping` 通 C5、`iperf`/对拉并记录吞吐与延迟（**实测**），以及 "HELLO 交换 + 双向 1 Hz 心跳 30 min 无丢帧"。n16r8 flash **1,843,121 B (58.6%)** / RAM **147,768 B (45.1%)**，napt **1,762,597 B (56.0%)** / **136,964 B (41.8%)**。**2026-12-06 再测（时钟阶梯 + 总线探针）**：把 40 MHz 一次尝试改成阶梯 400 kHz → 1M → 4M → 10M → 20M → 40M，第一级跑 1-bit 并打开主机内部上拉（杜邦线没有外部电阻，CMD/DAT 必须有人拉住），返回码改用 `esp_err_to_name()` 打印（裸 `3` 是误打，`0x107` 才是 TIMEOUT）。新增 `GET /api/c5/probe?mode=high|low|float|pulse`：用上下拉读数判总线 + 单级 1-bit init，结论文字直接说清“哪几根能确定通”。**结论**：`down=000001`（C5 运行）说 D3 这根通、C5 在跑——SD 模式下从机会把 D3 拉高来声明自己用 SD 而不是 SPI；CMD/D0–D2 读低**不能**说明没接（这几根的上拉在主机侧），CLK 是纯输入探不到。但 400 kHz/1-bit 仍然 `ESP_ERR_TIMEOUT`，所以问题在 CMD/CLK/D0 三根线的接法或时序，不在速度。**自动探测已默认关闭**（`kAutoProbe = false`）：实测每一轮阶梯都会让 core 0 的 IDLE0 饿死 5 s 触发 task watchdog 重启（串口 `task_wdt ... IDLE0 (CPU 0) ... CPU 0: net`），一块自检都不能自检的板子不该自己重启；要看链路就显式调 `/api/c5/probe`。S3 侧引脚 14/15/2/4/12/13 ↔ C5 侧 9/10/8/7/14/13，只有 D3 同号，逐根核对时按这张表。 | 1.3 |
| 1.5 | 双独立射频验证 | 同时：S3 AP 服务本机网页 + S3 STA 连 2.4 GHz + C5 STA 连 5 GHz，三条路径互不干扰；记录 RSSI/信道/丢包 | 1.4 |
| 1.6 | 网络抽象 `UpstreamRouter` | 按域名/端口选择出口；C5 掉线自动回落 S3 STA 并在 60 s 内恢复 | 1.5 |
| 1.7 | C5 复位与自愈 | GPIO42 硬件复位后链路在 5 s 内回到 READY；连续 20 次复位无卡死 | 1.3 |
| 1.8 | 性能基准 | SDIO 4-bit 多个时钟档位下的吞吐/延迟表（真实数字） | 1.4 |

**退出条件**：设备在"AP 服务 + 2.4 GHz STA + 5 GHz STA 经 C5"三路并发下稳定运行 1 小时，`/api/monitor` 能看到 C5 链路统计。

**1.3 / 1.4 的边界（必须写清楚，否则下一个人会把"编译通过 + PC 单测通过"读成"链路通了"）**：

已做的是**代码**。策略在 `protocol/c5link_core.c`（纯 C，152 + 343 行，无 Arduino、无 IDF），传输在 `src/C5Link.cpp`（360 行，SDMMC host 4-bit @ 40 MHz、ESSL SDIO、GPIO42 20 ms 复位脉冲、`poll()` 先排空接收队列再推进状态机）。时序契约（500 ms 心跳 / 1500 ms 判降级 / 2000 ms 探测与降级超时 / 1000 ms 起退避、翻倍至 60000 ms）定义在 `protocol/c5link_core.h`，没有第二份拷贝。PC 侧 `tests/host/c5link_core_test.cpp` 用假时钟与假传输跑 12 个用例。

1.4 的数据面同样是代码：`protocol/proto_data.{h,c}` 分片/重组（15 个用例，含 14→1518 全扫逐字节比对），`src/C5Netif.cpp` 挂 lwIP netif，C5 侧 `esp_wifi_internal_reg_rxcb` 接收 + `PROTO_MSG_DATA` 双向转发。`tests\host\run_tests.bat` 五套全绿。

**没有**做、也不能写进任何"已验证"栏的，全部需要实物：

- 与一颗**真正运行**的 C5 完成 HELLO 交换——至今没有任何硬件被接上这块 S3。上面 17 个用例证明的是状态机与分片器对"假 C5"的行为，不是 SDIO 电气层的行为。
- 1.4 的验收（S3 `ping` 通 C5、`iperf` 吞吐与延迟）一次都没跑过；`essl_sdio_init_dev()` 在真实总线上能否成功未知。
- 1.5 的三射频 1 小时长跑；1.6 的 C5 掉线回落；1.7 的 GPIO42 连续 20 次复位；1.8 的时钟档位扫描。这四项都依赖 1.4 实物验证先通过。
- 因此 1.5–1.8 一个都没开始，阶段退出条件也未评估。

唯一可以当作"实测"读的数字是两套 env 的 flash/RAM 占用，以及主机侧测试的通过套数；其余一律是代码审阅结论。

---

## Phase 2 — 系统服务重构  `[~]`

五项落地（2.1 / 2.3 / 2.4 / 2.5 / 2.6），2.2 只做了 keep-alive 与延迟统计。2.6 的用户/审计页面与独立工作区仍缺。
凡是「代码层完成、等实物验证」的条目都标 `[~]`，不标 `[x]`——`[x]` 留给有实测数字的。

| # | 任务 | 状态 | 验收标准与证据 |
|---|---|---|---|
| 2.1 | `StorageService`（LittleFS） | `[~]` | **新分区表可烧 ✅**（`partitions_ota.csv` 16 MB，nvs/phy_init/otadata 保持历史偏移；app0/app1 各 4 MiB，LittleFS 7 MiB，coredump 384 KB，余 512 KB）；**原子写/配额/GC 通过断电注入测试 ✅**（`storage_core` 24 例：`.tmp`+rename 原子替换、写一半断掉后 `scan_end` 回退到最后一条完整记录、环形日志超 512 KB 丢最旧、CRC 错拒读、40 条记录经 64 B 缓冲断续读完全对上）；**页面落盘 ✅（真板验证：重启后三页全部恢复，见 `f04dfaf`）**（`2a8d71f`：agent 发布的页面以 `page.<name>` 写进同一个 `storage_core`，重启后由 `PageStore::restore()` 读回 PSRAM 槽位；放不下的页面留在 flash 并记日志，不删；`/api/status.pages` 可看到 `persistent`）；**工作区落盘 ❌**——属 Phase 3 `WorkspaceManager`；**Skills 落盘 ❌**——仓库里目前没有任何 Skill 子系统，不存在“改成落盘”这件事 |
| 2.2 | `HttpServer` 重写 | `[~]` | **keep-alive ✅ 真板实测复用**（`6ae0946`：单 socket 最多 16 个请求，复用空闲 200 ms、首请求 1200 ms；一条连接连发两次 `GET /api/status` 后 `/api/status.http` 从 `conns 10 / requests 10 / reused 0` 变成 `conns 10 / requests 11 / reused 1`，也就是说刷新页面不再重新握手；之前的 `reused 0` 是 curl 每次开新连接造成的）；三种情况强制 close——客户端要求、body 超出 1536 B 请求缓冲、处理器接管了 socket）；**延迟 P95 有数 ✅**（`http_stats_core` 64 样本环形 + 最近秩百分位，`/api/status.http` 与配置页可见）；**路由注册式 ❌**、**并发连接数可配 ❌**——`src/HttpPortal.cpp` 与 `src/PortalRoutes.cpp` 仍是 if 链，改它要动全部路由且没有实物无法验证，故意后推，用新拿到的 P95 作为改前改后的判据 |
| 2.3 | `TaskScheduler` | `[~]` | **队列/优先级/超时/退避 ✅**（`c7a8489`：`sched_core` 19 例 160 断言——同 id 幂等占位、FIFO 且同毫秒由票据号定序、`SCHED_MAX_TASKS` 上限、90 s 预算超时释放槽位、超时按 2/4/8…60 s 退避、`millis()` 回绕安全）；**内存不足时拒绝而非堆积 ✅**（准入看 `ESP.getMaxAllocHeap()`，等不到就排队而不是开 12 KB 栈去赌）；**单用户配额 ❌**——调度器里没有用户维度，配额属于 2.6 |
| 2.4 | `EventBus` | `[x]` | 定长订阅表（6 槽）+ 24 条编码事件环形；跨任务发布有界不丢：87 条断言覆盖环形溢出计数、慢订阅者被告知落后（`restart` 而非重放）、sink 拒收后不重复不丢失；`/api/events`（SSE + `Last-Event-ID` 续传）；四个发布点（链路/聊天/AI 调度/存储）；三个页面的 `setInterval` 全部退役，只留「事件到达后重新取一次快照」 |
| 2.5 | `SystemMonitor` | `[~]` | **对齐 GOAL §20 的 27 项 ✅**（`ec925ac`：1 Hz 采样、60 样本环形 3,616 B，编译期断言 ≤ 4 KiB；`/monitor` 页按处理器/内存/存储/SDIO/网络/模型/系统分组，八项带火花线）；**三项如实显示「不可用」**——S3 core0/core1 与 C5 CPU 需要 FreeRTOS 运行时统计，本 SDK 未编译该选项且 `libfreertos.a` 里没有 `uxTaskGetSystemState`（用 nm 查证，不是推测）；**1 Hz 采样 24 h 内存增长 < 4 KB ❌ 未实测**——结构上不可能增长（定长环形，插入只覆盖槽位），但 24 h 长跑要实物 |
| 2.6 | 用户/权限/配额 | `[~]` | **Token 鉴权 ✅**（`8c2ca03`：`auth_core` 4 账号 / 6 会话 / 十二小时滑动过期 / 5 次失败锁 60 s；SHA-256 写在文件里以便三个工具链用同一个已知答案钉住；比较是常量时间的；不存在的账号和错密码回答一模一样）；**角色隔离 ✅**（关卡在 `HttpPortal::serveOne` 的最前面，不在 `route()` 里——OTA/图片/云存档直接读 socket；`/accounts` 已归入管理员清单）；**API Key 不出现在响应与日志中 ✅**（grep 证明：全仓只有三处读密钥，全部用于构造出站 `Authorization` 头；响应里只有 `AiKey::masked()`）；**用户管理页与审计页 ✅**（`3675391`：`/accounts` 列账号/角色/今日token/并发，能建号、改密、删号，审计最近 24 条；值全走 `textContent`，当前用户名进 JS 字面量前在 C++ 侧转义）；**独立工作区/文件空间 ❌**——属 Phase 3 `WorkspaceManager` |

---

## Phase 3 — AI 与 Agent 升级  `[~]`

| # | 任务 | 验收标准 |
|---|---|---|
| 3.1 `[~]` | `ProviderEngine` | 错误分类与退避 **✅**（`8930ade`：11 类错误、`Retry-After`、四次上限且受本次运行总超时约束，194 checks）；用途→模型映射 **✅ 策略层**（`provider_model_for`，还没有调用方）；OpenAI 兼容 + DeepSeek **✅ 沿用现有两provider**；自定义 base URL **✅**（`provider_parse_url` 拆 scheme/host/port/path，NVS 字段 `base_cc`/`base_ds`，`POST /api/ai/base` 写入前校验、空串恢复内置，设置页有输入框与「恢复内置」；存 `http://` 时客户端自动换成明文 `WiFiClient`）；连通性测试 **✅**（`POST /api/ai/ping` 对 DNS→TCP→TLS 三段分别计时，板子上实测 `api.deepseek.com` DNS 16 ms / 连接 143 ms / TLS 完成；域名解析不了时 6.5 s 后给出中文原因） |
| 3.2 `[x]` | 多会话 + 持久化 | **会话 CRUD/改名/归档/搜索/分支 ✅**（`51d7afa`：`session_core` 133 checks + `SessionStore` 每账号一份 LittleFS 索引；`/api/sessions` GET/POST/PUT/DELETE、`/api/sessions/turns`；`/ai` 页面有会话抽屉）；**重启后完整恢复（含分支树）✅ 实测**（RTS 复位后会话与两轮内容完整，分叉会话的 `parent`/`branch_at` 原样恢复；搜索 `q=内存` 命中 2 条）；**页面不再上传 history ✅**（请求只带 `session`，history 由板子从转录副本重建） |
| 3.3 `[x]` | SSE v2 | **`Last-Event-ID` 断线续传 ✅ 实测**（`tools/sse_resume_test.py` 对真板四次全过：连着时发布的事件即时到达；断开期间的两条重连后按 `51,52` 补齐，不重复不丢；从最新 id 续传只给新的一条；id 已被环形缓冲覆盖时先发 `event: restart` 再补现存事件，25 帧里第 1 帧就是 restart）。**顺带修掉两个让流从来没真正工作过的缺陷**：`ChunkedWriter` 把响应头也按 chunk 分帧，线上第一行是 `b7\r\nHTTP/1.1 200 OK`，任何客户端都无法解析（Phase 2.3 起 EventSource 一直是死的，假 DOM 测不出来）；以及 keep-alive 心跳要等满 15 s 才发现对端没了，一个休眠的手机占住 16 个 lwIP socket 中的一个，现在按 1 s 切片轮询，死连接约 1 s 回收 |
| 3.4 `[~]` | `AgentHarness` | **工具权限 ✅**（`a19798f`：`harness_core` 把 13 个工具做成 16 位掩码，按角色算出来在 `AgentTools::run()` 派发之前检查，破坏性工具 `page_remove`/`page_upload`/`log_clear` 只有管理员有；同一句请求实测 bob 得到 `{"error":"tool not permitted for this account"}`、admin 得到 `{"ok":true}`）；**检查点恢复 ✅ 实测**（每账号一个 `chk0..chk3`，写一步存一步；跑完后重启仍是 `done`，跑到第 2 步按复位后重启读到 `interrupted step 2 tool web_search`）；**会话级上下文 ✅**（3.2 已把 history 挪到板子，页面不再回传）；**暂停/取消传播到子 Agent ❌**——目前只有一个 Agent，没有子 Agent 可传播，等 3.5 之后的分解再做 |
| 3.5 `[~]` | Context Engine | **预算内压缩 ✅**（`context_core` 先压工具结果、再丢最早的消息、永远不丢 system/pinned，切分按 UTF-8 字符边界；`AgentLoop` 在拼 `messages` 前按 `AI_AGENT_CONTEXT_BUDGET`=96 KB 截断，超限写 `[省略 N 字节]` 标记而不是报错）；**工具结果引用化 ✅ 的一半**（`fetch_url` 现在走 DeepSeek Fetch 接口拿 Markdown 正文，一页 1.5 MB HTML → 3 KB 正文，不再把 16 KB 垃圾塞进上下文）；**摘要 ❌**（没有第二遍摘要调用——用 `fetch_url` 的 `max_chars` 换成本更低）；**压缩在真板上还没触发过**——两次实测上下文 5 KB / 10 KB，离 96 KB 很远，等长任务再说 |
| 3.6 `[~]` | 调度器接入 | **并发由内存准入决定 ✅**（`sched_core` 用 `ESP.getMaxAllocHeap()` 做准入，不看固定并发数；`AI_MAX_RUNS` 只是上限而不是策略）——但**同一账号的并发闸门靠的是 `auth_acquire_run`，与内存无关**，两者是两件事，别混读；**单用户配额 ✅**（`beginRun` 同时看 token 与费用，额度用完回 429 `今日额度已用完`；`chargeRun` 按输出字符/3 记 token）；**费用预算 ✅**（`auth_spend_cost` + `provider_cost_milli`，默认 ¥0.50/天，按 2000/8000 每百万 token 进位取整；实测把上限改成 ¥0.001 后连续两次被拒 `今日费用预算已用完`，改回 ¥0.5 立刻恢复）；**同一账号第二个并发请求被拒 ✅ 实测 429 `该账号已有任务在跑`**；**❌ 不是真账单**：两家都不回 `usage`，token 是从字符数估的，数字只能当预算闸门；**❌ 没有随用量自动降级**，只有硬拒 |
| 3.7 `[~]` | Skills | **静态编译 + 运行时配置 ✅**（7 条正文编译进固件，开关存在 LittleFS 的 `skills` 值里）——GOAL §12 的"在线创建/编辑"没做：板上没有解释器，改正文只能重新烧写，这一点写在交付说明里而不是假装支持；**按任务加载 ✅ 实测**（系统提示只带"可用技能（需要时用 skill_load）"加命中的名字与一句摘要，正文由 `skill_load` 现取；实测一次 agent 运行第一轮 reasoning 直接引用索引、随后两次 `skill_load`、再 `page_write` 491 B 页面并用 `page_list` 确认）；**启用/禁用生效 ✅ 实测**（关掉 `web-development` 后同一问题只列出 `page-publish`；硬复位后 `GET /api/skills` 仍是关闭态）；**判分只看关键词**（ASCII 大小写折叠，优先级只在已命中时加分，取前 3 条，超出 512 字节从尾部裁），没有向量检索——换来的是几百次比较就能决定，且不会因为检索失败挡住一次运行；**❌ 没有 Agent 级/工作区级技能**：目前只有一个全局掩码，多租户细化等 Phase 5 的 WorkspaceManager |

---

## Phase 4 — Intelligent UI  `[ ]`

| # | 任务 | 验收标准 |
|---|---|---|
| 4.1 `[~]` | schema v1 + 校验器 | **服务端校验器有单测 ✅**（`protocol/ui_core.c`，176 条断言：25 个组件的名字折叠、节点键白名单、props 值类型、深度/节点/字符串/子节点/字节六道上限、`when` 表达式语法、16 个拒绝码各有一条用例）；**超限降级为 Markdown ✅**（`ui_to_markdown` 走同一棵树的宽松检查，实测拒绝 `barchart` 后给出的兜底里带着组件名与 props：`- 未支持的组件 barchart:x=a`）；**`ui_render` 工具 ✅ 上板实测**（合法文档回 `{"ok":true,"schema":1,"nodes":4,"depth":2,"bytes":244}`，模型随即把它放进 ```ui 代码块；非法文档回 `{"ok":false,"error":"component","message":"不认识的组件：barchart",…}` 并直接改用兜底 Markdown 作答，两轮各 11.5 s / 11.3 s）；**❌ 还没有渲染器**（4.2）：本阶段只保证"服务端说合法"，页面上仍是代码块 |
| 4.2 `[~]` | 渲染器 | **25 个白名单组件全部可渲染 ✅**（`src/UiRuntime.cpp` 里的 `window.UIRender`，经 `/ui.js` 发给浏览器；`tools/ui_render_test.js` 用假 DOM 逐个渲染出 `.uir` 面板，102 条断言：卡片/行/列/网格/标签页/折叠/时间线/表单/表格/指标/进度/徽章/图表位，以及 8 个输入类组件的 `uir-change`、`uir-action`、`uir-submit` 事件）；**深度/节点上限两端都生效 ✅**（服务端 `protocol/ui_core.c` 128 节点 6 层，浏览器端同样再挡一次并回中文原因：`节点超过 128 个`、`层级超过 6 层`、`这张页面不认识 schema v2`）；**模型文本永不进 innerHTML ✅**（假 DOM 里 `<img src=x onerror=…>` 只产生一个文本节点，没有元素）；**渲染失败退回代码块 ✅**（`md()` 里 `fromText` 返回原因，页面画 `<pre><code>` 并加一行 `UI 没能渲染：…`）；**/ui.js 上板实测 ✅**（19,532 B，`application/javascript; charset=utf-8`，`ETag "27ba39a4"`，`Cache-Control: public, max-age=2592000`，带 `If-None-Match` 复问回 304 且 0 字节；`/ai` 与 `/agent` 各引用 1 次，两页脚本 `node --check` 都过）；**❌ 未在真实浏览器里看过**（只有假 DOM 与线上字节，没跑过一台真机的截图）；**❌ `when` 条件渲染还没接**（属于 4.3） |
| 4.3 `[~]` | 受限表达式 | **自有 AST，无 eval/Function ✅**（`UiRuntime` 里先 `exprLex` 分词、再 `exprParse` 建树、最后 `exprWalk` 求值：没有 `eval`、没有 `Function`、没有任何按名字算出来的属性访问；标识符只认 `state.<名字>[.<字段>]`，且用 `hasOwnProperty` 读，继承来的属性读不到）；**恶意样例被拒 ✅**（假 DOM 里 22 条拒绝用例：`alert(1)`、`state.a.replace(…)`、`state.__proto__.x`、`state.constructor.x`、`(function(){})()`、`window.location`、`document.cookie`、`state.a[0]`、模板字符串、`;` 分隔、赋值、`1+1`、超长/超深表达式；`__proto__/constructor/prototype/hasOwnProperty/toString/valueOf` 这类名字按名拒绝，不靠"读不到所以无害"）；**`when` 条件渲染接上了 ✅**（编译在 `annotate()` 预扫里做，语法错=整份文档被拒并退回代码块；真值在 `build()` 里按当次 state 判，假就整节点不建，折叠面板不会多出一个空壳）；**两端文法对齐 ✅**（板子的 `ui_expr_ok` 同步拒绝这些保留名，并把 `&&`/`\|\|` 的join 上限压到 7 条——客户端每 join 递归一层、八层封顶，第八条会被客户端拒；不对齐就是"板子说合法、页面只能退回代码块"）；**页面开始喂 state 了 ✅**（4.4）：`mount(doc, box, state)` 会把 `localStorage` 里存的状态交进去，`when` 因此按真实状态判；直接调 `fromText(text, box)` 仍是不生效的那种（宁可不隐藏，也不让一份文档莫名其妙变空），显式传 `{}` 才是"条件已判定" |
| 4.4 `[~]` | 状态与事件 | **绑定写进文档、值来自状态 ✅**（props 里唯一的对象形状是 `{"bind":"名字"}`，`protocol/ui_core.c` 在服务端就只认这一个键：`props 里的对象只能是 {"bind":"状态名"}`、`bind 的状态名不合法（小写字母开头，只能有 a-z0-9_）`、`bind 对象只能有一个键`，Markdown 回退里印成 `value=(绑定 volume)` 而不是一段 JSON——回退是用户最后真会读到的东西）；**交互组件把值写回状态 ✅**（`UiRuntime` 里 slider/select/checkbox/radiogroup/segmented/datepicker/text 在派发 `uir-change` 之前先 `writeBind`；`mount()` 返回一个 `ctl`，`ctl.get/set/paint/unmount`，`set` 会先按 `BIND_NAME` 校验名字再重绘；重绘保留焦点：`markFocus` 记 `data-uir-key`，`ctl.paint()` 之后 `findByKey` 找回同一个输入框，正在打字的内容不会丢）；**事件真的回到 Agent ✅**（两个聊天页都把 `uir-action` 变成一条用户消息发出去，`uir-submit` 变成 动作名+状态快照；真机一轮：`ui_render` 收到 `"value": {"bind": "level"}` 的文档，答 `{"ok":true,"schema":1,"nodes":4,"depth":2,"bytes":327}`，模型第二步把同一份 JSON 放进 ```ui 代码块，12.8 s；`/ui.js` 上板 33,676 B、`ETag "645b8d4a"`，`mount`/`resolveBinds`/`writeBind`/`onSet` 都在；`/ai` 33,606 B、`/agent` 17,314 B 都引了 `mountUi`）；**历史重开能恢复交互状态 ✅**（`localStorage` 键 `uir:<会话 id>:<文档 hash>`，`ctl.onSet` 是运行时唯一一个持久化钩子，页面自己决定存哪；重开历史时按 hash 取回，同一段对话里两份同文文档互不覆盖）；**假 DOM 21 条新断言 ✅**（`tools/ui_render_test.js` 180 → 192：绑定取值、`when` 随状态变、`ctl.set` 重绘后控件显示新值、拖动绑定控件写进 state 且事件只发一次、`ctl.set('Bad Name',1)` 被拒、重绘不丢无关输入框里的字、坏 `when` 让 `mount` 报 `ctl.error` 且什么都不画）；**❌ 没在真实浏览器里点过**（假 DOM 与线上字节，没有真机截图）；**❌ 事件只到聊天页**（Agent 页和 AI 页各自实现了一份 `mountUi`，没有共享的页面级库）；**❌ 状态没有服务端副本**（只在浏览器 `localStorage`，换设备或清缓存就回到默认值） |
| 4.5 `[~]` | 图表/数学 | **Canvas 增量重绘 ✅**（曲线画在离屏位图上，来一个点就把它整体左移一列、只补画最后一段，`chartPush` 的代价与窗口大小无关；只有"图片形状变了"才整幅重画——尺寸、范围、类型变了，或者来的是替换不是追加。整幅重画次数直接暴露成 `ctl.chart().size().draws`，假 DOM 用它断言：追加一个范围内的点时 `draws` 不变、只多一次 `clip`、把位图平移两次贴上来；追加一个范围外的点时 `draws` 才 +1）；**2000 点在真实引擎里远快于 30 FPS ✅**（`tools/fps_bench.py` 把板子实际发出的 `ui.js` 抽出来，在 headless Chrome（`--disable-gpu`、360×260 CSS px、dpr=1）里画 2000 点：首帧 7.9 ms，增量追加一次端到端 p95 0.2 ms（含整块 `getImageData` 读回强制栅格化），强制整幅重画 p95 0.4 ms，60 FPS 的预算是 16.7 ms）；**❌ 目标设备上没测**（这是本机桌面版 Chrome 的软件栅格，手机浏览器没跑过，也没有真机截图）；**数学组件 ✅**（`math` 组件认一套 LaTeX 子集：`\frac`起两层分数、`\sqrt`加根号横线、`^`/`_` 变 `<sup>`/`<sub>`、希腊字母与运算符查表、未知命令原样印成 `\foo` 而不是丢掉——丢掉会让一条略有笔误的公式悄悄变成另一条公式；公式永远走文本节点，假 DOM 里 `<img src=x onerror=alert(1)>` 造不出任何元素）；**服务端也认这两种组件 ✅**（`protocol/ui_core.c` 的组件表 25 → 27，`chart` 归数据类、`math` 归文本类；`series`/`labels` 两个 prop 单独放到 `UI_SERIES_MAX` 8192 字节，因为一条曲线整串装在一个 prop 里，512 字节只够四个数；Markdown 回退给出可读的摘要：`- chart: line · 8 点 · 范围 82 - 99`，公式印成行内代码）；**上板实测 ✅**（`ui_render` 校验一份含 `chart`+`math`+`text` 的文档答 `{"ok":true,"schema":1,"nodes":4,"depth":2,"bytes":327}`；`/ui.js` 49,753 B，`chartEl`/`chartPush`/`mathEl`/`CHART_POINTS` 都在；`tools/check_ui45.py` 把板子发出来的这份 `ui.js` 交给 headless Chrome，用同一份文档画出 8 点曲线、一个分数和一个指标，报 `UI45 OK`） | 

---

## Phase 5 — Artifacts 与 App Studio  `[~]`

`workspace_*` / `file_*` / snapshot / rollback / publish 工具族；iframe 沙箱（无同源、无 Key、无系统接口）；文件树 + 编辑器 + 实时预览 + 版本管理；配额与隔离测试。

| 步骤 | 内容 | 状态 | 依赖 |
| --- | --- | --- | --- |
| 5.1 `[~]` | 工作区纯逻辑（项目/文件/版本/发布指针） | **`protocol/workspace_core.{h,c}` 落地 ✅**：4 个项目 × 24 个文件 × 6 个版本，全部固定数组——一块跑一周的板子不该在发布应用时问堆要内存；**Patch 用"把这段原文换成那段"而不是 diff ✅**（模型写的 diff 差一行就整段错位，而替换只有两种失败：找不到、找到不止一处，两种都能说清楚。命中多处一律拒绝——悄悄改第一处看起来像成功，实际改错了地方）；**同一内容不算改动 ✅**（`ws_file_put` 比对字节和 hash，相同则 `changed=false` 且不动 `mtime`/`updated`，否则每次"重写一样的文件"都会刷新版本时间，历史就失去意义）；**版本记形状不记内容 ✅**（`files` + `bytes` + 标签 + 时间；正文另存，否则一份 20 KB 的应用配 6 个版本就是 120 KB）；**线上那份不会被顶掉 ✅**（版本表满时只淘汰最早的一份**未发布**版本，全被发布指针挡着就返回 `WS_ERR_FULL`——把线上应用悄悄下线，比拒绝一次保存糟糕得多）；**索引可回放且能识别半截写入 ✅**（`ws1|<行数>` + 每行一个记录，标题/标签放在行尾所以里面带 `|` 也不会切错字段；行数对不上就整份拒绝并清空，主机侧用例把"掉一整行"和"切在行中间"两种都覆盖了）；**主机侧 224 条断言全 PASS ✅**（新增第 17 套 `tests/host/workspace_core_test.cpp`，`run_tests.bat ws`）；**❌ 还没落盘**（`WorkspaceStore` 未写，文件正文怎么分块进 `storage_core` 的 48 字节名/64 KB 值是 5.2 的事） | — |
| 5.2 `[~]` | 落盘适配 `WorkspaceStore` | **索引一个值 ✅**（`wsp`，就是 5.1 那份可回放的纯文本；读不回来只记日志并从空工作区开始，不阻止开机）；**正文按内容寻址 ✅**（`wsb<8 hex>`：同一份内容只占一份地方，名字 11 字节离 48 字节上限很远，版本只记形状所以"回滚"不必复制正文）；**一个文件一条值，不分块 ✅**（单文件上限 48 KB < `STORAGE_VALUE_MAX` 64 KB，于是不存在"多条值写到一半断电"这种最难解释的坏状态）；**先写正文再写索引 ✅**（正文没有索引引用只是垃圾，索引指向不存在的正文就是一个打不开的应用）；**删文件/删项目时回收正文 ✅**（删之前先问全表还有没有别的文件用同一个 hash）；**同一内容不写盘 ✅**（hash 和大小都一样就直接返回 `changed=false`，连 `mtime` 都不动）；**❌ 还没有出口**（没有 HTTP 路由、没有 Agent 工具、没有 `/a/` 预览，文件正文现在只能由代码写进去；`patchFile` 走的是自己的读-改-写，`ws_patch_apply` 不承诺就地改所以另开了一块缓冲） | 5.1 |
| 5.3 | 工具族与 `/a/` 预览 | **代码落地**（commit 见下）。`workspace_list/create/remove`、`file_list/read/write/patch`、`app_publish` 八工具进 Agent，`/api/workspace*` 走管理接口（普通账号 403），`/a/<project>/<path>` 匿名可开、按 `ws_content_type()` 发 MIME，未知扩展名一律 `application/octet-stream`。**实测**：一句话任务 33.4 s 走完 create→write→list→publish，`/a/counter/` 匿名 200 / 2233 B `text/html; charset=utf-8`，缺文件 404。修掉四个只有真板子才看得见的问题：`jsonField()` 不解 `\uXXXX`（标题存成了 `u6f14`）、`snapshot` 从不生成版本号（永远 400）、`publish` 省掉版本号会静默下线、`/a/` 曾经被登录门挡住。❌ 发布不冻结内容：版本只记文件清单和字节数，改完文件 `/a/` 立刻变，所以要 5.4 的版本清单 | 5.2 |
| 5.4 | App Studio 页面与沙箱隔离 | **发布冻结内容，回滚可用**（commit 见下）。版本清单 `wsm<项目>-<版本>` 在 `snapshot` 时写盘（路径|哈希|字节），`/a/` 只认清单里的正文：发布 v1 → 把文件改成 v2 → 链接还是 v1；发布 v2 → 换 v2；`app_publish {"version":"v1"}` 即回滚。**实测**：`/a/freeze/` 四步都验过（草稿 200 / 发布后 v1 / 改完仍 v1 / 回滚回来 v1），Agent 一句话 15.1 s 完成回滚。修掉三个只有真机才看得见的问题：清单名跨项目撞车（版本号只在项目内唯一）、换正文时把旧 blob 回收掉（发布出去的内容被删）、`/a/` 的 404 不说原因。**App Studio 页面落地**：`/studio` 管理员页（项目选择/新建/删除、文件列表、编辑器、实时预览 iframe、版本面板、一句话快照与发布），`/a/?draft=1` 带登录才给工作副本。**实测**：页面 14401 B，假 DOM 27 项通过，`bob` 访问 `/studio`、`/api/workspace` 全 403，而 `/a/freeze/` 匿名 200；草稿预览读到 `<h1>v2 改过</h1>`，匿名读到的还是 `<h1>v1 原文</h1>`。**沙箱真的隔开了 ✅**：`/a/` 和 `/p/` 的响应带 `Content-Security-Policy: sandbox allow-scripts allow-forms allow-popups allow-modals allow-downloads`，文档变成不透明源。**A/B 实测**（同一个探针应用，headless Chrome 渲染后读 DOM）：不加头时应用脚本读到 `LEAK 401 {"ok":false,"need_login":true,…}`——它确实能同源读到门户应答，带着访问者的 cookie 就会读到管理接口；加上头之后是 `BLOCKED TypeError | cookie threw SecurityError ; ls threw SecurityError`。❌ 没有按配额的应用数据存储（应用现在只能自己带数据）、❌ 页面没在真浏览器里**点**过（只渲染过） | 5.3 |
| 5.5 `[~]` | 应用数据存储（按应用配额、token 认证） | **按应用命名空间 + 令牌 ✅**（`protocol/appdata_core.{h,c}` 是纯逻辑：键名 1–32 字节 `[a-z0-9_.-]`、令牌 16 位十六进制、单键 8 KB / 单应用 32 KB / 24 个键）；令牌存 `wst<项目>`，`/a/` 出货时替换页面里的 `__APP_TOKEN__`，别的应用拿不到；**唯一一个不要会话的接口 ✅**（`/api/appdata` 靠 `?app=&key=&token=` 认应用，`Access-Control-Allow-Origin: *` 只给这一个口子，预检 204）；**配额每次现算 ✅**（扫这个应用的记录，不存会漂的计数器）。**实测**（`tools/appdata_check.py`）：匿名 `PUT hits=7` → `{"ok":true,"key":"hits","bytes":1}`，`GET` 回 `value:"7"` 且带 `ACAO: *`；错令牌/无令牌/拿 counter 的令牌读 probe 全 `403`；`Bad Key` 与 9000 字节分别 `400`；headless Chrome 打开已发布的 `/a/counter/counter.html`，页面自己读到 `before=7 after=8`，PC 再读板上是 `value:"8"`——沙箱页真的能读写自己的数据。**❌** 没有事务和 `PATCH`（并发写后写的赢）；配额是按应用不是按访客；只在 headless Chrome 验过，手机上没验。 |

---

## Phase 6 — 云端与应用生态  `[~]`（6.1–6.6 板上落地，6.7 云后端已上线并在公网验证）

先**审计现有** `esp32.zuoqirun.top` 服务（GOAL §13.4 明令不得未经分析覆盖现有网页存储/固件/OTA 服务），再新增 SQLite 与同步：增量同步、冲突处理、离线队列、导出/删除、配额、备份。

2026-12-06 用户把这一阶段的范围明确成「`esp32.zuoqirun.top` 上的操作」，并给了服务器凭据与建站规范。于是 6.1–6.6 保持板上实现不动，另开 **6.7 云后端**（本仓库新增 `cloud/`，部署在服务器上）。审计结论见 [`docs/CLOUD-AUDIT.md`](docs/CLOUD-AUDIT.md)，契约见 [`docs/CLOUD-SYNC-PROTOCOL.md`](docs/CLOUD-SYNC-PROTOCOL.md)。

| 步骤 | 内容 | 状态 |
| --- | --- | --- |
| 6.1 `[~]` | 知识库 | **纯逻辑落地 ✅**：`protocol/kb_core.{h,c}`——16 篇 × 96 块 × 4 KB，中文按 UTF-8 字符二元组切词（`内存不足` → `内存/存不/不足`，按字节配对会切出 `E5 86` 这种垃圾），孤立单字走子串匹配，BM25（`k1=1.2`、`b=0.75`，log 里 `+1` 所以"每块都有"仍得分 > 0），固定容量 top-6 命中表；索引 `kb1|<行数>` 可回放，行数对不上整份拒绝。**落盘 ✅**：`KnowledgeStore` 按账号存索引 `kbi<账号>`，分块 `kbc<账号><文档 id><两位块号>`，先写分块再写索引、任何一块失败整篇回滚，删文档先删分块。**Agent 四工具 ✅**（`kb_add/kb_search/kb_list/kb_remove`，工具总数 23 → 27）+ `GET/PUT/DELETE /api/kb`（管理员）。**实测**：`q=内存不足 堆` 一条命中 `score 3.94 matched 4`、摘要落在原文命中处（629 ms）；不存在的词命中 0 条不编内容；真模型 37.3 s 走完 `kb_add → kb_search →` 回答里给出真实文档 id `kbe46fc407`，并如实说明第一次查询无命中。**顺手修掉的回归 ✅**：`gIndex[4]` 四份索引常驻把空闲堆从 93 KB 压到 68 KB，Agent 的 TLS 握手因此失败（`上游没有响应`+整板 180 s 不应答，无 panic），改成单槽索引后 **78,172 B**。**❌ 板上没有解析器**（PDF/DOCX/OCR 交浏览器或受信服务端，只收已经是文本的正文）；❌ 没有向量/embedding；❌ 检索是线性全扫（96 块 200–630 ms，再多要加倒排表） | — |
| 6.2 `[~]` | 数据同步（增量/冲突/离线队列） | **决定表 ✅**：`sync_decide()` 是唯一一条“该做什么”的规则，冲突的唯一定义是“上次同步之后两边都变了”（靠 `base_hash`，不是 mtime：这块板子上电后 `time()` 在 SNTP 之前返回开机秒数，5.4 踩过）；冲突不静默选边，远端那份留档为 `<key>@conflict-<base36 mtime>`；删除是一等动作，墓碑带时间戳；墓碑遇到“对面又改过”让位（`PULL`/`PUSH`），因为删掉别人的新改动是最坏的结果。离线队列退避 5/10/20/40/80 秒、上限 300 秒，第 6 次失败放弃并出队；配额单条 64 KB、总量 512 KB。**板上出口 ✅**：`GET /api/sync` 报状态、`GET /api/sync/export` 一次导出整个白名单（会话/页面/工作区/知识库/应用数据）、`POST /api/sync/import` 回放同一份包并给出 `applied/conflicts/queued/skipped`。**实测**：导出 8,730 字节、32 条记录，头部声称 6,207 字节 = 正文实际 6,207 字节、剩余 0（一次导出就是一次完整的真话）；匿名 `GET /api/sync` → 401；空包 → `包是空的`、非包 → `这份包没有正文分界`、长度不符 → `包里的正文长度和记录对不上` 且**一个字都没写**；同一份旧包连发两次，第一次 `conflicts:1`、第二次 `conflicts:0`（存档不会堆积）；删掉一篇文档后回放旧包：`applied:0, queued:1`，墓碑 `…|0|…|0|10` 原样保留（没有复活），把同一记录的 `lm` 推后两小时再回放：`applied:1`，正文 239 字节原样回来。`PASS sync_core (229 checks)`，宿主 20 套全绿。**❌ 没有云端**（写于 6.2 落地时）：`esp32.zuoqirun.top` 当时只有页面中继（`/api/pages`、`/api/search`、`/healthz`），没有账号/会话/工作区/同步端点——**这一条已由 6.7 补上云侧，板子侧客户端仍是 6.8**；❌ 同步表是全局的、只有管理员能碰，没有按账号分域；❌ 导出手动点一下，没有自动/定时；❌ Agent 没有同步工具（故意：导出是一次有后果的用户动作） | — |
| 6.3 `[~]` | 工作流 | **调度逻辑 ✅**：`protocol/workflow_core.{h,c}`——一个工作流 = 存下来的指令 + 一个触发时机，所以它会在没人看着的时候做事。触发只有三种：`manual`、`every`（5..1440 分钟）、`daily`（本地墙钟的某一分钟），因为 cron 解析器和任务图都超出这块板子的正当范围。`wf_next_after()` 的 DAILY 分支先把时间搬进本地时区再算（`local = now + tz; local - day + target`），在 UTC 里算会让 08:00 变成 CST 的 00:00；`wf_mark_run()` 成功时清零 `fails` 并按计划排下一次，失败时 `60 << min(fails-1, 6)` 封顶 3600 秒——失败要退避，但不能退到用户以为它停了。`wf_collect_answer()` 从 SSE 流里只取 `"t":"text"` 帧的 `"d"` 负载并解 `\uXXXX` 与代理对，因为一次运行的产出必须是一段能发表的正文（只有日志行的定时任务不值一跑）。索引里只存 `prompt_bytes` 不存正文：8 条 2 KB 的提示词就是 16 KB 静态 RAM，这块板子刚为同类问题付过代价（6.1 的 `gIndex[4]` 花了 11 KB，把 TLS 握手饿死）。**实测** `PASS workflow_core (157 checks)`，宿主 21 套全绿。**设备侧 ✅**：`src/WorkflowStore.cpp` 把索引放在 `wfstate`、提示词放在 `wfp<名字>`，`loop()` 里 `tick()` 每秒查一次（`AiClient::runBusy()` 或已有运行在跑时跳过），运行放在自己的 12 KB 任务里，并且**不直接调 `AgentLoop::run`，而是复用 `AgentServer::stream()`**——同一条 `/api/agent` 入口，顺带拿到 run 票、SSE 分帧和记账；产出用 `wf_collect_answer()` 从流里取正文，写成 `/p/wf-<名字>` 页面。`/api/workflows`（GET 列表、POST 建、PATCH 启停、DELETE 删、POST /run 立即跑）仅管理员；`/workflows` 管理页 + 导航入口，bob 访问 403。两个工具：`workflow_list`（只读，人人可用）、`workflow_create`（仅管理员，`HARNESS_TOOL_COUNT` 27 → 29）。**实测**：`daily-mem`（每天 08:00）手动触发后 `ok=True bytes=222`，`/p/wf-daily-mem` 200/657 B，正文是模型真的回答；失败记录如实写着原因（`上游没有响应（连接或读取超时）`）。**同时修掉的**：`writeAll()` 一次 11 KB 的写会挤爆 mbedtls/lwIP 缓冲并卡到 socket 超时——改成每次最多 1 KB，前后对比是`write 0/11390 n=0` → `stream done text=6`；`jsonField()` 只认带引号的字符串，导致 `{"at":480}` 被存成 0（新增 `jsonNumber()`）；`stampText()` 用 `localtime_r` 把已经是本地时间的 `time()` 又加了 8 小时；`create()` 一直没写 `prompt_bytes`。**❌ 没有云端端点**：`esp32.zuoqirun.top` 只有页面中继与搜索，工作流只在本机跑；**❌ `/p/` 在登录门后**，定时任务的产出页不公开；**❌ 没有按账号隔离**，`wfstate` 是全局一份。 | — |
| 6.4 `[~]` | 应用管理（配额/统计/错误日志） | **统计 ✅**：`protocol/appmgr_core.{h,c}`（4 个应用 × 8 条错误环）+ `AppManager` 适配层。统计每次打开页面重新走一遍工作区索引和 `appdata` 前缀，不存累加计数器——一个会漂移的计数器比走 24 个文件更危险；配额（24 文件 / 96 KB）是**提醒**不是保险箱，超了照样报真实大小并标 `overBudget`。错误只留在 RAM：一个每次重绘都抛错的应用会把 flash 填满自己的噪音，重启清空正是想要的。**记录点**：`/a/` 的两种 404（应用不在 / 文件不在）、`/api/appdata` 的令牌 403 与配额 400、以及沙箱页面用**应用自己的令牌**自报的 `POST /api/apps/error`（应用没有登录，唯一能证明的就是“我是这个应用”）。**页面** `/apps`：`appmgr_core` 88 项宿主检查；板上 `GET /api/apps` 列出 3 个应用的真实数字（`freeze` 1 文件/18 B/2 版本/已发布 `tpm4fka`、`counter` 6 版本/1 个数据键），`ghost-app-64` 的 404 让它自己在列表里出现并带 1 条记录，`freeze` 缺文件的 404 记在项目名下，沙箱页读到令牌（16 字节）后自报 → 200 且列表里出现 `页面报错 / 自报错：Uncaught TypeError`；bob 对 `/apps`、`/api/apps`、`/api/apps/errors` 全 403。❌ 错误只在这次开机内有效（没有落盘）；❌ 统计只按项目，不按账号（工作区本来就没有账号维度）；❌ 配额只在管理页显示，写入路径还没有按它拒绝 | — |
| 6.5 `[~]` | 数据备份与导出 | **导出与恢复都落地了，而且恢复真的换了内容**：`protocol/backup_core.{h,c}`（格式 `iflytek-backup/1`，头 `created/board/entries/bytes`，每条 `B|名字|字节数|FNV 哈希` + 原始正文 + 换行；读的时候长度先行 + 逐条校验，任何一条不对整体拒绝，不做“尽量恢复”）＋ `src/BackupStore.cpp`（白名单决定什么可搬：`page.`/`sess.`/`wsp`/`wsb`/`wsm`/`wst`/`wad`/`kbi`/`kbc`/`wfp`/`wfstate`，`syncstate` 明确不备份——那是“另一边现在有什么”的画像，恢复它会让下一次同步说谎；导出的两块缓冲轮换放 PSRAM，因为响应是在路由返回之后写出去的）＋ `/api/backup`（GET 状态、GET export 走 `out.raw` 不复制、PUT upload 分块累计、POST apply `?dry=1` 预演）＋ `/backup` 页面（导出下载、48 KB 分块上传带进度、先预演再确认恢复）。**实测**：`PASS backup_core (83 checks)`、`BACKUP DOM OK 27 checks`、宿主 23 套全绿；板上导出 47 项 10,293 B、`left=0`，恢复后读回 `<h1>v1-before-backup</h1>`；`bob` 对 `/backup`、`/api/backup`、`/api/backup/export` 全 403。**❌ 只有管理员能备份**（包里含所有人的会话与知识库，没有按账号切分）；**❌ 页面没在真实浏览器点过**（只有 fake DOM）；**❌ 没有“定时自动备份”**，也没有把包传到远端的通道（云端只有 `/api/pages`） | 6.6 一起收尾 |
| 6.6 `[~]` | SQLite 审计结论 | **结论：不引入，理由写在 [`docs/STORAGE-AUDIT.md`](docs/STORAGE-AUDIT.md)**。装得下不是理由（app 槽位剩 1,867,539 B、文件系统 7 MiB 用了 112 KB、PSRAM 空闲 8,288,087 B），用不上才是：板上全部持久数据 112 KB，分成 11 类按名字取值的对象，查询只有“按名字取一个值”、“列前缀再累加”、“在内存里对 ≤96 个分块算 BM25”三种，没有一处需要 join、跨对象事务或对成千上万行做范围扫描。换它要付出：同一片 flash 两个主人（LittleFS 有磨损均衡，SQLite 的 journal 在 NOR 上每次提交写两遍）、索引“一眼看得出写了一半”这个性质改由 500 KB 二进制承担、页缓存只能放 PSRAM、备份从“逐条读值+哈希”变成“复制一个可能正在被写的文件”。三条会推翻结论的前提已写进文档（文档/分块到几十万、出现跨存储事务、要把 SQL 当用户接口），真发生时落点是 C5 或云端，不是这颗 SoC | — |
| 6.7 `[~]` | 云后端（账号 / 设备令牌 / 同步 / 版本 / 备份 / 导出） | **已上线并在公网上验证 ✅**：本仓库新增 `cloud/`，一个只用标准库的 Python 服务（`schema.sql`+`db.py`+`authz.py`+`service.py`+`main.py`），systemd 跑在 `127.0.0.1:8094`，nginx 的 `^~ /api/v1/` 反代出去（**8093 被页面中继占着，最早写的 8093 会直接起不来**）。端点：`/api/v1/{healthz,login,whoami,quota,usage,devices,accounts,sync,sync/object,versions,versions/blob,backups,export}`。**三条设计决定都有审计依据**（[`docs/CLOUD-AUDIT.md`](docs/CLOUD-AUDIT.md)）：① 设备令牌而不是共享 key——页面中继那把 `X-Board-Key` 硬编码在 `app.py:19` 且被编译进每一份固件、无法轮换，不能当能写能删的凭据，所以这里按设备签发、只存 sha256、可单台吊销；② 只监听 loopback + nginx 反代——这台域名的 TLS 由 Tencent EdgeOne 终结、回源是明文 HTTP:80，在 vhost 上加 `listen 443` 或无条件 301 会直接掐断回源；③ 前缀 `/api/v1/` 不挤进 `/api/`——`^~ /api/` 的 `client_max_body_size` 只有 1m，且 `/api/pages`、`/api/search`、`/healthz`、`/p/<name>` 必须在服役中保持原样。**冲突语义与板上一致**（[`docs/CLOUD-SYNC-PROTOCOL.md`](docs/CLOUD-SYNC-PROTOCOL.md)）：`PUT ...&base=<版本>`，与云端当前版本不符即 409（默认交给调用方决定），`on_conflict=archive` 存成 `<key>@conflict-<base36 时间戳>`；同内容重复写回 `unchanged` 不烧版本；删除写墓碑，**墓碑 GET 回 200 + `X-Object-Deleted: 1` + 0 字节**（不是 404：板上“被删了”和“从来没有过”会导致相反的动作）；版本历史留最近 8 条；备份包原字节进出，服务器不解包不改包。**实测**：`python cloud/tests/test_service.py` → **25 项全 OK**（真起服务、真发 HTTP；登录字段/吊销/409/归档/墓碑/版本窗口/租户隔离/配额先拒后写/导出 tar.gz/gc）；公网 `tools/cloud_smoke.py` **24 项全 PASS**（`https://esp32.zuoqirun.top/api/v1/...` 全链路 EdgeOne→nginx→8094，含 PUT/GET 字节一致、过期 base 409、归档、tar.gz 导出），同时复验中继老接口未受影响（`/healthz` 200、`/api/pages` 仍 401、`/p/` 目录列表 200）；`gc --tombstone-days 0` 清掉 3 条测试墓碑，账号配额回 `0/2000`。运维走 `main.py` 子命令（服务器上**没有 sqlite3 命令行**，不能靠手敲 SQL）：建号、发令牌、吊销、`gc`（含墓碑按天清理）。**❌ 板子侧客户端还没写**（6.8）；❌ 没有速率限制（要按 `X-Forwarded-For`，因为 `$remote_addr` 是 EdgeOne 边缘）；❌ 备份不去重；❌ `/www/wwwlogs` 没配 logrotate | 6.8 |
| 6.8 `[~]` | 板子侧云客户端 | **已落地 ✅**：`src/CloudSync.cpp` 跑一轮同步——`GET /api/v1/sync` 拿清单、`cl_plan()` 摊成决定（内部就是那张唯一的 `sync_decide()` 表）、逐条 `GET`/`PUT`/`DELETE`，再把 `version` 记回本地；云端有、本地表里没有的对象单独补一轮（别的设备写的）。三条路由 `GET /api/cloud`（状态）、`POST /api/cloud/sync`、`POST /api/cloud/backup`，全部管理员限定、匿名 401。凭据用按设备签发的 `X-Device-Token`（`include/Secrets.h` 的 `SECRET_CLOUD_DEVICE_TOKEN`，服务器 `device-add` 签发，只存 sha256、可单台吊销），**不是**页面中继那把共享 `X-Board-Key`。**哈希与云端同一口径**：`sha256` 的 32 字节再走 FNV-1a 折成 32 位（`src/SyncStore.cpp hashOf()` ↔ `cl_parse_list()`），算法不一致会让成功的同步被下一轮读成"两边都改过"、变成永久冲突。**三个真缺陷都是上板才发现的**：① `rescan()` 缺失——刚写的对象还没进表，这一轮既推不上去也记不成"云端多了一条"；② 表容量 32 条装不下板上已有 47 个对象（两侧都提到 96，表与云端清单搬进 PSRAM，RAM 185,132 → 183,076 B）；③ `Cloud::request()` 头部里多了一个 `\r\n`，把头部提前结束，于是**所有带正文的请求**都被服务器读成"空正文"。**实测**（`tools/cloudsync_check.py`，六个场景全绿 `CLOUDSYNC OK`）：新文件 → `pushed:2`（正文 + 清单）且云上按内容寻址多一个 `wsb<8hex>`；改文件 → 旧正文在本地被回收、同步把墓碑报上去；云端改一条弃用的正文 → 板子 `pulled:1` 且本地记录的哈希 == `sha256` 折叠值、字节数一致（**墓碑让位给更新的远端修改**，不是删掉别人的新改动）；应用数据两边都改同一个键 → `conflicts` 加一、云端与本地内容**都保持原样**；本地删文件 → 云端变墓碑、墓碑 `GET` 回 200 + 0 字节；备份 → `backupId:8`、云端 `GET /api/v1/backups/8` 回的是 `iflytek-backup/1` 原字节。每次同步前 `rescan()` 要把全部对象重读一遍（约 5–6 秒，Phase 7.2 已知的 LittleFS 代价）。`PASS sync_core (301 checks)`、`PASS cloudlink_core (248 checks)`，宿主 24 套全绿。**❌ 冲突没有解决界面**（只记计数，谁也不覆盖，等人来定）；❌ 同步是手动点一下，没有定时；❌ 同步表是全局的（没有按账号分域，只有管理员能碰）；**✅ `/backup` 页有"推到云端"按钮**（2026-12-07 补上：点一下把同一份包 `POST /api/cloud/backup`，成功显示编号与字节数，失败显示服务器给的原因；`tools/backup_page_test.js` 27 → 35 项，上板实测 `{"ok":true,"bytes":9957,"backupId":9}`）；**✅ 存上去的包能取回来**：`GET /api/cloud/backups` 列出云端每一份的编号与字节数，`POST /api/cloud/restore?id=N[&dry=1]` 取回来落地。恢复和页面上传走同一条通道——整包先进 RAM、`bk_parse` 校验通过才开始写 flash，任何一条不对就整体拒绝；`apply()` 只写不删，所以备份之后新建的对象不会被清掉。**实测**（`tools/cloud_restore_check.py`，14 项）：云端 5 份（`id 9/8/7/6/5`，9,957 B … 9,082 B）、`dry=1` 回 `{added:0,overwritten:0,skipped:77,refused:0}`（板子和包里已经一致）、真恢复 200 且 `refused:0`、错编号回 502 + `云端没有这一份`、`id=0` 回 502 + `要带上 id`。**❌** 恢复没有页面入口（只有 API 与 curl）；恢复是"写回包里的那一份"，不做三方合并，也不删除多出来的对象 | — |

---

## Phase 7 — 全面优化  `[~]`

内存优化、网络性能、并发、72 h 长跑、碎片与泄漏、断电恢复、安全复查、全套文档。所有数字必须实测。

| # | 内容 | 状态 | 说明 |
| --- | --- | --- | --- |
| 7.0 | 功能回归 | ✅ | `tools/regress.py`（约 46 项，一次过扫公共面/认证/工作区/应用数据/知识库/同步/工作流/备份/应用管理/七个页面），顺手修掉 `jsonString` 把换行变空格的缺陷。提交 `8929d25` |
| 7.2 | 内存与读写路径 | ✅ | `/api/sync` 14.41 s → 0.22 s（状态页不再重扫）、`/api/status` 1.27 s → 0.06 s（用量 30 秒缓存）、每次读值 3 次文件系统调用 → 1 次、`/api/sync/export` 13.60 s → 7.63 s（扫描顺带把正文交给导出）。剩 `/api/backup/export` 8.8 s 与导出 7 s，天花板是"每个对象一次 open ≈ 140 ms" |
| 7.1 | 内存预算 | ✅ | [`docs/MEMORY-BUDGET.md`](docs/MEMORY-BUDGET.md)：静态 183,076 B 的五块大头（`gLog` 15,404、`gEvents` 15,360、`c5netif` 13,868、`gChat` 13,072、`ChatStore::replay` 13,056 = 静态的 42%）+ 运行时低水位归因表 + PSRAM 清单。**改动**：`dashboard()` 与 `logJson()` 原来各自持有一块 15,360 B 的事件快照（共 30,720 B），合成一块 → 静态 RAM 183,076 → **167,716 B（51.2%）**；实测空闲 75,228 → **90,576 B**、空闲低水位 57,488 → **71,412 B**、一轮云同步的低水位 19,244 → **35,120 B**。**硬规则**：一次 HTTPS 握手 ~38 KB 内部 RAM，所以 `CloudSync::run()` 加了两道闸（`free < 45000` 与 `AiClient::runBusy()` 都拒绝，宁可不动也不要在握手中途失败——失败会在表里留下"动过"的假记录，下一轮变冲突）。剩下没搬的：`gChat`/`replay`（热数据，跨总线不划算）、`CAPTURE_LOG_CAPACITY` 64→32（省 7.7 KB，代价是抓包历史减半）、`c5netif`（不能搬）。省时间的下一步是复用一条 TLS 连接（同步 48 个对象 25.6 s 里几乎全是握手）。**顺手修**：备份包上限 64 → 128（板子上已有 69 个可备份对象，多出来的只被记成 `left out`），档案与计划表搬进 PSRAM；`CaptureLog` 的连续同源合并会把每条 `left out` 的原因压成一行，改由对象名当 peer 保存 |
| 7.3 | 有界并发 | ✅ | 并发是**两层**：① 账号级 `UserService::beginRun()`（`AUTH_DEFAULT_CONCURRENT 1`）在 `/api/ai`、`/api/agent` 分支里先判，超出直接 `429` + 中文原因；② 全局 `AiClient` 调度器（`runBegin/runBeginWait/runEnd/runBusy/runQueueDepth`，`AI_MAX_RUNS 1`、`AI_QUEUE_WAIT_MS 180000`）才排队并发 `queue` SSE 帧；`/api/status` 的 `sched.running/waiting` 是调度器自己报的数。**本轮修一个真崩溃**：两个账号同时发 agent 请求时堆掉到 17.9 KB，core 0 的 http 任务以 `InstrFetchProhibited`（PC `0xfffffffd`，返回地址被踩烂）重启；加 `AI_STREAM_MIN_FREE_HEAP 90000` 闸（`src/HttpPortal.cpp`，`new WiFiClient` 之前，拒绝时 `UserService::endRun()` 还票）。**实测**（`tools/concurrency_check.py`，12 项全 PASS）：`max running=1`、第二个账号得到 `429 模型正在跑，而且内存不够再排一个人：等这一轮结束再发`、同账号第二回合 `429 这个账号正在跑，一次一个`、admitted 回合 23.3 s / 849 字、工作流空闲后 `ok=True bytes=6`、采样期间 `uptime` 不回退、`/api/status` 0 次失败；堆最低 8,012 B（跑一轮的时候）。**❌** 没有真正的并行（1 个是实测选择不是常量巧合）；排队路径只在 ≥90 KB 空闲时才可达，所以现实中第二个人拿到的是拒绝而不是排队；8 KB 的低水位说明没有余量；`sched.waiting` 在这几轮里从未 >0 |
| 7.4 | 长时间稳定性 | [ ] | 采样脚本 + 在最终固件上真跑，文档只写实际时长 |
| 7.5 | 断电恢复 | ✅ | **两个真漏洞，都是实测找出来的。** ① `storage_put()` 先写 `<name>.tmp` 再 rename，断电会留下残留 `wfp`/`wsp.tmp`，而 `SyncStore` 按前缀挑、`BackupStore` 按名单导出 → `wsp.tmp`、`kbi0.tmp` 会被当成数据备份甚至同步上云；修法：`storage_temp_name()` + 挂载时 `sweepTemps()` + `test_temp_name()`（11 条断言）。② **索引先落盘、正文后回收**：`writeFile()` 原来是"写新正文 → 改索引(RAM) → 回收旧正文 → 落盘索引"，断电落在最后两步之间，flash 上留着**旧索引**指向**刚被回收的正文**，这个文件从此永久回 `正文丢了（索引还在）`；`removeFile()` 同样顺序。改成先 `saveIndexLocked()` 再 `dropBlobIfUnusedLocked()`——坏结果从"指针指着空"变成"一块没人指着的垃圾"。**实测**（`tools/powerloss_check.py`，RTS 复位、30 KB 文件、每轮重启后重新登录再读回）：修之前一轮出现 `unreadable 正文丢了（索引还在）`；修之后 `PASS rounds=8 outcomes=[old,old,old,old,old,old,old,new]` ——8 轮全部是完整的旧值或完整的新值，而且两种结果都出现过（说明探针能分辨）。副作用发现：`POST /api/workspace` 只认 `name`、读文件只认 `?name=`，与 `project` 同义字段不一致 → 加了 `projectValue()`/`projectFromQuery()` 两种都收。**孤儿正文的账**：顺序修复的代价是断电会留下没人指的正文，实测删掉 `pl` 后板上还有三块 30 KB 孤儿，把备份包撑到 100,798 B（超过 96 KB 上限）→ 导出开始丢条目 24 项 → 加 `sweepOrphanBlobsLocked()`（启动时清一次，只认 `wsb`+8 位十六进制，且只要有一个项目带版本就整轮跳过，因为 `wsm` 清单也指着正文），清完导出 9,898 B / 76 项 / 0 left out。**❌** 只做了 RTS 复位（真断电还会丢 flash cache，行为不一定相同）；只测了 30 KB 单文件，没测恢复/同步过程中断电；没验证 `fsync` 在 LittleFS 上的真实持久化边界 |
| 7.6 | 安全检查 | ✅ | [`docs/SECURITY-AUDIT.md`](docs/SECURITY-AUDIT.md)：按攻击者排序的清单（同 Wi-Fi 旁听、拿到板子、第三方页面、应用作者、中转机、上游 MITM）。**本轮修两条**：(1) 密码哈希从单轮 salted SHA-256 改成 **4096 轮拉伸**（`auth_hash_stretched` + `AUTH_HASH_ROUNDS`），老记录在登录成功那一刻就地升级——实测登录 325/387/342 ms、约 65 µs/轮，离线成本乘 4096；顺手抓到"升级会作废刚发的 token"（表现为第一次登录成功后一刷新就掉线），升级后重新签发。(2) 每个响应加 `X-Content-Type-Options: nosniff`，HTML 加 `X-Frame-Options: SAMEORIGIN`，但跳过自带 CSP sandbox 的 `/a/`、`/p/`（否则工作台预览 iframe 被自己挡住）。**接受并写清理由**：明文 HTTP 会话可被旁听、`setInsecure()`、flash 里的 API key、SameSite 代替 CSRF token（前提是写操作永远不是 GET）、`/api/appdata` 的 `Allow-Origin: *`、无匿名健康探针。**没做**：渗透测试、在线爆破速率量化、CSP 绕过研究（文档第 5 节明说） |
| 7.7 | 完整文档 | ✅ | 三份东西都落地了：[`docs/ROUTES.md`](docs/ROUTES.md)（从 `src/PortalRoutes.cpp` 抽出 **85 条 distinct 路由**= 30 个页面路径 + 55 个 `/api/*`，按"三道门"分组 + 页面表 + API 表 + 五条改动约定）、[`docs/README.md`](docs/README.md)（文档索引：先读四份 / 审计与预算 / 契约与映射 / 固件与子系统 / 截图）、`README.md` 头部（文档索引入口 + V2 新增页面一览）。**没有做**：逐条声称每个 API 的方法——静态扫描只认出 44 处方法字面量，与其猜不如把读写约定写清楚；`docs/ROUTES.md` 不含响应体示例（那属于 `docs/CLOUD-SYNC-PROTOCOL.md` 与各页面的源码） |

**SDIO 引脚纠正（2026-12-06，用户指出）。** 固件原来用的是 S3 的 slot-1 IOMUX 默认脚
（CLK 14 / CMD 15 / D0 2 / D1 4 / D2 12 / D3 13），而 `GOAL.md` §3 的接线表是
**CLK 11 / CMD 12 / D0 10 / D1 9 / D2 13 / D3 14**（C5 侧硅片固定：9/10/8/7/14/13）。
`ARCHITECTURE.md` 与 `README.md` 当时照抄了固件，所以三方一致、只跟 GOAL 和实板不一致。
S3 的 SDMMC 可以走 GPIO matrix（`soc/esp32s3/include/soc/sdmmc_pins.h` 原话 "configurable through GPIO matrix ... 
kept for compatibility only"），所以"哪六个脚"由接线决定。改完实测：
- 改前：`sdmmc_card_init` 从 400 kHz 到 40 MHz **六级全部 `ESP_ERR_TIMEOUT`**（`sdmmc_init_ocr` 0x107）。
- 改后：`sdmmc_card_init @1000 kHz 1-bit: ESP_ERR_INVALID_RESPONSE` → **`sdio link up: 1000 kHz 4-bit`**。
  阶梯也按用户指示（"杜邦线不稳，从 1M 起步逐级上调"）改成「时钟 + 位宽」成对：
  `{1000,1},{1000,4},{4000,4},{10000,4},{20000,4},{40000,4}`，C5 复位后等待 1200 → **2200 ms**
  （1200 ms 时 C5 还在 bootloader 里，第一级失败看着像接线故障）。
- **数据面仍未通**：`essl_sdio_init_dev` 的 CMD53 读寄存器一直 `sdmmc_io_rw_extended: sdmmc_send_cmd returned 0x107`
  （超时），所以 1-bit/4-bit 的数据线到底通不通还没证明。症状是链路"起来了但读不出东西"，
  每次失败在驱动里花 ~120 ms，20 ms 一次的 drain 循环会把 HTTP 一起拖慢。
- 因此新增 `C5LINK_AUTOSTART 0`：**开机不再自动建链**，改由 `GET /api/c5/probe?mode=high` 显式触发；
  同时数据面连续 32 次读失败就自己降级（`kRecvFailLimit`，日志 `sdio: %u reads in a row failed - link dropped`），
  板子回到一个可用网站而不是一台读不了总线的服务器。
- 下一步是 C5 侧：确认 `firmware/c5` 的从机真的在服务 CMD53（`sdio_slave_start()` 之后的收发缓冲、
  `LINK_RECV_BUF` 与主机 `C5_SDIO_RECV_BUF 128` 是否一致），再用 `probe` 复测。

**SDIO 数据面：链路真的通了，档位是 20 MHz 1-bit（2026-12-08 实测）。** `essl_sdio_init_dev()` 是纯内存函数、一条 SDIO 事务都不发（`vendor/essl/essl_sdio.c:104-129`），真正写 CCCR `0x02 |= BIT(1)` 的是 `essl_sdio_init()`（`vendor/essl/essl_sdio.c:167-168`，`FUNC1_EN_MASK` 在 `:40`），只被 `essl_init()`（`vendor/essl/essl.c:45-48`）调起，而这个工程**一次都没调过**——枚举只走 function 0（`sdmmc_init.c:151`），所以枚举成功之后，第一条 function-1 CMD53（读 0x60 `PKT_LEN`）必然回 `0x107`。修法是不直接调 `essl_init()`（它等 FN_READY 是无超时 `while`、设块大小用 `ESP_ERROR_CHECK`，从机一没准备好就挂死网络任务或 abort 板子），而是把它那三步重写进 `src/C5Link.cpp` 的新函数 `openFunction1()`：读 CCCR 0x02/0x03 → 写 0x02|=bit1 → 有上限地等 FN_READY（50 × 10 ms）→ 设 FBR 块大小 512 → 打一条 `essl_get_rx_data_size` 当验证。共 +119 行，中文注释，所有证据与排除项在 [`docs/SDIO-DATAPATH-DEBUG.md`](docs/SDIO-DATAPATH-DEBUG.md)。


  实测补充：五处缺陷修完之后（从机心跳不再被主机门住、从机发送槽位改成 4 字节对齐、主机补上 `openFunction1()`、复位线先放再初始化控制器、从机 `RESET_NOTICE` 每次开机只发一次），**1-bit 双向全通**（`rx`/`tx` 持续增长、`tx_dropped=0`、`crc_errors=0`）；爬梯 4/10/20/40 MHz 都能枚举，但 40 MHz 爬完重新枚举会失败，所以开机落在 `[c5] sdio link up: 20000 kHz 1-bit`。4-bit 仍是"读全对、写 `INVALID_CRC`/`TIMEOUT`"，等 PCB 再验。`C5LINK_AUTOSTART` 暂时定 0：netif 一起来之后 `/api/backup/export` 会挂住（>90 s 不返回），关掉后同一条导出 19.4 s、89 项、`X-Backup-Left-Out: 0`，`tools/regress.py` 87 项全绿。
**但这版还没被验证**：补丁烧上去的那一刻 C5 已经不再拉高 D3 了。新加的 `probe?mode=trace`（释放复位后每 100 ms 采一次 D3，窗口 8 s）返回 80 个 0；`sdmmc_card_init` 一律 `ESP_ERR_TIMEOUT`（连 400 kHz 1-bit 都不应答）。时间线是：22:5x 建链成功 → 23:0x–23:2x "链路 up 但每条 CMD53 都超时"、主机按 20 ms 节拍持续打 → 00:20 之后 D3 变 0。最像的解释是从机在 `sdio_slave` 的错误路径上 panic 后再也起不来；S3 能做的只有拉复位线（300 ms 脉冲 + 6 s 等待、高阻、默认 20 ms 全试过），救不回来。**下一步需要人**：给板子断电重插，或者把 C5 的 UART 接出来（`COM9` 现在 0 字节，独确认它是不是 C5 的串口）。C5 回来后按三行验收：`sdio fn1: CCCR 0x02=0x02 0x03=0x02 block=512`、`sdio fn1: first CMD53 -> ESP_OK, pkt_len=0`、每 120 ms 的 `0x107` 消失。

---

## 立即可做的下一步（不依赖实物硬件）

1. ~~提交 Phase 0 产出（0.8）~~ → `4418123`。
2. ~~Phase 1.1 移除 TFT~~ → `8533262`。
3. ~~Phase 1.2 让 C5 工程真正编译通过~~ → 910,864 B 的 bin，见 `firmware/c5/README.md`。
4. ~~Phase 1.3 S3 侧 `C5Link`（SDMMC host + 帧层，状态机用 `tests/host` 里同一份 codec 在 PC 上跑通）~~ → `2464bb3`；剩下的是需要实物的那半。
5. ~~Phase 1.4 数据面代码（`proto_data` 分片/重组 + `C5Netif` + C5 侧 RX 转发）~~ → 两套 S3 env 与 C5 工程全绿，主机侧五套测试全 PASS；验收等实物。
6. ~~Phase 2.1 分区表 + LittleFS~~ → `971831a`；~~2.2 keep-alive 与 P95~~ → `6ae0946`；~~2.3 调度器~~ → `c7a8489`；~~2.4 事件总线~~ → `5da5630`；~~2.5 监控~~ → `ec925ac`。
7. ~~**不需要实物**：`PageStore` 接到 LittleFS~~ → `2a8d71f`（`page.<name>` 走同一个 `storage_core`，重启由 `restore()` 读回）。剩下的：~~**用户管理页与审计页**~~ → `3675391`（`/accounts`）；**2.2 路由注册化**（动全部路由，建议排在前两项之后）；然后进 Phase 3的 `AgentHarness`——工作区、Skills、检查点都在那一层，不存在先把它们“接到落盘”这件事。
8. **下一步（需要实物）**：把 SDIO 12 线与 3.3V 接起来，按 1.4 → 1.5 → 1.6 → 1.7 → 1.8 的顺序把 1.3/1.4 留下的 HELLO、心跳、吞吐验收补上；0.7 的接线表确认是这一步的前置。
9. ~~Phase 3.1–3.7（ProviderEngine、多会话、SSE v2、AgentHarness、Context Engine、调度器接入、Skills）~~ → `d4a82c5`、`51d7afa`、`6e3e4f9`、`a19798f`、`c80c8f0`、`7d323fd`、`e786da9`。Phase 3 剩下的两处硬缺口：**并发上限还写死在 `AI_MAX_RUNS`**（内存准入只是让它更早排上），**费用数字不是账单**（两家都不回 `usage`，token 是按字符估的）。
