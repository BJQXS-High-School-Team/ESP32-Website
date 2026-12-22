# PROVIDERS：上游模型通道怎么配、怎么跑、怎么记账

本文是这份固件里「上游模型通道（provider）」的参考手册：两个 provider 各自是什么、哪些字段能在板上改、一次请求到一次流式回复之间发生了什么、token 数字从哪来、以及新增一个 provider 要动哪些文件。它是**读代码写出来的实现说明**，不是厂商 API 文档，也不是账单说明——凡涉及费用，本文只描述板子如何估算，不对应任何真实发票。文中所有数字都标了出处行号；查不到实测的写「未确认」并说明怎么验。

## 1. provider 表

### 1.1 两个 provider

表本身在 `src/AiProvider.cpp:20-24`，结构体定义在 `include/AiProvider.h:18-26`：

| 字段 | `commandcode` | `deepseek` |
| --- | --- | --- |
| 显示名 `label` | `Command Code` | `DeepSeek` |
| 编译期 host / port | `api.commandcode.ai` / `443`（`include/Config.h:196-197`） | `api.deepseek.com` / `443`（`include/Config.h:212-213`） |
| 编译期 path | `/provider/v1/chat/completions`（`include/Config.h:198`） | `/chat/completions`（`include/Config.h:214`） |
| 默认模型 | `deepseek/deepseek-v4.1-flash`（`include/Config.h:206`） | `deepseek-chat`（`include/Config.h:215`） |
| `official` 标志 | `false` | `true` |
| 认证 | `Authorization: Bearer <key>`（两者相同，`src/AiClient.cpp:516-517`） | 同左 |
| 传输 | TLS（`setInsecure()`，`src/AiClient.cpp:478-482`） | 同左 |
| 流式 | ✅ SSE，`"stream":true` 恒定（`src/AiClient.cpp:404-406`） | ✅ |
| 是否请求 `usage` | ❌ 不下发 `stream_options` | ✅ 下发 `stream_options.include_usage`（`src/AiClient.cpp:407-412`） |
| 实测会报 `usage` | **✅ 会（2026-12-09 实测）** | ✅ 2026-12-08 从 PC 实测（`CHANGELOG.md:9-20`） |
| 对话通道 | 恒开（`src/AiProvider.cpp:218-221`） | 关。`AI_OFFICIAL_CHAT 0`（`include/Config.h:216-218`） |
| 运行期可改 base URL | ✅ NVS `base_cc` | ✅ NVS `base_ds` |
| 运行期可改 key | ✅ NVS `key` | ❌ 只有读路径，见 2.3 |

「是否请求 `usage`」这一列的差别**只关于 `stream_options` 这一个字段，不关于能不能拿到数字**：`src/AiClient.cpp:407-412` 只在 `provider.official` 时下发 `stream_options.include_usage`，因为网关若是不认识这个字段的实现，可能把整个请求体 400 掉（板子没有「试探并降级」的路径）。**2026-12-09 实测补上了原来标「未确认」的那一格**：拿仓库里 `include/Secrets.h` 的 `SECRET_AI_API_KEY` 从 PC 向 `api.commandcode.ai/provider/v1/chat/completions` 发两次请求（`max_tokens: 8`，流式），

- **不带 `stream_options`**：`200`，六条 `data:` 行，倒数第二条就是 usage 块（`choices: []`、`"prompt_tokens": 32`、`"completion_tokens": 8`、`"total_tokens": 40`、`"prompt_tokens_details": {"cached_tokens": 0}`），最后一条是 `data: [DONE]`；
- **带 `stream_options.include_usage`**：同样 `200`，七条 `data:` 行，多出来的是**空 delta 的收尾块**，usage 块位置不变、内容不变。

两条结论：网关**默认就报 usage**，而且**接受**这个字段（不会 400）。所以 `usage_core` 在两条通道上都能拿到真数字；`stream_options` 留在 official 分支只是一个保守选择，不是「网关不支持」的证据。**复现时的一个坑**：用 Python 的 `urllib` 默认 UA 会被 Cloudflare 挡在门口（`403`、正文 `error code: 1010`），换成浏览器的 UA 或者干脆**不发 `User-Agent`**（`http.client` 手写请求，也就是板子的形状）都是 `200`——板子正是后者。

`usage` 拿不到时的后果是具体的：`tok_in` 与 `cached` 永远是 0（`src/SystemMonitor.cpp:281-287` 只在 `usage.seen` 时被调用），因此 `cache_pm`（缓存命中率）不会显示；`tok_out` 退回「字节数 ÷ 3」的估算（`src/SystemMonitor.cpp:273-275`）。**这条现在只在中继回包被截断、或上游换成一个真的不报 usage 的实现时才会发生。**

### 1.2 模型白名单

白名单是硬编码数组，不在表里的模型**不报错，静默回落默认模型**（`src/AiProvider.cpp:202-214`，回落发生在 `src/AiClient.cpp:378-380`）。

- `commandcode` 九个：`deepseek/deepseek-v4.1-flash`、`Qwen/Qwen3.8-Flash`、`z-ai/glm-5.3-flash`、`moonshotai/Kimi-K3`、`tencent/hy4-flash`、`inclusionai/ling-3.1-flash`、`minimax/minimax-m3.1-flash`、`meituan/LongCat-2.0`、`ornith/ornith-1.5-122b`（`src/AiProvider.cpp:27-31`）。
- `deepseek` 两个：`deepseek-chat`、`deepseek-reasoner`（`src/AiProvider.cpp:32`）。

