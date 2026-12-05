# LEGACY_INVENTORY — ESP32-Website V1.x 代码资产清单

> 本文件是 GOAL.md 强制要求的第一阶段交付物：**在动任何源文件之前**，把现有项目的每一个模块、每一项膨胀配置、每一个硬件依赖和每一个已知债务写清楚，并给出「保留 / 改造 / 重写 / 废弃」的判定与其理由。
> 判定口径：**保留**＝可以直接搬进新架构（最多换 include 路径）；**改造**＝职责和接口大体成立，但要按新架构重切边界或补齐能力；**重写**＝当前实现无法承载 V2.0 的目标（多为协议/存储/调度层面），只保留其中的业务知识；**废弃**＝随硬件裁剪删除。

统计口径：`git rev-parse --short HEAD` = `2c9dbe2`（Checkpoint before ESP-IDF migration）。`src/` 541,649 字节、43 个 `.cpp`；`include/` 674,703 字节、45 个头文件（其中 `BuiltinGamesData.h` 591 KB 为生成文件）。源码总行数 27,534 行。

---

## 1. 建设基线与当前固件事实

| 项目 | 数值 | 来源 |
| --- | --- | --- |
| 主控 | ESP32-S3-WROOM-1-N16R8（16 MB flash / 8 MB Octal PSRAM / 双核 LX7） | `platformio.ini:6`、`sdkconfig.defaults` |
| 框架 | PlatformIO `espressif32@6.9.0`：Arduino core 3.20017.241212 + ESP-IDF 4.4.7 | `platformio.ini:18`、`~/.platformio/packages/framework-espidf/version.txt` |
| env `esp32-s3-n16r8`（纯 Arduino） | 构建通过 60 s；Flash **1,879,713 B / 3,145,728（59.8%）**；静态 RAM **163,840 / 327,680（50.0%）** | `pio run -e esp32-s3-n16r8`（本机实测） |
| env `esp32-s3-napt`（Arduino-as-component，`IFLYTEK_IDF_APP=1`） | 构建通过 15.7 s；Flash **1,794,629 B（57.0%）**；静态 RAM **153,028 B（46.7%）** | `pio run -e esp32-s3-napt`（本机实测） |
| 段分布（napt） | `.iram0.text` 83,095 + `.dram0.data` 107,044 + `.dram0.bss` 45,984 ≈ **238 KB 内部 RAM**；`.flash.text` 762,879 + `.flash.rodata` 840,584 ≈ **1.60 MB flash** | `xtensa-esp32s3-elf-size -A .pio/build/esp32-s3-napt/firmware.elf` |
| 分区表 | `nvs 0x9000/16K`、`phy_init 0xD000/4K`、`otadata 0xE000/8K`、`app0 0x10000/3M`、`app1 0x310000/3M`、`coredump 0x610000/256K`；**16 MB 中 6 MB 给双 OTA，约 8.8 MB 未分配** | `partitions_ota.csv` |
| 文件系统 | **无**。全项目没有任何 LittleFS/SPIFFS/FATFS 挂载 | 全仓搜索 |
| 持久化现状 | 只有 Arduino `Preferences`（NVS）：AI provider 配置、AI key、Wi-Fi STA 凭据、AP 覆盖配置、触摸校准 | `src/AiProvider.cpp:52`、`src/AiKey.cpp`、`src/NetManager.cpp`、`src/PortalRoutes.cpp`、`src/TouchInput.cpp` |
| 并发模型 | `setup()` 起 4 个钉核任务：dns 6144/prio4、http 20480/prio3（兼跑 `/api/ai` TLS）、tls 20480/prio3、net 6144/prio2，全在 core 0；另有按需生成的 AI/agent 流式任务 | `src/main.cpp:104-205` |
| 栈保护等级 | 三个 20 KB 级的重任务 + mbedTLS，内部 RAM 只剩约 90 KB 余量，这是 24576/45000/52000 三个堆闸门的由来 | `include/Config.h:255-256,309`、`src/AiClient.cpp:159` |
| host 侧测试 | 3 个套件全绿：`proto_codec`、`proto_stream`、`parse`（TlsHello/JA3）；`tests/host/run_tests.bat` 一条命令跑完 | 本机实测 |

**README 与实测不一致**：`README.md:87` 写的是「38% / 1.2 MB」，实际是 59.8% / 1.88 MB。ROADMAP 里把「文档与实测数字同步」列为 Phase 0 的收尾项。

---

## 2. 模块清单

字段含义：**职责**一句话；**对外 API** 只列真正跨模块使用的入口；**依赖**只列本地头文件与非 SDK 依赖；**硬件**标出 TFT/触摸等会随裁剪消失的耦合；**判定**见文首口径。行数取自 `Measure-Object -Line`。

### 2.1 启动与调度

