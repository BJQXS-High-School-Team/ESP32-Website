# 烧录与升级

## 1. S3 的分区表

ESP32-S3 N16R8 的各环境共用 [partitions_factory.csv](../partitions_factory.csv)。单个 factory 固件区从 0x20000 开始，大小 4 MiB。LittleFS 从 0x420000 开始，大小 11.5 MiB。NVS 与 PHY 保持原地址，尾部 384 KiB 给 coredump。ESP32-C5 的分区和升级方式不变。

**从旧双槽布局升级，请先阅读第 5 节。直接上传固件不会移动数据。** 旧布局的 `partitions_ota.csv` 仅供识别备份。

## 2. C5 的分区表

### 2.1 表

**工程里没有 C5 的 csv**。它用的是 ESP-IDF 内置的 `partitions_singleapp_large.csv`，由 `firmware/c5/sdkconfig.defaults:59-60` 选中（`CONFIG_PARTITION_TABLE_SINGLE_APP_LARGE=y` + `CONFIG_PARTITION_TABLE_FILENAME="partitions_singleapp_large.csv"`）。那个文件的偏移一栏是空的，真正落到 flash 里的偏移由生成器分配，所以下表取的是**构建产物**解码，不是 csv：

来源：`firmware/c5/build/partition_table/partition-table.bin`（3 072 B，表头 magic `0x50AA`，每项 32 字节）与 `firmware/c5/build/flasher_args.json` 的 `flash_files`。

| 标签 | 类型/子类型 | 偏移 | 大小 | 装什么 |
| --- | --- | --- | --- | --- |
| （bootloader） | — | `0x2000` | 22 112 B（窗口 `0x2000`–`0x8000` 共 24 KiB，占 90.0%） | RISC-V 二级 bootloader（`flasher_args.json`） |
| （分区表） | — | `0x8000` | 3 072 B | 同上 |
| `nvs` | data / nvs | `0x9000` | `0x6000`（24 KiB） | WiFi 驱动自己用的 NVS；**不是**我们存凭据的地方（见 §6） |
| `phy_init` | data / phy | `0xf000` | `0x1000`（4 KiB） | RF 校准 |
| `factory` | app / factory | `0x10000` | `0x177000`（1 536 000 B = 1500K） | 唯一的 app，没有 A/B |

表尾停在 `0x187000`。flash 按 **4 MB** 目标构建（`firmware/c5/sdkconfig.defaults:53-54`），所以后面 `0x279000`（2 592 768 B）是空的——那是留给以后 C5 做 A/B 的地方，现在还没用上（`firmware/c5/sdkconfig.defaults:56-58` 写着「single-app image, no OTA on this chip yet」）。

### 2.2 实测余量

- `firmware/c5/build/esp32c5_coproc.bin` = **968 688 B**，占 1500K 槽的 **63.1%**，余 **567 312 B（约 553 KiB）**。
- bootloader 22 112 B 塞在 24 KiB 窗口里，余 2 464 B——**不要再往 C5 的 bootloader 里加东西**，这个窗口快满了。
- 这组数字说明：短期内 C5 不用动分区表；真要加 A/B，`firmware/c5/sdkconfig.defaults:57` 已经算过「4 MB 够放两个 1.4 MB 槽加一个小数据分区」。

## 3. 烧 S3

### 3.1 空板或已迁移的单分区板

示例端口须按实际连接替换，使用与板型匹配的环境。PCB 版使用 `esp32-s3-pcb`。

```powershell
# pio 不在 PATH 时用 %USERPROFILE%\.platformio\penv\Scripts\pio.exe（README.md:61）
pio run -e esp32-s3-n16r8 -t upload --upload-port COM8
pio device monitor -b 115200 --port COM8        # 只写 -b 115200 也行（README.md:64），但同时插着两块板时要指定端口
pio run -e esp32-s3-napt -t upload --upload-port COM8   # 带 NAT 的那套
```

参数来自 `platformio.ini:24-25`（`upload_speed = 921600`、`upload_protocol = esptool`）与 `platformio.ini:32-33`（`monitor_speed = 115200`、`monitor_filters = esp32_exception_decoder, time`）。

### 3.2 为什么必须点名 COM8

两个 USB 串口设备同时插着：**COM8 是 S3**（`e0:72:a1:a9:68:2c`，`CHANGELOG.md:1672`），**COM9 是 C5**（`ESP32-C5`，`14:c1:9f:89:fb:b0`，`CHANGELOG.md:1671`）。不写 `--upload-port` 时 PlatformIO 自己挑一个，挑到 COM9 就是把 S3 的镜像往 C5 上送——esptool 的 chip 校验会拒，但那一轮握手的 DTR/RTS 已经打过，等于白踢 C5 一脚（`tools/c5_flash.py:1-22` 记录的就是 esptool 把 C5 弄进 ROM 下载模式这件事）。同一台机器上出现过 `--upload-port COM5` 的写法（`README.md:100`），那是另一块板子，不是这对。