`/ai` 页面的下拉框只列了 `commandcode` 的八个——`ornith/ornith-1.5-122b` 在表里但不在页面上（`src/AiPage.cpp:255-261`）。也就是说通过界面选不到它，只能直接 POST `/api/ai` 时手写 `"model"`。另外页面下拉里 `deepseek` 那项被注释掉了（`src/AiPage.cpp:252-254`），所以 DeepSeek 官方通道在当前构建里从 UI 到 API 都不可达。

### 1.3 provider 的解析入口

`AiProvider::find(id)`（`src/AiProvider.cpp:97-100`）对未知 id **静默返回 `kProviders[0]`**，即 `commandcode`。所以 `{"provider":"openai"}` 不会 400，它只是悄悄用了第一个通道。

## 2. 配置面

分三层：编译期常量、编译期密钥、运行期 NVS。只有第三层能不改固件就生效。

### 2.1 编译期常量（`include/Config.h`）

| 常量 | 值 | 作用 | 行 |
| --- | --- | --- | --- |
| `AI_API_HOST` / `AI_API_PORT` / `AI_API_PATH` | `api.commandcode.ai` / `443` / `/provider/v1/chat/completions` | 通道一的三元组 | 196-198 |
| `AI_MODEL_DEFAULT` | `deepseek/deepseek-v4.1-flash` | 通道一默认模型 | 206 |
| `AI_OFFICIAL_HOST` / `_PORT` / `_PATH` | `api.deepseek.com` / `443` / `/chat/completions` | 通道二三元组 | 212-214 |
| `AI_OFFICIAL_MODEL_DEFAULT` | `deepseek-chat` | 通道二默认模型 | 215 |
| `AI_OFFICIAL_CHAT` | `0` | 0 = 官方对话通道关闭（key 仍给搜索/抓取用） | 218 |
| `AI_MAX_TOKENS` | `0` | 0 = 完全不下发 `max_tokens` | 247 |
| `AI_SYSTEM_PROMPT` | 见文件 | 一句中文约束（≤200 字） | 248-251 |
| `AI_READ_TIMEOUT_MS` | `12000` | 单次 `readLine` 的空闲上限 | 253 |
| `AI_TOTAL_TIMEOUT_MS` | `75000` | 整次上游调用的硬上限，覆盖所有重试 | 254 |
| `AI_MAX_RUNS` | `1` | 全局并发上限 | 262 |
| `AI_QUEUE_WAIT_MS` | `180000` | 排队最长等待 | 263 |
| `AI_RUN_MIN_HEAP` | `24576` | 调度器准入的最低 `getMaxAllocHeap()` | 271 |
| `AI_MIN_FREE_HEAP` | `52000` | `/api/ai` 入口的堆闸门 | 272 |
| `AI_STREAM_MIN_FREE_HEAP` | `90000` | 已有流在跑时的第二道堆闸门 | 368 |
| `AI_CHAT_CONTEXT_BYTES` | `64*1024` | 历史切片预算 | 286 |
| `AI_CHAT_HISTORY_TURNS` | `40` | 单次可带的历史条数上限 | 287 |
| `AI_CHAT_BODY_MAX` | `24*1024` | `/api/ai` 接受的请求体上限 | 288 |

`AI_MAX_TOKENS` 的语义值得单列：它是一个**回复**的上限，不是一轮对话的上限。`include/Config.h:241-246` 记录过后果——6000 的 cap 曾经让 agent 每步都把预算花在 reasoning 上，最后一句答案为空。0（不下发）是现在的默认，厂商自己定（`deepseek-chat` 4096，`deepseek-reasoner` 更高）。

### 2.2 编译期密钥（`include/Secrets.h`）

`include/Secrets.example.h:16` 与 `:20` 列了两个变量名：`SECRET_AI_API_KEY`（通道一）与 `SECRET_DEEPSEEK_API_KEY`（通道二）。文件头还写了第三种方式：`-DAI_API_KEY=\"user_...\"` 编进 `build_flags`，`include/Config.h:203-205` 的 `#ifndef` 让这个 flag 赢过默认空串。

`src/AiKey.cpp:12-14` 有一层兜底：`SECRET_AI_API_KEY` 没定义时退回 `AI_API_KEY`。也就是说无论走 Secrets 还是编译 flag，`AiKey::load()` 都读得到。

密钥「读得到」这条链分三种来源，`/api/status` 里以字符串回给页面（`src/AiKey.cpp:80-91`）：

- `nvs` —— 板子里存的，优先级最高；
- `secrets` —— 编译期 `Secrets.h`；
- `config` —— 编译期 `Config.h` 的 `AI_API_KEY`（**只有通道一有这个态**，官方通道的 `keySource()` 只有 `nvs`/`secrets`/`none`，见 `src/AiProvider.cpp:193-200`）。

### 2.3 运行期设置（NVS / `/config` 页）

命名空间统一是 `aikey`（`src/AiProvider.cpp:34`）。页面上只有三个控件，都在 `/config`（也就是 `/setup`）的「AI 助手」卡里（`src/ConfigPage.cpp:175-209`）：