| 模块 | 行数 | 职责 | 关键 API / 事实 | 依赖 | 硬件 | 判定 |
| --- | --- | --- | --- | --- | --- | --- |
| `src/main.cpp` | 183 | 单点装配：全局对象、`setup()` 初始化顺序、4 个钉子任务、NAPT 开启、自检 | `setup()` 顺序：`gLog.gChat→PageStore→ImageStore→AgentSession→DuelRoom→WebProxy::begin→gUi→gTouch→AgentTools::begin→gNet.begin→时区 CST-8→dns/http/tls/sniffer/relay begin→4 任务→selfTestStart`；`startNapt()` 走 lwIP `ip_napt_enable()` | 全部 | **TFT/触摸**（`TftUi.h`、`TouchInput.h`、`gUi.begin`、`gUi.tick()`） | **改造**：装配逻辑保留，必须去掉 `gUi/gTouch` 与 `TftUi*` 参数；任务划分要按 V2.0 的「网络协处理器 + 存储 + 调度器」重排 |

### 2.2 网络层

| 模块 | 行数 | 职责 | 关键 API / 事实 | 依赖 | 硬件 | 判定 |
| --- | --- | --- | --- | --- | --- | --- |
| `src/NetManager.cpp` + `include/NetManager.h` | 443 / 96 | 唯一持有射频：softAP（SSID 派生自 MAC、信道 1/6/11 派生）+ 可选 STA 上行；AP/STA 凭据落 NVS | `begin/poll/saveSta/forgetSta/staConnected/scanJson/saveAp/resetAp/factoryApSsid`；`esp_wifi_get_config(WIFI_IF_AP)` 强改 `WPA_WPA2_PSK + TKIP_CCMP`；`WiFi.setMinSecurity(WPA_PSK)` | `Config.h` | 无 TFT | **改造**：V2.0 要双 STA（S3 自有上行 + C5 上行）与双模 AP（2.4/5G 分域），当前是单射频 `WIFI_AP_STA` 时间片；状态机与 NVS 键值可复用，`esp_wifi_get_config` 那几行要按 IDF 5 的 authmode 枚举重写 |
| `src/PortalRoutes.cpp` | 849 | **超级路由表**：全部页面路由 + 全部 JSON API + 两个内部头文件 | `resolve(method,path,query,host,agent,body,net,log,apIp,apSsid,secure,out)`；`formValue()`；含 27 个页面路径 + 26 个 `/api/*` | `CaptureLog`、`NetManager` + 所有页面模块 | 无直接 TFT | **改造（拆）**：这是 V2.0 前端重构最大的阻塞点——路由、页面渲染、API 三层全揉在一个文件里；保留路由语义与 URL 契约，按「路由分发表 + 独立 handler 注册」重切 |
| `src/HttpPortal.cpp` + `.h` | 572 / 34 | `:80` 明文门户：接受连接、解析请求行/头、交给路由、写响应（≤1024 B 分块）、ETag/304 | `begin(CaptureLog*,NetManager*,ssid)`、`poll()`、`serve(WiFiClient&, preload, preloadLen)`；`detached_` 标记流式任务接管 socket | `CaptureLog`、`NetManager` | 无 | **改造**：手写 HTTP/1.1 无 keep-alive、无分块请求体、无并发连接池；V2.0 要求 SSE 断点续传 + 多会话，建议改为「最小 HTTP 服务器 + 连接对象」重写，但请求解析与 ETag 逻辑可搬 |
| `src/TlsPortal.cpp` + `.h` | 313 / 58 | `:443` 离线 TLS 门户：把 sniffer 已读的 ClientHello 回放给 mbedTLS，用内置 CA 完成握手后按明文门户同一套路由应答 | `begin(log,net,ssid)`、`ready()`、`serve(client, replay, replayLen, sni)`；持有 `mbedtls_ssl_config/x509_crt/pk/entropy/ctr_drbg` | `CaptureLog`、`NetManager` | 无 | **保留但隔离**：不属于 AI/Web 主路径，属「DNS 劫持演示」子系统，随 Phase 7 一起搬进可选模块；mbedTLS 4.4→5.5 API 迁移成本中等 |
| `src/TlsSniffer.cpp` + `.h` | 154 / 38 | 被动嗅探 `:443`/`:853` 首个 record，提取 SNI/ALPN/加密套件/JA3，写日志后决定交给 TlsPortal 还是丢弃 | `begin(log,http,portal)`、`poll()`、`handle(client,port)`；4 KB 缓冲 | `CaptureLog`、`HttpPortal`、`TlsPortal` | 无 | **保留但隔离**（同上） |
| `src/TlsHello.cpp` + `.h` | 196 / 24 | 纯函数 ClientHello 解析器（SNI/ALPN/curves/JA3），**已有 host 测试** | `parseClientHello(data,len,TlsHello&)`、`tlsVersionName`、`tlsCipherName`；`TlsHello{valid,version,handshakeLen,cipherCount,firstCipher,extensionCount,sni[72],alpn[48],curves[48],ja3[33]}` | 仅 libc | 无 | **保留**：零依赖纯函数，已经能 host 测试，直接进 `shared/` |
| `src/RelayGateway.cpp` + `.h` | 162 / 34 | 非劫持流量的 TCP 透传：把已检查过的字节回放后按字节双向 splice，TLS 保持端到端 | `pass(client, host, port, preload, preloadLen)`、`activeCount/sessionCount/byteCount/deniedCount`；上限 4 会话、堆闸门 16000 | `CaptureLog` | 无 | **保留但隔离**：V2.0 在 NAPT 可用后是纯兜底，价值下降；代码短、可整体搬 |
| `src/CaptureDns.cpp` + `.h` | 235 / 38 | 通配 DNS：A 记录答 AP 地址，AAAA/HTTPS/SVCB 回空 NOERROR；NAPT 模式下只劫持 `www.iflytek.com`，其余转发上游 | `begin(log)`、`poll()`、`handle()`；`isHijackHost/isQuietHost/forward` | `CaptureLog`、`Config.h` | 无 | **保留但隔离**：同上，属演示子系统 |
| `src/CaptureLog.cpp` + `.h` | 123 / 58 | 全局抓包环形缓冲，供演示页面与 agent 读取 | `CaptureKind{CAP_DNS,CAP_TLS,CAP_HTTP,CAP_DOT}`、`CaptureEvent{host[72],peer[18],info[128],hits,firstMs,lastMs,iflytek,decrypted,relayed}`、容量 64、带 mutex 与 `version()` | FreeRTOS | 无 | **保留**：算法与结构没毛病，进 `shared/` |
| `src/NaptState.cpp` + `.h` | 8 / 12 | 运行期 NAPT 开关的全局标志 | `setEnabled/enabled` | 无 | 无 | **保留**：8 行，直接搬 |
| `src/WebProxy.cpp` + `.h` | **1,746** / 76 | 板载网页代理：`/https://host/...` 形状、HTML 重写（链接/CSS/表单）、`/raw//text//fresh/` 前缀、二进制直通、PSRAM 缓存命中 | `matches/canonical/page/handle`；依赖 `ProxyCache`、`Prefetch`；`WEB_PROXY_ENABLED 0`（代码在、默认关） | `PortalRoutes` | 无 | **改造（降级为可选）**：V2.0 不再以「代理浏览」为主功能；保留作为离线/兜底能力，但从主固件路径里挪出去，先冻结 |

