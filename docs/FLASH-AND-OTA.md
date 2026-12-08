# 烧录与升级

这块板子上有两颗芯片，两张互不相干的分区表，两条互不相干的烧录路径：

- **ESP32-S3**（N16R8，16 MB flash / 8 MB PSRAM）：主控，Arduino 那套 PIO 工程，`partitions_ota.csv` 定义分区，支持 `/ota` 在线升级。
- **ESP32-C5**：协处理器，独立 ESP-IDF 工程（`firmware/c5/`），单 app 分区，**没有 OTA**，只能从 COM9 烧。

本文只讲「怎么把固件弄进 flash、怎么升级、升坏了在哪看」。日常编译、两套 env 的差别、`/ota` 页面的使用，已经在 `README.md` §3「编译与烧录」和 §6「在线升级」里写过，这里交叉引用、不重复。

**数字口径**：本文每一个偏移、大小、命令都来自仓库里的文件，写在行尾。凡是没有文件能证明的，一律标「未确认」，并在 §8 说明拿什么去确认它。镜像大小是 `.pio/build/` 与 `firmware/c5/build/` 里当前产物的实测字节数，**不是**板上正在跑的那一份——12 小时长稳占着硬件（`CHANGELOG.md:20`），本文写作期间没有烧过任何东西。

## 1. S3 的分区表

### 1.1 表

来源：`partitions_ota.csv:31-38`，两个 env 用同一份（`platformio.ini:23`、`platformio.ini:78`）。构建时由 PlatformIO 生成 `partitions.bin`，两个 env 生成的 3072 B 表逐项一致（对照 `.pio/build/esp32-s3-n16r8/partitions.bin` 与 `.pio/build/esp32-s3-napt/partitions.bin` 的 32 字节记录解码）。

| 标签 | 类型/子类型 | 偏移 | 大小 | 装什么 |
| --- | --- | --- | --- | --- |
| （bootloader） | — | `0x0` | 15 104 B（n16r8）/ 22 224 B（napt） | 二级 bootloader，不写在 csv 里，由 esptool 直接落到 `0x0`（`.pio/build/esp32-s3-napt/flasher_args.json`） |
| （分区表） | — | `0x8000` | 3 072 B | 上面这张表本身的二进制，同样不在 csv 里 |
| `nvs` | data / nvs | `0x9000` | `0x4000`（16 KiB） | 掉电保留的键值，只有两个在用：WiFi 凭据 `netcfg`（`ssid`/`pass`/`apssid`/`appass`/`apchan`，`src/NetManager.cpp:25-30`）与 AI 通道 `aikey`（`key`/`keyds`/`base_ds`/`base_cc`，`src/AiProvider.cpp:34-42`）。另有一个 `touchcal` 命名空间是 TFT 时代留下的——Phase 1 移除 TFT 后没有任何代码再写它，只有 `POST /api/wipe?nvs=1` 顺手清（`src/PortalRoutes.cpp:3249-3300`） |
| `phy_init` | data / phy | `0xd000` | `0x1000`（4 KiB） | 射频校准数据，丢了要重校（`partitions_ota.csv:12-16`） |
| `otadata` | data / ota | `0xe000` | `0x2000`（8 KiB） | bootloader 的选槽记录；`Update.end()` 改的就是它 |
| `app0` | app / ota_0 | `0x20000` | `0x400000`（4 MiB） | A 槽：完整 app 镜像 |
| `app1` | app / ota_1 | `0x420000` | `0x400000`（4 MiB） | B 槽：同上，OTA 永远写「没在跑的那个」 |
| `littlefs` | data / spiffs | `0x820000` | `0x700000`（7 MiB） | StorageService 的文件系统；标签叫 `littlefs` 但子类型只能是 `spiffs`（`partitions_ota.csv:22-26`） |
| `coredump` | data / coredump | `0xf20000` | `0x60000`（384 KiB） | panic 转储，放最后是为了坏掉的核心不会落进 app 槽或文件系统（`partitions_ota.csv:28-29`） |

表尾停在 `0xf80000`，到 16 MB 末尾还空 `0x80000`（512 KiB）。`0x10000`–`0x20000` 那 64 KiB 也故意不分配，跟 ESP-IDF 自己的默认 16 MB 表一致，同时让 `app0` 保持 64 KiB 对齐给 MMU 用（`partitions_ota.csv:18-20`）。

