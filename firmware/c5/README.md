# ESP32-C5 协处理器固件（独立 ESP-IDF 工程）

本目录是 **C5 的独立固件工程**，不经过 PlatformIO 的平台包解析。
原因（实测，见 `../LEGACY_INVENTORY.md` §5）：本机 PlatformIO `espressif32@6.9.0 / 6.12.0 / 9.0.0` 的
`builder/main.py:239,260` 与 `builder/frameworks/espidf.py:69-73` 都把 RISC-V 工具链硬编码为
`("esp32c3", "esp32c6")`，`esp32c5` 会落到 `xtensa-esp32c5` 而失败；磁盘上也不存在任何
`esp32-c5-devkitc-1.json`。改平台文件属于"强行绕过依赖检查"，GOAL §4.2 明令禁止。

## 版本

| 项 | 值 |
|---|---|
| ESP-IDF | **v5.5.5**（`IDF_PATH`，本仓库默认 `.pio/idf55/esp-idf`） |
| 目标 | `esp32c5` |
| 工具链 | riscv32-esp-elf **14.2.0**（IDF v5.5 要求 ≥ 14.2；旧版 8.4.0 会失败） |
| 芯片 | ESP32-C5-12E-H4（4 MB flash，无 PSRAM，2.4/5 GHz Wi-Fi 6） |

上游依据：ESP-IDF v5.5 是首个提供 **量产级 ESP32-C5 支持**的稳定版（espressif/esp-idf#14021）；
本目录在该版本树里确认到 `components/soc/esp32c5/`、`SOC_SDIO_SLAVE_SUPPORTED=1`、
`components/soc/esp32c5/include/soc/sdio_slave_pins.h`。

## 构建

```powershell
# 1) 取 IDF（若还没有）
git clone --depth 1 --branch v5.5.5 --recurse-submodules --shallow-submodules `
    https://github.com/espressif/esp-idf.git .pio\idf55\esp-idf

# 2) 工具链（PlatformIO 的包目录里已经有，直接指过去即可）
$env:IDF_PATH   = "$PWD\.pio\idf55\esp-idf"
$env:IDF_TOOLS_PATH = "$env:USERPROFILE\.espressif"

# 3) 让 idf.py 找到 riscv32-esp-elf（14.2.0）
$env:PATH = "$env:USERPROFILE\.platformio\packages\toolchain-riscv32-esp@14.2.0+20241119\bin;$env:PATH"

# 4) 生成配置并编译
python "$env:IDF_PATH\tools\idf.py" -C firmware\c5 -DIDF_TARGET=esp32c5 build
```

> `idf.py` 需要 `IDF_PYTHON_ENV_PATH` 或系统 Python 具备 `esp-idf-kconfig` 等依赖。
> 若不想装 IDF 的 venv，可只用 CMake：
> `cmake -S firmware\c5 -B firmware\c5\build -G Ninja -DIDF_TARGET=esp32c5 -DCMAKE_TOOLCHAIN_FILE=$env:IDF_PATH\tools\cmake\toolchain-esp32c5.cmake`

## 目录

```
firmware/c5/
  CMakeLists.txt        顶层工程（include ../../protocol）
  sdkconfig.defaults    target/C5 专属默认配置
  main/
    CMakeLists.txt
    coproc_main.c       app_main：初始化顺序、命令分发、心跳
    net_sta.c/.h        STA 状态机、扫描、连接、计数
    sdio_link.c/.h      SDIO slave 链路（帧收发、队列、计数）
  components/           预留：自研组件（现阶段为空）
protocol/               ../protocol（S3/C5 共同编译，纯 C，无 Arduino/无 IDF 依赖）
```

## 与 S3 的约定

线协议见 `../protocol/proto_codec.h` 与 `ARCHITECTURE.md` §3.4。
尺寸断言在编译期强制：`proto_ack_t 4`、`proto_sta_state_t 44`、`proto_scan_entry_t 42`、
`proto_connect_req_t 104`、`proto_ipinfo_t 20`、`proto_link_stats_t 32`、`PROTO_MAX_FRAME 1034`。

C5 的 SDIO slave 引脚由 `sdio_slave_pins.h` 固定为 CLK 9 / CMD 10 / D0 8 / D1 7 / D2 14 / D3 13，
与 GOAL §3 的接线表一致，`sdio_link.c` 里有编译期断言守着这件事。

## 当前状态（Phase 1.2）

- 代码已按 IDF 5.x 的组件布局写好，**尚未编译验证**（工具链 14.2.0 安装中）。
- `PROTO_MSG_DATA` 目前返回 `PROTO_ERR_UNSUPPORTED`：IP 转发（lwIP `IP_FORWARD` + NAPT）尚未实现。
- 上电时序、C5 复位（S3 GPIO42）与 `HELLO` 重连策略见 `ARCHITECTURE.md` §5。