### 2.3 AI 与 Agent

| 模块 | 行数 | 职责 | 关键 API / 事实 | 依赖 | 硬件 | 判定 |
| --- | --- | --- | --- | --- | --- | --- |
| `src/AiProvider.cpp` + `.h` | 126 / 56 | provider 注册表：`commandcode`（聚合网关）与 `deepseek`（官方），OpenAI 兼容 | `Info{id,label,host,port,path,model,official}`、`count/at/find/fallbackDefault`、`key/ready/keySource/modelAllowed/defaultModel/chatEnabled/listJson`；key 存 NVS（`AiProvider.cpp:52`） | 无 | 无 | **重写**：V2.0 要「任意 base URL + 自定义模型 + 按用途选模型 + 用量统计」，当前是编译期数组 + 白名单，配置能力不足；保留 `chatEnabled` 这类开关语义 |
| `src/AiClient.cpp` + `.h` | 346 / 62 | 流式客户端：TLS 直连上游、SSE 解析、`data:{"t":"think|text","d":"..."}` 转发；run ticket 并发闸门 | `StreamSink`（`write/alive`）、`runBegin/runBeginWait/runEnd/runBusy/runCount`、`jsonString`、`stream(provider,prompt,model,sink,useImage,historyJson)`；`while (gRuns >= AI_MAX_RUNS \|\| ESP.getMaxAllocHeap() < AI_RUN_MIN_HEAP)`（`AiClient.cpp:159`） | `AiProvider` | 无 | **改造**：SSE 解析与 sink 抽象直接留用；要补「seq 化事件 + 断点续传 + 增量渲染所需的事件类型」，并把 ticket 队列换成 V2.0 调度器的配额模型 |
| `src/AiServer.cpp` + `.h` | 292 / 28 | HTTP→AI 的粘合：发 SSE 序言、`ChunkSink` 分块封装、`/api/ai` 同步与异步两条路径 | `stream(sink,...)`、`streamAsync(WiFiClient*,...)`；响应头 `Transfer-Encoding: chunked` + `X-Accel-Buffering: no` + `Connection: close`（`AiServer.cpp:283-286`） | `AiClient` | 无 | **改造**：粘合层思路留用；`Connection: close` + 现有 chunk 封装必须重做才能支持「SSE 断线按 seq 续传」 |
| `src/AiKey.cpp` + `.h` | 78 / 16 | AI key 的 NVS 读写与脱敏 | 见 `.h` | NVS | 无 | **保留** |
| `src/AgentLoop.cpp` + `.h` | **740** / 62 | 板载 agent 主循环：多步工具调用、暂停/停止、堆闸门、按会话区分控制位 | `run(provider,prompt,model,sink,fetchOnly,historyJson,useImage,sessionId)`、`requestStop/requestPause/paused/running/clientGone/runCount`；事件词表 `step/tool/think/text/err/end` | `AiClient`、`AiProvider` | 无 | **改造（核心资产）**：这是 V2.0「Agent Harness 2.0」的起点；要多会话上下文预算、压缩、checkpoint、子代理与模式（Ask/Plan/Agent/Build/Study/Research），当前是单循环 + 全局开关 |
| `src/AgentTools.cpp` + `.h` | **956** / 46 | 工具目录与执行器：12 个工具的 JSON schema + 实现 | `device_status`、`capture_recent`、**`screen_text`（TFT 专用）**、`page_write`、`page_list`、`page_read`、`page_remove`、`page_upload`、`page_download`、`page_cloud_list`、`web_search`、`fetch_url`；`catalog/catalogFetchOnly/run/names`；结果上限 `AI_AGENT_TOOL_MAX` 16 KB | `CaptureLog`、`NetManager`、**`TftUi`**（`AgentTools.h:8` 前向声明、`:16` 形参） | **TFT**（`screen_text` 必须删除或改为「通知/日志」工具） | **改造**：目录机制、schema 生成、结果截断全部留用；工具集要按 V2.0 重排（存储、App Studio、知识库、双机状态），并彻底解耦 TFT |
| `src/AgentServer.cpp` + `.h` | 265 / 30 | `/api/agent` SSE 端点，异步任务版可被 `/api/agent/stop` 打断 | `stream`、`streamAsync`；与 `AgentSession` 协作 | `AiClient`、`AgentSession` | 无 | **改造** |
| `src/AgentSession.cpp` + `.h` | 201 / 40 | **板载拥有的会话槽**（PSRAM，按客户端 id 索引），含运行态与 transcript | `begin/startRun/noteStep/appendAnswer/endRun/stateJson/messageCount/clear/runningCount`；空 id = "main" | PSRAM | 无 | **改造（重要起点）**：V2.0「AI Chat 2.0 多会话/持久化/分支」的地基，但目前只在 RAM、无分支、无持久化、无事件日志 |
| `src/PsramString.cpp` + `.h` | 88 / 79 | PSRAM 感知字符串，PSRAM 分配失败回落内部 RAM | `heap_caps_malloc(MALLOC_CAP_SPIRAM\|MALLOC_CAP_8BIT)` + 内部 RAM 兜底（`PsramString.cpp:14-15`） | esp_heap_caps | 无 | **保留**：V2.0 的四层存储里「PSRAM 层」的现成积木 |
| `src/PsramJson.cpp` + `.h` | 218 / 32 | 手写 JSON 读写（无第三方库），PSRAM 缓冲 | 见 `.h` | `PsramString` | 无 | **改造**：现在够用；V2.0 的声明式 UI schema、Artifact、工具参数校验都需要更严格的解析器，建议补一个零依赖的校验收紧层而不是引入 ArduinoJson |
| `src/ImageStore.cpp` + `.h` | 99 / 30 | 一轮对话一张图的 PSRAM 图库 + base64 data URL 生成 | `put/data/length/mime/present/clear/appendDataUrl` | `PsramString` | 无 | **保留** |
| `src/Prefetch.cpp` + `.h` | 79 / 34 | 代理页面的资源预取（单 worker、单连接） | `begin/submit/setBusy/busy/clear/pending/fetching` | — | 无 | **冻结**：只服务 WebProxy，随 WebProxy 一起降级 |
| `src/ProxyCache.cpp` + `.h` | 123 / 44 | 代理资源 PSRAM LRU（带 pin 语义） | `store/lookup/pin/unpin/clear/usedBytes/entryCount`、`Pin` RAII | — | 无 | **改造后可复用**：LRU + pin 的实现质量不错，V2.0 的「页面/工件缓存」可以直接借这个模式 |