| 设置 | 控件 | 路由 | NVS 字段 | 类型 / 上限 | 校验 | 默认 | 重启 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 通道一/二的 key | `#aikey`（password） | `POST /api/aikey`（表单） | `key` | 字符串，≤200 字节 | 超长回 400「key 太长（上限 200 字节）」 | 空 | ❌ 不需要 |
| 自定义 base URL | `#aibase`（text） | `POST /api/ai/base` | `base_cc` / `base_ds` | 字符串，`<PROV_URL_MAX`（192） | 必须 `https://` 或 `http://` 开头、host 非空、无空格与控制字符；端口 1–65535；不接受 `@`（userinfo）与 `[`（IPv6 字面量） | 空 = 用编译期三元组 | ❌ 不需要 |
| base URL 更新到哪个通道 | `#aibaseProvider`（select） | 随上一条一起发 | — | `commandcode` / `deepseek` | — | `commandcode` | — |

几个必须知道的细节：

- **清空就是恢复内置**。`POST /api/ai/base` 带 `url:""` 会 `prefs.remove(baseField)`（`src/AiProvider.cpp:153-158`）。只有这一条路能回到编译期地址。
- **保存的是 base，不是完整 URL**。`AiProvider::endpoint()` 会去掉尾部 `/` 再补 `/chat/completions`（`src/AiProvider.cpp:133-138`）。所以填 `https://gw.example.com/v1` 最终打到 `https://gw.example.com/v1/chat/completions`；填 `https://gw.example.com/v1/chat/completions` 也认（已经带了就不重复补）。
- **协议决定传输对象**。存 `http://` 就自动换成明文 `WiFiClient`（`src/AiProvider.cpp:114-140` 的 `Endpoint::tls`，`src/AiClient.cpp:475-483` 据此选 `WiFiClientSecure` 还是 `WiFiClient`）。`src/AiClient.cpp:471-474` 的注释解释了为什么必须跟着 URL 走：在明文端口上拨 TLS，mbedTLS 报的错和真正的错误毫无关系。
- **官方 key 在运行期写不进去**。`/api/aikey` 的处理只调 `AiKey::save()`，落的是字段 `key`；而官方通道读的是 `keyds`（`src/AiProvider.cpp:35,58-61`），全仓 grep 只有读这一处、没有写。要在板上用官方 key，只能把它编译进 `SECRET_DEEPSEEK_API_KEY`。
- 两个路由都在管理员门里（`docs/ROUTES.md:12`），非管理员拿 403 `{"ok":false,"forbidden":true,"message":"这个操作需要管理员"}`。
- **`/api/aikey` 只认表单**。它的处理用 `formValue(body,"key")` 而不是 `bodyValue`（对比 `/api/ai/base:3105-3106` 用的 `bodyValue`），所以 JSON 体里的 `{"key":"..."}` 读不到，落下去的是一个空串——等于清除。要写 key 请用 `-d 'key=xxx'` 这种表单编码。而且 `AiKey::save(key)` 的返回值被丢掉了（`src/PortalRoutes.cpp:3144-3146`），NVS 写失败也回 `{"ok":true}`。
- **未知 provider id 不会报错**。`/api/ai/base` 用 `find()` 解析 id，未知 id 会静默落到 `commandcode`（见 1.3），于是 `{"provider":"openai"}` 写的是 `base_cc`。

### 2.4 有没有需要重启的

**没有**。key 与 base URL 都是「用的时候现读」：`AiKey::load()` 每次调用都重新 `Preferences::begin` 再取；`storedBase()` 同理（`src/AiProvider.cpp:68-69`）。所以保存后下一次请求即生效，`/config` 页保存完也只调 `refresh()` 重读 `/api/status`，不发重启指令。

真正需要重新编译烧写的只有 2.1 与 2.2 两节的常量。

### 2.5 `/api/status` 里能看到的

`ai` 段由 `statusJson()` 拼（`src/PortalRoutes.cpp:286-297`）：`model`（恒为编译期 `AI_MODEL_DEFAULT`，**不是**每请求实际用的模型）、`key`（`AiKey::masked()`，形如 `****abcd`）、`ready`、`source`、`providers`（`listJson()`，字段 `id/label/model/key/ready/chat`）、`base`（`baseUrlJson()`，字段 `id/base/custom`）。注意 `providers` 和 `base` 里都**没有 host**——想知道板子到底在拨哪个主机，用 `/api/ai/ping`（见 5.3）或串口日志。

## 3. 请求/响应生命周期

### 3.1 入口

`POST /api/ai`，`AiServer::stream()`（`src/AiServer.cpp:234`）。接受 JSON 或表单，字段：`prompt`、`model`、`provider`、`tools`、`image`、`session`、`history`。板子给每一轮都钉上 `AI_CHAT_PINNED_SKILL`（默认 `intelligent-ui`），不用页面选：`AgentLoop::run(..., skillId)` 把该技能正文接在这轮 system prompt 后面（`src/AiServer.cpp:240-273`）。`tools=1` 走 `AgentLoop::run(..., fetchOnly=true, ...)`（只带 `fetch_url`），`tools=0` 走 `AiClient::stream()`（`src/AiServer.cpp:357-379`）。两条路都先 `SessionStore::appendTurn("user")`、再 `captureBegin()`、跑完 `runEnd()`。

拒绝顺序是固定的，每一条都是 400/503 + 一句中文（`src/AiServer.cpp:275-307`）：`prompt` 空 → 400；WiFi 未连 → 503；`chatEnabled` 假 → 503（文案里点名 `AI_OFFICIAL_CHAT 0`）；`ready` 假（key < 16 字符）→ 503；`freeHeap < AI_MIN_FREE_HEAP` → 503。

