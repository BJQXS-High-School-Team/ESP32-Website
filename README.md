# IFLYTEK TRACE · ESP32-S3 版「DNS 劫持 + 请求抓包」控制台

把一块 ESP32-S3 做成一台**便携式中间人演示终端**：它开一个热点，把连上来的设备的所有 DNS 请求指回自己，接管 `443/80` 端口，实时记录每一条请求，并用自签 CA 让浏览器把 `https://www.iflytek.com` 的请求交出来。板子没有屏幕——所有画面都在客户端浏览器里（`/` 看板、`/api/log` 与 `/api/status`、`/ai` 对话、`/agent` 工具控制台）。

- 硬件：ESP32-S3 N16R8（16 MB Flash / 8 MB PSRAM）**无显示**；V2.0 起再挂一颗 **ESP32-C5** 当 Wi-Fi 协处理器（SDIO 4-bit，见 §2、`GOAL.md` §3）
- 烧录：S3 只用板载原生 USB（D+/D-，GPIO19/GPIO20），无需 USB-TTL；C5 走它自己的 USB-Serial-JTAG
- 工程：S3 = PlatformIO / Arduino framework（`env:esp32-s3-n16r8`、`env:esp32-s3-napt`）；C5 = 独立 ESP-IDF 5.5 工程 `firmware/c5`（见 `firmware/c5/README.md`）
- 架构：`ARCHITECTURE.md`（双 SoC 分层、SDIO 线协议、数据契约）；阶段计划与验收 `ROADMAP.md`；旧代码资产盘点 `LEGACY_INVENTORY.md`
- **文档索引：[`docs/README.md`](docs/README.md)**——安全/内存/存储/云四份审计，`docs/ROUTES.md` 是每个板载路径的门与行为，`docs/CLOUD-SYNC-PROTOCOL.md` 是板子↔服务器的唯一契约
- 板载网页：捕获面板 `/`（顶部导航直达聊天室、AI、配置）、设备配置页（`www.iflytek.com` / `/setup`）、局域网聊天室 `/chat`、AI 对话 `/ai`（SSE 流式）、板内 agent `/agent`、网页仓库 `/cloud`、街机厅 `/play`、在线升级 `/ota`
- V2 新增的页面（都在管理员门后）：应用工作台 `/studio`（项目/文件/版本/发布/草稿预览）、定时任务 `/workflows`、应用统计 `/apps`、备份 `/backup`（导出、上传、预演恢复）；发布的页面在 `/p/<名字>`，应用沙箱在 `/a/<项目>/<文件>`
- 不含任何密钥：仓库里没有 API key、没有私钥、没有别人的 SSID；证书在首次编译时本地生成（`certs/` 与 `include/PortalCerts.h` 已 gitignore），key 用 `/setup` 页写进板子或放进 `include/Secrets.h`

![配置页](docs/config-page.png)

---

## 1. 它能截到什么，截不到什么

| 流量 | 能否看到 | 说明 |
| --- | --- | --- |
| DNS 查询（UDP 53） | ✅ 完整域名 | 通配应答，任何域名都指回 `192.168.4.1`，只记录 A 类真实查询 |
| TLS ClientHello（TCP 443） | ✅ SNI / 版本 / 密码套件 / ALPN / JA3 | 握手第一包本来就是明文 |
| DoT（TCP 853） | ✅ SNI / JA3 | 同样被中继放行，查询内容仍是密文 |
| HTTPS 请求行、Host、User-Agent | ⚠️ 需在客户端装 CA | 该行在 `/monitor` 里带 `*` 标记，表示已解密 |
| HTTP 请求（TCP 80） | ✅ 完整 | 含热点的连通性探测，会 302 到面板 |
| HTTP/3（QUIC，UDP 443） | ❌ | 固件不处理 UDP 443，浏览器会回落到 TCP |
| 证书固定（pinning）的 App | ❌ | 会直接握手失败，只能在日志里看到失败 |
| 装 CA 后的正文/表单内容 | ❌ | 只读第一行请求头，不做完整代理与内容解密 |
| 其它网站的访问（放行） | ⚠️ 只看到目的地 | 默认 env：其余域名（含 `mail.`、`sso.` 等 iflytek 同名域）走 TCP 中继原样透传，日志里记一条绿色 `PASS`；`esp32-s3-napt` env：NAPT 直接路由，只显示 `NAT`，看不到逐条目的地。两者都不解密内容 |

设计目标是**演示 DNS 劫持 + 请求可视化**：只有 `www.iflytek.com`（HTTP 与 HTTPS 都算）落到板子上被记录并回设备配置页（见 §6），同域的 `mail.` / `sso.` / apex 等名字照旧走真实服务器；访问板子自己的地址得到面板/配置/聊天/AI；**其余网站全部放行**，由板子按 Host/SNI 中继到真实服务器，见 §6「其它网站怎么办」。

## 2. 接线

V2.0 的板子是**两颗 SoC**：S3 做全部业务（DNS 劫持、门户、AI、Web），C5 只当 Wi-Fi 协处理器（扫描 / 连上游 / 第二套射频，把 IPv4 包经 SDIO 塞给 S3）。S3 的 2.8" 屏和触摸已经在 V2.0 移除，那些引脚现在归 SDIO 用。

**S3 ↔ C5：SDIO 4-bit**（引脚是芯片固定的，不能在 `Config.h` 里改；依据 `GOAL.md` §3、IDF `components/soc/esp32c5/include/soc/sdio_slave_pins.h`）

| 信号 | C5 侧（SDIO slave，固定） | S3 侧（SDMMC host，默认） | 说明 |
| --- | --- | --- | --- |
| CLK | GPIO9 | GPIO11 | 时钟，先跑 20 MHz 再往 40 MHz 试 |
| CMD | GPIO10 | GPIO12 | 命令线 |
| D0 | GPIO8 | GPIO10 | 数据 0 |
| D1 | GPIO7 | GPIO9 | 数据 1 |
| D2 | GPIO14 | GPIO13 | 数据 2 |
| D3 | GPIO13 | GPIO14 | 数据 3 |
| GND | GND | GND | 必须共地，飞线尽量短 |
| EN / RST | EN | GPIO42 | S3 拉低即可硬件复位 C5（C5 死机时的最后手段） |

- C5 的 SDIO 引脚是**芯片内部固定**的（`sdio_slave_pins.h`），改不了；S3 侧可以换，改 `Config.h` 的 `PIN_SDIO_*` 即可，但四根数据线必须是同一组 IO_MUX 直连引脚。
- 上电顺序无所谓：S3 先起，`C5Link` 会一直探测；C5 起来后主动发 `HELLO`。
- 线协议（magic `0xE5D1`、8 字节头、CRC-16/CCITT、1024 字节负载上限）见 `protocol/proto_codec.h`，PC 端单测在 `tests/host/`。
- C5 的 Wi-Fi 天线要离 S3 的天线远一点（≥3 cm），两颗 2.4 GHz 射频同板时这是最容易踩的坑。

**S3 自己的接口**：只有原生 USB（D+/D-，GPIO19/GPIO20），烧录与串口共用这一条，不需要 USB-TTL。

## 3. 编译与烧录

```powershell
# pio 不在 PATH 时用 %USERPROFILE%\.platformio\penv\Scripts\pio.exe
pio run                     # 编译（首次会联网拉 Adafruit 库，并自动生成演示证书）
pio run -t upload           # 走原生 USB 烧录（自动找 COM 口）
pio device monitor -b 115200
```

要点：

- 仓库里**没有任何密钥**：`certs/` 与 `include/PortalCerts.h` 由首次编译自动生成（`tools/gen_certs_pio.py`），AI 的 key 要么在 `include/Secrets.h`（`copy include\Secrets.example.h include\Secrets.h` 后填，已 gitignore），要么开机后到 `/setup` 页粘贴（存 NVS，换机器/重烧都不丢）。
- **想把 key 编译进固件**（每次烧录都自带、不用再进 `/setup`）两种做法：
  ```text
  1) 本地文件（推荐，不进仓库）
     copy include\Secrets.example.h include\Secrets.h
     然后填 #define SECRET_AI_API_KEY "user_..."

  2) 写进 platformio.ini 的 build_flags 末尾（注意引号要转义）
     build_flags =
       -O2
       -D ARDUINO_USB_MODE=1
       ...
       -D AI_API_KEY=\"user_...\"
  ```
  `Config.h` 里那行 `AI_API_KEY` 已经用 `#ifndef` 包住，所以 ini 里的 `-D` 会盖掉它。运行时优先级仍是 **NVS（`/setup` 填的）> `Secrets.h` > `Config.h` > `-D`**，`/api/status` 的 `ai.source` 会告诉你这次真正用的是哪一个（`nvs` / `secrets` / `config` / `none`）；想改用编译期那个，先在 `/setup` 点「清除」把 NVS 里的旧 key 删掉。

- 板子插上后出现的是 **CH343 桥**（`USB-Enhanced-SERIAL CH343`，本机是 **COM8**），S3 的 `Serial` 走 UART0 进这颗桥——所以**打开 COM8 就等于按了一次复位**（DTR/RTS 接了 EN/GPIO0）。硅片自带的 **USB-Serial/JTAG**（VID:PID `303A:1001`）只有 `esp32-s3-napt` 那套（`ARDUINO_USB_CDC_ON_BOOT=1`）才把控制台挪过去；`esp32-s3-n16r8` 是 `=0`，插原生 USB 口看不到日志。C5 的 CH340 是另一个口（本机来回在 **COM7 / COM9** 之间变，取决于谁先枚举），别烧错：
`tools/c5_flash.py` 会问 Windows 要 CH340 的端口号，也可以用 `ESP32_C5_PORT` 指定。
- 自动进下载模式失败时：按住 **BOOT** → 点一下 **RST** → 松开 BOOT，再执行 `pio run -t upload`。
- **`esp32-s3-napt` 那套**把 `Serial` 重定向到原生 USB CDC（`ARDUINO_USB_CDC_ON_BOOT=1`），`src/main.cpp:177` 留了 1.2 s 等枚举，避免开机日志丢失；`esp32-s3-n16r8` 不重定向（见上一条，它走 CH343）。
- 分区用 `partitions_ota.csv`：`otadata 0xe000`、`app0 0x20000/0x400000`、`app1 0x420000/0x400000`（A/B 两个 4 MiB app 槽）、`littlefs 0x820000/0x700000`、`coredump 0xf20000/0x60000`。当前固件约 2.4 MB（`esp32-s3-n16r8`，占 4 MiB 槽的 57% 左右）、NAPT 版约 2.2 MB（52% 左右）——具体数字以每次 `pio run` 末尾那两行为准，这里只说明余量还有一倍多。**从 `huge_app.csv` 换过来的板子必须走一次 USB 烧录**（分区表只能离线写），之后就能用 `/ota` 在线升。
- 两块板子的固件不是同一份：`esp32-s3-napt` 的固件只认 `env=napt` 的包，`esp32-s3-n16r8` 的只认 `env=n16r8`（`OTA_FW_ENV` 按编译宏自动选），仓库那边两个 env 各存一个 `.bin`。

### 两套编译环境：`esp32-s3-n16r8`（默认）与 `esp32-s3-napt`

| env | framework | AP 下的客户端能否借板上网 | 除 `www.iflytek.com` 外的流量 |
| --- | --- | --- | --- |
| `esp32-s3-n16r8` | `arduino`（PlatformIO 预编译 IDF 库） | 不能：`liblwip.a` 里没开 `CONFIG_LWIP_IP_FORWARD` | 用户态 **TCP 中继**（`RelayGateway`），日志里记 `PASS` |
| `esp32-s3-napt` | `arduino, espidf`（IDF **4.4.7** 从源码编 lwIP） | **能**：`CONFIG_LWIP_IP_FORWARD=y` + `CONFIG_LWIP_IPV4_NAPT=y` | 客户端按真实 IP **直连**，板子只做 NAT，`/monitor` 显示 `NAT` |

```powershell
pio run -e esp32-s3-n16r8                    # 默认（Arduino，最稳）
pio run -e esp32-s3-napt -t upload --upload-port COM5   # 带 NAT 的版本
```

两套环境共用同一份 `src/`，差别只有 `include/Config.h` 里由 `CONFIG_LWIP_*` 推出来的 `CAPTURE_NAPT`：

- `CAPTURE_NAPT=1` 时：DNS 只劫持 `www.iflytek.com`，其余名字原包转发给上游解析器并原样回吐（`src/CaptureDns.cpp` 的 `forward()`）；`main.cpp` 在 AP netif 上 `ip_napt_enable()`，日志里出现绿色 `NAT`，`/api/status` 的 `pass.napt` 变成 `true`。
- `CAPTURE_NAPT=0`（默认 env）时：DNS 通配劫持全部 A 记录，非 `www.iflytek.com` 的流量走 TCP 中继（对端看到的是真证书）。

踩过的坑，改 `sdkconfig.defaults` 时注意：

- **PSRAM 必须写 `CONFIG_ESP32S3_SPIRAM_SUPPORT=y`**：IDF 4.4 里 S3 只认这个符号（它会 `select CONFIG_SPIRAM`），单独写 `CONFIG_SPIRAM=y` 会被**静默忽略**，`# CONFIG_ESP32S3_SPIRAM_SUPPORT is not set` 就是这么来的。
- **`CONFIG_LWIP_MAX_SOCKETS` 上限是 16**（Kconfig `range 1 16`），写 20 不会报错，只会被丢掉退回 10。
- **`CONFIG_MBEDTLS_PSK_MODES` 等 5 个 PSK 开关必须打开**：arduino-esp32 的 `libraries/WiFiClientSecure/src/ssl_client.cpp` 整个实现被 `#if !defined(MBEDTLS_KEY_EXCHANGE_SOME_PSK_ENABLED)` 包着，不打开的话这个文件编成空壳，链接期报一串 `undefined reference to start_ssl_client / ssl_init / send_ssl_data`。
- 生成的 `sdkconfig.esp32-s3-napt` 已 gitignore；**改了 `sdkconfig.defaults` 要把它删掉**，PlatformIO 只在文件缺失或比 `build.ninja` 旧时才重新生成。
- 分区表得给 IDF 一个**项目内的 csv**（`partitions_napt.csv`，factory 6 MB + coredump），它不认 PlatformIO 自带的 `huge_app.csv`。
- `src/idf_app.cpp` 提供 `app_main()`：Arduino-as-component 不会自动生成它，缺了链接报 `undefined reference to app_main`。
- 文件名大小写要小心：`include/CaptureDns.h` 原来叫 `DnsServer.h`，Windows 大小写不敏感，IDF 构建会把它解析成 Arduino 自带的 `DNSServer.h`。