### 2.4 存储、OTA、云

| 模块 | 行数 | 职责 | 关键 API / 事实 | 依赖 | 硬件 | 判定 |
| --- | --- | --- | --- | --- | --- | --- |
| `src/PageStore.cpp` + `.h` | 219 / 42 | 板载页面注册表：agent 写的 HTML 立刻可从 `/p/<name>` 访问；**存 PSRAM，重启即失** | `put/get/remove/clear/validName/listJson/listHtml/listText/usedBytes`；名字 `[a-z0-9._-]`；槽位 8、单页 48 KB、池 512 KB | PSRAM | 无 | **重写（V2.0 App Studio 地基）**：接口形状可留，存储必须换成 LittleFS + 快照/回滚/发布 |
| `src/Cloud.cpp` + `.h` | 326 / 42 | 中继主机 `esp32.zuoqirun.top` 的 REST 客户端：页面 list/pull/push/drop、固件 `fwLatest/fwReport`、`search` | `configured/list/pull/push/drop/fwLatest/fwReport/search`；同步阻塞 | `PsramString` | 无 | **改造**：现有云端契约必须继续可用（V2.0 的云侧是「新建 SQLite 后端」而不是替换）；把阻塞调用改成带超时/可取消 |
| `src/Ota.cpp` + `.h` | 300 / 44 | 双槽 OTA：浏览器上传 `/api/ota` 与板子自己拉 `/api/fw/latest`；重启延后到响应发完 | `statusJson/runningPartition/buildVersion/begin/writeChunk/finish/abort/pullUrl/scheduleReboot/rebootDue` | `Update.h` | 无 | **改造**：S3 侧可留；V2.0 要新增 C5 固件 OTA 与「协议兼容性校验」，且分区表要重排（见 ROADMAP） |
| `src/ChatStore.cpp` + `.h` | 149 / 44 | 局域网聊天室环形缓冲（RAM only，带 mutex） | `add/since/snapshot/lastId/count/clear/json`、`ChatMessage{id,ms,name[],text[]}`、`extern ChatStore gChat` | FreeRTOS、`Config.h` | 无 | **保留**：内置应用之一，直接进 V2.0 的「内置 App」集合 |
| `src/DuelRoom.cpp` + `.h` | 288 / 36 | 双人游戏房间：两路计数 + 赢家标记 + 共享 JSON blob（带 revision 防覆盖） | `joinJson/putState/stateJson/putBlob/blobJson/blobSeq/seq` | — | 无 | **保留**：跨设备小游戏的现成机制 |
| `src/SelfTest.cpp` + `.h` | 545 / 6 | 可选环回自检（`CAPTURE_SELFTEST` 默认 0；其中 `CAPTURE_NAPT` 下为 NAPT 版本，省 523 行） | `selfTestStart()` | — | 无 | **保留**：V2.0「验收矩阵」可以在它基础上长出自检页 |