配额与并发在 HTTP 层更早处判（`src/HttpPortal.cpp:915-944`），比上面这串更早：先 `UserService::beginRun()`，失败回 429 `{"ok":false,"message":"<UserService 给的原因>"}`；然后若已有流在跑且 `ESP.getFreeHeap() < AI_STREAM_MIN_FREE_HEAP`，先把票 `endRun()` 还回去再回 429「模型正在跑，而且内存不够再排一个人：等这一轮结束再发」。

### 3.2 请求体

在 PSRAM 拼（`PsramString`，`src/AiClient.cpp:397-403`），形状：

```
{"model":"<白名单校验后的模型>","stream":true
 [,"stream_options":{"include_usage":true}]   // 仅 official
 [,"max_tokens":N]                            // 仅 AI_MAX_TOKENS > 0
 ,"messages":[{"role":"system","content":"<AI_SYSTEM_PROMPT>"}
 ,<历史轮次，原样切片拼接>
 ,{"role":"user","content":<字符串或 parts 数组>}]}
```

历史是**整段 JSON 原样拼进去**，不重新序列化（`src/AiClient.cpp:421-439`）：从最新往回累加，直到超 `AI_CHAT_CONTEXT_BYTES`，丢最旧的。带图片时 user content 变成两段式 `[{"type":"text",...},{"type":"image_url","image_url":{"url":"data:..."}}]`（`src/AiClient.cpp:441-465`）。

### 3.3 HTTP 报文

普通 AI 对话与 Agent 的请求头如下。Command Code 通道使用账号与对话 ID 生成会话标识。同一对话的追问、工具调用、重试及恢复共用该标识。没有可用对话 ID 时，为本次运行生成随机标识。

```
POST <path> HTTP/1.1
Host: <host>[:<port>]        ← 端口只在非默认时才带（:510-515）
Authorization: Bearer <key>
CommandCode-Session-Id: <conversation-id>  ← 仅 Command Code 通道
Content-Type: application/json
Accept: text/event-stream
Content-Length: <N>
Connection: close
```

**没有 `User-Agent`、没有 `Accept-Encoding`、没有 `Expect`。** `Connection: close` 是有意的：这条连接用完就关，不复用（见第 6 节）。

响应侧：读第一行拿状态码，取第一个空格后的三位（`src/AiClient.cpp:530-531`）；头循环只保留 `Retry-After`（`:535-542`），其余头直接丢弃。

### 3.4 非 200 与错误分类

状态码先粗分类一次（不带 body），不是 `PROV_OK` 才去读 body——而且只读到 500 字符（`src/AiClient.cpp:544-557`）。分类函数在 `protocol/provider_core.c:45-123`，看的是状态码加上前 2048 字节里的关键词：

| 分类 | 触发条件 | 可重试 | 给用户的中文（`protocol/provider_core.c:142-168`） |
| --- | --- | --- | --- |
| `network` | `status == 0`（连不上、没状态行） | ✅ | 连不上模型服务：检查上游 WiFi 与 base URL |
| `auth` | 401，或 403 且不像额度问题 | ❌ | API key 不对或已被吊销：到 /setup 重新粘一个 |
| `payment` | 402，或 403/402 带 `insufficient balance`/`余额` | ❌ | 账户余额不足：充值后再试 |
| `rate_limit` | 429 且不带 `insufficient_quota`/`额度` | ✅ | 请求太快，模型服务要求降速：稍后自动重试 |
| `quota` | 429 或 402/403 带 `insufficient_quota`/`额度`/`billing` | ❌ | 今天的额度用完了：等额度恢复，或换一个 key |
| `context` | 413，或 4xx 带 `context_length_exceeded`/`上下文` 等七个关键词之一 | ❌ | 上下文超过模型上限：开新会话或减少历史 |
| `model` | 404 且带 `model`/`模型` | ❌ | 这个模型名服务端不认：换一个模型 |
| `bad_request` | 其余 4xx | ❌ | 请求本身有问题：检查 base URL 与模型名 |
| `server` | 5xx | ✅ | 模型服务端出错：不是这台板子的问题，稍后自动重试 |
| `unknown` | 其余 | ❌ | 模型服务返回了一个没见过的错误 |

最终发给浏览器的 `err` 帧还会拼上 `" · 服务端原文："` 加 body 前 120 字符（`src/AiClient.cpp:570-574`）。

### 3.5 重试

`PROV_RETRY_ATTEMPTS 4`、`PROV_RETRY_BASE_MS 1000`、`PROV_RETRY_MAX_MS 60000`（`protocol/provider_core.h:80-82`）。规则（`src/AiClient.cpp:564-587`）三个条件同时满足才重试：

1. 该分类可重试（只有 `network`/`rate_limit`/`server`）；
2. `attempt < 4`；
3. **整次运行还没超 `AI_TOTAL_TIMEOUT_MS`**——同一个 75 s 覆盖所有尝试，否则四次重试能把一个并发槽占成四倍。

等待时长：优先用服务端的 `Retry-After`；否则 `provider_backoff_ms()`，普通错误 1000 ms 起、`rate_limit` 2000 ms 起，每次翻倍封顶 60000。

`provider_retry_after_ms()`（`protocol/provider_core.c:209-233`）**只认 delta-seconds**：纯数字，允许前后空格，尾部有杂字符就拒绝（`"12x"` 不算）。HTTP 日期形式（`Retry-After: Wed, 21 Oct...`）一律忽略，退回退避。