## 4. 三分钟演示流程

1. **上电**，浏览器打开 `http://www.iflytek.com/` 看板，四个统计块（DNS / TLS / HTTP / DOT）与最新事件列表就在页面上。
2. **连热点**：`IFLYTEK-DEMO` / 密码 `iflytek123`（2.4 GHz，最多 4 台）。
   - 热点 DHCP 下发的 DNS 就是 `192.168.4.1`，连上即生效；个别设备不认，手工把 DNS 设成 `192.168.4.1`。
3. **在被测设备上打开** `https://www.iflytek.com`：
   - 看板立刻出现 `DNS www.iflytek.com`（命中劫持名单，域名显示为琥珀色）；
   - 紧跟着一条 `TLS` 行：`sni=www.iflytek.com TLS1.2 ECDHE-...-AES128-GCM alpn=http/1.1 ja3=...`；
   - 浏览器随后报证书错误，因为用的是自签 CA。**这一步已经证明劫持成功**。
4. （可选）**装 CA 看明文**：在被测设备上访问 `http://www.iflytek.com/ca.crt` 下载根证书并装成受信任的 CA：
   - Android：设置 → 安全 → 加密与凭据 → 安装证书 → CA 证书 → 选 `ca.crt`；
   - iOS：下载描述文件 → 设置 → 通用 → VPN 与设备管理 安装 → 通用 → 关于本机 → 证书信任设置 → 打开完全信任；
   - Windows：`certutil -addstore -f "ROOT" ca.crt`；
   - macOS：钥匙串访问 → 系统 → 导入 → 始终信任。

   装完再打开 `https://www.iflytek.com`，浏览器会直接渲染**板子自己的设备配置页**（见 §6「设备配置页」），看板上同时多出一行带 `*` 的 `HTTP` 记录：`GET / (decrypted)`。演示结束把这张 CA 删掉即可。
5. **配网（可选）**：在这个配置页里扫描并填上家里路由器的 SSID/密码 → 保存，板子就会自己连上游 WiFi（AP 热点不掉），之后可以做 NTP 对时、也能用 AI 对话。
6. **打开面板** `http://www.iflytek.com/` 可以看到同一份日志的网页版（3 秒自动刷新）。
7. **聊天室**：`http://www.iflytek.com/chat`（只走 HTTP），手机和电脑各自打开就能互发消息，日志里会有 `HTTP /chat`。
8. **AI 对话**：`http://www.iflytek.com/ai`，先在第 5 步配好上游网络，选个模型直接问；回答是板子用 `WiFiClientSecure` 转发 Command Code 的 SSE 流回来的，`/ai?ask=用一句话介绍 ESP32-S3` 可以直接带问题打开。
9. **放行验证**：在被测设备上打开**任意别的网站**（`https://example.com`、百度、学校官网都行）——能正常打开，看板上多一行绿色 `PASS`，`/api/status` 的 `pass.sessions` +1。原理与限制见 §6「其它网站怎么办」。

## 5. 无屏之后：界面在哪

V2.0 的板子没有屏幕，所有可视化都在客户端浏览器里。原来那块 TFT 上画的四件事，现在各有落点：

| 原来在屏上 | 现在在哪 |
| --- | --- |
| 顶栏 + 统计块（DNS / TLS / HTTP / DOT 计数） | `/` 看板头部，3 s 自动刷新；`/api/status` 里有同一份数字 |
| 事件列表（类型色条、`*` 解密标记、`PASS`/`NAT`） | `/` 看板的表格（最近 64 条环形日志）；`/api/log` 是同一份 JSON，agent 的 `capture_recent` 也读它 |
| 详情页（域名、时间、端口、字节数、JA3、ALPN） | 看板每行的「主机 / 请求」列：`info` 字段里就写着 SNI、JA3、ALPN 与端口 |
| 状态行的时钟 / 过滤 / `PASS n` | 看板右上角：运行时长或 NTP 时间、过滤开关、`pass.{active,sessions,bytes,denied}` |

- **没有手势了**：原来的滑动 / 长按 / 三点校准都随触摸控制器一起删掉。浏览器里的等效操作就是点行、点过滤块、翻页。
- **板子仍然可离线操作**：门户、聊天室、AI、`/play` 都在板子上；只有浏览器这个「显示器」需要另一台设备。
- **想恢复一块屏**：不属于 V2.0 范围（`GOAL.md` 明确移除 TFT）。要做就得重新引入面板驱动、把 `TftUi` 的事件源换成 `EventBus` 订阅者，并在 `ARCHITECTURE.md` §2 的 L3 里加一层渲染。

## 6. Web 面板接口

| 路径 | 作用 |
| --- | --- |
| `/` | 捕获面板（HTML，3 秒刷新），顶部一排导航卡片直达 `/chat`、`/ai`、`/agent`、`/play`、`/p`、`/cloud`、`/ota`、`/setup`，下面还有一排子站点卡片 |
| `/setup`、`/config` | 设备配置页（配网 / 状态 / 设备信息，「子站点」区块把板子所有页面都列成十宫格卡片） |
| Host 为 `www.iflytek.com` 的任意路径 | 同一个配置页（`www.iflytek.com` 指过来看到的就是它），同时记一条 HTTP 日志 |
| `/chat` | **局域网聊天室**（仅 HTTP；热点下所有设备共享，消息存在板子 RAM） |
| `/api/chat` | `GET` 全量 / `POST` 表单 `name` + `text` 发消息（仅 HTTP） |
| `/api/chat/<id>` | `GET` 增量拉取（`id` 之后的新消息），前端 1.2 s 轮询用（仅 HTTP） |
| `/api/chat/clear` | `POST` 清空聊天记录（仅 HTTP） |
| `/ai` | **AI 对话页**（仅 HTTP，DeepSeek 风格，SSE 流式），顶部可选 AI 通道与「联网抓取」，`/ai?ask=问题` 可直接提问 |
| `/api/ai` | `POST` JSON `{"prompt":"…","model":"…","provider":"deepseek","tools":true}` → `text/event-stream` 流式应答（仅 HTTP）；`tools` 为真时模型可以自己调 `fetch_url` 抓网页 |
| `/agent` | **板内 agent 控制台**（仅 HTTP）：一个输入框，䬋务调用卡片实时流出来 |
| `/api/agent` | `POST` JSON `{"prompt":"…","provider":"deepseek"}` → SSE：`step` / `tool` / `think` / `text` / `err` / `end`（仅 HTTP），跑在独立任务里，所以下面两个控制端点仍能进得来 |
| `/api/agent/stop` | `POST`（空体即可）立刻停止正在跑的那一轮：置停止位，最迟 0.5 s 收尾 |
| `/api/agent/pause` | `POST` JSON `{"on":true}` / `{"on":false}`：在下一步之前挂住 / 继续（正在生成的那段会先收完） |
| `/api/agent/state` | 共享会话 JSON：`{"running","paused","step","prompt","live","messages":[{role,content}]}`。agent 页刷新后从这里把历史画回来，另一个客户端也能看到「板子正在跑什么、跑到第几步」 |
| `/api/agent/reset` | `POST`：清空板子上那份共享会话（页面上「清空」按钮走这里），所有客户端下次轮询就空了 |
| `/ota` | **固件更新页**：显示当前槽 / 版本 / 下一个槽，直接拖一个 `.bin` 传上去，或者让板子去仓库拉（`POST /api/ota/pull`） |
| `/api/ota` | `GET` 返回 `{"running":"app0","version":…,"slot_bytes":3145728,"next_slot":"app1","next_bytes":…}`；`POST` 原始 `firmware.bin` 字节 → 写进另一个 OTA 槽并重启（`A/B`，失败还能回旧槽） |
| `/api/ota/pull` | `POST`：从 `esp32.zuoqirun.top` 的 `/api/fw/latest?env=napt` 问最新固件，比对 sha256，下载写槽，再把结果 `POST /api/fw/result` 报回去 |
| `/api/duel/join` | `POST`：`{"ok":true,"player":1|2|0,"players":N,"seq":N,"state":{...}}`。两台手机各调一次，先来的当 P1、第二台 P2、再多的当观众（0）；一分钟没动静的玩家自动让位 |
| `/api/duel/state` | `POST` `{"p":1,"taps":37,"win":0}`（可带 `"reset":true` 清空整局）：**只合并发送方那一侧**，所以两台手机同时写也不会互相覆盖；`GET ?since=N` 拿全量，`N` 已经是最新就回 `{"same":true}` |
| `/play` | **街机厅**：十四个小游戏直接烧在固件里，断网也能玩（`/play/neon-drift`、`/play/pulse-grid`、`/play/gravity-well`、`/play/crypt-run`、`/play/neon-break`、`/play/pipe-works`、`/play/stack-tower`、`/play/block-fall`、`/play/lantern-run`、`/play/orbital-siege`、`/play/arcade`，外加四个联机的） |
| `/play/<name>` | 固件里的游戏页：从 flash 内存映射直接发（`no-store`，不写浏览器缓存）；名字不认识就回一页「固件里有哪些」 |
| `/p/<name>` | agent 发布的页面（PSRAM，`page_write` 同一次调用里已经存到服务器，所以断电也回得来）；`/p` 返回已发布列表 JSON |
| `/cloud` | **网页仓库**：列 `esp32.zuoqirun.top` 上的页面，一栏「载入」（拉到 PSRAM，同名的 `/p/<name>` 立刻就有）、一栏「编辑」、底下一个新建框 |
| `/cloud/load?name=` | 从服务器拉到 PSRAM 并存成同名页面，302 到 `/p/<name>` |
| `/cloud/edit?name=` | 打开编辑器（textarea 里是服务器上的原文），提交即覆盖 |
| `/cloud/save` | `POST` 原始正文（`?name=` 给名字，编辑器用 `fetch` 直接发，绕过表单 512 B 上限）：同时 `PUT` 到服务器与写进 PSRAM，回 `{"ok":true,"bytes":N}` |
| `/api/image` | `POST` 原始图片字节（不是表单！）：存进 PSRAM，返回 `{"ok":true,"id":"img1","bytes":N,"type":"image/jpeg"}`；下一次 `/api/ai`、`/api/agent` 带 `"image":true` 就把它当多模态图片发出去 |
| `/web` | **网页代理首页**：一个地址栏 + 几个快捷站点 + 这一版的限制说明（离线页面，不碰网络） |
| `/<scheme>://<host>/<path>` | **路径式代理**（ghproxy 形状）：`/https://example.com/a`、`/http://host/a`；`/raw/…` 不瘦身、`/text/…` 只留文字、`/fresh/…` 跳过缓存。被代理页里的 `href`/`src`/`action`/`srcset` 与 CSS 的 `url()` 全部改成同一形状，所以点链接、开图片都还在代理里 |
| `/web/r?u=<urlencode>` | 老形状：解出 `u`、补 `&text=1`/`&full=1` 后 302 到上面的路径式地址（书签仍然能用） |
| `/api/status` | 设备状态 JSON（固件/运行时长/热点/上游/堆/捕获计数，`pass` 段是中继计数） |
| `/api/scan` | 扫描附近 2.4 GHz 网络，返回 `[{"ssid","rssi","secure"}]`（阻塞 1–3 s） |
| `/api/wifi` | `POST` 表单 `ssid` + `pass`：写入 NVS 并存进内存，随即开始连接；空 SSID 返回 400 |
| `/api/wifi/forget` | `POST`：清除已保存的上游网络 |
| `/api/aikey` | `POST` 表单 `key`：把 API key 写进 NVS（空值即清除，上限 200 字节） |
| `/api/log` | 捕获日志 JSON（`kind/host/peer/port/hits/info`） |
| `/api/clear` | 清空日志 |
| `/api/wipe` | `POST`：把板子上存着的东西一次清掉——PSRAM 里的网页、聊天记录、AI 看过的那张图、agent 的共享会话、抓包 ring；加 `?nvs=1` 连 NVS 里的两处（WiFi 凭据 `netcfg`、AI key `aikey`）一起清，清完自动重启 |
| `/ca.crt` | 下载根证书（`application/x-x509-ca-cert`） |
| `/favicon.svg` | 内置站点图标（`image/svg+xml`） |
| 其它任意路径 | **中继放行**：Host 不是本机时把连接拼到真实服务器（TLS 端到端），日志里记一条绿色 `PASS` |
| `/generate_204` 等探测路径 | 302 到 `http://www.iflytek.com/setup`，触发系统「登录网络」提示并直接落到配置页（探测路径永远不被放行，否则提示就弹不出来） |

> 页面里所有超链接都写成 `http://www.iflytek.com/<path>` 的绝对地址（统一走 `include/Config.h` 的 `SITE_HOST` / `SITE_ORIGIN`），不再出现 `http://192.168.4.1/...`；热点 IP 只在纯文本状态信息里出现。agent 通过 `page_write` 发布的 `/p/<name>` 页面在落盘前也会把 `http://192.168.4.1` 折叠成 `http://www.iflytek.com`。

### 浏览器缓存：一条都不写（2026-12-08 起）

板子不再给浏览器任何可缓存的副本：每一个响应（明文 `:80`、TLS `:443`、内置游戏页、agent 页面、`/cloud`、被改写的代理页）都带 `Cache-Control: no-store`，不发 `ETag`，也不答 `304`。