### 2.5 页面与 UI

| 模块 | 行数 | 职责 | 关键 API / 事实 | 硬件 | 判定 |
| --- | --- | --- | --- | --- | --- |
| `src/PortalPages.cpp` + `.h` | 362 / 40 | 双门户共享 HTML：抓包落地页、仪表盘、日志 JSON、404、ETag 计算、`isIflytekHost` | 无 | **改造**：所有页面 HTML 都要交给 V2.0 的统一前端；`escape/jsonEscape/etagOf` 留下 |
| `src/ConfigPage.cpp` | 406 | `/setup`、`/config` 设备配置页（含 20 处显示相关字符串） | **TFT 文案耦合** | **重写**：配置项全部进入 V2.0 设置页与 schema |
| `src/AiPage.cpp` | 478 | `/ai` 聊天页（13 处显示相关） | **TFT 文案耦合** | **重写**：AI Chat 2.0 |
| `src/AgentPage.cpp` | 296 | `/agent` 智能体控制台（10 处） | 同上 | **重写**：Agent Harness 2.0 控制台 |
| `src/ChatPage.cpp` | 227 | `/chat` 局域网聊天页（14 处） | 同上 | **改造**：并入内置 App |
| `src/CloudPage.cpp` | 194 | `/cloud` 云端页面编辑器（4 处） | 同上 | **改造**：并入 App Studio |
| `src/OtaPage.cpp` | 121 | `/ota` 升级页（5 处） | 同上 | **改造** |
| `src/BuiltinGames.cpp` + `BuiltinGamesData.h` | 17 / 591 KB | 15 个内置游戏（`games/*.html` 打包进 flash；`tools/gen_builtin_games.py` 生成） | 无（数据在 flash） | **保留**：生成脚本与数据格式可继续用；V2.0 把游戏挪到「内置 App」目录 |
| `src/BuildStamp.cpp` + `BuildStamp.h`（生成） | — | 编译时间戳（`tools/gen_build_stamp.py`） | 无 | **保留** |
| `src/idf_app.cpp` | 19 | Arduino-as-component 的 `app_main()` 入口 | 无 | **保留**（仅 napt env） |

### 2.6 显示与输入（V2.0 全部废弃）

| 模块 | 行数 | 职责 | 耦合点 | 判定 |
| --- | --- | --- | --- | --- |
| `src/TftUi.cpp` + `.h` | 599 / 68 | ST7789 屏驱动 + 页面渲染 + tick 调度 | `main.cpp:52,151,193`；`AgentTools.h:16` 形参；`ConfigPage/AiPage/ChatPage/PortalPages` 等 8 个页面文件共 **79 处** 显示字符串 | **废弃** |
| `src/TouchInput.cpp` + `.h` | 315 / 88 | FT6336U 触摸 + 校准（NVS） | `main.cpp:51,152` | **废弃** |
| `lib_deps`（Adafruit ST7735/ST7789、ILI9341、BusIO） | — | 三个显示库 | `platformio.ini:26-30` | **删除**：去掉后 flash/静态 RAM 都会下降，正好抵掉 V2.0 新增的存储与协议代码 |
| `include/Config.h` 的 TFT/触摸段 | ~60 行 | 引脚、面板、校准常量 | `Config.h` | **删除**（保留与显示无关的常量） |

**裁剪清单（可执行级）**：删 `src/TftUi.cpp`、`src/TouchInput.cpp`、两个头文件、`lib_deps` 三项、`Config.h` 的 TFT/触摸段；改 `src/main.cpp`（删 `TftUi.h`/`TouchInput.h`/`gUi`/`gTouch`/`begin`/`tick`）、`include/AgentTools.h`（删 `class TftUi;` 与前向形参，`begin(log, net)`）、`src/AgentTools.cpp`（删 `screen_text` 工具及其 4 处）、8 个页面的显示文案段、`src/WebProxy.cpp` 的 4 处与 `src/PageStore.cpp` 的 2 处。

