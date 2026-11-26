# IFLYTEK TRACE · ESP32-S3 版「DNS 劫持 + 请求抓包」控制台

把一块 ESP32-S3 + 2.8 寸 SPI 触摸屏做成一台**便携式中间人演示终端**：它开一个热点，把连上来的设备的所有 DNS 请求指回自己，接管 `443/80` 端口，一边在屏上实时滚出请求列表，一边用自签 CA 让浏览器把 `https://www.iflytek.com` 的请求交出来。

- 硬件：ESP32-S3 N16R8（16 MB Flash / 8 MB PSRAM）+ 鸿讯 28005 2.8" 240×320 SPI TFT（ST7789V 或 ILI9341V 控制器 + FT6336U 电容触摸）
- 烧录：只用板载原生 USB（D+/D-，ESP32-S3 GPIO19/GPIO20），无需 USB-TTL
- 工程：PlatformIO / Arduino framework，`env:esp32-s3-n16r8`
- 教程级细节：屏上实时列表 + 详情页 + 手势，网页面板同源
- 板载网页：捕获面板 `/`（顶部导航直达聊天室、AI、配置）、设备配置页（`www.iflytek.com` / `/setup`）、局域网聊天室 `/chat`、AI 对话 `/ai`（Command Code 代理，SSE 流式）
- 不含任何密钥：仓库里没有 API key、没有私钥、没有别人的 SSID；证书在首次编译时本地生成（`certs/` 与 `include/PortalCerts.h` 已 gitignore），key 用 `/setup` 页写进板子或放进 `include/Secrets.h`

![屏幕示意](docs/ui-preview.png)

---

## 1. 它能截到什么，截不到什么

| 流量 | 能否看到 | 说明 |
| --- | --- | --- |
| DNS 查询（UDP 53） | ✅ 完整域名 | 通配应答，任何域名都指回 `192.168.4.1`，只记录 A 类真实查询 |
| TLS ClientHello（TCP 443） | ✅ SNI / 版本 / 密码套件 / ALPN / JA3 | 握手第一包本来就是明文 |
| DoT（TCP 853） | ✅ SNI / JA3 | 只嗅探，不透传（客户端会连接失败） |
| HTTPS 请求行、Host、User-Agent | ⚠️ 需在客户端装 CA | 屏上该行带 `*` 标记，表示已解密 |
| HTTP 请求（TCP 80） | ✅ 完整 | 含热点的连通性探测，会 302 到面板 |
| HTTP/3（QUIC，UDP 443） | ❌ | 固件不处理 UDP 443，浏览器会回落到 TCP |
| 证书固定（pinning）的 App | ❌ | 会直接握手失败，只能在日志里看到失败 |
| 装 CA 后的正文/表单内容 | ❌ | 只读第一行请求头，不做完整代理与内容解密 |

设计目标就是**演示 DNS 劫持 + 请求可视化**，所以 :443 上既不转发也不伪造正常响应，只回一个「请求已被捕获」的页面（Host 带 `iflytek` 时回设备配置页，见 §6）。

## 2. 接线

28005 模块与 ESP32-S3 的默认接线（可在 `include/Config.h` 改）：

| 模块引脚 | 功能 | ESP32-S3 |
| --- | --- | --- |
| VCC | 3.3V | 3V3 |
| GND | 地 | GND |
| CS | 片选 | GPIO10 |
| RESET | 复位 | GPIO15 |
| DC | 数据/命令 | GPIO14 |
| SDI | MOSI | GPIO11 |
| SCK | 时钟 | GPIO12 |
| LED | 背光 | GPIO16（PWM 调光） |
| SDO | MISO | GPIO13 |
| T_CLK | 触摸 I²C SCL | GPIO9 |
| T_SDI | 触摸 I²C SDA | GPIO8 |
| T_CS | 触摸复位 | GPIO17 |
| T_IRQ | 触摸中断 | GPIO18（固件用轮询，可不接） |
| T_SDO | 触摸 MISO | 不接 |

触摸芯片 FT6336U，7 位地址 `0x38`；屏幕按横屏 320×240 使用（`SCREEN_ROTATION 1`）。
屏幕与触摸共用 3V3，SPI 时钟默认 40 MHz；飞线较长时先把 `TFT_SPI_HZ` 降到 20–27 MHz 再排查花屏。

## 3. 编译与烧录