理由很直接：这份固件改得太频繁，而页面嵌着实时计数，缓存下来的那一份既可能过期、又会在刷完固件后让人以为"没生效"。代价是每次刷新都要回源付一次 TCP 握手（`:443` 还要多一次 TLS），在同一个热点上是几十毫秒，认了。

代码上：`PortalRoutes::Response` 里已经没有 `maxAge`/`etag` 两个字段，`HttpPortal::route()` 与 `TlsPortal::answer()` 也不再接 `If-None-Match`；`src/HttpPortal.cpp` 的 `sendResponseData()` 在 `extraHeader` 没有自带 `Cache-Control` 时统一补 `no-store`（目前没有任何路由自带）。`src/WebProxy.cpp` 转发外部资源时同样不写 `max-age`——PSRAM 里那份缓存还在，它省的是回源，不是浏览器的事。

### 设备配置页：`www.iflytek.com`

访问 `http(s)://www.iflytek.com` 时返回的不是“请求已被捕获”，而是**固件自带的设备配置页**：

- 模板在 `src/ConfigPage.cpp` 的 `kTemplate`（约 13 KB，单文件、零外部请求：不引 CSS/字体/远程脚本/远程图片，唯一图标走板载 `/favicon.svg`）；
- 顶部三宫格是实时状态：上游 WiFi（SSID / IP / 信号）、本机热点（SSID / IP / 客户端数）、运行时长与固件标识；
- WiFi 表单支持**扫描附近网络**（点 chip 直接填 SSID）、密码明文开关、保存并连接、忘记网络；
- **AI 助手**卡片可以粘贴 Command Code 的 API key（存 NVS 命名空间 `aikey`，也可清除），页面只显示掩码 `****后四位`；
- **子站点**区块紧跟在三宫格下面：十张卡片分别指向 `/`、`/chat`、`/ai`、`/agent`、`/p`、`/web`、`/setup`、`/ca.crt`、`/api/status`、`/api/log`，卡片之间用 `grid gap:12px` 隔开、窄屏自动折成一列，每张卡片上直接写着 `www.iflytek.com/...` 的地址；
- 设备表格显示热点地址、已连客户端、上游 IP/信号、已保存网络、空闲堆/最低堆、捕获计数；热点 IP 只作为纯文本出现，链接一律走域名；
- 凭据存在 NVS 命名空间 `netcfg`（键 `ssid` / `pass`），掉电保留、开机自动重连；改完不用重启，`NetManager` 会断开旧链路重连；
- 三个占位符 `@@SSID@@` / `@@IP@@` 在响应时替换成热点名与热点 IP；页面里的 `fetch` 用 `location.origin` 拼绝对地址，HTTP 与 HTTPS 两条路径都能用；
- **只有 `www.iflytek.com` 命中**（大小写不敏感、容忍结尾的根点）。`login.iflytek.com`、`mail.iflytek.com`、裸域 `iflytek.com` 一律放行到真实服务器，不会被这套 demo 接管；
- 改页面：直接编辑 `kTemplate` 里的 HTML → `pio run -t upload`；
- 想在电脑上先看效果：`python tools/preview_page.py` 会从 C++ 源码里把 HTML 抠出来、注入一份假的 `/api/status` 数据，写成 `docs/config-page.html`（截图见 `docs/config-page.png`）。

### 板子自己能不能上网？

- 射频是 **AP + STA 并存**（单 2.4 GHz 分时），所以在配置页里存好路由器之后，**板子自身**可以联网：NTP 对时、AI 对话、以后做 OTA 都能用，热点与门户照旧工作；
- **AP 下的客户端能不能借板子上网，取决于编的是哪个 env**：
  - `esp32-s3-n16r8`（默认）：不能。Arduino-ESP32 官方预编译库没开 `CONFIG_LWIP_IP_FORWARD`（`liblwip.a` 里导不出 NAPT 符号），这种情况下放行走用户态中继；
  - `esp32-s3-napt`：能。lwIP 从源码编译，NAPT 打开后 `192.168.4.0/24` 直接被 NAT 到 STA 侧，客户端按真实 IP 上网，板子不再逐条搬字节；
- **WPA1 也能连**：Arduino 核心把 STA 的最低安全等级写死成 `WIFI_AUTH_WPA2_PSK`（`WiFiSTA.cpp:118`，`begin()` 在 `:244` 直接把它塞进 `threshold`），只支持 WPA-PSK 的老路由器会被扫描阈值挡掉、`begin()` 只会超时；`NetManager::startSta()` 里改成 `WiFi.setMinSecurity(WIFI_AUTH_WPA_PSK)`，WPA1/WPA2/WPA3 都放行，纯开放网络仍被拒；
- **老客户端也能接入热点**：核心的 `softAP()` 同样写死 `WIFI_AUTH_WPA2_PSK`（`WiFiAP.cpp:160`），WPA1-only 的手机在关联阶段就会被踢掉；`NetManager::begin()` 起来后把 AP 配置改成 `WIFI_AUTH_WPA_WPA2_PSK` + `WIFI_CIPHER_TYPE_TKIP_CCMP`，串口会打 `[ap] authmode=4 cipher=5 (3=WPA2, 4=WPA/WPA2 mixed)` 作为证据，WPA2 客户端不受影响；
- 上游连接失败（密码错 / 5 GHz-only / 信号弱）不会影响热点与劫持演示，`/api/status` 的 `uptime` 照常往上走。

### 其它网站怎么办：默认全部放行

只有 `www.iflytek.com` 被劫持到板子里；**其余网站全部放行**，两条实现路径按 env 自动切换：

**A. `esp32-s3-napt`：真路由（推荐，速度是 Wi-Fi 级的）**

- DNS 只把 `www.iflytek.com` 答成 `192.168.4.1`，其余查询原样转发给上游解析器（`WiFi.dnsIP(0)`，拿不到时回落 `223.5.5.5`），把上游应答一字不改回吐给客户端——所以客户端拿到的是**真实 IP**；
- 板子在 AP netif 上 `ip_napt_enable()`，源地址改写后从 STA 侧发出，回包再改回来；客户端看到的是「连热点就能上网」；
- 看板上显示绿色 **`NAT`** 徽标，`/api/status` 里 `pass.napt=true`；
- **代价：放行流量不再终结在板子上，日志里就看不到它们的 SNI / Host**。要同时保留可视性，只能对 `www.iflytek.com` 继续留门户（现在的做法），或者上 `esp_wifi_set_promiscuous` 抓帧自己解。

**B. `esp32-s3-n16r8`：用户态中继（默认，能看能记）**

- DNS 仍然把每个 A 记录都答成 `192.168.4.1`（劫持率 100%，演示才有料），客户端于是把连接打到板子上；
- 板子看这次连接的 `Host`（HTTP）或 ClientHello 里的 **SNI**（TLS），自己用 STA 侧另开一条连接去连真实服务器，把已读到的请求原样回放，然后双向搬字节；
- **TLS 端到端**：板子只搬密文，不终止、不重签，客户端看到的证书仍是真实站点的（真机自检里 `example.com` 拿到的是 `Cloudflare TLS Issuing ECC CA 3` 签发的证书）；
- 只有 Host 是本机（热点 IP `192.168.4.1`、`192.168.4.*`、热点名、`www.iflytek.com`、以及板子的 STA IP）或者命中系统探测路径（`/generate_204` 等）才留在本地，所以「登录网络」提示照样弹、演示页照样进；
- 看板上这类连接标成绿色 **`PASS`**，`/api/status` 里对应 `pass.{active,sessions,bytes,denied}`；
- 并发 4 条连接（`RELAY_MAX_SESSIONS`）、空闲 20 s 或单条 120 s 强制收尾、空闲堆 < 16 KB 时拒绝新连接（回 503 `pass-through busy`），所以中继不会把演示拖垮；
- 实测速度：单射频分时，1 MB 静态文件约 **48 KB/s（≈0.4 Mbps）**，普通网页、图片够用，**看视频不行**。

**为什么默认 env 不能只靠「DNS 解析到真实 IP」？** 两种客户端要分开看：

| 客户端 | DNS 回真实 IP 够不够 | 说明 |
| --- | --- | --- |
| 电脑插着网线、只把 DNS 手动指到板子 | 够 | 流量走网线，板子只当解析器 |
| 手机 / 只有一块网卡的电脑连着 `IFLYTEK-DEMO` | 不够（除非编 `esp32-s3-napt`） | 默认网关就是板子，回真实 IP 之后包仍然先到板子；预编译 lwIP 没开 `CONFIG_LWIP_IP_FORWARD`，板子转发不了也 NAT 不了，包会被静默丢弃（连 RST 都不回），浏览器只能白屏等到超时 |

所以「放行」必须在板子上把字节搬过去：默认 env 用用户态中继（B 条），`esp32-s3-napt` 走真 NAPT 路由（A 条）。

### NAPT 版（`esp32-s3-napt`）实测记录

- 编译：RAM 44.5%（145 656 / 327 680）、Flash 16.9%（1 061 216 / 6 291 456）；启动日志 `[napt] routing 192.168.4.1/<mask 255.255.255.0> -> uplink is on (lwIP NAT, no relay)`、`[dns] hijack www.iflytek.com only, forward the rest upstream on udp/53`；
- **DNS 严格分流**（电脑在 `ESP32-LINK` 热点侧，直接 `Resolve-DnsName -Server 192.168.137.50`）——只有一行是板子，其余都是上游解析器给的真地址：

  | 查询 | 应答 |
  |---|---|
  | `www.iflytek.com` | `192.168.4.1`（劫持到板子） |
  | `mail.iflytek.com` | `117.48.148.116`（真实） |
  | `sso.iflytek.com` | `36.33.26.186`（真实） |
  | `iflytek.com`（裸域） | `42.62.43.163`（真实） |
  | `example.com` | `162.159.128.100 / 172.67.192.100`（真实） |
  | `www.baidu.com` | `CNAME www.a.shifen.com` + `110.242.70.57 / 110.242.69.21` |

- **HTTP 按 Host 分流**（`curl -H "Host: …" http://192.168.137.50/`）：`www.iflytek.com` → `200 / 14 628 B`（板子的配置页）；`mail.iflytek.com` → `200 / 18 942 B`（真实站点，被中继）；`iflytek.com` → `302 → https://www.iflytek.com/`（真实服务器的跳转）；`sso.iflytek.com` → `403 / 38 869 B`（真实服务器）；
- **TLS 端到端没被碰**（`openssl s_client -servername …`）：

  | SNI | 证书 subject / issuer |
  |---|---|
  | `www.iflytek.com` | `CN=www.iflytek.com` ← `IFLYTEK TRACE Demo Root CA`（板子自己签发，明文可见） |
  | `mail.iflytek.com` | `CN=*.iflytek.com, O=科大讯飞股份有限公司` ← `GlobalSign RSA OV SSL CA 2018`（**真证书**，说明只是转发） |

- **门户**（从 STA 侧打进来，和 AP 客户端走同一套 `HttpPortal`）：`/setup` `200`、`/chat` `200`、`/ai` `200`、`/api/log` `200`、`/ca.crt` `200`；
- **AI 流式**：`/api/ai` 13 个事件（12 段正文 + `end`），答复「我是 IFLYTEK TRACE 的板载 AI 助手，运行在 ESP32-S3 上…」；
- **`/api/status`**：`"pass":{...,"napt":true}`、`sta.ip=192.168.137.50`、`heap.free≈100 KB`。

> 劫持名单是**精确匹配**：实现见 `src/CaptureDns.cpp` 的 `isHijackHost()` 与 `src/PortalPages.cpp` 的 `isIflytekHost()`（大小写不敏感、容忍结尾根点，只认 `www.iflytek.com`）。想让别的名字也落到板子上，就往这两处各加一条。


> 这套 env 有个反直觉的副作用：**板子连不上自己的地址**（`192.168.4.1` 与 STA IP 都不行——lwIP 在这版是转发而不是本地终结）。因此 `CAPTURE_SELFTEST` 的 socket 探针在 NAPT 版会自动跳过，只打印 NAPT / 上行 / key 状态；验证请从电脑打 STA IP，或让手机连热点实测。

### 局域网聊天室：`/chat`

- 浏览器打开 `http://www.iflytek.com/chat`，同一热点下所有设备看到同一份消息，**消息只存在板子 RAM**，重启即清空；
- **只在 HTTP 提供**：`https://www.iflytek.com/chat` 会 `302` 到 `http://www.iflytek.com/chat`（不为了一个局域网页面再跑一次 TLS 握手）；
- 存储是 `include/ChatStore.h` 里的 48 槽环形队列：单条正文 ≤ 240 字节、昵称 ≤ 16 字节，超出按 UTF-8 边界截断；超过 48 条自动覆盖最旧的；
- 前端 1.2 s 轮询 `/api/chat/<lastId>` 增量拉取（不是 WebSocket，省内存），消息用 `textContent` 渲染，粘贴的 HTML 不会被执行；
- 昵称存在浏览器 `localStorage`，默认 `游客+4 位数字`；Enter 发送、Shift+Enter 换行；
- 截图：`docs/chat-page.png`（真机 `430×900`，用 `tools/cdp_shot.py` 通过 DevTools 协议截的）。

### AI 对话：`/ai`（两条通道 + 可选联网抓取）

- 页面参考 DeepSeek 开源的 chat 界面重画（单文件、无外部资源）：通道下拉 + 模型下拉、「联网抓取」开关、思考过程折叠块、markdown-lite 正文、停止按钮、建议问题 chips、`/ai?ask=问题` 深链；
- **两条通道**（`src/AiProvider.cpp`）：
  - `commandcode` — Command Code 代理，主机 `api.commandcode.ai`，key 走 NVS 的 `aikey/key`；
  - `deepseek` — **DeepSeek 官方**，主机 `api.deepseek.com`、路径 `/chat/completions`，key 走 NVS 的 `aikey/keyds`，或 `include/Secrets.h` 里的 `SECRET_DEEPSEEK_API_KEY`；
  - `/api/status` 的 `ai.providers` 会逐条列出通道、当前模型、key 来源（`nvs`/`secrets`）、是否可用；