`tools/` 下几个脚本默认也是 COM8：`tools/powerloss_check.py:98`、`tools/autosync_check.py:66`、`tools/mem_probe.py:74`。

### 3.3 打开端口对芯片做了什么、等多久

COM8 插上后系统认成 **USB-Serial/JTAG**（VID:PID `303A:1001`，`README.md:85`），串口与烧录共用 S3 自己的那条 D+/D-（`README.md:56`、`platformio.ini:59`）；仓库里另有一句说「CH343 桥在 UART0 上」（`platformio.ini:61`），跟前者对不上，见 §8 第 3 条。

不管桥是哪颗，**打开端口本身就是一次复位**：pyserial 一 open 就拉 DTR，EN 被按住，芯片停在复位里、串口一片静默——`tools/serial_capture.py:7-12` 把这条写成坑（「pyserial asserts DTR/RTS when the port is opened, and on an ESP devkit that holds EN low: the chip sits in reset and prints nothing」），并给了一个用 RTS 打脉冲的 `--reset`（RTS 在自动复位电路上就是 EN）。`pio device monitor` 自己会走一遍「按住→放开」，所以每次 attach 都能看到完整启动日志。

等多久：

- 复位后 **1.2 s** 出第一行——`setup()` 里 `Serial.begin(115200); delay(1200);  // native USB CDC needs a moment to enumerate after reset`（`src/main.cpp:174-176`），随后是 `[boot] IFLYTEK TRACE - ESP32-S3 DNS hijack console`（`src/main.cpp:178`）。
- 进 `/ota` 页面登录：板子起完 AP、跑完五个任务和自检才打 `[boot] ready - join the AP and open any site`（`src/main.cpp:331`）。`tools/c5_flash.py:48-56` 对「板子还在启动」的容忍是 12 次 × 3 s = 36 s，照这个上限等不会错。
- `[boot]` 到 `[boot] ready` 的墙钟秒数：**未确认**（要有 `monitor_filters` 带时间戳的完整启动日志才能给准数，见 §8）。
- 自动进下载模式失败时，手动：按住 **BOOT** → 点一下 **RST** → 松开 BOOT → 再 `pio run -t upload`（`README.md:86`）。

## 4. 烧 C5

C5 不走 PlatformIO：`espressif32@6.9.0` 的 builder 把 RISC-V 工具链写死成 `("esp32c3","esp32c6")`，`esp32c5` 会掉到 `xtensa-esp32c5` 上（`firmware/c5/README.md:3-7`，引的是 `.pio/coreidf/platforms/espressif32/builder/main.py:239,260` 与 `.pio/coreidf/platforms/espressif32/builder/frameworks/espidf.py:69-73`）。

### 4.1 编译

```powershell
python tools\c5_build.py              # 其实就是 ninja -C firmware\c5\build
```

脚本干三件事（`tools/c5_build.py:1-35`）：在 `%USERPROFILE%\.espressif\tools` 下找最新的 `ninja`、`cmake`、`riscv32-esp-elf\esp-15*`；把 `IDF_PATH`、`ESP_IDF_VERSION=5.5`、`IDF_PYTHON_ENV_PATH=…\python_env\idf5.5_py3.13_env` 塞进环境并把那个 env 的 `Scripts` 加到 PATH 最前面（「build tree 记得是哪个 python 配的它」）；然后 `ninja -C firmware\c5\build`。不用 `idf.py` 是因为 `export.ps1` 在这台机器上跑不起来（`tools/c5_build.py:1`）。原始的 `idf.py` 配方在 `firmware/c5/README.md:24-44`。

### 4.2 烧录与恢复链

```powershell
python tools\c5_flash.py              # 完整链路
python tools\c5_flash.py --check      # 只做复位那一半，不烧
```

脚本一条链走完（`tools/c5_flash.py:1-22, 87-155`）：