```powershell
# pio 不在 PATH 时用 %USERPROFILE%\.platformio\penv\Scripts\pio.exe
pio run                     # 编译（首次会联网拉 Adafruit 库，并自动生成演示证书）
pio run -t upload           # 走原生 USB 烧录（自动找 COM 口）
pio device monitor -b 115200
```

要点：

- 仓库里**没有任何密钥**：`certs/` 与 `include/PortalCerts.h` 由首次编译自动生成（`tools/gen_certs_pio.py`），AI 的 key 要么在 `include/Secrets.h`（`copy include\Secrets.example.h include\Secrets.h` 后填，已 gitignore），要么开机后到 `/setup` 页粘贴（存 NVS，换机器/重烧都不丢）。

- 板子插上后会出现一个 **USB-Serial/JTAG** 设备（VID:PID `303A:1001`），串口与烧录共用这一条 D+/D-。
- 自动进下载模式失败时：按住 **BOOT** → 点一下 **RST** → 松开 BOOT，再执行 `pio run -t upload`。
- `Serial` 已经重定向到 USB CDC（`ARDUINO_USB_CDC_ON_BOOT=1`），`setup()` 里留了 1.2 s 等枚举，避免开机日志丢失。
- 想换 ILI9341 版本的 28005：把 `include/Config.h` 里的 `CAPTURE_PANEL` 改成 `PANEL_ILI9341` 重编。
- 分区用 `huge_app.csv`（3 MB app），当前固件 Flash 34.9%（1098 KB）、RAM 47.5%。

## 4. 三分钟演示流程

1. **上电**，屏幕出现 `IFLYTEK TRACE` 顶栏与四个统计块（DNS / TLS / HTTP / DOT）。
2. **连热点**：`IFLYTEK-DEMO` / 密码 `iflytek123`（2.4 GHz，最多 4 台）。
   - 热点 DHCP 下发的 DNS 就是 `192.168.4.1`，连上即生效；个别设备不认，手工把 DNS 设成 `192.168.4.1`。
3. **在被测设备上打开** `https://www.iflytek.com`：
   - 屏上立刻出现 `DNS www.iflytek.com`（命中 `iflytek` 关键字，域名显示为琥珀色）；
   - 紧跟着一条 `TLS` 行：`sni=www.iflytek.com TLS1.2 ECDHE-...-AES128-GCM alpn=http/1.1 ja3=...`；
   - 浏览器随后报证书错误，因为用的是自签 CA。**这一步已经证明劫持成功**。
4. （可选）**装 CA 看明文**：在被测设备上访问 `http://192.168.4.1/ca.crt` 下载根证书并装成受信任的 CA：
   - Android：设置 → 安全 → 加密与凭据 → 安装证书 → CA 证书 → 选 `ca.crt`；
   - iOS：下载描述文件 → 设置 → 通用 → VPN 与设备管理 安装 → 通用 → 关于本机 → 证书信任设置 → 打开完全信任；
   - Windows：`certutil -addstore -f "ROOT" ca.crt`；
   - macOS：钥匙串访问 → 系统 → 导入 → 始终信任。

   装完再打开 `https://www.iflytek.com`，浏览器会直接渲染**板子自己的设备配置页**（见 §6「设备配置页」），屏上同时多出一行带 `*` 的 `HTTP` 记录：`GET / (decrypted)`。演示结束把这张 CA 删掉即可。
5. **配网（可选）**：在这个配置页里扫描并填上家里路由器的 SSID/密码 → 保存，板子就会自己连上游 WiFi（AP 热点不掉），之后可以做 NTP 对时、也能用 AI 对话。
6. **打开面板** `http://192.168.4.1/` 可以看到同一份日志的网页版（3 秒自动刷新）。
7. **聊天室**：`http://192.168.4.1/chat`（只走 HTTP），手机和电脑各自打开就能互发消息，屏上看不到但日志里会有 `HTTP /chat`。
8. **AI 对话**：`http://192.168.4.1/ai`，先在第 5 步配好上游网络，选个模型直接问；回答是板子用 `WiFiClientSecure` 转发 Command Code 的 SSE 流回来的，`/ai?ask=用一句话介绍 ESP32-S3` 可以直接带问题打开。

## 5. 屏幕界面与手势