- 真正的推理在云端，**API key 只在芯片里**：仓库里 `AI_API_KEY` 是空串，key 通过 `/setup` 页写进板子 NVS（命名空间 `aikey`），或者放在 `include/Secrets.h`（gitignored，见 `include/Secrets.example.h`）**编译进固件**——后者烧完即用，不用再进配置页；`/api/status` 的 `ai.source` 会显示当前生效的是 `nvs` 还是 `secrets`。浏览器只请求 `/api/ai`，永远看不到 key；
- 链路：浏览器 `POST /api/ai` → 板子用 `WiFiClientSecure` 连所选通道的 443 → 上游 SSE 逐块回传 → 板子转成 `data: {"t":"think|text","d":"…"}` 的 `text/event-stream`（chunked）→ 页面边收边渲染；
- **联网抓取**（页面开关，默认开）：勾上时 `/api/ai` 不再走纯流式，而是复用 agent 的工具循环（`AgentLoop::run(..., fetchOnly=true)`），工具表里**只放 `web_search` 与 `fetch_url`**，最多 3 步（`AI_CHAT_TOOL_STEPS`）、总预算 90 s。模型自己决定抓哪个地址；抓回的正文会先丢掉整块 `<script>`/`<style>`、自动解 chunked 帧、上限 6 KB，再回填给模型，最后由流式把结论讲出来，页面在结论上方显示一条「抓取 <url>」提示行。对纯 JS 渲染的站点（百度首页就是）板子会如实回「HTML 里没有可读正文」，不假装抓到了；
- **只在 HTTP 提供**：`https://…/ai` 与 `/api/ai` 都 `302` 到 `http://www.iflytek.com/...`；TLS 通道只用来做「装了 CA 看明文请求」的演示，不承担这些页面；
- 模型白名单（`src/AiProvider.cpp`）：`commandcode` 通道有 `deepseek/deepseek-v4.1-flash`（默认）、`Qwen/Qwen3.8-Flash`、`z-ai/glm-5.3-flash`、`moonshotai/Kimi-K3`、`tencent/hy4-flash`、`inclusionai/ling-3.1-flash`、`minimax/minimax-m3.1-flash`、`meituan/LongCat-2.0`、`ornith/ornith-1.5-122b`，`gpt-5.x` / `claude-*` 需要 Pro 档，会直接回 `err` 事件；`deepseek` 通道有 `deepseek-chat`、`deepseek-reasoner`；
- 上游要求先配好 WiFi（`/setup`），没连上游时 `/api/ai` 直接回 503 `上游 WiFi 未连接`；该通道没有 key 时回 503 `还没有 API key`；
- 第一次调用约 3–5 s 出首字（板子要跑一次完整 TLS 握手），纯流式最长 75 s 强制收尾，联网抓取模式另算 90 s；空闲堆低于 `AI_MIN_FREE_HEAP`（52 KB）时直接回 503，不会因为内存不足把板子拖挂；
- 截图（真机 `/ai`，通道下拉 + 模型下拉 + 联网开关）：`docs/ai-page.png`。
多轮上下文：页面会把此前的对话（最多 40 轮、约 6000 字）作为 `history` 数组随每个问题发回来，板子把它切片成消息数组、在 **PSRAM** 里拼完整请求体，超过 `AI_CHAT_CONTEXT_BYTES`（64 KB）就从最旧的开始丢。所以刷新页面之前的对话会丢——它存在浏览器里，不在板子上（`/agent` 那侧不一样，它的 transcript 在板子的 PSRAM 里，刷新回来还在）。

### 板内 agent：`/agent`（工具调用循环）

云端只负责「下一步做什么」，真正动手的是板子：`/api/agent` 把工具表 + 整段 transcript 发给
所选通道（默认 `api.commandcode.ai`，也可以选 DeepSeek 官方），模型回 `tool_calls`，板子本地
执行后再把结果喂回去。**步数和整轮时长都不设上限**（`AI_AGENT_MAX_STEPS` / `AI_AGENT_TOTAL_TIMEOUT_MS`
都是 0）：它一直做，直到某一轮不再要工具、撞上内存门槛，或者你按页面上的「停止」。

- 工具表（`src/AgentTools.cpp`，模型看到的就是能做的）：

  | 工具 | 作用 |
  | --- | --- |
  | `device_status` | 堆 / 最小堆 / 运行时长 / 上游 SSID·RSSI·状态 / 热点客户端 / 捕获计数 |
  | `capture_recent` | 最新 1–8 条被抓的 DNS·TLS·HTTP 事件（host、端口、次数） |
  | `agent_note` | 往板载事件日志里留一行 note（ASCII，截 120 字符），在 `/monitor` 与看板上能看到——模型用来「让用户看见一件事」 |
  | `page_write` | 创建或修改一个页面：`GET /p/<name>` 立刻可访问，**同一次调用里自动同步到服务器**（`esp32.zuoqirun.top`）。同名即覆盖，所以改已有页面先 `page_read` |
  | `page_read` | 读回一个页面的现有 HTML（先 PSRAM，没有再问服务器），用来在原文上改而不是盲写 |
  | `page_list` | 列 PSRAM 里的页面，**同时把服务器上的也列出来**（`in_psram` 标明本地有没有），所以上一次开机做的页面 agent 也看得见 |
| `page_remove` | 删除页面：PSRAM 和服务器都删；只在服务器上的也能删 |
  | `page_upload` / `page_download` / `page_cloud_list` | 手动双向同步：把 `/p/<name>` 推到服务器 / 从服务器拉回 PSRAM / 列出服务器上的名字 |
  | `log_clear` | 清空捕获日志，必须带 `confirm=true` |
  | `web_search` | 走 DeepSeek 的搜索接口（`api.deepseek.com/v1/tools/search`）找页面：回 `title`/`url`/`summary`/`site_name`/`date`，`count` 1–8 |
  | `fetch_url` | 用板子自己的上行 `GET` 一个 http(s) 地址，去标签后返回正文（默认 3 KB，最多 6 KB） |
  | `ota_status` | 报当前槽、版本、槽大小、下一个槽——升级前先看这个 |
  | `ota_pull` | 让板子自己去仓库问最新固件、比对 sha256、下载写槽并重启（必须 `confirm=true`）；成功后 2.5 s 重启 |

- **挂网页**：`page_write` 把 HTML 存进 PSRAM（8 槽、单页 48 KB、总计 512 KB），`PortalRoutes`
  直接以 `text/html` 回吐，不落 flash、不动分区；**同一次调用还会 `PUT` 到中继主机**，
  所以断电重启后 `/cloud` 里「载入」一下就回来了。同名就是改页面，工具描述里让模型先
  `page_read` 读回原文再整篇重写。实测三例：一句「创建 agent-card 页面」→ 模型调 `page_list`
  → `page_write` → 返回 `{"ok":true,"cloud":"saved"}`，服务器上立刻出现 2394 B 的 `agent-card`；
  一句「把 hello 页面改成深色卡片」→ `page_read`（从服务器拉回 20 B 的旧页）→ `page_write`
  覆盖 → 服务器上变成 1036 B；`page_list` 现在还会带出 `cloud` 数组与 `cloud_only` 计数
  （192.168.1.58 上实测 `cloud_only=4`），所以断电重启后 agent 自己就想得起来「上一轮做过哪些页面」。
- **刷 flash**：当前**不做**。`Update.h` / `esp_https_ota` 需要 `otadata` + 两个 app 分区，
  而现在 `partitions_napt.csv` 只有单个 `factory`；要开得重排分区（`nvs` → `otadata` →
  `ota_0` / `ota_1` 各 4 MiB → `littlefs` → `coredump`），并打开
  `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE` 让起不来的镜像自动回滚。这一步必须靠 USB 烧一次
  才能生效，所以留到下一轮做。
- **联网**：`fetch_url` 让 agent 真的能读外面的网页——它在板子上发一个 `GET`（https 走
  `WiFiClientSecure`、不校验证书），把 `<script>/<style>` 和所有标签去掉后只留正文，所以模型
  看到的是「Example Domain\nThis domain is for use in illustrative examples…」这种纯文本。
  拒绝 `localhost` / `127.0.0.1` / 板子自己的两个 IP，免得被网页反向驱动去打自己的门户。
  只支持 `GET`、不跟随 301、不带 cookie，单次 12 s（`AI_AGENT_FETCH_MS`）。
  注意：agent 自己的出站流量走 NAPT，**不会**出现在抓包日志里——日志只记经过板子 AP 的请求。
- 上下文与预算：只带 `system + user + 本次循环产生的 assistant/tool 消息`；单步等 90 s（流式里是
  「两段增量之间的空档」，不是整段超时）、写 20 s、工具结果截 16 KB，**整轮不限时**（`AI_AGENT_TOTAL_TIMEOUT_MS`
  为 0；设成正数时，剩余不足 9 s 就不再开新步）；transcript 到 `AI_AGENT_CONTEXT_BYTES`（512 KB）就自己收尾、不再接着烧 token；空闲堆低于 `AI_AGENT_MIN_FREE_HEAP`（24 KB）直接回 503。
- **能随时停、能中途挂住**：`/api/agent` 现在把 socket 交给一个独立任务（`AgentServer::streamAsync`，
  12 KB 栈），门户立刻回去接下一个请求，所以运行时还能处理控制请求——`POST /api/agent/stop`
  置停止位，`POST /api/agent/pause {"on":true|false}` 置暂停位。停止位在三个地方检查：步与步
  之间、每一行 SSE 之后、以及 `BodyReader` 等上游字节的那 2 ms 轮询里（所以「上游一声不吭」
  卡住时按停止也立刻生效）；实测按下停止后 0.34 s 收尾，只多发一条 `{"t":"step","d":"已停止"}`。
  暂停只在**步与步之间**生效——正在生成的那一段会先收完，否则上游会因为长时间没有读取而超时。
  页面关掉/切走也一样：`StreamSink::alive()` 变 false，下一行就收工，不会再往死 socket 里写。
  同一时刻只允许一个 AI 请求（第二条会拿到 503 `已经有一个 AI 请求在跑`），因为两条 TLS 的
  内部堆开销就会把板子打挂。
- 页面上的按钮：`发送` 旁边多了 `暂停`（切「继续」）和 `停止`；`停止` 同时 abort 掉浏览器的
  `fetch` 并给板子发 `/api/agent/stop`，两边都不再烧 token。`/ai` 的 `停止` 在勾着「联网抓取」
  时同样会发这个请求；纯聊天那一支靠断开连接（`sink.alive()`）收工。
- **刷新不丢历史，多个人看到同一件事**：对话记录由 `AgentSession` 存在板子的 PSRAM 里
  （`startRun` / `noteStep` / `appendAnswer` / `endRun`，最多 32 KB，超了从最早的滚掉），
  `/api/agent/state` 把它整份吐出来：`{"running","paused","step","prompt","live","messages"}`。
  `/agent` 打开就先拉一次、之后每 2 s 刷新——刷新页面能接着看旧对话，另一台设备打开同一个
  页面能看到顶上那条「板子正在跑：… · 第 3 步 · …」和已经生出来的文字。
- **真流式**：每一步都用 `"stream":true` 发出去，`data:` 帧边到边转发——`delta.reasoning_content`
  立刻变成 `{"t":"think"}`，`delta.content` 立刻变成 `{"t":"text"}`，浏览器不用等整段结束。
  `tool_calls` 是按 `index` 分片的，循环里把 `id` / `function.name` / `function.arguments`
  一片片接起来，接完再执行工具；`Transfer-Encoding: chunked` 由 `BodyReader` 在板子上解掉，
  chunk 边界跨行也不会把一行 SSE 切坏。
- **不发 `max_tokens`**：`AI_MAX_TOKENS` 默认 0，也就是请求里干脆没这个字段，上限交给上游
  （deepseek-chat 默认 4096、reasoner 更高）。想限制就把它设成正数，代码会自动把
  `"max_tokens":N` 加回去。之前写死 6000 的后果是：一步的推理把预算吃满，正文就是空的。
- 回填细节（踩过的坑）：`tool_calls[].id` 必须原样回填到 `role:"tool"` 的 `tool_call_id`，
  否则上游 400；assistant 那一轮现在是用流式增量**重建**的（`role` + `content` +
  `tool_calls[].function.arguments`），不再整段拼回原始响应——顺手把 `reasoning_content`
  丢掉了，因为 `deepseek-reasoner` 不接受把思考过程放回输入。`arguments` 里的引号/尖括号
  靠「字符串感知的花括号扫描」（`PsramJson::containerSpan` / `objectSpans`）切分，不会算错 span。
- **模型会思考，而且能看见**：`delta.reasoning_content` 一到就发一条 `{"t":"think"}`，页面渲成
  「思考 N 字」的可折叠卡片（默认展开，边想边长）。`deepseek-reasoner` 实测一句话就流出 28 段
  思考 + 32 段正文；`deepseek/deepseek-v4.1-flash` 也会思考（9 段），`deepseek-chat` 不思考。
  思考用英文是模型自己的语言，回答才是中文。
- 页面：`/agent`（仅 HTTP），工具调用以可折叠卡片实时流出（卡片插在答案上方，保持时间顺序）；
  答案按 markdown-lite 渲染——`**粗体**`、`` `行内代码` ``、`[链接](url)`、`#` 标题、有序/无序列表、
  ``` 代码块——都是页面里 30 行的 `md()` / `mdInline()`，不引第三方库。`/p` 是已发布页面列表。
- 截图（真机 `/agent`）：`docs/agent-page.png`（四步都跑完）、`docs/agent-page-md.png`
  （markdown 渲染：粗体 + 列表 + 代码块）、`docs/agent-page-fetch.png`（`fetch_url` 读
  `https://example.com` 后自己总结）、`docs/agent-page-think.png`（两步的「思考」卡片展开）；模型发布出来的 `http://<板子 IP>/p/status`：
  `docs/agent-page-published.png`。