1. 登进板子的门户（`http://192.168.1.53`，`admin` / 配置文件里写死的那组），12 次重试、每次隔 3 s。
2. `float`：把 GPIO42 设成输入（高阻），让载板自己的上拉决定复位线（`src/C5Link.cpp:1190-1193`）——esptool 要接管这条线，S3 必须先松手。
3. esptool 写三块：`0x2000 bootloader.bin`、`0x8000 partition-table.bin`、`0x10000 esp32c5_coproc.bin`，`--chip esp32c5 -p COM9 -b 460800 --connect-attempts 8`，`--flash_mode dio --flash_freq 80m --flash_size 4MB`（`tools/c5_flash.py:113-121`）。首次失败（`No serial data received` 是常见现象）自动再来一次，重试前先 `float` 一次让 C5 复位干净（`tools/c5_flash.py:124-135`）。
4. **`release`**：`pinMode(OUTPUT)` + 拉高，把复位线从 esptool 手里收回来（`src/C5Link.cpp:1112-1119`，注释原话：「the programmer leaves its own reset circuit in charge, and the S3 has to take the line back before the C5 will boot into our firmware」）。
5. **`reset`**：S3 打一个 400 ms 低脉冲（`?hold=400&wait=800`），然后立刻放手，让自动阶梯自己去建链（`src/C5Link.cpp:1122-1138`）。
6. 轮询 `/api/status` 的 `c5link.ready`：先用自动阶梯等 45 s；不成再补一次 `climb&wait=4000`，再等 20 s。
7. 只有整条链真的 ready 才打最后一行 `C5 READY`；否则 `C5 NOT READY` 并以 1 退出。

**这一步不是保险，是必须的**：esptool 烧完经常把 C5 留在 ROM 下载模式——表现是链路 `state: idle`、串口一片静默，能一直卡着（`CHANGELOG.md:6`）。所以「烧完就算完事」是错的，第 4–6 步是同一件事的一部分。实测 `--check` 一条链的打印顺序是 `release high` → `reset 400 ms` → `waiting: idle` → `waiting: handshaking` → `link ready` → `C5 READY`，约 6–9 s（`CHANGELOG.md:7`）。

### 4.3 还是 not ready 怎么办

按代价从小到大：

1. 再跑一次 `python tools\c5_flash.py --check`。复位后的自动阶梯本身有时序抖动，`GET /api/c5/probe?mode=reset` 手工打一次也要 3.9–4.5 s 才回 READY（`docs/PERFORMANCE.md:126`，20 轮实测，均值 4 079 ms）。
2. 看 `/api/c5/probe?mode=trace&wait=8000` 的 `verdict`（`src/C5Link.cpp:1141-1180`）：`D3 全程没有拉高` = C5 的应用没走到 `sdio_slave_start`（没启动、卡在 bootloader，或者一直复位）；`起来过又掉了` = 跑起来之后 panic 过一次。这两个结论指向的修法完全不同，别靠猜。
3. 烧录本身失败时脚本会打 `FLASH FAILED - the C5 still has its old image`，**并且仍然会跑一遍 `release`+`reset`**（`tools/c5_flash.py:138-155`）——不留它在下载模式，但镜像还是旧的，别当成「烧进去了」。
4. 复位救不回来就断电重插。C5 侧 panic 之后曾出现过「300 ms 脉冲 + 6 s 等待、高阻、默认 20 ms 全都救不回来」的记录（`CHANGELOG.md:418-421`），那时候只有拔电有效。
5. `COM9` 一个字节都没有时，先确认它真是不是 C5 的串口（`CHANGELOG.md:421` 当时就是这个疑问）——那台 CH340 桥对应 C5 的 UART0（`firmware/c5/sdkconfig.defaults:13-15`，控制台刻意留在 UART0，因为 USB-Serial-JTAG 控制台「会正常启动却一个字都不打」）。

## 5. 从旧双槽迁移数据

本节仅适用于旧表、未启用 Flash 加密的 16 MiB S3。全片备份包含账号和密钥，请放在本机私有目录，勿上传或放进 Git。旧 LittleFS 从 0x820000 开始，直接读新地址会读到旧 app1。固件不会自动格式化含数据的异常分区。

1. 停止写入，通过 USB 读取整片并保存原件。以下使用 esptool 4.x 的命令名，端口按实际 S3 替换。备份文件使用新路径。
2. 在电脑上运行迁移脚本。脚本验证旧分区表和校验和，挂载原卷，扩展副本，重新挂载并逐文件核对 SHA-256。若失败，保留原件并停止烧写。
3. 为当前板型编译，核对生成的分区表。只在备份有效、迁移通过后，将 bootloader、分区表、应用和新文件系统一次写入，避免旧固件在中途重启写盘。保留原 NVS 和 PHY 区域。

以下为 PCB 版 PowerShell 示例。先将 `$dir` 指向已有的私有备份目录。

```powershell
$port = "COM8"
$dir = "$HOME\s3-backup"
python -m esptool --chip esp32s3 --port $port read_flash 0 0x1000000 "$dir\old-flash.bin"
if ($LASTEXITCODE) { throw "读取失败" }
python -m pip install littlefs-python==0.19.2
if ($LASTEXITCODE) { throw "安装失败" }
python tools/migrate_littlefs.py "$dir\old-flash.bin" "$dir\littlefs-11m5.bin"
if ($LASTEXITCODE) { throw "迁移失败" }
pio run -e esp32-s3-pcb
if ($LASTEXITCODE) { throw "编译失败" }
```