```
┌──────────────────────────────────────────────┐
│ IFLYTEK TRACE           AP 192.168.4.1       │ 24px 顶栏
│ ALL  13/13                        T+01:23    │ 18px 状态行（过滤 / 计数 / 时钟）
├──────────┬──────────┬──────────┬─────────────┤
│ DNS   8  │ TLS   4  │ HTTP  1  │ DOT   0     │ 4 个统计块（可点）
├──────────┴──────────┴──────────┴─────────────┤
│ ▌www.iflytek.com            TLS     x2       │ 9 行，每行 15px
│ ▌www.iflytek.com            HTTP*   -        │ 左色条=类型，*=已解密
│ ▌xktptapi.changyan.com      TLS     -        │
│ ...                                          │
├──────────────────────────────────────────────┤
│ hold head=CAL   swipe=scroll    S1 X1 Y0     │ 页脚
└──────────────────────────────────────────────┘
```

手势（FT6336U 轮询，阈值见 `Config.h`）：

| 操作 | 效果 |
| --- | --- |
| 点列表行 | 打开详情页（域名、时间、端口、字节数、JA3、ALPN） |
| 详情页 PREV / NEXT 按钮 | 上一条 / 下一条（也可直接上下滑动） |
| 详情页 CLOSE 或点空白处 | 关闭详情 |
| 列表上下滑动 | 翻 3 行 |
| 长按列表空白处（>800 ms） | 清空日志 |
| 长按**顶栏**（y < 24） | 进入 3 点触摸校准（跟着三个校准环各点一次） |
| 长按**状态行**（24 ≤ y < 42） | 手动循环 8 种 `SWAP/FLIP` 组合，`MAP S1 X1 Y0 → … → S0 X0 Y0`；会清掉已存校准 |
| 长按**页脚**（y ≥ 227） | 切换屏幕颜色反相（换屏批次时现场救急） |
| 点任一统计块 | 切换「只看 iflytek」过滤 |

### 触摸校准：3 点仿射（推荐）

不同批次的 28005，触摸膜和面板的相对方向并不一致（有的转 180°，有的只镜像一个轴）。与其猜 `SWAP/FLIP`，固件直接解一个仿射矩阵：

1. 长按顶栏 1 秒，屏幕进入 `TOUCH CALIBRATION`；
2. 依次点三个校准环的圆心（左上 / 右上 / 左下），顺序屏上会提示 `1/3 → 2/3 → 3/3`；
3. 第三个点落下后立即求解 `x = a·u + b·v + c`、`y = d·u + e·v + f`（`u,v` 是 FT6336U 原始坐标），写入 NVS 命名空间 `touchcal`，重启后仍然有效；
4. 页脚右侧显示 `CAL`（绿色）表示正在用校准；显示 `S1 X1 Y0` 表示还在用默认 `SWAP/FLIP` 组合；
5. 校准失败（三次点得太近，三角形退化）会提示 `CAL FAILED`，重来即可；校准途中长按任意位置可取消。

默认组合（无校准时）与 Amap-for-ESP32 参考工程一致：`screen_x = 319 − raw_y`、`screen_y = raw_x`。

### 触摸排错

手指按下时不再往屏上画十字准星（那会把列表盖住）。排错看两处：

- **串口**：每次手势打印 `[touch] x=.. y=.. raw=..,.. held=..ms d=(dx,dy)`，校准过程中还有 `[touch] cal point 1/3 raw=..,.. -> target ..,..` 与 `[touch] calibrated x=… y=…`；
- **校准界面**：长按顶栏进入后，手指按在哪里就在哪里画一个蓝色小圈，页脚同步显示 `raw u,v`，可以直接对比“手指位置”和“原始坐标”。

`raw` 是 FT6336U 寄存器原值（`u` = 0x03/0x04，`v` = 0x05/0x06），`x y` 是映射到 320×240 之后的坐标；页脚右侧显示当前映射来源（`CAL` 或 `S1 X1 Y0`）。

左上角 `ALL / IFLYTEK` 表示当前过滤状态；时钟在没配上游网络时显示 `T+123s` 运行时长，在配置页存好路由器并连上后走 NTP 显示本地时间。

### 刷新方式（为什么现在不闪）

旧版每次重绘都先 `fillScreen()` 清空整屏、再逐块画回来，屏幕中间的 30 ms 空白就是肉眼看到的“一闪一闪”。现在改成**分区局部刷新**：

| 区域 | 何时重画 |
| --- | --- |
| 顶栏 `0–24` | 只在首次上电（内容静态） |
| 状态行 `24–44` | 每秒一次时钟，或过滤状态变化 |
| 四宫格 `44–80` | 计数变化时才重画 |
| 表头 + 9 行 `80–227` | 有新事件时逐行重画，无空白帧 |
| 页脚 `227–240` | 映射标签变化时 |