### 1.2 这些数字从哪来

- 4 MiB 一个槽不是猜的：Phase 1.1–1.4 实测 1 843 121 B（n16r8）与 1 762 597 B（napt）时就留了两倍余量（`partitions_ota.csv:6-10`）。
- 当前实测（`.pio/build/esp32-s3-n16r8/firmware.bin` 2 405 120 B；`.pio/build/esp32-s3-napt/firmware.bin` 2 178 432 B）分别占 4 MiB 槽的 57.3% 与 51.9%，还有 1.7–1.9 MB 可长。
- `nvs`/`phy_init`/`otadata` 保持历史偏移是刻意的：这张表要盖在已经存着 WiFi 密码和 PHY 校准的板子上，挪任何一个都要重校准，无头板上还会丢热点密码（`partitions_ota.csv:12-16`）。

> **仓库里还有十处在写「两个 3 MB 槽」**：`platformio.ini:21-22`、`README.md:88`、`README.md:175`（示例 `slot_bytes:3145728`）、`README.md:449`、`README.md:461`、`README.md:482`、`include/Ota.h:13`、`include/Config.h:407`、`src/OtaPage.cpp:89`、`tools/publish_fw.py:14-15,39`。`docs/PERFORMANCE.md:171` 已经注意到这件事（「后来分区表换成 4 MiB 槽位（`partitions_ota.csv:6`）」）。本文按 `partitions_ota.csv:35-36` 的 4 MiB 写；这些注释没跟着改，见 §8 第 1 条。

注意 `tools/publish_fw.py:39` 的 `SLOT_BYTES = 3 * 1024 * 1024` 是**脚本自己**的上限，`:123-124` 一旦超过就直接 `sys.exit`，比真实的 4 MiB 槽更紧；云端发布口也有同样的 3 MiB 上限（`tools/cloud_audit_raw.md:559` 的 `FW_PUBLISH_MAX`，nginx 给 `/api/fw/publish` 放开到 4m，`docs/CLOUD-AUDIT.md:11`）。所以「槽 4 MiB」和「发布链路只收 3 MiB」是两个不同的数，改的时候要一起改。

### 1.3 槽比 app 大 / 小

**大**：正常。`Update.begin(size)` 只要求 `size <= _partition->size`，多出来的空间不用（`Updater.cpp:114-177`）。`Updater.cpp` 不在本仓库，它在 `%USERPROFILE%\.platformio\packages\framework-arduinoespressif32\libraries\Update\src\`；本文后面每一条 `Updater.cpp:NNN` 都指这一份。。4 MiB 装约 2.3 MB 的镜像，剩一半。

**小**：写之前就拒，flash 里一个字节都不动。两道闸：

1. 上传路径先在 `Ota::begin(total)` 里比一次，比 `slot` 大就直接返回 false，串口打 `[ota] image %u B does not fit the %u B slot`（`src/Ota.cpp:124-139`），HTTP 侧回 400「这个固件写不进去（比空槽大，或者 OTA 分区还没准备好）」（`src/HttpPortal.cpp:326-393`）。
2. 拉取路径靠 `Update.begin()` 的返回值，失败串是 `Update.begin refused the image (slot too small?)`（`src/Ota.cpp:283`）；库内部同一条判断返回 `UPDATE_ERROR_SIZE`（`Updater.cpp:114-177`）。

所以「固件要和分区表配套」的实际含义只有两条：app 必须 ≤ 4 MiB；来自早期 6 MiB 工厂槽（`huge_app.csv`）的板子必须先走一次 USB 烧录把分区表换掉，之后才能在 `/ota` 里升（`README.md:468`）。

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

### 3.1 命令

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

### 3.4 两个 env 的固件不能混

`esp32-s3-napt` 的固件只认 `env=napt` 的包，`esp32-s3-n16r8` 的只认 `env=n16r8`：`OTA_FW_ENV` 按编译宏 `IFLYTEK_IDF_APP` 自动选（`include/Config.h:414-420`、`platformio.ini:93`）。拿错 env 的 `.bin` 烧上去能跑，但 NAPT 那半（`ip_napt_enable`）是编进去的，不是运行时可切的（`README.md:89`）。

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

## 5. 板上的 OTA

### 5.1 两条入口，同一道门

| 入口 | 谁发起 | 源码 |
| --- | --- | --- |
| `POST /api/ota` + 原始 `.bin` 字节 | `/ota` 页面的「上传并重启」，或 `curl --data-binary @firmware.bin http://192.168.4.1/api/ota` | `src/HttpPortal.cpp:326-393`、`src/OtaPage.cpp:108` |
| `POST /api/ota/pull` | `/ota` 的「从仓库拉」，或 agent 的 `ota_pull` 工具 | `src/PortalRoutes.cpp:1222-1255` |