重试只在「一个字都没发给浏览器」的阶段发生。一旦进了 SSE 主循环，不会有第二次尝试。

### 3.6 SSE 解析

主循环在 `src/AiClient.cpp:602-651`，每轮做五件事：

1. 查总超时 → 超了就发 `err`「上游超时，已断开」再 break；
2. `readLine(..., AI_READ_TIMEOUT_MS)` 失败 → **直接 break，不发 `err`**（断流是静默结束的）；
3. `!sink.alive()` → 浏览器走了，break，串口记 `[ai] browser hung up, stopping`；
4. 只处理以 `data:` 开头的行，其余（`event:`、`id:`、注释行、空行）全部忽略；
5. 剥掉 `data:` 前缀、trim，然后按内容分派。

分派顺序：

- `"[DONE]"` → `sawDone = true`，break；
- 含 `"error"` → 取 `"message"`（取不到就用前 200 字符）发 `err` 帧，然后 **continue——不终止**；
- `usage_scan()`（`protocol/usage_core.c:50-85`）命中就整体覆盖 `usage`，最后一个 chunk 赢；
- `"reasoning_content"` 非空 → `think` 帧；
- `"content"` 非空 → `text` 帧；**首次**非空时记 `firstTextMs = millis() - started`；`emitted += text.length()`。

`readLine()`（`src/AiClient.cpp:142-160`）单行上限 8192 字符，超出的部分一直吞到下一个 `\n`，`\r` 剥掉，超时值按**空闲间隔**算而不是整行耗时。

发给浏览器的是另一层封装：`data: {"t":"<type>","d":"<jsonEscape 后的文本>"}\n\n`（`src/AiClient.cpp:41-53`，`src/AiServer.cpp:156-165`）。帧类型：`sess`、`queue`、`think`、`text`、`tool`（tools 模式）、`err`、`end`。

### 3.7 收尾

`src/AiClient.cpp:653-671`，顺序固定：发 `end` 帧 → `client->stop()` → `noteAiRun(总耗时, 首字耗时, 输出字节, !sawDone, usage.seen)` → `usage.seen` 时 `noteAiUsage(...)` → `chargeRun(输出字节)` → 串口一行 `[ai] done|ended <model> <N> bytes in <M>ms`。

返回 `sawDone`。断流、超时、浏览器离开都得到 `false`。

### 3.8 首字延迟与输出速度怎么算

- **首字延迟 `ttft_ms`**：`millis() - started`，其中 `started` 在**建立连接之前**取的（`src/AiClient.cpp:485`），所以这个数包含 DNS + TCP + TLS 握手 + 首字节等待 + 模型吐第一个字。`firstTextMs` 只在第一个**非空 `content` delta** 上落一次（`:595-598`），reasoning 块不算——注释写明理由：思考过程不是读者在等的东西。
- **输出速度 `tok_s10`**：`src/SystemMonitor.cpp:164-168`，`tok_s10 = tok_out * 10000 / last_ms`，单位是 tok/s 的十倍（12.3 tok/s 存成 123），页面按 `/10` 打一位小数（`src/MonitorPage.cpp:171-187`）。
- `ttft_ms` 与 `tok_s10` 是窄字段（`int16`），超过 32767 就钉在 32767（`src/SystemMonitor.cpp:162-167` 的 `clamp16()`，饱和规则在 `protocol/monitor_core.c:130-138`）。

## 4. Token 记账

### 4.1 上游报的数

`usage_scan(const char* text, size_t len, usage_tokens_t* out)`（`protocol/usage_core.c:50`）。解析的是一个 `data:` payload 的完整 JSON 对象，规则很窄：

- 先在文本里找 `"usage"`，**只搜它之后的部分**（`:66`），这样用户内容里出现 "usage" 不会误判；
- 键名带引号匹配，所以 `"prompt_tokens"` 不会命中 `"prompt_cache_hit_tokens"`，也不会命中 `"prompt_tokens_details"`（`:70-81`）；
- `number_after()` 要求冒号后**紧跟数字**：`23.5`、`2e3`、`"23"`、`null`、超过 32 位一律判「没报」，不四舍五入；
- 结构体是 `{prompt, completion, total, cached, seen}`，`cached` 取的是 `prompt_cache_hit_tokens`；**0 是真实答案**（没命中缓存），所以「有没有报」由 `seen` 单独表示（`protocol/usage_core.h:21-29`）。

请求侧只在 `provider.official` 时才加 `stream_options.include_usage`（`src/AiClient.cpp:407-412`）。官方端点确实会回：2026-12-08 从 PC 实测，`max_tokens:5` 的响应最后一个 chunk 带 `{"prompt_tokens":14,"completion_tokens":1,"total_tokens":15,"prompt_tokens_details":{"cached_tokens":0},"prompt_cache_hit_tokens":0,"prompt_cache_miss_tokens":14}`（`CHANGELOG.md:19`）。同一段记录里还有个观察：请求写 `deepseek-chat`，回包 `model` 是 `deepseek-flash`，服务端做了别名映射，不影响解析。

### 4.2 板子估的数

估算公式只有一个数：`3`。`constexpr uint32_t kCharsPerToken = 3;`（`src/SystemMonitor.cpp:59`），注释给的依据是拉丁文接近 4、中日韩接近 1.5，3 是这台设备实际发出去的内容的中点。

用在哪：`noteAiRun()` 里 `if (!tokens_reported) gAi.tok_out += out_chars / kCharsPerToken;`（`src/SystemMonitor.cpp:273-275`）。