好处是永远不会有“整屏变黑再画回来”的中间帧；详情页打开后也停止跟随新流量重绘，读的时候画面不会抖。

## 6. Web 面板接口

| 路径 | 作用 |
| --- | --- |
| `/` | 捕获面板（HTML，3 秒刷新），顶部一排导航卡片直达 `/chat`、`/ai`、`/setup` |
| `/setup`、`/config` | 设备配置页（配网 / 状态 / 设备信息，页脚同样带 `/chat`、`/ai` 链接） |
| **Host 含 `iflytek`** 的任意路径 | 同一个配置页（`www.iflytek.com` 指过来看到的就是它），同时记一条 HTTP 日志 |
| `/chat` | **局域网聊天室**（仅 HTTP；热点下所有设备共享，消息存在板子 RAM） |
| `/api/chat` | `GET` 全量 / `POST` 表单 `name` + `text` 发消息（仅 HTTP） |
| `/api/chat/<id>` | `GET` 增量拉取（`id` 之后的新消息），前端 1.2 s 轮询用（仅 HTTP） |
| `/api/chat/clear` | `POST` 清空聊天记录（仅 HTTP） |
| `/ai` | **AI 对话页**（仅 HTTP，DeepSeek 风格，SSE 流式），`/ai?ask=问题` 可直接提问 |
| `/api/ai` | `POST` JSON `{"prompt":"…","model":"…"}` → `text/event-stream` 流式应答（仅 HTTP） |
| `/api/status` | 设备状态 JSON（固件/运行时长/热点/上游/堆/捕获计数） |
| `/api/scan` | 扫描附近 2.4 GHz 网络，返回 `[{"ssid","rssi","secure"}]`（阻塞 1–3 s） |
| `/api/wifi` | `POST` 表单 `ssid` + `pass`：写入 NVS 并存进内存，随即开始连接；空 SSID 返回 400 |
| `/api/wifi/forget` | `POST`：清除已保存的上游网络 |
| `/api/aikey` | `POST` 表单 `key`：把 API key 写进 NVS（空值即清除，上限 200 字节） |
| `/api/log` | 捕获日志 JSON（`kind/host/peer/port/hits/info`） |
| `/api/clear` | 清空日志 |
| `/ca.crt` | 下载根证书（`application/x-x509-ca-cert`） |
| `/favicon.svg` | 内置站点图标（`image/svg+xml`） |
| 其它任意路径 | 返回「请求已被捕获」页面（同时记一条 HTTP 日志） |
| `/generate_204` 等探测路径 | 302 到 `http://192.168.4.1/setup`，触发系统「登录网络」提示并直接落到配置页 |

### 设备配置页：`www.iflytek.com`

访问 `http(s)://www.iflytek.com` 时返回的不是“请求已被捕获”，而是**固件自带的设备配置页**：

- 模板在 `src/ConfigPage.cpp` 的 `kTemplate`（约 13 KB，单文件、零外部请求：不引 CSS/字体/远程脚本/远程图片，唯一图标走板载 `/favicon.svg`）；
- 顶部三宫格是实时状态：上游 WiFi（SSID / IP / 信号）、本机热点（SSID / IP / 客户端数）、运行时长与固件标识；
- WiFi 表单支持**扫描附近网络**（点 chip 直接填 SSID）、密码明文开关、保存并连接、忘记网络；
- **AI 助手**卡片可以粘贴 Command Code 的 API key（存 NVS 命名空间 `aikey`，也可清除），页面只显示掩码 `****后四位`；
- 设备表格显示热点地址、已连客户端、上游 IP/信号、已保存网络、空闲堆/最低堆、捕获计数，底部直链捕获面板、`/ca.crt`、`/api/status`；
- 凭据存在 NVS 命名空间 `netcfg`（键 `ssid` / `pass`），掉电保留、开机自动重连；改完不用重启，`NetManager` 会断开旧链路重连；
- 三个占位符 `@@SSID@@` / `@@IP@@` 在响应时替换成热点名与热点 IP；页面里的 `fetch` 用 `location.origin` 拼绝对地址，HTTP 与 HTTPS 两条路径都能用；
- 只要 Host 里带 `iflytek`（`www.iflytek.com`、`login.iflytek.com`、`iflytek.com:8443` 都算），HTTP 与 HTTPS 都会命中；
- 改页面：直接编辑 `kTemplate` 里的 HTML → `pio run -t upload`；
- 想在电脑上先看效果：`python tools/preview_page.py` 会从 C++ 源码里把 HTML 抠出来、注入一份假的 `/api/status` 数据，写成 `docs/config-page.html`（截图见 `docs/config-page.png`）。

