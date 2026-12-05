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
- S3 侧完全没有 SDIO host 代码（`C5Link` 尚未编写，Phase 1.3）。
- C5 镜像尚未上板烧录验证；当前 `--flash_size` 按 2 MB 传，要和 S3 的 16 MB 方案一起定。
- 目标设备（Blackmi PAD）不支持 IndexedDB / BroadcastChannel / OffscreenCanvas / 剪贴板 / 摄像头 / 麦克风，触摸仅 2 点 → GOAL §13.3 的浏览器 IndexedDB 层需按 `ARCHITECTURE.md` §7 改方案。
- `README.md` 里"38% / 1.2 MB"一类过期的尺寸描述已在 1.1 一并改成实测值。