- 调试期间抓到、值得记住的三个坑：

  1. **`WiFiClientSecure::print()` 会短写**：一步的请求体到 4.7 KB 时，`print()` 只把前面
     一截交给了 mbedTLS，服务器一直在等剩下的字节，15 s 后连接被关掉，板子看到的是
     「没有响应」。改成 `writeAll()` 循环直到 `write()` 返回 0 才认为失败。
  2. **模型会重复调用同一个工具**：同一组 `name + arguments` 在一步里再出现时，直接回
     `{"ok":false,"error":"重复调用已跳过…"}`，不真的再执行一遍（`page_write` 被执行三次会
     把步数烧光）。
  3. **`body.textContent = ans` 会清空气泡**：答案开头几个字一到，先前插进去的工具卡片就
     全没了。改成单独的 `<span class=ans>` 只更新它自己。
- 截图：`docs/ai-page.png`（真机 `1100×1000`，问题与回答都是板子转发回来的真实内容）。

### 网页仓库：`/cloud`（页面存在服务器上，断电不丢）

列表右上角有个**刷新**按钮。板子不写浏览器缓存（全站 `no-store`），所以普通刷新就能拿到最新列表；按钮把地址改成 `/cloud?r=<时间戳>` 只是为了在浏览器自己的"后退"缓存里也绕开那一份。


板子的 PSRAM 一掉电就清空，所以页面还有一个家：中继主机 `esp32.zuoqirun.top`
（家里那台机器只有 IPv6，用 EdgeOne 兜双栈、Cloudflare 灰云 CNAME 指过去）。

- `/cloud` 列出服务器上的页面（名字、大小、是否已经载入 PSRAM）。「载入」把它拉到
  PSRAM 并存成同名页面，之后 `/p/<名字>` 就提供它；「编辑」把原文塞进 textarea，
  提交时同时 `PUT` 回服务器和写进 PSRAM。
- 板子上的页面反方向也行：`/p` 列表顶部有「网页仓库」链接，agent 侧有
  `page_upload`（把 `/p/<name>` 推到服务器）、`page_download`（从服务器拉回来）、
  `page_cloud_list`（列出服务器上的名字）三个工具。
- 接口就是普通的 REST：`GET /api/pages`、`GET|PUT|DELETE /api/pages/<name>`，
  请求头 `X-Board-Key`（`include/Secrets.h` 的 `SECRET_BOARD_KEY`）。名字限
  `a-z 0-9 . _ -`、最多 24 个字符，body 上限 512 KB。
- 板子这边的上限是 `CLOUD_MAX_BYTES`（96 KB）：一次 TLS 抓取都在这块 SRAM 里跑，
  再大就得先想清楚内存。

### 在线升级：`/ota`（A/B 两个槽，升坏了还能回旧槽）

板子的 app 分区被切成 `app0` 和 `app1` 两个 4 MiB 槽（`partitions_ota.csv`）。`Update`
永远写**当前没在跑的那个**槽，写完重启由 bootloader 切过去——所以升级过程中拔电，
下次开机还是旧固件。

| 做法 | 怎么用 | 前提 |
| --- | --- | --- |
| 直接传 `.bin` | 打开 `/ota` 拖一个 `firmware.bin`，或者 `curl --data-binary @firmware.bin http://192.168.4.1/api/ota` | 板子只要活着就行，不需要外网 |
| 从仓库拉 | `/ota` 点「从仓库拉」→ `POST /api/ota/pull` | 板子连着上游；仓库那边有 `env` 对应的包 |
| 让 agent 自己干 | 对 `/agent` 说「看看仓库里有没有新固件，有就升」→ 它调 `ota_status` / `ota_pull` | 同上，`ota_pull` 要求 `confirm: true` |

- 传完写进槽、`Update.end(true)` 校验通过才重启；`pull` 那一路还会比对
  `sha256`（服务器给的长度和哈希都对上才写）。
- 板子这边一次只有 4 MiB 槽、`firmware.bin` 现在约 2.4 MB，够用；`/api/ota` 会告诉你
  `slot_bytes` 和 `next_slot`。
- **怎么知道跑的是哪一版**：`/api/ota` 的 `version` 来自镜像头（`git describe`），`build` 来自
  `include/BuildStamp.h`——那是个生成文件，`tools/gen_build_stamp.py` 在每次编译前把它写成
  `2026-12-02 23:21:26` 这种真实时间（`esp_app_desc_t` 和 `__DATE__` 在增量编译下都会停在
  第一次链接的时刻，别信它们）。所以两块板子 OTA 之后，`/api/ota` 里的 `running` 槽和
  `build` 行一定跟着一起变。
- 从旧分区表（`huge_app.csv`）过来必须先用 USB 烧一次，把分区表写进去。
- 实测：`POST /api/ota/pull` 板子自己去仓库拉 1204672 B，**160 s** 下完、sha256 对上、
  写槽、重启进 `app1`（`uptime` 归零即换槽成功）。
- 云端那份还需要 `/api/fw/latest?env=napt`、`/api/fw/publish`、`/api/fw/latest`（`POST` 提升
  / 回退指针）、`/api/fw/list`、`/api/fw/result` 几个端点（中继主机那边的 `esp32-pages` 服务）；
  没有它们时 `/ota` 的「从仓库拉」会回「仓库里还没有这个环境的固件」。
- 发布新固件用 `tools/publish_fw.py`（编译留在本地，服务器只做版本库 + latest 指针）：
  ```powershell
  python tools\publish_fw.py                     # 两个 env 都编、都传
  python tools\publish_fw.py --env napt          # 只编传 NAPT 那一个
  python tools\publish_fw.py --no-build          # 只传现成的 image
  python tools\publish_fw.py --env napt --promote-only 20261202-89be7f2-napt
  ```
  它传的是 `.pio/build/<env>/firmware.bin`（app 镜像，约 1.3 MB），不是 8 MB 的整片 dump；
  超过 4 MiB 槽会被脚本和 `Update.begin()` 双重拒绝。版本号默认 `<日期>-<git 短哈希>-<env>`，
  key 从 `include/Secrets.h` 的 `SECRET_BOARD_KEY` 读（或 `ESP32_BOARD_KEY` 环境变量）。

### 多个人一起用：第二条请求排队

一次只开一条上游 TLS 对话——两条并发（各约 40 KB）加上改写缓冲就是以前重启板子的
那个坑。所以第二个访客不再收到 503，而是**排着**：`AI_QUEUE_WAIT_MS`（180 s）之内
拿到空位就开始跑，超时才回「已经有一个 AI 请求在跑」。实测两条 `/api/ai` 同时发，
第一条 3.7 s、第二条 8.5 s，都 200。

### 街机厅：`/play`（十四个游戏烧在固件里，其中四个两台设备联机）

| 路径 | 玩什么 |
| --- | --- |
| `/play/neon-drift` | 霓虹漂移：三车道赛车，躲车流、吃光球叠连击，速度一路往上加 |
| `/play/pulse-grid` | 节拍网格：四轨下落式音游，程序化谱面，压线点按判 perfect/good，连击把 BPM 往上顶，结算给 S/A/B/C |
| `/play/gravity-well` | 重力翻转：一次点击翻转全场重力，把光球送进终点光环，十五关手调几何、带尖刺和活动门 |
| `/play/crypt-run` | 地窖行者：7×7 回合制地牢，点邻格走一步、怪物同步走一步，捡钥匙下楼梯，永久死亡 |
| `/play/neon-break` | 霓虹打砖：十二关手绘砖形、三层硬度，四种道具（多球 / 长板 / 慢球 / 穿透），三条命 |
| `/play/pipe-works` | 接水管：点按旋转水管把水从塔口接到排水口，先造通路再打乱朝向所以一定有解，计时逐关收紧 |
| `/play/stack-tower` | 叠塔：卡在恰到好处的一刻松手，塔越高越窄 |
| `/play/block-fall` | 方块落：十列浮光，幽灵落点 + Hold + 三个 NEXT，每十行提速 |
| `/play/lantern-run` | 提灯夜行：水墨山脊上跑，二段跳，灯笼光晕照出前路 |
| `/play/orbital-siege` | 卫星防卫：行星被引力拽着，瞄准连射守住它 |
| `/play/arcade` | 街机厅门面：上面十个自己玩，下面四个两台设备联机 |
| `/play/duel-pool` | 星尘台球（联机）：轮流拖杆出杆，进球 +1 并继续，先到 4 分赢 |
| `/play/duel-c4` | 四子连珠（联机）：7×6 玻璃棋孔，点列落子，连成四子胜 |
| `/play/duel-memory` | 翻牌记忆（联机）：4×4，翻到一对继续翻，翻错换人 |
| `/play/duel-tug` | 联机拔河：两台设备各点自己那侧，200 ms 内连点叠到 2 倍拉力 |

**联机的那四个**：两台手机各自打开同一个页面（`/p/duel-pool` 或板子上的 `/play/duel-pool` 都行），都连在板子热点上。页面先 `POST /api/duel/join` 领编号（先来的 P1、第二个 P2、再多就是观众），之后 250 ms 轮询 `GET /api/duel/blob?since=N`，走一步就 `POST /api/duel/blob`（带上自己的 `rev`，撞车会回 409 让你回滚重画）。**板子只当房间**：它保存一个 ≤2 KB 的 JSON 世界和版本号，不跑任何游戏逻辑，所以换游戏不用改固件；拔河那种拼手速的走的是另一条按玩家分槽的计数器通道（`/api/duel/state`），两边同时点也不会互相覆盖。

这些页不是从服务器拉的，也不在 PSRAM：`tools/gen_builtin_games.py` 在编译前把 `games/*.html` 烘成 PROGMEM 字面量（`include/BuiltinGamesData.h`，自动挑一个不会被正文干扰的原始字符串分隔符，跳过超过 48 KB 的页），路由把它们按 flash 内存映射直接写出去，所以：

- **断网也能玩**：只连着 `IFLYTEK-DEMO-…` 热点、上行什么都没连，`/play/neon-drift` 照样 200；`/play` 里的链接在烘制时被改成了 `/play/...`，不会指回服务器。
- **不占 RAM**：`Response.raw` 指向 flash，不复制成 `String`；每页几 KB 到几十 KB，直接走分块写出，不经过堆。
- **和云端是同一份**：同一个 `games/*.html` 也能用 `tools/upload_games.py` 推到 `https://esp32.zuoqirun.top/p/<name>`，在浏览器里直接玩；两边内容一致，只是板载版是「万一没有网」的保险。
- **联机对战**：`/api/duel/*` 是一个只有两个计数器的极简房间（见上面路由表），页面 250 ms 轮询一次，两台手机都连在同一个热点上就能玩；板子只做中继，游戏逻辑全在浏览器里，所以换游戏不用改固件。
- **加一个游戏**：把单文件 HTML 放进 `games/`（≤48 KB、无外链、移动优先），跑一次 `python tools/check_games.py --shot` 看字节数和截图，重新编译即可；固件里会有 `[games] N page(s), X KB of flash` 一行，`/api/status` 之外的 flash 占比也跟着涨。

### 网页代理：`/web`（板子替浏览器抓外站）

`/web` 是地址栏；真正的代理入口是**路径式**的，形状跟 ghproxy 一样：

| 写法 | 作用 |
| --- | --- |
| `/https://example.com/a/b?x=1` | 默认视图：改写链接 + 瘦身 |
| `/http://example.com/a` | 同上，走明文 |
| `/raw/https://example.com/a` | 不删任何东西，只改写指向 |
| `/text/https://example.com/a` | 只留文字 |
| `/fresh/https://example.com/a` | 跳过 PSRAM 缓存，强制回源 |
| `/web/r?u=<urlencode>` | 老形状：解出 `u` 后 302 到上面某个路径 |

**为什么把 `https://` 放进路径而不是 query**：`<form method="get">` 提交时浏览器会用表单字段
**整体替换** action 的 query，`u=` 会被第一个字段冲掉 —— 代理后的百度「百度一下」按钮就是这么
跑到外站去的。路径式地址没有这个坑：action 写成 `/https://www.baidu.com/s`，字段照常拼在后面。
`/web` 地址栏接受裸域名，提交后 302 到 `/https://<你输入的东西>`。

- **为白名单设备准备**：有的设备只放行 `www.iflytek.com` 一个域名，别的地址连 DNS 都不给解析。
  所以被代理页面里**每一个请求**都必须回到 `www.iflytek.com`：`href`、`src`、`action`、`formaction`、
  `poster`、`xlink:href`、`data`、`srcset` 逐个解析成绝对地址再包成 `/<scheme>://<host>/<path>`；
  `style` 属性与 `<style>` 块里的 `url()`、`@import` 也改写；独立的 `.css`（`Content-Type: text/css`）
  同样逐条改写后再吐回去。`#锚点`、`javascript:`、`data:`、`mailto:`、`tel:`、`about:`、`blob:`、
  `cid:` 原样保留。
- **`<base>` 的作用**：远端自带的 `<base>` 会被删掉，换成 `<base href="/<scheme>://<origin><dir>">`，
  这样连没改写的相对地址也自动走代理，不必逐个编码。
- **JS 后插的东西也能兜住**：页面尾部注入三段脚本（合计约 3 KB）。第一段扫 `a[href]`、挂捕获阶段
  `click` 委托，并改写 `<meta http-equiv=refresh>` 的 `content="…url=…"`；第二段盯
  `img/script/link/iframe/source/video/audio/embed/object/input` 的 `src`/`href`/`data`/`poster`/`srcset`，
  用 `MutationObserver` 处理动态插入的节点和属性变更，另外把 `fetch`（非 GET 直接拒绝）、
  `XMLHttpRequest.open`（非 GET 只在控制台 warn）、`sendBeacon`（丢弃）接管；第三段兜 `submit`
  事件与 `HTMLFormElement.prototype.submit`。所以链接是页面脚本刚渲染出来的、图片是懒加载换上去的，
  请求依旧落在 `www.iflytek.com` 上。
- **PSRAM 缓存是快的原因**：图片、字体、JSON 这类不改写的东西按 `模式 + host + path` 存进 PSRAM
  （默认最多 4 MB、单条 256 KB，LRU 淘汰）。命中时直接从内存吐字节，连 TCP 都不开，响应头带
  `X-Cache: hit`；刚抓回来的那次标 `stored`；没进缓存的标 `bypass`。`/raw/` 与 `/fresh/` 不读缓存。