---

## 3. 构建配置与工具链

| 文件 | 内容 | V2.0 处置 |
| --- | --- | --- |
| `platformio.ini` | `platform = espressif32@6.9.0`；`board = esp32-s3-n16r8`；`partitions = partitions_ota.csv`；`extra_scripts`（`gen_certs_pio.py`、`gen_build_stamp.py`、`gen_builtin_games.py`）；`lib_deps` 三个显示库 | 保留双 env 作为**冻结基线**；新增 env 承载 V2.0。C5 不走这个平台（见 §5） |
| `sdkconfig.defaults` | 4.4 期符号：`ESP32S3_SPIRAM_SUPPORT`、`SPIRAM_MODE_OCT/80M/USE_MALLOC/TRY_ALLOCATE_WIFI_LWIP`、PSK 套件（Arduino `ssl_client.cpp` 需要）、`LWIP_IP_FORWARD`、`LWIP_IPV4_NAPT`、`LWIP_MAX_SOCKETS 16`、TCP SND/WND 11680、`ESP_CONSOLE_USB_SERIAL_JTAG`、`FREERTOS_HZ 1000`、`ESP_MAIN_TASK_STACK_SIZE 8192`、`COMPILER_OPTIMIZATION_PERF` | **不能原样复用**：IDF 5 改名/移除多个符号（`ESP32S3_SPIRAM_SUPPORT` 已归入 `SPIRAM` 选项，`IPV4_NAPT` 改名）。迁移时必须逐条对照 IDF 5.5 `Kconfig` 重写并说明每一条为什么还在 |
| `CMakeLists.txt` / `src/CMakeLists.txt` | Arduino-as-component 胶水（gitignored，构建时重生成） | 保留 |
| `tests/host/` | `Arduino.h` 桩、`mbedtls/md5.h` 桩、`test_parse.cpp`、`hello_gen.py`、新增 `proto_codec_test.cpp`、`proto_stream_test.cpp`、`run_tests.bat` | **扩展**：V2.0 的协议、存储、调度纯逻辑都要能在这里跑 |
| `tools/` | `gen_certs.py`、`gen_certs_pio.py`、`gen_build_stamp.py`、`gen_builtin_games.py`、`publish_fw.py`、`upload_games.py`、`hotspot.ps1`、`cdp_shot.py`、`check_games.py`、`preview_page.py`、`probe_*.py`（8 个）、`render_without_aspect.py`、`serial_capture.py`、`shot_one.py` | 保留；V2.0 新增 `tools/build_c5.*` 与固件发布双产物脚本 |

---

## 4. 现有「能力」与 V2.0 目标的差距表

| V2.0 目标 | 现状 | 差距 |
| --- | --- | --- |
| AI Chat 2.0：多会话 / 持久化 / 分支 / SSE 按 seq 续传 / 增量渲染 | `AgentSession` 有 4 个 PSRAM 会话槽；SSE 是单向、`Connection: close`、无事件 id | 会话要在 flash 持久化、要有分支树、事件要带 `id:` 与重放缓冲 |
| Agent Harness 2.0：按会话上下文/工具/工作区、预算与压缩、带配额的调度、子代理、六种模式 | `AgentLoop` 单循环、全局暂停/停止、`AI_AGENT_CONTEXT_BYTES` 512 KB 硬上限、工具目录统一 | 无调度器、无 checkpoint、无子代理、无模式、无按会话工作区 |
| 智能 UI 引擎：声明式 JSON schema + Artifact 沙箱（禁 eval/Function） | 全是 C++ 里拼 HTML 字符串（`AiPage/AgentPage/ConfigPage/...` 共 ~1,500 行） | 需要 schema 定义、渲染器、Artifact 容器与 CSP 策略 |
| App Studio：`workspace_*/file_*/snapshot/rollback/publish` | `PageStore` 单层 PSRAM 注册表 + `Cloud` 手动 push | 需要工作区树、版本、快照与回滚、发布流水线 |
| Model Provider Engine：任意 base URL、按用途选模型、用量/缓存统计 | `AiProvider` 编译期数组 + 白名单 + NVS 单 key | 需要运行期 provider 表 + 用途路由 + usage 统计（含缓存命中） |
| 四层存储（PSRAM / 16 MB flash 双 OTA + LittleFS ~7 MiB / 浏览器 / 云端 SQLite） | **只有 PSRAM 与 NVS**；无文件系统；分区表 8.8 MB 未分配 | 分区要重排；LittleFS 从零引入；浏览器层要按目标机能力重设计（见 §6） |
| 会话/用户/权限/配额 | 无（任何人连上 AP 即全权） | 从零设计 |
| 双机协同（S3 应用主 + C5 网络协处理器） | C5 固件草稿已写（`coprocessor/`，未入库、未编译过）；S3 侧 SDIO 主端**零代码** | 协议头已有；SDIO 主机驱动、C5 复位、数据面转发全缺 |
| 系统监控页 / 测试验收矩阵 | `SelfTest` 有环回自检；`/api/status` 有部分计数 | 需要统一的指标注册表 + 页面 + 验收矩阵文档 |

