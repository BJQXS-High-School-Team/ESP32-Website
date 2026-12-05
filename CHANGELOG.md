# CHANGELOG

格式：日期 + 版本 + 变更。每次让 flash/RAM 增长超过 3% 的提交必须写明前后数值。
「实测」= 有命令输出或仪器读数；「计划」= 尚未验证。

## 未发布 — V2.0 Phase 0（代码审计与兼容性基线）

### 新增
- `GOAL.md`：V2.0 需求全文（双 SoC AI 应用平台）。
- `LEGACY_INVENTORY.md`：45 个头文件 / 43 个实现文件的逐模块审计（职责、API、依赖、硬件耦合、判定：保留/隔离/改造/重写/废弃），含 TFT 移除的逐文件清单与目标设备能力边界。
- `ARCHITECTURE.md`：分层与模块边界、五条关键取舍的理由、跨端数据契约（消息 v1 / SSE v2 / UI schema v1 / SDIO 线协议 v1）、Flash 分区提案、失败模式与恢复、多 Agent 文件所有权、与 GOAL 的差异登记。
- `ROADMAP.md`：七个阶段的逐条验收标准与证据要求。
- `tests/host/proto_codec_test.cpp`、`tests/host/proto_stream_test.cpp`、`tests/host/run_tests.bat`：主机侧三套单测（协议编解码、帧层重同步、TLS ClientHello 解析），一条命令跑完。
- `coprocessor/`（C5 侧固件雏形）：`protocol/proto_codec.c|h` 纯 C 帧编解码、`c5/main/sdio_link.c` SDIO slave 链路、`c5/main/net_sta.c` STA 状态机、`c5/main/coproc_main.c` 命令分发。

### 修复
- `coprocessor/protocol/proto_codec.h`：`proto_sta_state_t` 的枚举与结构体同名冲突（C 里 typedef 共用一个命名空间），导致任何编译都失败。枚举改名为 `proto_sta_phase_t`，同步 `net_sta.c` / `net_sta.h` / `coproc_main.c`。
- `coprocessor/protocol/proto_codec.h`：`proto_scan_entry_t` 实际 41 B（文档 42）、`proto_connect_req_t` 实际 102 B（文档 100）。按语义修正为 42 B / 104 B，并加编译期尺寸断言（C 用 `_Static_assert`，C++ 用 `static_assert`，由 `PROTO_STATIC_ASSERT` 宏分派）。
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

### 已知问题 / 阻塞
- C5 代码**尚未编译验证**（缺 RISC-V 工具链 14.2.0；正在安装）。
- `coproc_main.c` 里 `PROTO_MSG_DATA` 目前回 `PROTO_ERR_UNSUPPORTED`，IP 转发未实现。
- S3 侧完全没有 SDIO host 代码（`C5Link` 尚未编写）。
- 目标设备（Blackmi PAD）不支持 IndexedDB / BroadcastChannel / OffscreenCanvas / 剪贴板 / 摄像头 / 麦克风，触摸仅 2 点 → GOAL §13.3 的浏览器 IndexedDB 层需按 `ARCHITECTURE.md` §7 改方案。
- `README.md:87` 的"38% / 1.2 MB"早已过期，实际 59.8% / 1.88 MB。