核对地址和镜像后执行一次首次迁移。后续更新仅使用第 3 节的常规上传，不再重写文件系统。

```powershell
$build = ".pio\build\esp32-s3-pcb"
python -m esptool --chip esp32s3 --port $port write_flash 0x0 "$build\bootloader.bin" 0x8000 "$build\partitions.bin" 0x20000 "$build\firmware.bin" 0x420000 "$dir\littlefs-11m5.bin"
```

## 6. 升级后核对

确认串口没有 littlefs unavailable，确认存储分区大小为 12,058,624 字节。实际可用空间要扣除文件系统开销和已有数据。检查旧项目、版本、会话和知识库，再创建并重开一个测试文件。单分区无法在线回滚，保留原始备份。

## 7. 故障速查

| 症状 | 原因 | 动作 |
| --- | --- | --- |
| `pio run -t upload` 连不上 / 报 chip 不匹配 | 自动挑到了 COM9（C5） | 显式 `--upload-port COM8`（§3.2） |
| 串口一片静默，板子像没起来 | 端口 open 时 DTR 把 EN 按住（`tools/serial_capture.py:7-12`） | 放开 DTR，或用脚本的 `--reset` 打一次 EN 脉冲；`pio device monitor` 会自己走一遍 |
| 自动进下载模式失败 | 桥的自动复位时序没成 | 按住 BOOT → 点 RST → 松 BOOT，再 upload（`README.md:86`） |
| 刚烧完机 1–2 分钟内批量解冲突回「连不上 esp32.zuoqirun.top」 | SNTP 还没校准，TLS 握手过不去（`CHANGELOG.md:51`） | 等时钟同步再打，别怀疑固件 |
| C5 烧完链路 `idle`、串口静默 | esptool 把 C5 留在 ROM 下载模式（`CHANGELOG.md:6`） | `python tools\c5_flash.py --check`（它自己会 release + reset） |
| 同上，`--check` 也救不回来 | C5 侧 panic 后复位拉不起来（`CHANGELOG.md:418-421`） | 断电重插，再 `--check` |
| esptool 首次 `No serial data received` | C5 常见现象（`tools/c5_flash.py:14-19`） | 脚本已自动重试一次；手工跑就原样再来一遍 |
| 旧的在线升级入口返回 410 | 单分区不支持 OTA | 通过 USB 更新 |
| 开机日志有 `[storage] littlefs unavailable` | 分区表、镜像或挂载异常 | 保留备份，核对起点、容量与迁移校验结果，勿格式化 |

## 8. 未确认

3. ~~**COM8 到底是哪颗桥**~~：**已定（2026-12-09）**——`Win32_PnPEntity` 列出 COM8 = `USB-Enhanced-SERIAL CH343`、COM9 = `USB-SERIAL CH340`；`platformio.ini:61-65` 写着「CH343 桥在 UART0 上」并给 `esp32-s3-n16r8` 设了 `ARDUINO_USB_CDC_ON_BOOT=0`，所以 n16r8 的 `Serial` 走 UART0 进 CH343，原生 USB-Serial/JTAG（`303A:1001`）只属于 `esp32-s3-napt`（`=1`）。`README.md:85` 已按这个事实改写。
5. **`[boot]` 到 `[boot] ready` 的墙钟时间**：要 settle 就是抓一份带 `time` 过滤器的完整启动日志（`platformio.ini:33` 已经装了这个过滤器）。
6. **`firmware/c5/README.md:70` 说「尚未编译验证（工具链 14.2.0 安装中）」**，但 `firmware/c5/build/esp32c5_coproc.bin` 有 968 688 B。那个镜像来自哪一版源码，未确认。要 settle：比对 `firmware/c5/build/` 里 `.ninja_deps`/源文件 mtime，或直接重编一次看是否逐字节一致。
7. **C5 分区表没有仓库内的 csv**：偏移是 IDF 生成器分配的，仓库里只留了产物（`firmware/c5/build/partition_table/partition-table.bin`）。要不要把表固化成项目内文件，未确认；这会影响「C5 做 A/B」那一步能不能复现。
9. **`ARCHITECTURE.md:235` 的复位等待写 1200 ms**，而代码是 `kBootWaitMs = 2200`（`src/C5Link.cpp:159-162`，注释：「2200 ms, not 1200: at 1200 the very first rung came back ESP_ERR_INVALID_RESPONSE」；`ROADMAP.md:174-175` 记录了这次改动）。本文按 2200 ms 写。
10. **板上正在跑的固件**：`CHANGELOG.md:20` 说 12 小时长稳占着硬件，本文的镜像大小全来自磁盘上的 `.pio/build/`，与板上那一份是否逐字节相同，未确认。