- **预取**：一页改写完就把它的 `img[src]`、`link[rel=stylesheet]`、`script[src]`、`source[srcset]`
  排进队列（每页最多 12 条），由独立的 `prefetch` 任务在核心 0 上一条一条抓。浏览器随后自己来要
  这些资源时，命中率就很高 —— 这是「刷新一次图片全出来」的关键。预取与门户**互斥**：门户在服务
  请求时预取让路，预取抓着连接时门户最多等 2.5 s，避免两个 TLS 握手同时抢内部 RAM。
- **底部浮动条**：`← 代理首页` + 当前真实地址 + 「ESP32 转发」标记，截断时多一枚「已截断到 24 KB」。
- **抓取细节**：请求头伪装成桌面 Chrome（UA + `Accept-Language` + 首跳 `Referer`），
  `Accept-Encoding: identity`、`Connection: close`，自己解 `chunked`、按 `Content-Length` 收尾
  （不用「遇 0 就断」那种启发式，PNG/JPEG/WOFF 里全是零字节）；跟随 5 跳 `3xx`（相对 `Location`
  按当前目录解析，跨跳降级成 GET 并把 `Referer` 设成上一跳）。上游硬塞 `gzip` 时：`/raw/` 原样透传
  给浏览器解，默认视图直接报错而不是吐乱码。
- **读得多、给得少**：交回去的 markup 最多 `WEB_PROXY_MAX_BYTES`（24 KB，超了截断并标注），
  但**读**的时候按 `WEB_PROXY_MAX_SOURCE_BYTES`（320 KB）收 —— 大站的首屏常常是几十上百 KB 的
  `<head>`，只读 24 KB 就只剩 `<head>`。瘦身模式下如果 `<head>` 超过 `WEB_PROXY_MAX_HEAD_KEEP`
  （8 KB），会被换成一行精简头，再从 `<body>` 起取 `WEB_PROXY_MAX_TAIL`（64 KB）做改写；
  一旦拿到 `<body>` 后面这 64 KB 就提前收工，不再往下载剩余部分。
- **两张上限**：改写过的 markup 最多 `WEB_PROXY_MAX_BYTES`（24 KB，超了截断并标注），图片这类
  不改写的资源最多 `WEB_PROXY_MAX_ASSET_BYTES`（1 MB）。正文缓冲全部落在 PSRAM，内部堆只放
  一份源文本，写出去的是 PSRAM 里的结果 —— 这是从「两张 40 KB 的 String 同时存在就重启」改过来的。
- **瘦身细则**：丢外链 `script`（保留前 4 个）、广告 `iframe`、`video/audio/source`、预加载类
  `link`、超过 4 KB 的内联 `<script>`、超过 8 KB 的内联 `<style>`；`img` 只留前 8 张。
- **两个门槛**：空闲内部堆低于 `WEB_PROXY_MIN_FREE_HEAP`（12 KB）或最大连续块低于
  `WEB_PROXY_MIN_BLOCK`（8 KB）时直接 503。门槛压得低是有意的：真正的重启来自两个 TLS 握手
  撞在一起（已经互斥），单次分配失败只会得到一张截断页。
- **表单 POST 也转发**：首跳按 `application/x-www-form-urlencoded` 带 `Content-Length` 投出去，
  这样 `<form method=post>` 在白名单设备上也能用（重定向之后一律 GET）。
- **不许自抓**：`localhost`、`127.0.0.1`、热点 IP、STA IP、`www.iflytek.com` 一律 400 —— 否则
  代理会绕回自己的门户，转一圈把堆吃光。
- **做不到的**：不保存 Cookie（登录态带不过来）、不校验证书（板子没有实时时钟）、WebSocket /
  `EventSource` 不走代理、`location.href='https://外站'` 这种硬跳拦不住。**靠 JS 画出来的内容
  拿不到**：板子只读服务端那段 HTML，所以百度/必应这类「先跑脚本再渲染列表」的搜索页，代理后
  能看到搜索框、提交也留在域名内，但结果列表是空的 —— 换 `/text/` 至少文字能读，换 `/raw/`
  保留原样的脚本（脚本里绝对地址已被改写，能不能跑通看它自己的跨域策略）。
- `/web` 与路径式入口在 HTTP 和 TLS 上都提供（不在 `resolve()` 的「仅 HTTP」清单里）：从 TLS
  入口进来，`<base>` 与浮动条里的链接就写成 `https://www.iflytek.com/...`，从 HTTP 进来写
  `http://…`，保证一个客户端始终待在同一套地址里。
- 截图：`docs/web-proxy.png`（`/web` 地址栏）、`docs/web-proxy-page.png`（抓回来的
  `info.cern.ch`，底部那条浮动是板子插的）。

## 6.5 两种运行模式与 BOOT 键

板子有两种活法，出厂是第一种：

| 模式 | 地址栏/入口 | DNS | AP 网段 |
| --- | --- | --- | --- |
| `hijack`（出厂） | `http://www.iflytek.com`，页面里的链接也都是它 | 通配应答：任何域名都指到板子（NAPT 构建里只劫持这一个名字，其余转发上游） | `192.168.4.1` |
| `lan` | `http://192.168.40.1`（热点里直连，见下面「上行只有 C5」） | 一个名字都不劫持，全部照实转发上游 | `192.168.40.1` |

切换方式（两处等价，都存 NVS 后重启 —— 换网段要重新 `softAPConfig`，半途状态不值得维护）：

- **BOOT 键**：按一下、松手（≥1.2 s）切模式；按住 3 秒以上立刻擦掉 NVS 与 LittleFS 再重启（出厂状态）。
  S3 与 C5 各有一个 BOOT 键，做的事完全一样 —— 按哪块芯片上的那颗都对。
- **`/api/mode`**：`GET` 看现状，`POST {"mode":"lan"}` 切模式，`POST {"wipe":true}` 擦存储（都是管理员）。
  这个入口是给"手够不到板子"的场合准备的，和按钮走同一条代码路径。

局域网模式下页面里的绝对链接会被就地改写成板子的真实地址（响应出门前替换一次 `SITE_ORIGIN`），
所以导航、跳转、示例命令都还点得动，不用记两个地址。

### 上行只有 C5：S3 不开 STA

从 2026-12-10 起，这块板子的上行**只走 C5 的 5 GHz 站点**：C5 在 SDIO 上给 S3 一个
`10.7.0.2/30` 的网卡（`netif_set_default` 指过去），S3 收发的所有出站流量由 C5 做 NAT 出去；
S3 自己**不进 `WIFI_AP_STA`，只要 `WIFI_AP`**，射频只服务自己的热点。这么做是因为两块芯片都
开 STA 会互相抢 2.4 GHz 的空中时间，而 C5 的那条 5 GHz 链路本来就更干净。

后果，写清楚免得下次有人找"为什么 `sta.ip` 是空的"：

- `/api/status` 的 `sta.state` 是 **`ap-only`**，`sta.ip` 空着；`/api/wifi` 的扫描照样能用。
- **进站从 C5 的 DHCP 租约来**（今天是 `192.168.1.63`）。C5 在自己地址上 `listen :80`，
  每来一个连接就 `tcp_connect()` 到 `10.7.0.2:80`，两个方向对拷字节（`firmware/c5/main/port_forward.c`）。
  热点还在，但只有热点、没有入站映射的年代过去了：同一张 Wi-Fi 下的手机打开
  `http://192.168.1.63/` 就是这块板子。
- 时钟（SNTP）、DNS 转发的上游、OTA、云端同步、AI 出站，全部经 C5 出去；日志里能看到
  `[sta] ntp configured through the C5 uplink`。
- 现在是**默认开**（`UPLINK_VIA_C5 1`）：入站和出站都通了。出站是 C5 的 NAPT
  （`ip_napt_enable_netif` 打在它的私网接口上，`CONFIG_LWIP_IP_FORWARD`/`IPV4_NAPT` 必须开），
  实测 `http://223.5.5.5/` 58 ms（服务器自己回 404）、`/api/cloud/backups` 3.8 秒拿回
  7 份备份、`/api/agent` 三轮 4.4/3.6/5.4 秒、入站 `http://192.168.1.63/api/healthz`
  153 ms。要回到"S3 自己带 STA"的维护形态，置 0 再烧一版即可。
- 排查口诀：C5 每 **2.9 秒**掉一次、`/api/c5/wifi` 的 `connected` 永远是 false、
  `reason 15`（四路握手超时），而**手发一次 `/api/c5/connect` 立刻就好** —— 那不是
  信号问题，是 NVS 里存的凭据已经错了。`net_sta.c` 现在只在
  `IP_EVENT_STA_GOT_IP` 之后才落盘，所以错的密码再也覆盖不了对的那份。
- 兜底：判据是**C5 的 station 真的连上并且有租约**（`staState()` 是
  `PROTO_STA_PHASE_CONNECTED` 且 `ipInfo().ip != 0`），持续
  `UPLINK_VIA_C5_FALLBACK_MS`（45 秒）不成立，S3 就自己开 STA 顶上。只看
  `C5Link::ready()` 是不够的 —— SDIO 握手完成时 C5 可能已经被 AP 踢下线（今天它连踢
  五次后 `net_sta: giving up`），那种板子看起来像砖，其实只在等一条不存在的路。
- 用这条路的两个前提，都是踩出来的：① S3 发出的 SDIO 帧**以太网目的地址必须是单播**
  （现在是 C5 的 `02:C5:00:00:00:02`）——写成广播会让 C5 的 `ethernet_input()` 打上
  `PBUF_FLAG_LLBCAST`，`ip4_canforward()` 于是拒收，包进不了 NAPT，表现是"发得出去、
  一个字节都不回来"；② 在非 tcpip 线程里调 lwIP 原始 API 之前，确认 C5 的
  `CONFIG_LWIP_TCPIP_CORE_LOCKING=y`，否则 `LOCK_TCPIP_CORE()` 是空语句。

## 7. 配置项（`include/Config.h`）

