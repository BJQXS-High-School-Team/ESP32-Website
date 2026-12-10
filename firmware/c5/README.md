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
    uplink_netif.c/.h   给 S3 用的 lwIP netif（10.7.0.1/30）+ NAPT + portmap
    port_forward.c/.h   入站 TCP :80 的哑管道（原始 TCP API，每连接一个任务）
    tcp_relay.c/.h      出站中继 :1080（S3 把"走 C5 出口"的请求交给它）
  components/           预留：自研组件（现阶段为空）
protocol/               ../protocol（S3/C5 共同编译，纯 C，无 Arduino/无 IDF 依赖）
```

## 与 S3 的约定

线协议见 `../protocol/proto_codec.h` 与 `ARCHITECTURE.md` §3.4。
尺寸断言在编译期强制：`proto_ack_t 4`、`proto_sta_state_t 44`、`proto_scan_entry_t 42`、
`proto_connect_req_t 104`、`proto_ipinfo_t 20`、`proto_link_stats_t 32`、`PROTO_MAX_FRAME 1034`。

C5 的 SDIO slave 引脚由 `sdio_slave_pins.h` 固定为 CLK 9 / CMD 10 / D0 8 / D1 7 / D2 14 / D3 13，
与 GOAL §3 的接线表一致，`sdio_link.c` 里有编译期断言守着这件事。

## 从 LAN 进来：TCP :80 的哑管道

S3 只开 AP 的时候，从同一个 Wi-Fi 访问板子必须靠 C5：它在自己的 STA 地址上监听
`:80`，每来一个连接就 `tcp_connect()` 到 `10.7.0.2:80`（S3 的 C5 netif 地址），
然后两个方向对拷字节。整个文件不看 HTTP，也不知道自己在转发什么。

写成用户态代理而不是纯 `ip_portmap_add()` 是有原因的：portmap 的 DNAT 把 SYN 交给
S3 之后，S3 的回包按自己的默认路由出去，源地址是 S3 的地址而不是 C5 的租约地址，
客户端看到 SYN-ACK 的源不对就直接丢弃——表现是"连得上、就是没有响应"。`UPLINK_PORTMAP_INBOUND`
留着那条路（默认 0）只作复现用。

踩过的坑，按代价从大到小：

1. **`CONFIG_LWIP_TCPIP_CORE_LOCKING` 必须是 `y`**（`sdkconfig.defaults` 里已固定）。
   不是 `y` 的时候 `LOCK_TCPIP_CORE()` 展开成空语句，转发任务和 tcpip 线程会同时改同一个
   pcb，最终在 `tcp_out.c` 里对着已经 free 的 segment 解引用，`Load access fault`，
   `MTVAL` 是 `0xa0…` 这类堆毒化值。
2. **uplink netif 必须带 `NETIF_FLAG_ETHARP`**：`ethernet_input()` 在缺这个 flag 时
   `goto free_and_return`，入站 IPv4 帧整包丢弃（日志里 SYN-ACK 已经"到了"）。
3. **`tcp_connect()` 要真 `ip_addr_t`**：把 4 字节 `ip4_addr_t` 强转成 `ip_addr_t*` 时地址字节
   是对的、SYN 能发出去，但 `ip_addr_set()` 会拷进越界的 `type`，于是
   `ip_addr_eq(&pcb->remote_ip, ip_current_src_addr())` 永不成立，回包被丢。
4. **`tcp_bind_netif(pcb, NULL)` 要在 `tcp_connect()` 成功后立刻调**：`tcp_input()` 会跳过
   `pcb->netif_idx` 与入包 netif 不一致的 pcb。
5. **连接结构体放堆上、由 tcpip 线程释放**（`tcpip_callback_with_block(release_conn_cb, …)`）：
   放栈上会被 `vTaskDelete()` 在 lwIP 还在回调里时释放。

验收：`tools/c5_inbound_check.py`（PC 侧）比对"直连 S3"与"经 C5 租约地址"两条路的
状态码与字节数；实测 6,078 B 的 `/` 完全一致，30 次连续连接无一失败。

## 当前状态

- 能编、能烧、能跑：`tools/c5_build.py`（IDF 5.5）→ `tools/c5_flash.py`（经 S3 的 SDIO 写 C5）。
- 出站中继 `:1080`（`tcp_relay.c`）与入站转发 `:80`（`port_forward.c`）都在跑。
- NAPT 与 portmap 已生效（`apply napt=1 live=1 addr=<租约> add=1`），但入站不走 portmap。
- **没有**做的事：上电不自动重连 Wi-Fi（`net_sta_connect()` 只在收到命令时跑，凭据只在 RAM，
  所以 C5 复位后要重新 `POST /api/c5/connect`）；没有 OTA 分区；没有省电。