两个都进管理员门：`adminOnlyPath()` 收 `/api/ota` 与 `/api/ota/pull`（`src/HttpPortal.cpp:261-295`，判断在 `:727` 早于任何 handler 执行，因为裸 body 是边收边写的）。未登录 401 `{"ok":false,"need_login":true}`；登录了但不是管理员 403 `{"ok":false,"forbidden":true,"message":"这个操作需要管理员"}`；还没建管理员账号 403 `need_setup`（`docs/ROUTES.md:12`）。

另外 `/api/ota` 的 POST 只在不加密的那条（`:80`）上通：TLS 侧的路由对 POST 直接回 405，理由是「上传要边收边写 Update，而 TLS 那边请求体上限只有几百字节」（`src/PortalRoutes.cpp:1204-1218`）。

### 5.2 写之前校验什么

三条，按顺序：

1. **大小**：`Content-Length` 必须给（不给回 400「没有 Content-Length，不知道固件多大」），且 `total <= slot`，否则 `Ota::begin()` 直接拒（`src/Ota.cpp:124-139`）。
2. **镜像头**：Arduino `Update` 类在写第一块时校验 `ESP_IMAGE_HEADER_MAGIC`，头不对立刻 `_abort(UPDATE_ERROR_MAGIC_BYTE)`（`Updater.cpp:242-253`）。
3. **哈希**（只有拉取路径有）：sha256 一边写一边算，写完比对服务器给的值，不一致就打 `sha256 mismatch: got <hex>` 并 `Update.abort()`（`src/Ota.cpp:316-323`）。服务器不给哈希时跳过比对。

`pullUrl` 另外拒：非 http/https、没有 `Content-Length`、以及 **chunked**——`chunked firmware is not supported`，注释说 nginx 发静态文件是带 `Content-Length` 的，见到 chunked 说明中间有代理（`src/Ota.cpp:270-273`）。

### 5.3 写哪个分区、什么时候重启

- 写的一定是**没在跑的那个槽**：`Update` 内部 `esp_ota_get_next_update_partition(NULL)`，`/api/ota` 的 `slot_bytes`/`next_slot` 就是它（`src/Ota.cpp:32-35, 102-122`）。
- 镜像边收边写进槽，**不缓冲**：一个 2 KB 一块，约 1.2–2.3 MB 的固件从不整份进内存（`src/HttpPortal.cpp:326-393` 的注释原话：「Firmware is ~1.2 MB, so it is never buffered」）。
- 上传路径：`finish()` 调 `Update.end(true)`，成功才回 200 `{"ok":true,"bytes":N,"message":"写好了，板子重启进新固件"}`，然后 `client.flush(); client.stop(); delay(600); ESP.restart()`（`src/HttpPortal.cpp:389-392`）。
- 拉取路径：不是当场重启，`Ota::scheduleReboot(1800)` 记一个时刻，`loop()` 里 `Ota::rebootDue()` 到点再 `ESP.restart()`（`src/PortalRoutes.cpp:1255`、`src/Ota.cpp:165-169`、`src/main.cpp:334-340`）。这样那条 HTTP 回答能先发出去。
- 进度上限：整轮 `OTA_TIMEOUT_MS` 900 s，单次读的空档 `OTA_IDLE_MS` 25 s（`include/Config.h:408-412`）。超时留这么大是因为「经中继 + EdgeOne 拉 1.2 MB 实测只有 6–10 KB/s，旧的 120 s 上限把它杀在半路」——真正抓死连接的是 IDLE。

### 5.4 回退与启动决定（读代码，不是 ESP-IDF 默认值）