---

## 5. 双 SoC 与工具链结论（本轮实测）

1. **当前工具链造不出 C5 固件**。`espressif32@6.9.0` 带的是 ESP-IDF 4.4.7，其 `components/soc/` 只有 `esp32/esp32c3/esp32h2/esp32s2/esp32s3`，没有 `esp32c5`。
2. **升平台也不够**。`espressif32@8.0.0`/`9.0.0` 的 `builder/main.py` 里 RISC-V 工具链判定写死为 `if mcu in ("esp32c3", "esp32c6")`（`~/.platformio/platforms/espressif32/builder/main.py:239,260`），`6.12.0` 的 `builder/frameworks/espidf.py:69-73` 是同样的二元组；`esp32c5` 会落到 `xtensa-esp32c5` 前缀而失败。仓库内也没有任何平台目录含 `esp32-c5-devkitc-1.json`（`pio boards` 的 C5 板卡来自远端板卡目录，与本机 builder 不匹配）。
3. **结论（已定）**：C5 固件按**独立 ESP-IDF 工程**构建（自带 `sdkconfig`，用 ESP-IDF v5.5.x 的 tag/源码树，走 `esp_driver_sd_*`/`esp_hal_sd` 的 SDIO slave 路径），不经 PlatformIO 平台解析；S3 保持现有 6.9.0 双 env 不动，作为可回归的冻结基线。RISC-V 工具链本机已有（`toolchain-riscv32-esp` 14.2.0+20241119）。
4. **待补的一步**：本机还没有 IDF 源码树。两次尝试（全局安装 `espressif32@6.12.0`、`PLATFORMIO_CORE_DIR=.pio/coreidf` 局部安装）都只装到了 `toolchain-xtensa-esp32` 与 `tool-esptoolpy`，没装 `framework-espidf`。下一步是显式 `pio pkg install --global --platform "espressif32@6.12.0" --tool espressif/toolchain-riscv32-esp` 或直接 `git clone -b v5.5.6 --depth 1` IDF 源码到 `firmware/c5/idf/`（gitignore），再 `idf.py set-target esp32c5`。**在这一步完成前，C5 代码一律标记为「未编译验证」**，不得在文档里写成已通过。
5. **已发现的 C5 代码缺陷（本轮修复）**：
   - `coprocessor/protocol/proto_codec.h` 里 `proto_sta_state_t` 同时被用作状态枚举和元件结构体的 typedef 名，**这个头文件原先根本无法通过编译**（C 的 typedef 共用一个命名空间）。已把枚举改名为 `proto_sta_phase_t`，结构体保留原名，`net_sta.c/.h`、`coproc_main.c` 同步更新。
   - 结构体尺寸声明与实际不符：`proto_scan_entry_t` 实际 41 B（注释写 42），`proto_connect_req_t` 实际 102 B（注释写 100）。已按设计意图改为 `reserved[4]`→42 B、`pass[63]+reserved2[4]`→104 B（63 是 PSK 口令上限，64 十六进制 PSK 另论），并在 `proto_codec.c` 里用跨 C/C++ 的 `PROTO_STATIC_ASSERT` 把 6 个尺寸与 `PROTO_MAX_FRAME==1034` 钉死。
   - `proto.h`（带 `[enum ...]`/`#` 注释的 spec 文本）与 `proto_codec.h`（真实头文件）是两份可能走偏的真相；`proto.h` 里的结构体仍是旧的 42/100 尺寸，需要在 Phase 1 把它们合并成唯一来源（建议：`proto.h` 只做文档，尺寸由 `PROTO_STATIC_ASSERT` 唯一裁定）。

---

## 6. 目标设备（Blackmi PAD）的能力边界 — 硬约束

来源：`docs/PAD_CAPABILITIES.md`、`docs/PERFORMANCE_BUDGET.md`、`tests/Blackmi_PAD_Lab_*.json`（仓库 `github.com/xiaoblackmi/Blackmi-os`，`main@3300cfff`）。