**`out_chars` 其实是字节数，不是字符数。** 它来自 `emitted += text.length()`（`src/AiClient.cpp:649`），Arduino `String::length()` 数的是 UTF-8 字节。对纯中文回答，一个汉字 3 字节，于是「字节 ÷ 3」≈「汉字数」，估算实际落在「一个汉字算一个 token」上；纯英文则 3 字节 ≈ 3 个字母算一个 token，偏保守。这一点在文档和代码注释（`src/SystemMonitor.cpp:56-58`）里都写成了「字符」，「未确认」里单独记一条。

### 4.3 监控页显示的是哪个

两个数**混在同一个格子里**，页面上没有任何区分标记：

- `tok_in` / `cached`：**只有**上游报了才有数（`src/SystemMonitor.cpp:281-287`）。没报就一直是 0。`cache_pm` 的采样条件是 `ai.tok_in > 0`（`:171`），所以网关通道上这一格显示「不可用」，而不是 0%。
- `tok_out`：报了就用上游的，没报就用估算（`:273-275`）。同一个格子里可能这一刻是实测、下一刻是估算。

`/api/monitor` 的字段名与顺序来自 `protocol/monitor_core.c:8-20`：`tok_in` 是第 25 项、`tok_out` 第 26 项。它们是宽字段（`uint32_t`，`protocol/monitor_core.h:62-70`），`monitor_field_set()` 对它们**不做 int16 饱和**（`protocol/monitor_core.c:114-128`），所以这两个数本身不会钉在 32767。但 `src/SystemMonitor.cpp:169-170` 在交出去之前先套了 `clamp16()`，监控页上看到的仍然是「最多 32767」。这是个纯显示截断，不改内部计数。

**这个显示有一个已知的数值错误**：`tok_s10` 的分子是开机以来累计的 `tok_out`（`src/SystemMonitor.cpp:284` 累加），分母是**最近一轮**的 `last_ms`（`:276` 覆盖）。第一轮之后是对的，第二轮起分子会把历史一起算进最近一轮的耗时里，读数虚高。代码里没有把累计和单轮分开存。

### 4.4 为什么配额仍按字符

`UserService::chargeRun(uint32_t out_chars)`（`src/UserService.cpp:592-610`）：

```
tokens = out_chars / 3;  if (tokens == 0) tokens = 1;
cost   = provider_cost_milli(tokens, tokens);   // 输入按同样的 token 数再算一遍
auth_spend(...); auth_spend_cost(...);
```

理由写在 `src/AiClient.cpp:664-666` 与 `CHANGELOG.md:16`：配额的单位本来就是字符；而且**重试路径、网关通道、断流**这几条路上游可能一个字都不报，扣费必须在每条路径上都成立。所以计费不能依赖 `usage`。

`provider_cost_milli()`（`protocol/provider_core.c:384-397`）按 `PROV_PRICE_IN_MILLI 2000` / `PROV_PRICE_OUT_MILLI 8000`（即 ¥2 / ¥8 每百万 token，`protocol/provider_core.h:170-171`）算，64 位累加后**向上取整**（`(total + 999999) / 1000000`），溢出饱和到 `0xFFFFFFFF`。默认日配额 `AUTH_DEFAULT_TOKEN_QUOTA 40000`、`AUTH_DEFAULT_COST_MILLI 500`（¥0.50，`protocol/auth_core.h:53-57`）。

`chargeRun` 旁边的两处注释已经过期，读代码时不要被带偏：`src/UserService.cpp:596-601` 写「the usage block is only there when the provider feels like sending it (a gateway never does)」，`protocol/provider_core.h:160-164` 写「nothing in this firmware parses `usage`」——而 `protocol/usage_core.c` 就是干这个的（1.1、4.1）。这两段只在 V2.0 之前成立；**过期的是注释，不是扣费逻辑**，扣费按字符是 4.4 讲的那个有意的选择。

## 5. 配方

### 5.1 指向一个 OpenAI 兼容网关

1. `/config`（= `/setup`）→「AI 助手」卡 → `#aibaseProvider` 选 `Command Code`；
2. `#aibase` 填网关的 **base**，例如 `https://gw.example.com/v1`。板子会自己去补 `/chat/completions`；
3. 点「保存地址」，成功 toast 是「地址已保存，下次请求就走它」；
4. 点「测试 TLS 连接」，查看域名解析和连接耗时。
5. 回到 `/ai` 发一句话。

要满足的前提，缺一条都会以「请求本身有问题」或「模型名服务端不认」的形式失败：

- 认证只支持 `Authorization: Bearer <key>`（`src/AiClient.cpp:516-517`）。要 `x-api-key` 的网关现阶段接不了。
- 必须回 SSE：`data:` 前缀的 JSON、以 `[DONE]` 结束；`content` 增量要在 `"content"` 字段里。
- 模型名必须落在 1.2 的白名单里，否则会被静默换成 `deepseek/deepseek-v4.1-flash`——这在网关上多半是个不存在的模型名，于是 404。
- base URL 里的主机不支持 IPv6 字面量（`[::1]` 会被 `provider_parse_url` 拒绝，`protocol/provider_core.c:306-377`），也不能带 `user:pass@`。
- 恢复内置就是 `#clearBase`，等价于 `POST /api/ai/base` 带 `url:""`。

### 5.2 新增一个 provider 要动的地方

按顺序，缺一处会有具体的症状：