| 宏 | 默认 | 说明 |
| --- | --- | --- |
| `AP_SSID` / `AP_PASSWORD` | `IFLYTEK-DEMO` / `iflytek123` | 热点（密码至少 8 位） |
| `AP_IP_*` | 192.168.4.1 | 热点网段地址，DNS 应答也用它（局域网模式换成第三段 `AP_IP_LAN_C`） |
| `AP_IP_LAN_C` | 40 | 局域网模式的第三段：`192.168.40.1`。和家用常见的 `192.168.4.x` 岔开，两个网段不会撞 |
| `BOOT_BTN_PIN` / `BOOT_SHORT_MS` / `BOOT_LONG_MS` | 0 / 1200 / 3000 | BOOT 键（S3 与 C5 各一个，C5 的脚号在它自己的 `coproc_main.c` 里）：按一下松手切模式、按住 3 秒擦存储 |
| `UPLINK_VIA_C5` | 1 | 上行是否只走 C5 的站点。置 1 时 S3 只开 `WIFI_AP`、自己不连网：进站地址是 C5 的 DHCP 租约（C5 的 :80 哑管道转到 `10.7.0.2:80`），出站走 C5 的 NAPT；置 0 是维护形态，S3 自己拿 STA 租约（C5 的哑管道照样能用，所以两个地址都能进） |
| `UPLINK_VIA_C5_FALLBACK_MS` | 45000 | C5 的 station 这么久还没连上（或有链路没租约）就让 S3 自己开 STA 顶上（读不到网总比连不上好） |
| `AI_AGENT_CATALOG_COMPACT` | 3 | 工具目录的精简档位。0 = 原样；1 = 去掉参数描述、简介截到 60 字节；2 = 再给长 schema 的工具留空参数表；3 = **一律留空参数表**、简介截到 32 字节。目前用 3：每步请求体从 14,453 B 压到 6,171 B，模型仍会按工具名调（参数靠工具自己的报错纠正）。想换回完整 schema 就把这里改成 0，但要先接受"写 5 KB 就断"的老问题 |
| `AI_AGENT_WRITE_MIN_HEAP` | 8192 | 写请求体之前至少要留这么多内部堆，否则直接失败并打印原因（低于它硬写会把 lwIP 的 pbuf 用光，整块板子的网络一起沉默） |
| `CAPTURE_TLS_PORTAL` | 1 | 关掉就只嗅探 ClientHello，不做 TLS 服务端 |
| `CAPTURE_DOT_SNIFF` | 1 | 是否监听 853 |
| `CAPTURE_JA3` | 1 | 计算 JA3 MD5 |
| `CAPTURE_QUIET_DNS` | 1 | 过滤系统连通性探测的域名 |
| `CAPTURE_DEDUPE_MS` | 2500 | 同一条请求在该窗口内合并计数 |
| `CAPTURE_LOG_CAPACITY` | 64 | 环形日志条数 |
| `CAPTURE_PASS_THROUGH` | 1 | 除 `www.iflytek.com` 外的域名走 TCP 中继放行（见 §6「其它网站怎么办」）；编 `esp32-s3-napt` 时这些流量走 NAT，中继只做兜底 |
| `CAPTURE_NAPT` | 由 `CONFIG_LWIP_*` 推出 | 只在 `esp32-s3-napt` 里为 1：DNS 只劫持 `www.iflytek.com` + `ip_napt_enable()` 真路由 |
| `DNS_FORWARD_PORT` / `DNS_FORWARD_TIMEOUT_MS` | 5533 / 800 | NAPT 模式下转发上游查询的本地端口 / 等应答的超时（超时回 SERVFAIL） |
| `RELAY_MAX_SESSIONS` / `RELAY_TASK_STACK` | 4 / 6144 | 并发中继条数 / 每条中继任务栈 |
| `RELAY_IDLE_MS` / `RELAY_MAX_MS` | 20000 / 120000 | 空闲多久收尾 / 单条连接硬上限 |
| `RELAY_CONNECT_TIMEOUT_MS` / `RELAY_MIN_FREE_HEAP` | 8000 / 16000 | 连真实服务器的超时 / 空闲堆低于此值拒绝新中继 |
| `CAPTURE_SELFTEST` | 0 | 开机自检（见 §8） |
| `SELFTEST_UPLINK_SSID` / `_PASS` | 注释掉 | 让自检自己配网（写进 NVS），用于无电脑时的 AI / 中继验证 |
| `SELFTEST_KEEP_UPLINK` / `SELFTEST_WIFI_FIXTURE` | 0 / 0 | 保留自检写进去的上游凭据 / 是否跑「假 SSID 写入再删」这段 |
| `CHAT_CAPACITY` / `CHAT_TEXT_MAX` / `CHAT_NAME_MAX` | 48 / 240 / 16 | 聊天室容量与单条长度（字节） |
| `AI_API_HOST` / `AI_API_PATH` | `api.commandcode.ai` / `/provider/v1/chat/completions` | AI 代理的目标端点（OpenAI 兼容） |
| `AI_API_KEY` | `""`（空） | 编译期兜底 key，**仓库里保持空**；实际 key 优先级：NVS（`/setup` 页填写）> `include/Secrets.h` > 这里 > `-D AI_API_KEY=...`（`#ifndef` 保护，命令行可覆盖） |
| `AI_MODEL_DEFAULT` | `deepseek/deepseek-v4.1-flash` | Command Code 通道的默认模型（白名单见 `src/AiProvider.cpp`） |
| `AI_OFFICIAL_HOST` / `AI_OFFICIAL_PATH` / `AI_OFFICIAL_MODEL_DEFAULT` | `api.deepseek.com` / `/chat/completions` / `deepseek-chat` | DeepSeek 官方通道的主机、路径、默认模型 |
| `AI_CHAT_TOOLS` / `AI_CHAT_TOOL_STEPS` / `AI_CHAT_TOOL_TOTAL_MS` | 1 / 3 / 90000 | `/ai` 的「联网抓取」开关（0 = 页面上那个勾不再生效，走普通对话）、最多几步工具调用、整轮预算 |
| `AI_OFFICIAL_CHAT` | 0 | 0 = 关掉 DeepSeek 官方的两个 chat 模型（key 仍给 `web_search` 用）；改成 1 再把它加回 `/ai` 的下拉框 |
| `AI_QUEUE_WAIT_MS` | 180000 | 第二条 AI 请求排队的上限：一次只跑一条 TLS 对话（两条并发就是以前重启板子的那个坑），排队超时才回 503 |
| `CLOUD_HOST` / `CLOUD_PAGES_PATH` | `esp32.zuoqirun.top` / `/api/pages` | 网页仓库所在的中继主机与路径，`X-Board-Key` 在 `include/Secrets.h` 的 `SECRET_BOARD_KEY` |
| `CLOUD_MAX_BYTES` / `CLOUD_LIST_MAX` | 96 KB / 24 | 单个页面在板子这边的大小上限、`/cloud` 一次列多少个 |
| `IMAGE_MAX_BYTES` / `IMAGE_TIMEOUT_MS` | 320 KB / 15000 | `/api/image` 收图上限与收图超时；浏览器那边会先缩到 768 像素再传，所以正常只有 60–120 KB |
| `AI_AGENT_FETCH_MAX` | 24000 | 联网抓取（`fetch_url`）一次最多回填多少字符正文给模型；`/ai` 与 `/agent` 共用这一个值 |
| `AI_CHAT_CONTEXT_BYTES` | 64 KB | `/ai` 这一侧的历史预算：浏览器发回来的旧轮次按这个上限从**最旧的开始丢** |
| `AI_CHAT_BODY_MAX` | 24 KB | 一次 `/api/ai`、`/api/agent` 请求体最多收多少字节（历史就装在这里面，旁边还要留位置给 mbedTLS） |
| `AI_CHAT_HISTORY_TURNS` | 40 | 一次最多切出多少条历史消息 |
| `AI_READ_TIMEOUT_MS` / `AI_TOTAL_TIMEOUT_MS` | 12000 / 75000 | 单次读超时 / 整轮硬上限 |
| `AI_MAX_TOKENS` | 0 | 每步回复的 token 上限；**0 = 请求里不下发这个字段**，交给上游默认（非 0 时才发 `max_tokens`） |
| `AI_MIN_FREE_HEAP` | 40000 | 空闲堆低于此值直接 503。TLS 缓冲改从 PSRAM 拿（`include/TlsMem.h`）之后，这条线只为请求正文与 lwIP 留位置 |
| `AI_AGENT_MAX_STEPS` | 0 | 板内 agent 最多跑几轮工具调用；**0 = 不限**，一直跑到模型不再要工具、内存不够或用户按停止 |
| `AI_AGENT_TOTAL_TIMEOUT_MS` | 0 | 整轮硬上限；0 = 不限时（设成正数时，剩余不足 9 s 就不再开新步）。**没有单步超时**：一次上游请求的空档由 `AI_AGENT_READ_TIMEOUT_MS` 管，整轮由这个值管 |
| `AI_AGENT_READ_TIMEOUT_MS` / `AI_AGENT_WRITE_TIMEOUT_MS` | 45000 / 20000 | 两段流式增量之间允许的空档 / 写完一整条请求体的上限。读超时决定"上游卡住多久就放弃这一轮"——原来是 90 秒，一次卡顿就把唯一的 agent 名额占满一分半，2026-12-11 收到 45 秒 |
| `AI_AGENT_STEP_FLOOR_MS` | 9000 | 剩余预算少于此值就不再开新步，直接收尾 |
| `AI_AGENT_FETCH_MS` | 12000 | 单次 `fetch_url` 的连接+读取预算 |
| `AI_AGENT_TOOL_MAX` | 16 KB | 单次工具结果回给模型的字节上限，超了截断并在末尾标注 |
| `AI_AGENT_MIN_FREE_HEAP` | 24000 | agent 循环的内存门槛（内部堆；TLS 缓冲已在 PSRAM，所以与对话侧同档） |
| `AI_AGENT_CONTEXT_BYTES` | 512 KB | 一轮 agent 的 transcript 上限，全在 PSRAM 里；到顶就自己收尾，不再接着烧 token |
| `PAGE_SLOTS` / `PAGE_MAX_BYTES` / `PAGE_POOL_BYTES` | 8 / 48 KB / 512 KB | agent 发布页面的槽位、单页上限、总池子 |
| `OTA_TIMEOUT_MS` / `OTA_IDLE_MS` | 900000 / 25000 | 一次上传或一次仓库下载的总预算与「多久没新字节算断线」。经 EdgeOne 实测 1.2 MB 要 160 s（约 7.5 KB/s），旧的 120 s 总预算会把下载掐在一半 |
| `OTA_FW_PATH` | `/api/fw/latest` | 仓库里「最新固件」的查询路径，`?env=` 由编译宏决定 |
| `OTA_FW_ENV` | `napt` / `n16r8` | 自动按 `IFLYTEK_IDF_APP` 选：两个 env 的固件不能混装 |
| `WEB_PROXY_MAX_BYTES` | 24 KB | 一页改写后交回去的 markup 上限，超了截断并在浮动条标注 |
| `WEB_PROXY_MAX_SOURCE_BYTES` | 320 KB | 为了找到正文最多读多少原始 markup（大站的 `<head>` 可能上百 KB） |
| `WEB_PROXY_MAX_TAIL` | 64 KB | 从 `<body>` 起取多少字节进改写；够数就提前收工 |
| `WEB_PROXY_MAX_HEAD_KEEP` | 8 KB | 瘦身模式下 `<head>` 超过这个长度就换成精简头 |
| `WEB_PROXY_MAX_ASSET_BYTES` | 1 MB | 图片/字体这类不改写的资源上限 |
| `WEB_PROXY_TIMEOUT_MS` | 9000 | 一次代理的整段预算（连接 + 头 + 正文，含重定向在内） |
| `WEB_PROXY_MAX_REDIRECTS` | 5 | 最多跟几跳 `3xx` |
| `WEB_PROXY_MIN_FREE_HEAP` / `WEB_PROXY_MIN_BLOCK` | 12000 / 8192 | 空闲内部堆或最大连续块不够就直接 503，不去赌分配 |
| `WEB_PROXY_CACHE_BYTES` / `WEB_PROXY_CACHE_ITEM` | 4 MB / 256 KB | PSRAM 缓存总量与单条上限（LRU，命中带 `X-Cache: hit`） |
| `WEB_PROXY_PREFETCH_MAX` | 12 | 每页最多预取几条资源（`img`/`link[stylesheet]`/`script`/`source`） |
| `WEB_PROXY_MAX_IMAGES` / `WEB_PROXY_MAX_SCRIPTS` | 8 / 4 | 瘦身视图保留的图片与外部脚本条数，其余丢弃（`/raw/` 全留） |
| `WEB_PROXY_MAX_INLINE` / `WEB_PROXY_MAX_INLINE_STYLE` | 4 KB / 8 KB | 超过这个长度的内联 `<script>` / `<style>` 在瘦身视图里丢掉 |
| `NTP_SERVER_1/2`、`TIMEZONE_OFFSET_SEC` | 阿里/国家授时、+8 | 连上上游网络后对时（上游凭据在配置页里填，不再编译进固件） |

## 8. 自检（没有客户端也能验证）

把 `CAPTURE_SELFTEST` 置 1 重编，开机 2.5 s 后板子会用**自己的网络栈**连自己的两个门户（下面是 `esp32-s3-n16r8` 的输出；`esp32-s3-napt` 见本节末尾）：

```
[selftest] probing own portals (loopback through the soft AP)
[selftest] http 136 bytes: HTTP/1.1 200 OK
[selftest] http page: HTTP/1.1 200 OK            ← Host: www.iflytek.com 回配置页
[selftest] api-status: HTTP/1.1 200 OK           ← /api/status JSON
[selftest] config-page: HTTP/1.1 200 OK          ← /setup
[selftest] config-page-host: HTTP/1.1 200 OK     ← Host: www.iflytek.com
[selftest] api-wifi-empty: HTTP/1.1 400 Bad Request
[selftest] api-wifi-save: HTTP/1.1 200 OK        ← 存进 NVS 并开始连接
[selftest] sta state=connecting saved=selftest-fixture
[selftest] api-wifi-cleanup: HTTP/1.1 200 OK     ← 清掉测试凭据
[selftest] chat-post: HTTP/1.1 200 OK            ← /api/chat 发一条
[selftest] chat-get: HTTP/1.1 200 OK (84 bytes, chinese=1)
[selftest] chat-page: HTTP/1.1 200 OK (8192 bytes)
[tls] 192.168.4.1:443 sni=192.168.4.1 TLS1.2 ECDHE-ECDSA-AES256-GCM ja3=120ada5e5b44bcad9ade720d0342b25b
[tls] handshake ok sni=192.168.4.1 alpn=-
[selftest] tls-page body 8192 bytes, setup=1 json=0 ok=0   ← HTTPS 侧同样是配置页
[selftest] ai: HTTP/1.1 503 Service Unavailable in 17ms     ← 没有上游 WiFi 时直接 503
[selftest] done - open the dashboard to see the captured rows
```

配好上游网络（或临时在 `Config.h` 里填 `SELFTEST_UPLINK_SSID` / `SELFTEST_UPLINK_PASS`，自检会直接把凭据写进 NVS 自己配网）后，同一个自检会真的问一次模型，并顺手验一遍中继放行：

```
[selftest] uplink: joining "MY-2G-HOTSPOT" -> saved
[sta] connected ssid=MY-2G-HOTSPOT ip=192.168.1.57 rssi=-36
[selftest] probing own portals over the uplink at 192.168.1.57
[ai] heap free=90256 min=14352
[ai] done deepseek/deepseek-v4.1-flash 100 bytes in 11508ms
[selftest] ai: HTTP/1.1 200 OK in 13252ms, 720 bytes, events=16 text~300 think~263
[pass] example.com:80 closed 931 bytes in 2617ms (active=0)
[selftest] pass-http: HTTP/1.1 200 OK, 589 bytes, real-server=1        ← 真的从 example.com 拉到了页面
[selftest] pass-tls: sni=example.com rc=0 TLSv1.2 TLS-ECDHE-ECDSA-WITH-AES-128-GCM-SHA256 in 2023ms,
                     issuer=C=US, O=SSL Corporation, CN=Cloudflare TLS Issuing ECC CA 3   ← 真证书透传，没被 MITM
[selftest] pass-guard: sni=192.168.4.1 rc=0 ... CN=IFLYTEK TRACE Demo Root CA  ← 连自己不会回环
[selftest] pass: 2 new sessions, 5198 bytes relayed, active=0 denied=0
```

`esp32-s3-napt` 版自检会跳过所有 socket 探针（板子在这版连不上自己的地址），只报状态：

```
[selftest] socket probes skipped: this build routes with lwIP NAPT
[selftest] napt=1 uplink=connected/192.168.137.50 heap=103427 ai=****aB3d
[selftest] relay slots=4 sessions=0 bytes=0 denied=0
```

三个开关都默认「不动你的东西」：

- `SELFTEST_KEEP_UPLINK 1` → 自检写进去的上游凭据**保留**，方便接着从电脑打 STA IP；默认 `0` 会在结尾 `forgetSta()` 清掉；
- `SELFTEST_WIFI_FIXTURE 1` → 才跑「写一条假 SSID 再删」这段；默认 `0`，**不会清掉你自己在 `/setup` 里存的上游网络**（早期版本没这个开关，踩过坑）；
- `/api/aikey` 的存取测试只在 NVS 里没 key 时执行（key 来自 `Secrets.h` 时完全不碰 NVS）。

一次跑通就说明 HTTP 解析、ClientHello 解析、mbedtls 服务端握手、请求解密、路由分发、表单解析、聊天室读写与 NVS 写入全链路正常。默认关闭，避免污染演示日志。

## 9. 代码结构