### 板子自己能不能上网？

- 射频是 **AP + STA 并存**（单 2.4 GHz 分时），所以在配置页里存好路由器之后，**板子自身**可以联网：NTP 对时、以后做 OTA 都能用，热点与门户照旧工作；
- **AP 下的客户端不能借板子上网**：这需要 lwIP 编译期打开 `CONFIG_LWIP_IP_FORWARD` + NAPT，而 Arduino-ESP32 官方预编译库没开（`liblwip.a` 里 `ip4_napt.c.obj` 存在但导不出符号，`esp_netif_napt_enable()` 不可用），所以本项目只做 DNS 劫持，不做热点路由；
- 真要给客户端做“连热点就能上网”，得用自定义 `sdkconfig` 重编 Arduino core（或直接写 ESP-IDF 工程）打开 `CONFIG_LWIP_IP_FORWARD`，本项目不依赖这条路径；
- 上游连接失败（密码错 / 5 GHz-only / 信号弱）不会影响热点与劫持演示，状态栏照常显示 `T+123s` 运行时长。

### 局域网聊天室：`/chat`

- 浏览器打开 `http://192.168.4.1/chat`，同一热点下所有设备看到同一份消息，**消息只存在板子 RAM**，重启即清空；
- **只在 HTTP 提供**：`https://www.iflytek.com/chat` 会 `302` 到 `http://192.168.4.1/chat`（不为了一个局域网页面再跑一次 TLS 握手）；
- 存储是 `include/ChatStore.h` 里的 48 槽环形队列：单条正文 ≤ 240 字节、昵称 ≤ 16 字节，超出按 UTF-8 边界截断；超过 48 条自动覆盖最旧的；
- 前端 1.2 s 轮询 `/api/chat/<lastId>` 增量拉取（不是 WebSocket，省内存），消息用 `textContent` 渲染，粘贴的 HTML 不会被执行；
- 昵称存在浏览器 `localStorage`，默认 `游客+4 位数字`；Enter 发送、Shift+Enter 换行；
- 截图：`docs/chat-page.png`（真机 `430×900`，用 `tools/cdp_shot.py` 通过 DevTools 协议截的）。

### AI 对话：`/ai`（Command Code 代理）

- 页面参考 DeepSeek 开源的 chat 界面重画（单文件、无外部资源）：模型下拉、思考过程折叠块、markdown-lite 正文、停止按钮、建议问题 chips、`/ai?ask=问题` 深链；
- 真正的推理在云端，**API key 只在芯片里**：仓库里 `AI_API_KEY` 是空串，key 通过 `/setup` 页写进板子 NVS（命名空间 `aikey`），或者放在 `include/Secrets.h`（gitignored，见 `include/Secrets.example.h`）。浏览器只请求 `/api/ai`，永远看不到 key；
- 链路：浏览器 `POST /api/ai` → 板子用 `WiFiClientSecure` 连 `api.commandcode.ai:443` → 上游 SSE 逐块回传 → 板子转成 `data: {"t":"think|text","d":"…"}` 的 `text/event-stream`（chunked）→ 页面边收边渲染；
- **只在 HTTP 提供**：`https://…/ai` 与 `/api/ai` 都 `302` 到 `http://192.168.4.1/...`；TLS 通道只用来做「装了 CA 看明文请求」的演示，不承担这些页面；
- 免费档实测可用的模型（写死在 `src/AiClient.cpp` 的白名单里）：`deepseek/deepseek-v4.1-flash`（默认）、`Qwen/Qwen3.8-Flash`、`z-ai/glm-5.3-flash`、`moonshotai/Kimi-K3`、`tencent/hy4-flash`、`inclusionai/ling-3.1-flash`、`minimax/minimax-m3.1-flash`、`meituan/LongCat-2.0`、`ornith/ornith-1.5-122b`；`gpt-5.x` / `claude-*` 需要 Pro 档，会直接回 `err` 事件；
- 上游要求先配好 WiFi（`/setup`），没连上游时 `/api/ai` 直接回 503 `上游 WiFi 未连接`；没有 key 时回 503 `还没有 API key`；
- 第一次调用约 3–5 s 出首字（板子要跑一次完整 TLS 握手），整轮最长 75 s 强制收尾；空闲堆低于 `AI_MIN_FREE_HEAP`（52 KB）时直接回 503，不会因为内存不足把板子拖挂；
- 截图：`docs/ai-page.png`（真机 `1100×1000`，问题与回答都是板子转发回来的真实内容）。