1. `include/Config.h:196-218` 一带 —— 加 `host` / `port` / `path` / 默认模型四个宏。
2. `src/AiProvider.cpp:20-24` —— `kProviders[]` 加一项。`official` 决定三件事：要不要 `stream_options`、key 从哪个字段读、`chatEnabled()` 走哪条分支。
3. `src/AiProvider.cpp:27-32` —— 加模型白名单数组。
4. `src/AiProvider.cpp:40-42` —— `baseField()` 加映射。**NVS key 上限 15 字符**，`base_<id>` 超了会静默存不进去（注释写在 `:38-39`）。
5. `src/AiProvider.cpp:103-108` —— `key()` 分支。若它有自己的 key 槽，参照 `storedOfficial()`（`:58-61`）。
6. `src/AiProvider.cpp:193-200` —— `keySource()`，页面靠它显示 key 来自哪儿。
7. `src/AiProvider.cpp:202-214` —— `modelAllowed()`，不加就永远回落默认模型。
8. `src/AiProvider.cpp:218-221` —— `chatEnabled()`，不加就恒为开（新通道如果也要开关，得自己写）。
9. `src/AiPage.cpp:141-143` + `:255-261` —— `/ai` 的 `#provider` 下拉与显示名映射。不加就是「UI 里看不见」。
10. `src/ConfigPage.cpp:190-195` —— `/config` 的 `#aibaseProvider` 下拉，不加就配不了自定义地址。
11. 如果新通道的 URL 或错误形状需要新规则，`tests/host/provider_core_test.c` 补用例；`provider_core` 是纯 C，宿主可测。

`baseUrlJson()`、`listJson()`、`endpoint()`、`find()` 都是按表遍历的，不用改。另有一处**不需要改但会残留**：`/api/status` 的 `ai.model` 恒为 `AI_MODEL_DEFAULT`（2.5），新通道的默认模型不会出现在那里。

### 5.3 验证

今天存在的、不占用硬件的命令只有两条（都是宿主测试，不碰板子）：

```
tests\host\run_tests.bat prov      # provider_core 策略层（URL 解析、错误分类、退避、Retry-After、定价）
tests\host\run_tests.bat usg       # usage_core 的 18 项，含真末块原文
```

管理员可在设备配置的「AI 助手」中分两步排查。

1. 「测试 TLS 连接」调用 `POST /api/ai/ping`。它检查 DNS 和 TLS，返回 `dns_ms`、`connect_ms`、`ok` 和 `message`。不会发送密钥。
2. 「验证 Command Code 密钥」在用户确认后调用 `POST /api/ai/verify-key`，请求体为 `{"provider":"commandcode","confirm":"verify"}`。仅支持内置 Command Code 地址。板子使用当前生效的密钥向默认模型发送一次独立的 `Hi`，设置 `max_tokens=1`，可能计费。不会携带用户聊天记录或自动重试。响应中的 `status` 是上游 HTTP 状态，0 表示没有可用的上游状态。只有 200 会显示成功。公开的模型列表无需登录，不能验证密钥。