```
include/Config.h        引脚、热点、端口、UI 几何、功能开关
include/CaptureLog.h    环形日志（64 条，去重合并，互斥锁）
include/DnsServer.h     UDP 53 通配应答 + 域名记录（文件已改名 CaptureDns.h，见下方说明）
include/CaptureDns.h    DNS 服务：默认通配劫持；`CAPTURE_NAPT=1` 时只劫持 iflytek、其余转发上游
include/NaptState.h     运行期 NAPT 标志（看板 `NAT` 徽标与 `/api/status` 的 `pass.napt`）
include/NetManager.h    AP + STA 射频管理，NVS 存上游凭据，扫描与重连
include/TlsHello.h      ClientHello 解析（SNI / ALPN / 密码套件 / JA3）
include/TlsSniffer.h    TCP 443 / 853 嗅探，分发到门户或只记录
include/TlsPortal.h     mbedtls 服务端，回放已读 ClientHello，读出明文请求
include/RelayGateway.h  非 iflytek 域名的 TCP 中继（按 SNI/Host 拼真实服务器，TLS 端到端）
include/HttpPortal.h    TCP 80 门户（读请求 + 表单体）
include/PortalRoutes.h  :80 与 :443 共用的路由（页面 / JSON API / 配网）
include/ConfigPage.h    设备配置页 + 图标模板
include/ChatStore.h     48 槽环形聊天记录（互斥锁、UTF-8 安全截断、JSON 输出）
include/ChatPage.h      聊天室页面（轮询 /api/chat/<id>，textContent 防 XSS）
include/AiPage.h        AI 对话页面（SSE 增量渲染、通道/模型下拉、联网开关、思考块、markdown-lite）
include/AiProvider.h    两条 AI 通道的清单：主机、路径、默认模型、白名单、各自的 key
include/AiClient.h      上游客户端：按通道发请求、SSE 解析、reasoning/content 分流
include/AiServer.h      /api/ai 的分块转发（ChunkSink 包 HTTP socket；联网开关改走 AgentLoop）
include/AgentTools.h    工具表（OpenAI function schema）+ 同步执行器
include/AgentLoop.h     工具调用循环：发 messages → 读 tool_calls → 回填 tool 结果
include/AgentServer.h   /api/agent 的 SSE 包装（与 /api/ai 同样的 chunked 框）
include/AgentPage.h     /agent 控制台页面（单文件、无外部资源）
include/PageStore.h     PSRAM 页面注册表，/p/<name> 直接服务
include/AiKey.h         API key 来源：NVS → Secrets.h → Config.h → -D，并报告 source
include/Secrets.example.h  Secrets.h 模板（真文件 gitignored）
include/PortalPages.h   内嵌 HTML（捕获页 / 捕获面板 / 转义 / JSON 转义）
include/SelfTest.h      开机环路自检
src/main.cpp            SoftAP、NAPT 装配、core 0 上的四个任务
src/idf_app.cpp         仅 `esp32-s3-napt` 用：Arduino-as-component 的 `app_main()`
sdkconfig.defaults      `esp32-s3-napt` 的 Kconfig 基线（NAPT / PSRAM / PSK / 16 个 socket）
partitions_napt.csv     `esp32-s3-napt` 的分区表（factory 6 MB + coredump），IDF builder 只认项目内文件
tools/gen_certs.py      生成 CA + *.iflytek.com 证书 → include/PortalCerts.h
tools/gen_certs_pio.py  PlatformIO 预构建钩子：证书缺失时自动生成（产物 gitignored）
tools/preview_page.py   从 ConfigPage.cpp 抠出 HTML（带假数据）做离线预览
tools/cdp_shot.py       用 Chrome DevTools 协议给真机页面截图（含 JS 执行）
tools/serial_capture.py 抓串口日志（pyserial）
tools/gen_builtin_games.py 编译前把 games/*.html 烘成 include/BuiltinGamesData.h（板载离线副本）
tools/check_games.py    检查每个游戏的字节数/外链/自检项，--shot 顺手截图到 docs/games/
tools/upload_games.py   把 games/*.html 逐页 PUT 到 esp32.zuoqirun.top（网页仓库）
tools/publish_fw.py     编译并 POST 固件到 /api/fw/publish（--env napt|n16r8|both）
games/*.html            十四个单文件游戏（neon-drift / pulse-grid / gravity-well / crypt-run / neon-break / pipe-works / stack-tower / block-fall / lantern-run / orbital-siege / duel-pool / duel-c4 / duel-memory / duel-tug / arcade）
tools/hotspot.ps1       用 Windows PowerShell 5.1 + WinRT 开 2.4 GHz 移动热点（做真机联调时给板子当上游）
docs/config-page.png    配置页效果图（1100×960）
docs/web-proxy.png      `/web` 地址栏（真机页面）
docs/web-proxy-page.png `/web/r` 抓到的一页（底部浮动条显示真实地址与「ESP32 转发」）
docs/chat-page.png      聊天室效果图（真机 430×900）
docs/ai-page.png        AI 对话效果图（真机 1100×1000，真实模型回答）
tests/host/             ClientHello 解析器的 PC 端单元测试（g++）
```

任务划分：`dns`（6 KB 栈）、`http`（16 KB）、`tls`（20 KB）、`net`（6 KB，轮询上游状态）固定在 core 0；core 1 上是 Arduino 的 `loop()`（只做 OTA 重启闸门与空闲 tick，V2.0 起没有 UI 与触摸了）。`/api/ai` 与 `/api/agent` 各自在独立任务里跑（队列上限 180 s，见 §12），所以请求跑着的时候别的面板页面照样能开。

## 10. 重新生成证书

`certs/` 与 `include/PortalCerts.h` **不进版本库**（里面有私钥），首次 `pio run` 会自动调用 `tools/gen_certs.py` 生成；也可以手动跑：

```bash
python tools/gen_certs.py                  # 自动在 PATH / 常见安装位置找 openssl
python tools/gen_certs.py --openssl /path/to/openssl --days 3650
```

生成物：`certs/`（CA、服务器证书、私钥）+ `include/PortalCerts.h`（PEM 已转成 C 字符串，重编即生效）。
CA 主题 `CN=IFLYTEK TRACE Demo Root CA`；服务器证书 SAN 覆盖 `iflytek.com`、`*.iflytek.com`、`www/login/passport/account.iflytek.com` 与 `IP:192.168.4.1`。
CA 换了之后，手机/电脑里要重新装一次 `http://www.iflytek.com/ca.crt`。

## 11. 常见问题

| 现象 | 原因与处理 |
| --- | --- |
| 连上热点但网页打不开 | 设备没用热点下发的 DNS，手工把 DNS 设为 `192.168.4.1` |
| 配置页里扫描不到网络 | 扫描是单射频分时操作，连热点期间会短暂影响自身链路，属正常；路由器若是 5 GHz-only 则扫不到，换 2.4 GHz SSID |
| 配好上游后手机还是上不了网 | 默认 env 没有 NAT（见 §6「板子自己能不能上网」），热点只用于看门户与劫持演示；要真上网请编 `esp32-s3-napt` |
| 编 `esp32-s3-napt` 报 `undefined reference to start_ssl_client` | `sdkconfig.defaults` 里的 `CONFIG_MBEDTLS_PSK_MODES` 没生效：删掉 `sdkconfig.esp32-s3-napt` 再编（PlatformIO 不会因为 defaults 变了就重建它） |
| 编 napt 版后 `/api/status` 里 `pass.napt` 还是 `false` | 串口会打 `[napt] AP netif not ready ...`：等 STA 连上（走 `/setup` 配网）后会自己重试并打印 `[napt] routing 192.168.4.1/<mask ...> -> uplink is on` |
| 配网提示「还没连上」 | 密码错、信号弱或路由器拒绝：串口会打 `[sta] connect failed ...` 与重试计数，改密码后再存一次即可 |
| 浏览器报 `ERR_CERT_AUTHORITY_INVALID` | 预期行为：没装 CA 的样子，装了才会走明文分支 |
| 装了 CA 仍只有 TLS 行、没有 `*` 的 HTTP 行 | 客户端坚持 TLS 1.3，或开了 QUIC/HTTP3；关掉浏览器 QUIC 再试 |
| `[tls] handshake failed -0x....` | 客户端拒绝了我们的证书（未装 CA / 证书固定 / SNI 不在 SAN 内），属正常失败路径 |
| 面板刷新慢 | 单连接串行处理：同一时刻只服务一个客户端，页面 3 秒刷新 |
| `/ai` 回 `503`「上游 WiFi 未连接」 | 先在 `/setup` 配好 2.4 GHz 路由器；5 GHz-only 的 SSID 连不上 |
| `/ai` 回 `503`「内存不足」 | 空闲堆低于 `AI_MIN_FREE_HEAP`（52 KB）：等一下再问，或重启板子 |
| `/ai` 只吐出思考片段就停 | 该模型先流 `reasoning_content`，等正文即可；一直不结束就是上游拒绝（换模型） |
| 聊天室消息重启就没了 | 设计如此：只存 RAM，48 条环形 |
| 聊天室/配置页右侧被切掉 | 用手机浏览器打开；桌面窗口过窄时页头会隐藏「看板」入口 |
| 打开 `https://…/chat` 被跳到 `http://www.iflytek.com/chat` | 设计如此：聊天室与 AI 页只在 HTTP 提供，`302` 是正常的 |
| 其它网站打不开、一直转圈 | 上游 WiFi 没连（`/setup` 配 2.4 GHz 路由）、或路由只有 5 GHz；空口分时下大页面本来就慢 |
| 看视频卡成幻灯片 | 中继实测约 48 KB/s（单射频分时），只适合网页/图片；视频请用真路由器 |
| 看板上 `PASS` 行很多、日志被刷满 | 放行请求也记一条（绿色 `PASS`），`CAPTURE_LOG_CAPACITY` 是 64 条环形；`POST /api/clear` 或看板上的「清空」清掉 |

错误码速查：`-0x7280`（`MBEDTLS_ERR_SSL_WANT_READ`，正常轮询）、`-0x2700`（`X509_CERT_VERIFY_FAILED`，客户端不信任证书）、`-0x7780`（`FATAL_ALERT_MESSAGE`，对端发了 alert）。

## 12. 已知限制

- TLS 服务端只协商到 **TLS 1.2**；只支持 TLS 1.3 的客户端会握手失败。
- 单客户端串行：`TlsPortal` / `HttpPortal` 同一时刻处理一个连接，多标签页并发会排队。
- ClientHello 缓冲 4 KB，个别带超大 post-quantum key share 的浏览器可能被截断。
- 不处理 UDP 443（QUIC）、不做 DoH 解密、不转发真实站点内容。
- 只解析 HTTP/1.1 请求行；ALPN 被刻意限制在 `http/1.1`，避免 h2 帧解析。
- **默认 env 不做 NAT**：AP 客户端不能借板子上网（Arduino 预编译 core 未开 `CONFIG_LWIP_IP_FORWARD`）；放行靠用户态 TCP 中继，见下一条。要真路由请编 §3 里的 `esp32-s3-napt`。
- `esp32-s3-napt` 有 NAT，但**放行流量不再终结在板子上**：看板只显示 `NAT` 徽标，看不到那些站点的 SNI / Host（只有 `iflytek` 走的门户还完整可见）。两者都要就别开 NAPT，或用 `esp_wifi_set_promiscuous` 自己抓帧。
- 中继是**单射频分时**：AP 与 STA 共用 2.4 GHz，实测 1 MB 静态文件约 48 KB/s（≈0.4 Mbps），并发 4 条、空闲 20 s 收尾；够开网页与图片，**看不了视频**，也不适合大文件下载。（`esp32-s3-napt` 走 NAT 后不受这条限制）
- 中继只做明文 TCP 搬运：不缓存、不压缩、不改内容；QUIC/HTTP3（UDP 443）的连接不会被中继，浏览器会自动降级到 TCP 443。
- 配网扫描是阻塞操作（1–3 s），期间门户会短暂停摆；扫描结果不缓存，每次都要重新扫。
- `/api/ai` 与 `/api/agent` 现在各跑在自己的任务里（`AiServer::streamAsync` / `AgentServer::streamAsync`），门户不会因为它们卡住；但同时只跑一条，第二条会排队最多 180 s（`AI_QUEUE_WAIT_MS`），超时才 503。
- 聊天室与 AI 页面**只在 `:80` 提供**，`:443` 上对这几个路径只回 `302`，不做 TLS 版的流式转发。
- 板内 agent **不限步数**，一直做到不再要工具、撞上内存门槛或你按停止；页面的「停止 / 暂停」通过 `/api/agent/stop`、`/api/agent/pause` 打到正在跑的那个任务。
- 外壳页面带 30 天浏览器缓存（见 §6「浏览器缓存」）：改完固件如果浏览器还是旧样子，`Ctrl+F5` 一下；`/api/*` 与看板始终是实时的。
- agent 发布的页面在 **PSRAM**：重启就没了，而且没有路径隔离（只能生成 `[a-z0-9._-]` 的名字）；同一热点内任何人都能读、也能通过 `/api/agent` 让板子写页面，演示环境不要开放到不可信网络。
- agent **不能刷写 flash**：分区表没有 `otadata` / 双 app 槽，`Update.h` 会直接报错；要开得重排分区并重烧一次 USB（见 §6「板内 agent」一节末尾）。
- agent 不支持并行工具调用：一轮里模型返回多个 `tool_calls` 会按顺序一个个执行，不会并发。
- AI 走 `WiFiClientSecure::setInsecure()`（不校验云端证书）以省 40 KB 堆；只连 `api.commandcode.ai:443` 这一个固定域名。
- 聊天室消息只在 RAM：48 条环形、单条 ≤240 字节，重启即清空；没有鉴权，同一热点内任何人都能读和发。
- 上游只支持 2.4 GHz：路由器如果只开 5 GHz，`/api/scan` 看不到、也连不上（ESP32-S3 没有 5 GHz 射频）。

---

仅供自有设备与授权环境内的安全演示、教学与固件实验使用。CA 私钥在 `certs/`（已被 `.gitignore` 忽略），演示完请从被测设备上删除该根证书。