## 7. 配置项（`include/Config.h`）

| 宏 | 默认 | 说明 |
| --- | --- | --- |
| `CAPTURE_PANEL` | `PANEL_ST7789` | 面板控制器；白屏/花屏时换 `PANEL_ILI9341` |
| `TFT_SPI_HZ` | 40 MHz | 屏 SPI 时钟 |
| `SCREEN_ROTATION` / `TFT_INVERT` | 1 / 1 | 横屏；这块 28005 出厂颜色是反的，所以默认置 1（可长按顶栏现场切换） |
| `AP_SSID` / `AP_PASSWORD` | `IFLYTEK-DEMO` / `iflytek123` | 热点（密码至少 8 位） |
| `AP_IP_*` | 192.168.4.1 | 热点网段地址，DNS 应答也用它 |
| `TOUCH_SWAP_XY` / `TOUCH_INVERT_X` / `TOUCH_INVERT_Y` | 1 / 1 / 0 | 无校准时的默认映射（与 Amap-for-ESP32 一致：`x=319−raw_y`、`y=raw_x`）；长按状态行可现场循环，长按顶栏做 3 点校准 |
| `CAPTURE_TLS_PORTAL` | 1 | 关掉就只嗅探 ClientHello，不做 TLS 服务端 |
| `CAPTURE_DOT_SNIFF` | 1 | 是否监听 853 |
| `CAPTURE_JA3` | 1 | 计算 JA3 MD5 |
| `CAPTURE_QUIET_DNS` | 1 | 过滤系统连通性探测的域名 |
| `CAPTURE_DEDUPE_MS` | 2500 | 同一条请求在该窗口内合并计数 |
| `CAPTURE_LOG_CAPACITY` | 64 | 环形日志条数 |
| `CAPTURE_SELFTEST` | 0 | 开机自检（见 §8） |
| `CHAT_CAPACITY` / `CHAT_TEXT_MAX` / `CHAT_NAME_MAX` | 48 / 240 / 16 | 聊天室容量与单条长度（字节） |
| `AI_API_HOST` / `AI_API_PATH` | `api.commandcode.ai` / `/provider/v1/chat/completions` | AI 代理的目标端点（OpenAI 兼容） |
| `AI_API_KEY` | `""`（空） | 编译期兜底 key，**仓库里保持空**；实际 key 优先级：NVS（`/setup` 页填写）> `include/Secrets.h` > 这里 |
| `AI_MODEL_DEFAULT` | `deepseek/deepseek-v4.1-flash` | 默认模型（白名单见 `src/AiClient.cpp`） |
| `AI_READ_TIMEOUT_MS` / `AI_TOTAL_TIMEOUT_MS` | 12000 / 75000 | 单次读超时 / 整轮硬上限 |
| `AI_MIN_FREE_HEAP` | 52000 | 空闲堆低于此值直接 503，避免 TLS 客户端把板子拖挂 |
| `NTP_SERVER_1/2`、`TIMEZONE_OFFSET_SEC` | 阿里/国家授时、+8 | 连上上游网络后对时（上游凭据在配置页里填，不再编译进固件） |

## 8. 自检（没有客户端也能验证）

把 `CAPTURE_SELFTEST` 置 1 重编，开机 2.5 s 后板子会用**自己的网络栈**连自己的两个门户：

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

配好上游网络（或临时在 `Config.h` 里填 `SELFTEST_UPLINK_SSID` / `SELFTEST_UPLINK_PASS` 让自检自己配网）后，同一个自检会真的问一次模型：

```
[selftest] uplink: joining "MY-2G-HOTSPOT" -> HTTP/1.1 200 OK
[sta] connected ssid=MY-2G-HOTSPOT ip=192.168.1.57 rssi=-36
[ai] heap free=90256 min=14352
[ai] done deepseek/deepseek-v4.1-flash 100 bytes in 11508ms
[selftest] ai: HTTP/1.1 200 OK in 13252ms, 720 bytes, events=16 text~300 think~263
```