这条得说清楚，容易想当然：

- **选槽的唯一一处**：Arduino `Update` 类在 `end()` 收尾时，先把押着没写的那 16 字节头部补上，`_partitionIsBootable()` 确认首字节还是镜像 magic，然后 `esp_ota_set_boot_partition(_partition)` 写 otadata，失败则 `_abort(UPDATE_ERROR_ACTIVATE)`（`Updater.cpp:255-273`）。我们自己的 `src/Ota.cpp` **从不调用** `esp_ota_set_boot_partition()`。
- **写了一半的镜像永远不会被选中**：`Update` 故意把前 16 字节押在 `_skipBuffer` 里，`end()` 之前不落盘，所以断电/拔线只会留下一个「不可启动」的槽，bootloader 继续选旧的（`Updater.cpp:188-207`，注释原话：「Stash the first 16 bytes of data … so that partially written firmware will not be bootable」）。
- **没有应用层回滚**：`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE` 在 `esp32-s3-napt` 的生成配置里是关的（`# CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE is not set`，同一份里 `# CONFIG_APP_ROLLBACK_ENABLE is not set`；那份 `sdkconfig.esp32-s3-napt` 是构建产物、被 `.gitignore:32` 挡着，克隆下来没有，所以这里不给行号——想要就 `Select-String -Path sdkconfig.esp32-s3-napt -Pattern ROLLBACK`），仓库里两份受版本控制的 `sdkconfig.defaults` 也都没有放开它，代码里也没有 `esp_ota_mark_app_valid_cancel_rollback()`；`README.md:362` 只是「要不要打开」的提案。所以**「新固件起不来会自动回滚」是错的**——能回旧槽的前提是「新镜像压根没写成功」，不是「写成功了但起不来」。写成功但运行即 panic 的镜像会一直跑下去，直到你再传一次。
- 换槽成功的自证：`/api/ota` 的 `running` 变了、`build` 行跟着变（`include/BuildStamp.h` 每次编译重写，别信 `__DATE__`），以及 `/api/status` 的 `uptime` 归零（`README.md:463-470`）。

### 5.5 浏览器里看到什么

`/ota`（`src/OtaPage.cpp`）三张卡：

- **这台板子**：当前槽 / 固件版本 / 槽大小 / 下一个槽 / 编译于，全来自 `GET /api/ota`（`{"running","version","slot_bytes","next_slot","next_bytes","free_heap","build"}`，`src/Ota.cpp:102-122`）。
- **传一个固件**：选文件 → 「上传并重启」→ 「已传 N%（X / Y）」。用 XHR 不用 `fetch`，因为 `fetch` 报不了上传进度，而一个 1.2 MB 的 POST 走热点需要进度条（`src/OtaPage.cpp:104-105`）。成功显示「写好了，板子正在重启…」，6 s 后跳回 `/`；非 200 显示「失败：」+ 前 200 字节（板子回的 JSON 里就是上面那些错误串）；连接断了显示「连接断了，再试一次」。
- **从仓库拉**：先显示仓库状态，`仓库：<host> · 已配 key` 或「仓库没配 key（`include/Secrets.h` 里的 `SECRET_BOARD_KEY`），只能手动传固件」；点了先 `confirm`，跑起来显示「板子正在下载并校验…」，成功「已安装 `<version>`，正在重启…」并 20 s 后刷新，失败「没装上：`<message>`」（`src/OtaPage.cpp:120-131`）。

## 6. 带数据升级

### 6.1 什么活下来