| 能力 | 实测 | 对 V2.0 的影响 |
| --- | --- | --- |
| **IndexedDB** | `SecurityError` | GOAL §13.3 的「浏览器 IndexedDB 层」**不可用**；离线缓存/草稿必须走服务端（LittleFS/云） |
| **BroadcastChannel** | `NotSupportedError` | 多标签页协同不可用；会话主控必须在服务端（板子）而不是浏览器 |
| **OffscreenCanvas** | `ReferenceError` | 渲染必须留在主线程；Worker 只能做纯计算 |
| localStorage | 64 Ki 字符可写，但重启后标记消失 | 只能当页面内缓存，不能当持久层 |
| 触摸 | 最多 2 点，728 次 move，2 次捕获/抬起 | 无三指/捏合手势；交互按单指/双指设计 |
| 剪贴板 / 摄像头 / 麦克风 | 全部 `NotAllowedError` | 无拍照答题、无语音输入、无「复制代码」便捷路径 |
| 音频 / 振动 | AudioContext running 但用户听不到；振动 API 存在但无感 | 不能把声音/振动作为反馈手段 |
| 文本输入（IME） | 视口 600→600，不 resize | 键盘弹出不改变布局，`position: fixed` 输入框会被遮住 → 必须用 scroll-into-view |
| Canvas 2D | 60 FPS @100/500 对象，48.8 ms/帧 @3000 DOM 节点 | 游戏/可视化上限：动态对象 ≤500，DOM 每帧更新 ≤100 节点 |
| WebGL1 | 4096 纹理上限，回读可用 | 可用，但要限纹理尺寸 |
| Worker | 启动 12.4 ms，1 MiB transferable 往返 0.3 ms | 可用一个常驻 Worker + 有界队列（与 `PERFORMANCE_BUDGET` 一致） |
| 文件/导出 | 211286 B / 1803×1128 可读；导出需用户确认 | 大文件读写受限，导出走「下载一次」路径 |
| 后台 | 前后台切换 7.59 s，75 tick，最大间隔 101 ms，`hidden=0` | 定时器不可信，SSE 心跳与重连必须由服务端驱动 |
| WebRTC | 跨设备 ICE 停在 `checking` | 不做 P2P，走板子转发 |

**结论**：V2.0 的「浏览器侧存储/计算」必须重画成「**服务端持久 + 浏览器只做渲染与短生命周期缓存**」，且所有长任务都要能在页面不可见时由板子继续完成。

---

## 7. 已知债务清单（按风险排序）

1. **单文件 1,746 行的 WebProxy.cpp 与 849 行的 PortalRoutes.cpp**：改一处路由要通读全文，V2.0 的前端重构必须先拆。
2. **无文件系统**：所有页面的「创意」（agent 写的页面）重启即失，与 V2.0 的 App Studio 直接冲突。
3. **手写 HTTP/1.1、无 keep-alive、无请求流式**：SSE 续传、大文件上传（OTA 之外的工件）都受限。
4. **射频单点**：现在一个 2.4 GHz 射频时间片服务 AP+STA；V2.0 的 5 GHz 能力必须来自 C5，主固件要承认「AP 2.4G / 上行可 5G」的拓扑。
5. **堆闸门是经验值**（16000/24576/45000/52000）：加 LittleFS + SDIO 缓冲后必然要重算，必须有可复现的测量而不是拍脑袋。
6. **NVS 承担过多职责**：provider、key、Wi-Fi、AP、触摸校准混在一个命名空间；V2.0 要引入配置版本与迁移。
7. **文档与实测漂移**（README 87 行 38%/1.2 MB）。
8. **C5 代码未编译验证**（§5.4）。
9. **`proto.h` / `proto_codec.h` 双真相**（§5.5）。
10. **无任何 S3 侧 SDIO 主端代码**：`esp_serial_slave_link`、C5 硬复位（GPIO42）、断链重连状态机全缺。

---

## 8. 判定汇总

| 判定 | 模块 |
| --- | --- |
| **保留**（7 个） | `TlsHello`、`CaptureLog`、`NaptState`、`AiKey`、`PsramString`、`ChatStore`、`DuelRoom`、`SelfTest`、`ImageStore`、`BuiltinGames`、`BuildStamp`、`idf_app` |
| **保留但隔离**（4 个） | `TlsPortal`、`TlsSniffer`、`RelayGateway`、`CaptureDns`（DNS 劫持演示子系统，默认关） |
| **改造**（16 个） | `main`、`NetManager`、`PortalRoutes`（拆）、`HttpPortal`、`AiClient`、`AiServer`、`AgentLoop`、`AgentTools`、`AgentServer`、`AgentSession`、`PsramJson`、`Cloud`、`Ota`、`PortalPages`、`ChatPage`、`CloudPage`、`OtaPage`、`ProxyCache`、`WebProxy`（降级冻结） |
| **重写**（5 个） | `AiProvider`（→ Provider Engine）、`PageStore`（→ App Studio）、`ConfigPage`/`AiPage`/`AgentPage`（→ 声明式 UI + 新前端） |
| **废弃**（3 组） | `TftUi`、`TouchInput`、`lib_deps` 三个显示库 + `Config.h` 显示段 + 所有 TFT 文案耦合 |

---

## 9. 本轮已验证的质量门

```
pio run -e esp32-s3-n16r8   → SUCCESS (60 s, 59.8% flash, 50.0% RAM)
pio run -e esp32-s3-napt    → SUCCESS (15.7 s, 57.0% flash, 46.7% RAM)
tests\host\run_tests.bat    → ALL HOST TESTS PASSED (3 suites: proto_codec, proto_stream, parse)
```

任何后续重构提交都必须让这三条命令保持绿，并在 CHANGELOG.md 里记录新的尺寸数字。