一次跑通就说明 HTTP 解析、ClientHello 解析、mbedtls 服务端握手、请求解密、路由分发、表单解析、聊天室读写与 NVS 写入全链路正常，自检结束后会把测试用的 `selftest-fixture` 凭据删掉。默认关闭，避免污染演示日志。

> ⚠️ 自检会 `POST /api/wifi` 写入一条假凭据再 `forget`，**因此会清掉你之前存进 NVS 的上游网络**。演示前请先在 `/setup` 里重新填一次路由器密码。

## 9. 代码结构

```
include/Config.h        引脚、热点、端口、UI 几何、功能开关
include/CaptureLog.h    环形日志（64 条，去重合并，互斥锁）
include/DnsServer.h     UDP 53 通配应答 + 域名记录
include/NetManager.h    AP + STA 射频管理，NVS 存上游凭据，扫描与重连
include/TlsHello.h      ClientHello 解析（SNI / ALPN / 密码套件 / JA3）
include/TlsSniffer.h    TCP 443 / 853 嗅探，分发到门户或只记录
include/TlsPortal.h     mbedtls 服务端，回放已读 ClientHello，读出明文请求
include/HttpPortal.h    TCP 80 门户（读请求 + 表单体）
include/PortalRoutes.h  :80 与 :443 共用的路由（页面 / JSON API / 配网）
include/ConfigPage.h    设备配置页 + 图标模板
include/ChatStore.h     48 槽环形聊天记录（互斥锁、UTF-8 安全截断、JSON 输出）
include/ChatPage.h      聊天室页面（轮询 /api/chat/<id>，textContent 防 XSS）
include/AiPage.h        AI 对话页面（SSE 增量渲染、思考块、markdown-lite）
include/AiClient.h      上游客户端：白名单模型、SSE 解析、reasoning/content 分流
include/AiServer.h      /api/ai 的分块转发（ChunkSink 包 HTTP socket）
include/AiKey.h         API key 来源：NVS → Secrets.h → Config.h（仓库里为空）
include/Secrets.example.h  Secrets.h 模板（真文件 gitignored）
include/PortalPages.h   内嵌 HTML（捕获页 / 捕获面板 / 转义 / JSON 转义）
include/TftUi.h         320×240 深色控制台 + 详情层 + 手势
include/TouchInput.h    FT6336U 直读驱动 + 手势识别 + 3 点仿射校准（NVS）
include/SelfTest.h      开机环路自检
src/main.cpp            SoftAP、服务装配、core 0 上的四个任务
tools/gen_certs.py      生成 CA + *.iflytek.com 证书 → include/PortalCerts.h
tools/gen_certs_pio.py  PlatformIO 预构建钩子：证书缺失时自动生成（产物 gitignored）
tools/preview_page.py   从 ConfigPage.cpp 抠出 HTML（带假数据）做离线预览
tools/cdp_shot.py       用 Chrome DevTools 协议给真机页面截图（含 JS 执行）
tools/serial_capture.py 抓串口日志（pyserial）
docs/config-page.png    配置页效果图（1100×960）
docs/chat-page.png      聊天室效果图（真机 430×900）
docs/ai-page.png        AI 对话效果图（真机 1100×1000，真实模型回答）
docs/ui-preview.png     屏幕界面效果图（640×480，2 倍模拟）
tests/host/             ClientHello 解析器的 PC 端单元测试（g++）
```

任务划分：`dns`（6 KB 栈）、`http`（16 KB）、`tls`（20 KB）、`net`（6 KB，轮询上游状态）固定在 core 0，UI 与触摸在 core 1 的 `loop()` 里跑，互不阻塞。`/api/ai` 在 http/tls 任务里同步转发（最长 75 s），这期间其它面板请求会排队，见 §12。

## 10. 重新生成证书

`certs/` 与 `include/PortalCerts.h` **不进版本库**（里面有私钥），首次 `pio run` 会自动调用 `tools/gen_certs.py` 生成；也可以手动跑：

```bash
python tools/gen_certs.py                  # 自动在 PATH / 常见安装位置找 openssl
python tools/gen_certs.py --openssl /path/to/openssl --days 3650
```

生成物：`certs/`（CA、服务器证书、私钥）+ `include/PortalCerts.h`（PEM 已转成 C 字符串，重编即生效）。
CA 主题 `CN=IFLYTEK TRACE Demo Root CA`；服务器证书 SAN 覆盖 `iflytek.com`、`*.iflytek.com`、`www/login/passport/account.iflytek.com` 与 `IP:192.168.4.1`。
CA 换了之后，手机/电脑里要重新装一次 `http://192.168.4.1/ca.crt`。