- **OTA**（写空闲 app 槽）：除了被写的那 4 MiB，flash 上什么都没有动。`nvs`、`phy_init`、`otadata`（只有选槽指针）、`littlefs` 7 MiB、`coredump` 全部原样。所以 WiFi 密码、AI key、已发布页面、知识库、工作流都在。
- **USB 烧 S3**：`pio run -t upload` 写 bootloader（`0x0`）+ 分区表（`0x8000`）+ app（写进 `0x20000`，实测一次真实写入是 `Wrote 2404016 bytes @0x00020000`，`CHANGELOG.md:39`）。`0x9000` 之后的 NVS 和 `0x820000` 之后的 LittleFS 不在写入范围里，一样保留——**前提是分区表没变**。
- **分区表变了**（比如改了 `littlefs` 的偏移或大小）：`nvs` 那几样会因为偏移对得上而还在，LittleFS 挂不上。挂不上不致命：`StorageService` 打 `[storage] littlefs unavailable - running without persistence` 继续开机（`src/main.cpp:216-218`，注释理由：拒绝启动比降级更糟），但持久化的东西都要重建。
- LittleFS 的挂载是 `LittleFS.begin(true, "/littlefs", 10, "littlefs")`——第一个 `true` 就是 **formatOnFail**（`src/StorageService.cpp:245-251`，注释：「False keeps the board bootable when the partition is missing entirely (an old table), which is a different failure from a corrupt filesystem」）。所以「文件系统坏了」和「分区表里根本没有这块地方」是两种结局：前者下次开机会被格式化掉、然后照常挂载（原来存的东西没了），后者永远挂不上、只能改分区表。

### 6.2 什么会丢

- **C5 的 WiFi 凭据不持久化**。`net_sta_connect()` 只把 SSID/密码塞进内存里的 `wifi_config_t` 再 `esp_wifi_connect()`，没有一个字节写 NVS（`firmware/c5/main/net_sta.c:243-288`）；`net_sta_disconnect()` 只是把本地缓冲清零（`:290-302`）。所以 **C5 只要复位（含每次烧录、每次 `mode=reset`）就得重新 `POST /api/c5/connect`**。S3 侧热点不会因此断——两条独立的网。
- **内存里的一切**：聊天记录、AI 看过的那张图、agent 会话、PSRAM 里的页面——重启即空（`README.md:197`）。页面要留下就先让 agent `page_write` 同步到仓库。
- **清 NVS 才丢的**：`POST /api/wipe?nvs=1` 会清 `netcfg`（WiFi 凭据）、`aikey`（AI key 与通道地址）以及 TFT 时代留下的 `touchcal`，然后在 900 ms 后重启（`src/PortalRoutes.cpp:3249-3300`）。三处都是整命名空间 `prefs.clear()`，不依赖键名。不带 `nvs=1` 的 wipe 只清内存。
- **S3 的 STA 上不了网时的表现**：不影响热点与劫持演示，`uptime` 照常涨（`README.md:237`）。

### 6.3 升完核对

1. `GET /api/ota`：`running` 是不是换了槽、`version` 与 `build` 是不是新的（`src/Ota.cpp:102-122`）。
2. `GET /api/status`：`uptime` 应该从 0 起；`c5link.ready` 与 `state` 是不是还 `ready`（C5 的凭据理论上不受 OTA 影响，因为它根本不该被复位）。
3. 串口：`[boot] ready - join the AP and open any site`，没有 `[storage] littlefs unavailable`。
4. `/setup`：已保存的上游 SSID 还在、AI key 的掩码还在（存在 `netcfg` / `aikey` 命名空间，`README.md:223`）。
5. 如果换了分区表：确认 `/api/ota` 的 `slot_bytes` 是 4194304。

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
| `/api/ota` 400「这个固件写不进去」 | 镜像 > 4 MiB，或分区表还是旧的单工厂槽 | 换配套固件；旧表先走一次 USB 烧录（`README.md:468`） |
| 上传 200 了但版本没变 | `Update.end()` 没过（串口有 `[ota] Update.end failed:`），或选中的槽没变 | 看串口与 `/api/ota` 的 `running`；别指望自动回滚（§5.4） |
| `/ota` 403 | 不是管理员 / 没登录 | 用管理员账号登录（`docs/ROUTES.md:12`） |
| `/api/ota/pull` 502「仓库里还没有这个环境的固件」 | `env` 对不上（`OTA_FW_ENV`）或仓库没发布 | 确认 `env=napt`/`n16r8`，先 `python tools\publish_fw.py`（`README.md:471-483`） |
| 拉固件中途「download stalled」 | 上行断了，`OTA_IDLE_MS` 25 s 到点 | 换个上行再试；重试会从头写干净，槽里不会留半个镜像 |
| 开机日志有 `[storage] littlefs unavailable` | 分区表里没有 `littlefs` 这一行，或标签对不上（`src/StorageService.cpp:245-251`） | 文件系统损坏时 `formatOnFail=true` 会自愈，分区缺失不会；先确认烧的是配套的分区表，仍不行见 §8 第 8 条 |