NVS 保存的密钥优先于固件内置值。只填写原始密钥，不附加 `Bearer`。遇到 401 请核对有效密钥。缺少会话 ID 对应 `400 session_id_required`，详见 [Command Code Provider API](https://commandcode.ai/docs/provider)。

`tools/` 下 68 个脚本里**没有一个是专门测 provider 或 base URL 的**。能碰到这条链的只有两个，都直连真板子（默认 `http://192.168.1.59`），本次不动硬件的前提下不跑：`tools/regress.py`（全表面回归，覆盖门与主链路，不覆盖上游；`docs/ROUTES.md:136` 写「87 项」，脚本里 `check(` 的调用点是 65 处，前者按检查点数、后者按函数调用数，两个数都是真的）与 `tools/concurrency_check.py`（并发与排队，14 个 `check()` 调用，其中一个直接断言第二个并发请求拿到 `429` 且带原因）。

新增 provider 之后的自检顺序（前三步不需要板子）：`tests\host\run_tests.bat prov` 与 `usg` 先过一遍纯 C 层；再编译一次，看 `include/Config.h` 的四个新宏有没有写错；然后 `POST /api/ai/ping` 确认 TLS 握手成功；再看 `/api/status` 里 `ai.providers` 新 id 的 `model`/`key`/`ready`/`chat` 四个字段；最后才发一次真请求——这一步会花钱，也会真的花掉一次配额。

## 6. 已知限制

- **`usage` 两条通道都有，但「板子这一侧」还没实测**。2026-12-09 从 PC 直连网关量过：不带 `stream_options` 也会在 `[DONE]` 之前收到 usage 块（见 2.1 那两条）。`src/AiClient.cpp` 的循环在 `usage_scan()` 命中后调 `SystemMonitor::noteAiUsage()`，所以 `tok_in`/`cache_pm` 在网关通道上**也应该**出数字——**这一句是推理，不是测量**：要板上确认，得烧一版带 `usage_core` 的固件、发一次网关请求、看 `/monitor` 的 `tok_in` 是否非零。官方通道的数字已经在 2026-12-08 的原始响应里见过。
- **没有 TLS 会话复用，重试也不复用**。请求头固定 `Connection: close`，每次运行都是一次完整握手；`client->stop()` 之后重新 `connect`（`src/AiClient.cpp:562`），注释解释了原因：读到一半的响应没法续。所以一次 3 次重试的运行 = 4 次握手 + 4 次 DNS。`docs/MEMORY-BUDGET.md:50-66` 量过一笔：一次 HTTPS 握手峰值约 38 KB 内部 RAM，且做完就还回去。`include/Config.h:255-261` 也是按这个数设的准入闸门。
- **证书不验**。`secure.setInsecure()`（`src/AiClient.cpp:479`），注释给的理由是板上没有 RTC，没有钟就没法校验有效期。也就是说 TLS 只提供加密，不提供身份认证——中间人能解密，只是在你没配代理的情况下不会。
- **`max_tokens` 是「一次回复」不是「一轮」**。`include/Config.h:241-246` 记录了 6000 的 cap 让 agent 每步把预算烧在 reasoning 上、最后答案为空的历史。默认 0（不下发）。
- **模型名打错不报错**。白名单外一律静默回落默认模型（`src/AiProvider.cpp:202-214`）。这是最容易浪费半小时排查的一处。
- **`deepseek` 通道在当前构建里是关的，且它的 key 运行期改不了**。`AI_OFFICIAL_CHAT 0`，`/api/ai` 直接 503 并给出一句点名开关的话（`src/AiServer.cpp:285-291`），`/ai` 的下拉里也没有它；它的 key 仍然供 `web_search` / `fetch_url` 用。`keyds` 只有读路径（见 2.3），要用官方 key 只能编译进去。
- **一次只有一个上游会话**。`AI_MAX_RUNS 1` + 内存准入 + 账号级 `auth_acquire_run`，三层叠着（`include/Config.h:255-272`、`src/HttpPortal.cpp:915-941`）。第二个人在堆不够时拿到的不是排队，是 429。
- **流里的错误不一定终止**。`data:` 帧里带 `"error"` 时只发一帧 `err` 然后继续读（`src/AiClient.cpp:622-629`），循环靠 `[DONE]`、断流或总超时结束。
- **断流与超时的处理不对称**。总超时发 `err`「上游超时，已断开」（`:603-606`），单次读超时静默 break（`:607`）。后者在浏览器上表现为「回答说到一半就没了」，而 `end` 帧照发。
- **`tok_s10` 第二轮起虚高**，见 4.3。
- **`chargeRun` 的输入按回复估算**：同一份 token 数算两遍（`src/UserService.cpp:602-607`），注释说这是「保守的替代」——长对话短回答时低估输入，短对话长回答时高估。这个数**不是账单**，`CHANGELOG.md:1551` 早就这么写了。
- **`provider_retry_after_ms` 不认 HTTP 日期**。服务端若用日期形式回 `Retry-After`，板子退回自己的指数退避。
- **单行 8192 字符上限**。一个超大 chunk 会被截断后继续吞到换行（`src/AiClient.cpp:142-160`）。「未确认」里记了一条：真实网关会不会吐这么长的单行，没有样本。

## 附：未确认清单

| # | 事项 | 怎么确认 |
| --- | --- | --- |
| 1 | ~~`api.commandcode.ai` 是否会在响应里带 `usage`~~ | **已确认（2026-12-09，从 PC 实测）：会，且不需要 `stream_options`**。流式回复的倒数第二条 `data:` 就是 usage 块（`prompt_tokens: 32` / `completion_tokens: 8` / `total_tokens: 40` / `prompt_tokens_details.cached_tokens: 0`），最后一条是 `[DONE]`。详见 2.1 |
| 2 | ~~网关照抄 `stream_options.include_usage` 时会不会 400~~ | **已确认（2026-12-09）：不会，`200`**。带与不带这个字段的唯一差别是少一条空 delta 的收尾块，usage 块内容一致。同上 |
| 3 | 「`deepseek-chat` 被服务端映射成 `deepseek-flash`」在板上是否同样成立 | `CHANGELOG.md:19` 是 2026-12-08 从 PC 实测的；板上要看串口 `[ai] done <model>` 那行回显的模型名，需要一次真板运行。**补一条 2026-12-09 的旁证**：网关对请求里的 `deepseek/deepseek-v4.1-flash` 在中间块回显 `deepseek-v4.1-flash-dedicated`、在 usage 块回显请求里的原名 —— 同一个网关也会改模型名，别把回显当请求 |
| 4 | 估算公式「字节 ÷ 3」与真实 `completion_tokens` 的偏差有多大 | 需要一次同时有 `usage` 与估算值的运行：开 `AI_OFFICIAL_CHAT 1` 跑一轮，对比串口日志与 `/api/monitor`；现无样本 |
| 5 | 单行 8192 字符上限是否会被真实网关触发 | 需要抓一份网关的原始 SSE 流，量最长一行的长度 |
| 6 | `tok_s10` 在第二轮之后的偏差量级 | 从代码可推断方向（分子累计、分母单轮），但没有实测数字；要连跑两轮读 `/api/monitor` |
| 7 | `Command Code` 官方文档支持哪些请求字段 | 仓库里没有任何一家厂商的字段清单，只有 `include/AiProvider.h:7-15` 的一句「Both speak the OpenAI-compatible /chat/completions shape」。需要厂商文档或抓包 |
| 8 | 自定义 base URL 之后，`/api/ai/ping` 的 `connect_ms` 是否仍包含 TLS 握手 | 代码里 `setHandshakeTimeout(10)` 之后才 `connect`（`src/PortalRoutes.cpp:600-620` 一带），按实现是包含的；但成功文案把两者分开描述，板上实测样本只有 `api.deepseek.com` 那一次（`ROADMAP.md:94`） |