## 11. 常见问题

| 现象 | 原因与处理 |
| --- | --- |
| 屏幕全黑 / 白屏 | 控制器不对：`CAPTURE_PANEL` 换 `PANEL_ILI9341`；或背光没接（GPIO16） |
| 颜色反相 | `TFT_INVERT` 置 1 |
| 触摸无反应 | 检查 GPIO8/9/17 与 3.3V；串口应打印 `[touch] FT6336U ready, chip id 0x64 mapping=S1 X1 Y0`，并按一下屏幕看有没有 `[touch] x=.. y=.. raw=..,..` |
| 刷新时一闪一闪 | 已改为分区局部刷新（见 §5「刷新方式」）。若仍有整块抖动或花屏，多半是杜邦线太长导致 40 MHz SPI 信号完整性变差：把 `TFT_SPI_HZ` 降到 `27000000UL` 再试 |
| 触摸点与手指位置镜像/旋转错位 | 长按顶栏做 3 点校准（推荐）；或长按状态行循环 8 种 `SWAP/FLIP`，直到点左上角时校准环落在左上角 |
| 校准后仍偏移 | 校准前先确认 `Wire.setTimeOut`/I2C 正常（串口有 `[touch] FT6336U ready, chip id 0x64`），三个校准点要尽量离得远；页脚显示 `CAL` 才说明校准生效 |
| 连上热点但网页打不开 | 设备没用热点下发的 DNS，手工把 DNS 设为 `192.168.4.1` |
| 配置页里扫描不到网络 | 扫描是单射频分时操作，连热点期间会短暂影响自身链路，属正常；路由器若是 5 GHz-only 则扫不到，换 2.4 GHz SSID |
| 配好上游后手机还是上不了网 | 预期行为：固件没编 lwIP NAT（见 §6「板子自己能不能上网」），热点只用于看门户与劫持演示 |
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
| 打开 `https://…/chat` 被跳到 `http://192.168.4.1/chat` | 设计如此：聊天室与 AI 页只在 HTTP 提供，`302` 是正常的 |

错误码速查：`-0x7280`（`MBEDTLS_ERR_SSL_WANT_READ`，正常轮询）、`-0x2700`（`X509_CERT_VERIFY_FAILED`，客户端不信任证书）、`-0x7780`（`FATAL_ALERT_MESSAGE`，对端发了 alert）。

## 12. 已知限制

- TLS 服务端只协商到 **TLS 1.2**；只支持 TLS 1.3 的客户端会握手失败。
- 单客户端串行：`TlsPortal` / `HttpPortal` 同一时刻处理一个连接，多标签页并发会排队。
- ClientHello 缓冲 4 KB，个别带超大 post-quantum key share 的浏览器可能被截断。
- 不处理 UDP 443（QUIC）、不做 DoH 解密、不转发真实站点内容。
- 只解析 HTTP/1.1 请求行；ALPN 被刻意限制在 `http/1.1`，避免 h2 帧解析。
- **不做 NAT**：AP 客户端不能借板子上网（Arduino 预编译 core 未开 `CONFIG_LWIP_IP_FORWARD`），只有板子自身能通过 STA 侧联网。
- 配网扫描是阻塞操作（1–3 s），期间门户会短暂停摆；扫描结果不缓存，每次都要重新扫。
- `/api/ai` 是**同步**转发：一次提问会占住 `http` 任务直到上游答完或超时（最长 75 s），期间其它面板/聊天请求排队；要并发得改成独立任务 + 队列。
- 聊天室与 AI 页面**只在 `:80` 提供**，`:443` 上对这几个路径只回 `302`，不做 TLS 版的流式转发。
- AI 走 `WiFiClientSecure::setInsecure()`（不校验云端证书）以省 40 KB 堆；只连 `api.commandcode.ai:443` 这一个固定域名。
- 聊天室消息只在 RAM：48 条环形、单条 ≤240 字节，重启即清空；没有鉴权，同一热点内任何人都能读和发。
- 上游只支持 2.4 GHz：路由器如果只开 5 GHz，`/api/scan` 看不到、也连不上（ESP32-S3 没有 5 GHz 射频）。

---

仅供自有设备与授权环境内的安全演示、教学与固件实验使用。CA 私钥在 `certs/`（已被 `.gitignore` 忽略），演示完请从被测设备上删除该根证书。