## 8. 未确认

1. ~~**「两个 3 MB 槽」这句注释**~~：**已定（2026-12-09）**——按 `partitions_ota.csv:35-36` 的 4 MiB 定稿，`tools/publish_fw.py` 的 `SLOT_BYTES`、`include/Ota.h`、`include/Config.h`、`src/OtaPage.cpp`、`README.md`、`platformio.ini` 都已改成 4 MiB。`ARCHITECTURE.md` 里「若固件仍 <2.4 MB 可缩到 3 MB 槽」那段是 Phase 3 的提案，已标注不落地——分区表只能离线写，为省 1 MiB 换一次 USB 烧录不划算。
2. ~~**`ARCHITECTURE.md`（§3.5 分区表）与真正落地的 `partitions_ota.csv` 不一致**~~：**已改（2026-12-09）**——§3.5 现在就是 `partitions_ota.csv:31-38` 那张表（`nvs 0x9000/16 K`、`phy_init 0xd000`、`otadata 0xe000`），并多列出两段没有分区声明的区间（`0x10000` 那 64 K、表尾到 16 MB 那 512 K）。
3. ~~**COM8 到底是哪颗桥**~~：**已定（2026-12-09）**——`Win32_PnPEntity` 列出 COM8 = `USB-Enhanced-SERIAL CH343`、COM9 = `USB-SERIAL CH340`；`platformio.ini:61-65` 写着「CH343 桥在 UART0 上」并给 `esp32-s3-n16r8` 设了 `ARDUINO_USB_CDC_ON_BOOT=0`，所以 n16r8 的 `Serial` 走 UART0 进 CH343，原生 USB-Serial/JTAG（`303A:1001`）只属于 `esp32-s3-napt`（`=1`）。`README.md:85` 已按这个事实改写。
4. **`esp32-s3-n16r8`（Arduino 预编译 IDF）的 bootloader 到底带不带 rollback**：生成配置里那句 `is not set`（见 §5.4 第一条，同样不给行号）只证明 NAPT 那套关着——`esp32-s3-n16r8` 用的是 Arduino 预编译的 bootloader，配置不在本仓库里。要 settle：从板子读回 bootloader 二进制（`esptool read_flash 0x0 <n> bootloader.bin`）查 `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`，或看 Arduino 包里的 `bootloader` 预编译配置。
5. **`[boot]` 到 `[boot] ready` 的墙钟时间**：要 settle 就是抓一份带 `time` 过滤器的完整启动日志（`platformio.ini:33` 已经装了这个过滤器）。
6. **`firmware/c5/README.md:70` 说「尚未编译验证（工具链 14.2.0 安装中）」**，但 `firmware/c5/build/esp32c5_coproc.bin` 有 968 688 B。那个镜像来自哪一版源码，未确认。要 settle：比对 `firmware/c5/build/` 里 `.ninja_deps`/源文件 mtime，或直接重编一次看是否逐字节一致。
7. **C5 分区表没有仓库内的 csv**：偏移是 IDF 生成器分配的，仓库里只留了产物（`firmware/c5/build/partition_table/partition-table.bin`）。要不要把表固化成项目内文件，未确认；这会影响「C5 做 A/B」那一步能不能复现。
8. **`partitions_napt.csv` 是否存在**：`README.md:114` 说 IDF 那套要一个项目内的 csv，但仓库根目录只有 `partitions_ota.csv`，`platformio.ini:78` 也已经指向它。未确认那句是遗留还是另有所指。
9. **`ARCHITECTURE.md:235` 的复位等待写 1200 ms**，而代码是 `kBootWaitMs = 2200`（`src/C5Link.cpp:159-162`，注释：「2200 ms, not 1200: at 1200 the very first rung came back ESP_ERR_INVALID_RESPONSE」；`ROADMAP.md:174-175` 记录了这次改动）。本文按 2200 ms 写。
10. **板上正在跑的固件**：`CHANGELOG.md:20` 说 12 小时长稳占着硬件，本文的镜像大小全来自磁盘上的 `.pio/build/`，与板上那一份是否逐字节相同，未确认。
