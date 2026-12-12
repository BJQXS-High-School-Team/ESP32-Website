# Agent 工具参考

这份文档写的是**模型和这块板子之间那份合同**：模型能看见哪些工具、每个工具的名字和参数长什么样、板子把它们解析成什么、返回值的确切形状、哪些身份能触发、以及代码在哪一行真正拦住了越界。它**不是**一份产品说明，也**不是**目标架构——`GOAL.md` 描述的 AgentHarness 2.0（子 Agent、六种模式、`blob://` 引用）多数还没有落地，本文只记录已经编进固件、能被模型真正调到的行为；两者不一致的地方集中写在最后一节。

来源：`src/AgentTools.cpp`（工具表与执行器）、`src/AgentLoop.cpp`（调用循环）、`protocol/harness_core.c`（权限掩码）、`src/HttpPortal.cpp` / `src/AgentServer.cpp`（门与配额）、`protocol/workspace_core.c` 与 `src/WorkspaceStore.cpp`（文件规则）。讲页面与路由的部分见 [`ROUTES.md`](ROUTES.md)，讲 schema 的见 [`UI-SCHEMA.md`](UI-SCHEMA.md)。

## 一回合是怎么跑起来的

`/api/agent` 收到 `POST {"prompt","history"?,"image"?,"session"?}` 之后，门户先做两道闸：`UserService::beginRun()` 失败直接 `429 {"ok":false,"message":"今日额度已用完"|<其它固定文案>}`；`AiClient::runBusy() && 空闲堆 < AI_STREAM_MIN_FREE_HEAP(90 KB)` 也回 429（`src/HttpPortal.cpp:915-944`）。通过后 socket 交给 `AgentServer::streamAsync` 起的 12 KB 任务，门户回去继续服务 `/api/agent/stop`（`src/AgentServer.cpp:306`）。

每一回合的请求体由 `AgentLoop::run()` 拼出来，形状固定（`src/AgentLoop.cpp:640-653`）：

```json
{"model":"<model>","stream":true,"tools":[<catalog>],"messages":[<messages>]}
```

- `AI_MAX_TOKENS` 为 0 时**不发** `max_tokens`（`include/Config.h:247`），写死会让推理吃满预算、正文为空。
- `tools` 是全表 `AgentTools::catalog()`；`/ai` 的联网抓取走 `catalogFetchOnly()`，只含 `web_search` 与 `fetch_url` 两项（`src/AgentTools.cpp:1131-1156`）。
- system 消息 = `AI_AGENT_SYSTEM_PROMPT`（`include/Config.h:369-375`）＋全部已启用技能的目录。星号标出最多三项关键词推荐，正文由模型按需调用 `skill_load` 读取。`/agent` 的技能下拉框可将技能名插入当前输入。
- 历史只回填最后 `AI_AGENT_HISTORY_TURNS(24)` 条、总量不超 `AI_AGENT_HISTORY_BYTES(56 KB)`（`src/AgentLoop.cpp:557-571`）。

模型回的是流式 `tool_calls`，解析在 `streamOnce()`：按 `index` 落到 `ToolCall calls[4]`（`src/AgentLoop.cpp:602`、`:383-409`），`arguments` 是**字符串**，跨 delta 用 `call.args += value` 拼接（`:404-406`）。所以**一步最多 4 个工具调用**，多出来的被 `maxCalls` 丢掉。

## 调用的上限与错误行为

| 项 | 值 | 依据 |
| --- | --- | --- |
| 一步最多工具调用 | 4 | `src/AgentLoop.cpp:602`、`:387` |
| 步数上限 | `/ai` 3 步；`/agent` 0 = 不限 | `include/Config.h:307`、`src/AgentLoop.cpp:506` |
| 整轮时长 | `/ai` 90 s；`/agent` 0 = 不限 | `include/Config.h:309`、`src/AgentLoop.cpp:507` |
| 单次上游读 | 流式增量之间的空档 90 s | `include/Config.h:311` |
| 单次上游写 | 20 s（整段请求体） | `include/Config.h:310` |
| 单个工具结果 | 16 KB（`AI_AGENT_TOOL_MAX`） | `include/Config.h:315`、`src/AgentTools.cpp:1094-1099` |
| 进上下文的预算 | 96 KB（`AI_AGENT_CONTEXT_BUDGET`） | `include/Config.h:356`、`src/AgentLoop.cpp:787-814` |
| 整轮 `messages` 硬上限 | 512 KB（`AI_AGENT_CONTEXT_BYTES`） | `include/Config.h:347`、`src/AgentLoop.cpp:631-636` |
| 请求体 | 24 KB（`AI_CHAT_BODY_MAX`） | `src/HttpPortal.cpp:854-856` |
| 入口空闲堆 | 45 KB | `include/Config.h:362`、`src/AgentLoop.cpp:495-499` |

错误按发生的位置分四层：

- **参数解析不做 JSON 校验**。`argText()` 用 `PsramJson::stringValue()` 取不到键就返回空串，`argInt()` 取不到就用默认值，`argBool()` 先试真 JSON bool 再退 `startsWith("true")||startsWith("1")`（`src/AgentTools.cpp:136-159`）。所以坏 JSON 不会报「语法错误」，而是各工具自己回一句中文或英文的 `{"error":…}`。
- **未知工具**：派发链走到最后回 `{"error":"unknown tool"}`（`src/AgentTools.cpp:1677-1679`）。
- **工具结果过大**：`clampToolResult()` 截到 `AI_AGENT_TOOL_MAX-20` 字节再追加字面 `...truncated"}`，串口打 `[agent] tool result clamped to %u B`（`src/AgentTools.cpp:1094-1099`）。这是第二轮截断——进上下文前还有一次 `context_clip()` 按剩余预算截成「头＋`…[省略 N 字节]`＋尾」（`src/AgentLoop.cpp:795-813`、`protocol/context_core.c:40-102`）。
- **上游出错**：非 200 时把正文前 240 字节塞进 `{"t":"err"}` 帧；`answered` 为假且什么都没收到则报「上游没有响应（连接或读取超时）」（`src/AgentLoop.cpp:327-343`、`:672-680`）。

循环里还有两条「不执行」的规则：同一组 `name+arguments` 与上一步相同（FNV-1a 签名相等）时不执行，直接回 `{"ok":false,"error":"重复调用已跳过：上一步已经用相同参数调用过这个工具，请换参数或直接给结论。"}`（`src/AgentLoop.cpp:743-752`）；按下停止后不再执行任何工具（`:735-741`）。到步数上限时补一条 user 消息要求直接给结论、再发一次**不带 tools** 的请求（`:825-851`）。

## 工具清单

模型看到的 36 个工具按 `kTools[]` 的顺序（`src/AgentTools.cpp:44-155`；`ota_status`/`ota_pull` 与末尾五条 `file_search`/`app_preview`/`workspace_snapshot`/`workspace_rollback`/`app_unpublish` 都是 2026-12-09 补登记的，见「诚实的缺口」）。名字、参数名与大小写全部逐字照抄；`additionalProperties` 在每一份 schema 里都是 `false`。执行顺序与权限检查见 `run()`（`src/AgentTools.cpp:1471-1681`）。除非另注明，「门」指 `harness_core` 的角色掩码：管理员全部可用，其它账号（含未知角色）是「全表减去 `admin_only_mask()` 的 11 项」（`protocol/harness_core.c:22-46`）。

### `device_status`
- 参数：无（`src/AgentTools.cpp:45-46`）。
- 返回：`{"free_heap","min_heap","free_psram","uptime_s","sta","rssi","ap_clients"[,"captures":{"dns","tls","http","relay"}],"pages"}`（`src/AgentTools.cpp:173-203`）。`gNet` 为空时 `sta` 是 `"n/a"`、`rssi` 为 0；`gLog` 为空时整段 `captures` 不出现。`captures` 是抓包环的累计计数，`pages` 是 PSRAM 页池已用字节，都不是本回合的统计。
- 副作用：无。门：普通用户可用。

### `capture_recent`
- 参数：`limit` integer，「1-8, default 5」，clamp 到 1..8（`src/AgentTools.cpp:205-215`）。
- 返回：`{"count":N,"events":[{"kind","host","port","hits","info"}]}`；`kind` 取自 `{"DNS","TLS","HTTP","DoT"}`，`relayed` 的事件一律写成 `"PASS"`（`:216-236`）。日志未就绪回 `{"error":"capture log unavailable"}`。
- 副作用：无。门：普通用户可用。

### `agent_note`
- 参数：`text` string 必填（描述「ASCII, max 120 chars」）；超过 120 字节 `truncate(120)`（`src/AgentTools.cpp:239-246`）。
- 返回：`{"ok":true,"logged":"<原文>"}`；空回 `{"error":"text is required"}`；日志未就绪回 `{"error":"log not ready"}`。
- 副作用：写进抓包环 `gLog->add(CAP_HTTP,"agent","local",0,text,0)`（`:253`），所以它出现在 `/monitor`、`/api/log` 和 `capture_recent` 里，**不进 LittleFS 日志文件**。门：普通用户可用。

### `page_write`
- 参数：`name`（`[a-z0-9._-], max 23 chars`）与 `html`（`full document, max 48 KB; links must be absolute http://www.iflytek.com/<path>`），都必填（`src/AgentTools.cpp:53-54`）。
- 返回：成功 `{"ok":true,"url":"/p/<name>","bytes":N}`，再按中继结果追加 `,"cloud":"saved","host":"esp32.zuoqirun.top"` 或 `,"cloud_error":"…"`（`:314-329`）。`html` 空回 `{"error":"html is required"}`；`PageStore::put` 的英文拒绝直接透出（`src/PageStore.cpp:242-255`）。
- 副作用：写 PSRAM 页槽并尽力落 LittleFS，再推一份到中继。写入前把 `https://<AP IP>`、`//<AP IP>` 改写成 `www.iflytek.com`（`src/AgentTools.cpp:287-294`）。门：**普通用户可用**——发布是产品本身（`protocol/harness_core.c:19-21`）。

### `page_list`
- 参数：无。返回：`{"pages":[…],"used_bytes":N,"cloud":[{"name","bytes","in_psram"}],"cloud_only":N,"text":"…"}`；中继列不出来时 `"cloud":[]` 并追加 `"cloud_error"`（`src/AgentTools.cpp:332-368`）。
- 副作用：一次到中继的出站请求。门：普通用户可用。

### `page_read`
- 参数：`name` 必填。返回：`{"name","from":"psram"|"cloud","bytes":N,"html":"…"}`，正文超过 `AI_AGENT_TOOL_MAX-64` 时截断并在字符串内追加字面 `...truncated`（`src/AgentTools.cpp:1503-1532`）。`name` 空回 `{"error":"需要 name"}`。
- 副作用：PSRAM 未命中时会从远端拉一次（`Cloud::pull`）。门：普通用户可用。

### `page_remove`
- 参数：`name` 必填。返回：`{"ok":true,"removed","psram":bool,"cloud":bool[,"cloud_error"]}`；两处都没有回 `{"error":"no such page (psram and the relay host both said no)"}`；`name` 空回 `{"error":"no such page"}`（`src/AgentTools.cpp:377-405`）。
- 副作用：删 PSRAM 槽、删 LittleFS 上的 `page.<name>`、请求中继删除。门：**仅管理员**（`protocol/harness_core.c:23`）。

### `page_upload`
- 参数：`name` 必填（描述「an existing /p/<name>」）。返回：`{"ok":true,"name","bytes","host":"esp32.zuoqirun.top"}`；板上没有回 `{"error":"板上没有这个页面"}`（`src/AgentTools.cpp:1566-1583`）。
- 副作用：一次到中继的写。门：仅管理员。

### `page_download`
- 参数：`name` 必填。返回：`{"ok":true,"url":"/p/<name>","bytes":N}`；`name` 空回 `{"error":"需要 name"}`，中继或 `PageStore::put` 失败各透出自己的错误串（`src/AgentTools.cpp:1584-1606`）。
- 副作用：写 PSRAM 页槽与 LittleFS。门：普通用户可用。

### `page_cloud_list`
- 参数：无。返回：`{"host":"esp32.zuoqirun.top","pages":[{"name","bytes"}]}`，最多 `CLOUD_LIST_MAX(24)` 条；失败透 `{"error":"…"}`（`src/AgentTools.cpp:1607-1626`）。源码里它的 schema 与 `log_clear` 挤在同一物理行（`:66-68`）。门：普通用户可用。

### `log_clear`
- 参数：`confirm` boolean 必填。`false` 回 `{"error":"pass confirm=true to wipe the log"}`，成功回 `{"ok":true}`（`src/AgentTools.cpp:985-996`）。
- 副作用：只清 `gLog`（抓包环），**不碰** LittleFS 上的 `/log/*.log`。门：仅管理员。

### `web_search`
- 参数：`query` 必填（超 128 字节截断）、`count` integer「1-8, default 5」（`src/AgentTools.cpp:603-613`）。请求打到 DeepSeek：`POST https://api.deepseek.com/v1/tools/search`，body 形如 `{"query":…,"count":N,"need_content":false}`（`:626-650`）。
- 返回：`{"query","count","elapsed_ms","results":[{"title","url","summary","site","date"}]}`，`summary` 取 `summary` 字段、没有就退 `snippet`，上限 700 字节（`:676-713`）。
- 错误串：`{"error":"query is required"}`、`"no DeepSeek key on the board, cannot search"`（key < 16 字节）、`"the board has no uplink right now"`、`"connect to api.deepseek.com failed"`、`{"error":"search returned HTTP N","body":"<前 300 B>"}`、`"no results array in the response"`。副作用：一次 TLS 出站。门：普通用户可用（`/ai` 的联网抓取也用它）。

### `fetch_url`
- 参数：`url` 必填（`absolute http:// or https:// URL`）、`max_chars` integer「100-24000, default 6000」，clamp 到 `[100, AI_AGENT_FETCH_MAX]`（`src/AgentTools.cpp:851-853`）。
- 行为：先走 DeepSeek `POST /v1/tools/fetch {"url":…}` 拿 Markdown；失败才由板子自己 `GET` 再 `stripHtml()`（`:836-958`）。单次 GET、不跟 301、不带 cookie、`setInsecure()`、整段 12 s（`include/Config.h:313`）。
- 返回：`{"status","host","chars","via":"deepseek"|"board"[,"api":"<为什么没用阅读器>"],"elapsed_ms","text"}`（`:962-982`）；`via` 为 `deepseek` 时 `status` 恒为 200。正文不足 40 字节时 `text` 换成 `(HTML 里没有可读正文，页面由 JS 渲染) 标题：<title>`（`:948-957`）。
- 拒绝串：非 http(s) → `only absolute http:// or https:// URLs`；无 host → `no host in url`；`localhost`/`127.0.0.1`/AP IP/STA IP → `refusing to fetch the board itself`（`:882-886`）；连不上 → `connect failed`。门：普通用户可用。

### `skill_load`
- 参数：`id` 必填。返回：`SkillService::bodyJson(id, 2400)` 的结果——`{"ok":true,"id","name","tools","body"}`（正文超 2400 字节从尾部截），或 `{"ok":false,"message":"没有这个技能"|"这个技能被停用了"|"技能正文缺失"}`（`src/SkillService.cpp:242-272`）。`id` 空回 `{"error":"pass the skill id from the prompt index"}`（`src/AgentTools.cpp:1633-1644`）。
- 副作用：无（管理员可在 /skills 编辑正文，覆盖内容保存在 LittleFS）。门：普通用户可用。

### `ui_render`
- 参数：`document`——**嵌套 object，不是转义字符串**（`src/AgentTools.cpp:85-90`），用 `valueSpan()` 从原始参数里切出来，validator 走的就是客户端将收到的那些字节（`:1003-1044`）。
- 成功：`{"ok":true,"schema":1,"nodes":N,"depth":N,"bytes":N,"hint":"把这段 JSON 原样放进回答的 ui 代码块，客户端会渲染它"}`，**不回显文档**（`:1064-1074`）。
- 失败：`{"ok":false,"error":"<ui_error_name>","message":"<中文原因>","markdown":"<≈等价 Markdown，≤6 KB>","hint":"按 message 改一次再调；或者直接把 markdown 字段当作回答，别再重试同一个文档"}`，串口打 `[agent] ui_render refused: %s (%s)`（`:1077-1091`）。缺 `document` 回 `{"error":"需要一个 document 对象：{\"v\":1,\"root\":{...}}"}`。
- 副作用：无（只校验，不渲染、不落盘）。门：普通用户可用。

### `workspace_list`
- 参数：无。返回：`{"persistent":bool,"projects":[<projectJson>],"hint":"项目页面在 /a/<项目名>/ ，例如 /a/demo/"}`（`src/AgentTools.cpp:1217-1223`）；`projectJson` 形如 `{"name","title","root","published","files":[path…],"versions":[{"id","label","files","bytes","created"}],"bytes","updated"}`（`src/WorkspaceStore.cpp:880-928`）。门：普通用户可用。

### `workspace_create`
- 参数：`name`（`[a-z0-9-], max 20 chars, also the URL segment`）必填、`title` 可选（`src/AgentTools.cpp:97-98`）。起始文件硬编码为 `index.html`（`:1234`）。
- 返回：`{"ok":true,"project":<projectJson>,"url":"http://www.iflytek.com/a/<name>/","next":"用 file_write 写 index.html，再 app_publish"}`；失败透 store 的中文原因（`项目名只能是小写字母、数字和 -，1-20 字节，不能以 - 结尾` / `项目已存在` / `项目已满（4 个）`，`protocol/workspace_core.c:206-224`）。门：**仅管理员**。

### `file_list`
- 参数：`project` 必填。返回：`{"ok":true,"project":"…","files":[{"path","bytes","mtime","type"}]}`，`type` 来自 `ws_content_type()`（`src/WorkspaceStore.cpp:459-492`、`protocol/workspace_core.c:140-176`）。没有项目回 `{"error":"没有这个项目"}`。门：普通用户可用。

### `file_read`
- 参数：`project` + `path`（描述「e.g. index.html or css/app.css」）。返回：`{"path","type","bytes","text"}`（`src/AgentTools.cpp:1330-1356`）。拒绝语：`没有这个项目`/`没有这个文件`/`内存不够读这个文件`/`正文丢了（索引还在）`/`读正文失败`（`src/WorkspaceStore.cpp:494-529`）。门：普通用户可用。

### `file_write`
- 参数：`project`+`path`+`text` 必填，描述写明「max 32 KB of text」。返回：`{"ok":true,"changed":bool,"bytes":N}`，内容一字未变时追加 `,"note":"内容和原来一模一样，没有改动时间戳"`（`src/AgentTools.cpp:1358-1385`）。
- 超限拒绝：`文件太大（上限 32 KB）`（`src/WorkspaceStore.cpp:623-625`，上限常量 `kFileMax = 32 * 1024` 在 `include/WorkspaceStore.h`）；文件槽满回 `这个项目的文件已经满 24 个`（`protocol/workspace_core.c:76`）。门：**仅管理员**。

### `file_patch`
- 参数：`project`+`path`+`find`+`replace` 必填，`find` 必须**恰好出现一次**（`src/AgentTools.cpp:105-106`）。返回：`{"ok":true,"changed":bool,"hits":N}`（`:1387-1414`）。
- 拒绝语逐字：`文件里找不到这段原文，先读一遍再改` / `这段原文出现了不止一处，多给几行上下文让它只出现一次` / `要替换的原文是空的` / `改完会超出这个文件的上限`（`protocol/workspace_core.c:94-103`）。门：仅管理员。

### `workspace_remove`
- 参数：`project` 必填。返回：`{"ok":true,"removed":"<project>"}`；没有项目回 `没有这个项目`（`src/AgentTools.cpp:1416-1432`）。
- 副作用：删项目、回收正文 blob、连带清掉该应用的 appdata 与令牌（`src/WorkspaceStore.cpp:383-416`）。门：仅管理员。

### `app_publish`
- 参数：`project` 必填，`label`（`max 32 chars`）与 `version` 可选；带 `version` 就是回滚，不再 snapshot（`src/AgentTools.cpp:1434-1456`）。
- 返回：`{"ok":true,"version":"<id>","url":"http://www.iflytek.com/a/<project>/","hint":<首次/回滚两种文案>}`（`:1461-1468`）。版本满 6 份时顶掉最老的**未发布**版本（`protocol/workspace_core.c:425-441`）；清单写不下去回 `写版本清单失败（flash 满？）`。门：仅管理员。

### `kb_add`
- 参数：`title`+`text` 必填，可选 `id`（不给就生成 `kb%08lx`）与 `type`（`text|md|json|pdf|docx|html`）（`src/AgentTools.cpp:111-113`、`:1260-1266`）。
- 返回：`{"ok":true,"id","bytes","docs","hint":"已经进库了，之后用 kb_search 检索"}`；`text` 空回 `{"error":"要带 text 字段（正文全文）"}`；其余拒绝透 store：`知识库还没准备好`/`单篇最多 256 KB`/`文档 id 要是 6-12 位小写字母或数字`/`flash 写不进去了（可能满了）`（`src/KnowledgeStore.cpp:195-210`）。门：**仅管理员**。

### `kb_search`
- 参数：`query` 必填。返回 `KnowledgeStore::searchJson(user, query, 6000)` 原文（`src/AgentTools.cpp:1298-1308`）：`{"ok":true,"terms":N,"scanned":N,"hits":[{"doc","title","type","chunk","score","matched","snippet"}],"ms":N}`；库空或无检索词时 `hits` 为空数组并带 `"note"`（`src/KnowledgeStore.cpp:344-484`）。`query` 空回 `{"error":"要带 query 字段"}`。门：普通用户可用。

### `kb_list`
- 参数：无。返回：`{"ok":true,"persistent":bool,"bytes":N,"docs":[{"id","title","type","chunks","bytes","seen"}]}`（`src/KnowledgeStore.cpp:308-342`）。门：普通用户可用。

### `kb_remove`
- 参数：`id` 必填。返回：`{"ok":true,"removed":"<id>"}`；失败透 `没有这个文档` 等（`src/AgentTools.cpp:1284-1296`）。门：仅管理员。

### `workflow_list`
- 参数：无。返回：`{"ok":true,"persistent":bool,"count":N,"now":epoch,"max":WF_MAX,"items":[{"name","title","trigger","enabled","every","at","promptBytes","next","nextText","last","fails","runs":[…],"page":"wf-<name>"}]}`（`src/WorkflowStore.cpp:431-503`）。门：普通用户可用。

### `workflow_create`
- 参数：`name`+`prompt` 必填，可选 `title`、`trigger`（`manual`/`every`/`daily`）、`every`（分钟）、`at`（本地零点后分钟数）（`src/AgentTools.cpp:126-128`、`:1170-1188`）。
- 返回：`{"ok":true,"name":"…","page":"wf-…","hint":"到点会自己跑，结果写在 /p/wf-…"}`（`:1206-1212`）。`trigger` 非法回 `{"error":"trigger 只能是 manual、every 或 daily"}`；`prompt` 空回 `{"error":"要带 prompt：这是每次要问模型的话"}`；其余透 store（`提示词不能为空…`/`提示词太长了（最多 2 KB）`/`已经有同名的工作流了；要改就先删掉再建`，`src/WorkflowStore.cpp:508-604`）。
- 副作用：落盘一条工作流，之后由 `tick()` 触发、复用 `AgentServer::stream()` 跑，产出写成 `/p/wf-<名字>`。门：**仅管理员**。

## 权限：谁能触发哪个工具

掩码是 `uint64_t`（2026-12-09 从 `uint32_t` 放宽：第 32 个工具会让位落在类型之外，而「落在类型之外」的结果是**允许**，不是拒绝），一位一工具，顺序由 `protocol/harness_core.c:9-17` 的 `kToolNames[]` 决定——**注意它与 `kTools[]` 的排列不同**（例如 `app_publish` 在 `workspace_remove` 之前），引用位时不能按表序推。默认值：管理员拿全集，其余（含 0、未知、负数）拿「全集减 14 项」，失败方向是拒绝（`protocol/harness_core.c:39-46`）。

`admin_only_mask()` 恰好这 11 项（`protocol/harness_core.c:22-35`）：`page_remove`、`page_upload`、`log_clear`、`workspace_create`、`file_write`、`file_patch`、`app_publish`、`workspace_remove`、`kb_add`、`kb_remove`、`workflow_create`。普通账号因此能用 18 个工具，其中可写的是 `page_write`、`agent_note`，以及 `page_download`（会把远端页面拉回 PSRAM）。

检查点在派发器的最前面（`src/AgentTools.cpp:1481-1491`），在比较工具名之前：

```cpp
if (gAllowMask != 0xFFFFFFFFu) {
  const int index = harness_tool_from_name(name, nameLen);
  if (index >= 0 && !harness_allowed(gAllowMask, (harness_tool_t)index)) {
    // {"error":"tool not permitted for this account","tool":"<name>"}
```

两个实现事实要记住：全 1 掩码表示「没装策略」，此时整段检查跳过（`src/AgentTools.cpp:31-34`，`gAllowMask` 用 `~static_cast<harness_mask_t>(0u)` 初始化）；名字不在 `harness_core` 表里（`index < 0`）时**也跳过检查**、继续往下派发——2026-12-09 之前 `ota_status`/`ota_pull` 就卡在这里：名字不在 `harness_core` 表里，所以模型既看不见、调用时也跳过权限检查；现在两条都已登记进名称表与掩码。身份来自启动这一轮的那个已认证请求，整轮固定，工具调用换不了身份（`src/AgentLoop.cpp:515-525`）。

## 安全边界（按代码，不按意图）

- **可写的文件根**：只有一个内容寻址的存储命名空间（`wsb<8 hex>` 正文、`wsm<项目>-<版本>` 清单、`page.<名字>`、`kbi/kbc<账号>…`、`wfp<名字>`）。没有真实路径，所以没有「跳出目录」这一说；越界的表现是名字不合规而被拒。
- **路径穿越**：`ws_path_ok()` 拒开头 `/`、空段、结尾 `/`、段内非法字符、段长 > 24、段恰为 `.` 或 `..`、总长 > 64；`ws_project_name_ok()` 要求小写字母开头、只 `a-z0-9-`、1..20 字节、不以 `-` 结尾（`protocol/workspace_core.c:107-138`）。`ws_set_root`、`ws_file_put`、`ws_file_rename` 都过同一函数（`:249`、`:286`、`:331`）。页面名另有一套：`[a-z0-9._-]`、长度 < `PAGE_NAME_MAX(24)`、且不得是 `.`/`..`（`src/PageStore.cpp:227-236`）。
- **大小上限**：单文件 32 KB（`include/WorkspaceStore.h` 的 `kFileMax`）；页面 48 KB、8 槽、池 512 KB（`src/PageStore.cpp:69-101`、`include/Config.h:392-395`）；单篇知识库 256 KB；工作流提示词 2 KB；工具结果 16 KB；`/api/agent` 请求体 24 KB。
- **数量上限**：4 个项目、每项目 24 个文件、6 个版本（`protocol/workspace_core.h:24-29`），8 个页面槽（`include/Config.h:392`），每账号 16 篇知识库文档、96 块、单块 4 KB（`protocol/kb_core.h:27`），8 条工作流（`protocol/workflow_core.h:45`）。
- **沙箱用户应用能做什么**：`/a/<项目>/<文件>` 公开可开、带 `Content-Security-Policy: sandbox allow-scripts allow-forms allow-popups allow-modals allow-downloads`，文档是不透明源（`src/PortalRoutes.cpp:789-796`）；它能带令牌读写自己那份 key-value（`/api/appdata`，8 KB/键、32 KB/应用、24 键，CORS `*`），能通过 `/api/apps/error` 自报错误。**不能**做的事由同一道 CSP 挡住：读门户应答、读 cookie、拿管理接口（A/B 实测见 `ROADMAP.md:125`：不加头时读到 `LEAK 401 …`，加头后 `SecurityError`）。
- **沙箱用户应用不能做什么（代码层面）**：它拿不到 agent 工具——工具只在 `/api/agent` 的循环里由固件调用，浏览器没有可调入口；它也拿不到会话 cookie（CSP 让 `document.cookie` 抛异常）。
- **反射/内网**：`fetch_url` 拒 `localhost`、`127.0.0.1`、AP IP、STA IP（`src/AgentTools.cpp:882-886`），注释写明是为了不让一个页面驱动 agent 反复打自己的门户。除此之外没有通用 SSRF 过滤：其它内网地址照样能抓。
- **输出**：`/a/` 的 MIME 由 `ws_content_type()` 决定，认不出的扩展名一律 `application/octet-stream`（`protocol/workspace_core.c:140-176`，注释：把不明文件当 html 返回等于让它在门户来源下执行）。
- **门的顺序**：`/api/agent` 是登录门（不是管理员门），`/agent` 页面同样只要登录（`docs/ROUTES.md:24`、`:62`）；额度与内存两道闸在交 socket 之前（`src/HttpPortal.cpp:915-944`）。

## 持久化与可观测性

- **一次工具的痕迹**：串口 `[agent] tool %s(%.80s) -> %u B in %ums`（`src/AgentLoop.cpp:762-764`）、裁剪时 `[agent] tool result clipped to %u B (context %u / %u)`、夹紧时 `[agent] tool result clamped to %u B`（`src/AgentTools.cpp:1098`）。搜索与抓取另有自己的一行（`src/AgentTools.cpp:714-715`、`:829-830`）。
- **页面上的样子**：工具调用走 `{"t":"tool"}` 帧，内容是 `name(args 前 200 字节) -> result 前 700 字节` 的预览串（`src/AgentLoop.cpp:769-779`）；`/agent` 把它渲染成一条 `<details>` 卡片，summary 是前 90 字符（`src/AgentPage.cpp:161-164`、`:260`）。预览不是完整结果。
- **回合状态**：`AgentSession` 存在 PSRAM（4 槽），`/api/agent/state` 吐 `{"session","running","paused","ok","step","uptime_ms","prompt","live","messages"}`，再被 `HarnessStore::attachCheckpoint()` 拼上 `"checkpoint"` 字段（`src/AgentSession.cpp:171-213`、`src/HarnessStore.cpp:211-221`）。空槽返回的 JSON 里**没有** `session` 键。
- **检查点**：每账号一条 `chk<0..3>`，**每一步开始前**写，字段含会话 id、步号、问题原文、正在跑的工具名（`src/HarnessStore.cpp:142-158`）；开机把还处于 `running`/`paused` 的记录改判 `interrupted`（`protocol/harness_core.c:100-105`），并在抓包环里留一行。序列化格式 `v1|<总长>|<account>|<state>|<step>|<turns>|<started>|<saved>|<session>|<tool>|<prompt>`，带声明长度，所以半截写入会被抓出来（`:138-184`、`:250-325`）。
- **主动续跑**。设备重启后，同一账号和会话可在 `/agent` 选择继续。每账号单独保存一条最多 48 KiB 的 LittleFS 记录，包含原提示词、模型、已完成的步数、请求上下文和工具结果。固件在调用工具前写入开始标记，收齐整批结果后再提交可续跑记录。若重启发生在两者之间，页面提示中断的位置，由用户核对相应操作是否已执行。图片请求和超过容量的请求只有步骤诊断。会话的实时显示仍使用 PSRAM。
- **轨迹**：`AiClient::captureAppend` 会收 `{"t":"text"}` 增量，所以 agent 的正文也会进板载会话转录；`{"t":"tool"}` 帧不进转录。

## 诚实的缺口

- **`ota_status` / `ota_pull` 曾经有实现但模型调不到（2026-12-09 已修）**。两条分支在 `src/AgentTools.cpp:1542-1575`，此前不在 `kTools[]`、也不在 `harness_core` 的名称表里 ⇒ 模型看不到，且 `harness_tool_from_name` 返回 -1 会**跳过**权限检查（谁把名字加进表里，谁必须同时把它加进掩码，否则等于给普通用户开了一个管理员工具）。现在 `protocol/harness_core.h` 有 `HARNESS_TOOL_OTA_STATUS = 29`、`HARNESS_TOOL_OTA_PULL = 30`、`HARNESS_TOOL_COUNT 31`（附 `#error` 护栏，因为掩码是一位一个 `uint32_t`），名字表与 `admin_only_mask()` 各加两个 bit，`tests/host/harness_core_test.cpp` 把总数、`destructive` 掩码、两个名字的 `name`/`from_name` 往返都钉住了。
- **`GOAL.md:615-628` 列的五个应用工具，2026-12-09 补上了**：`file_search`、`workspace_snapshot`、`workspace_rollback`、`app_preview`、`app_unpublish` 此前只出现在文档里（模型看不到 ⇒ 永远不调）。现在五个都在 `kTools[]` 末尾、都在 `harness_core` 的名字表里、都有自己的 bit（31..35）。只读的两个（`file_search`、`app_preview`）普通账号可用；`workspace_snapshot`/`workspace_rollback`/`app_unpublish` 在 `admin_only_mask()` 里。`workspace_rollback` 需要一条新路径：`WorkspaceStore::restoreVersion()` 按该版本的清单重建工作区文件表（`src/WorkspaceStore.cpp:885-1000`）。**这条路径当天是坏的**：清单第一行是格式头 `v1`（`src/WorkspaceStore.cpp:792` 的 `writeManifestLocked()`），原来的紧循环把任何没有 `|` 的行都当坏行，于是任何真实清单都回「这个版本的清单读不懂」。解析现在只有一份，在 `protocol/workspace_core.c:141-256`（`ws_manifest_parse` / `ws_manifest_lookup` / `ws_manifest_has_hash`），认表头、跳空行、每一行都校验路径/哈希/字节数、路径不许重复。`file_search` 扫的是文件正文（`readFile`，每文件 ≤24 KB、命中上限 16、搜索词 ≤64 字节），**不是** `ws_search()`——后者只按文件名匹配（`protocol/workspace_core.c:337`）。
- **顺手修掉一个会毁掉线上应用的缺陷**：回收正文 blob 时只看工作区的文件表，不看**已发布版本的清单**，于是「改一下线上应用的文件」会把旧正文当场删掉，已经发出去的链接从此回 500（`正文丢了（清单还在）`）。现在 `hashStillUsedLocked()` 会先问 `hashInPublishedManifestLocked()`（`src/WorkspaceStore.cpp:185-210`），用的也是 `ws_manifest_has_hash()` 那一份解析。
- **三个"只有定义"的常量，2026-12-09 各归各位**：`AI_AGENT_STEP_TIMEOUT_MS` 与 `AI_AGENT_RESP_MAX` **已删**（`src/` 里从来没人读，README 却写着「单步上限 60 s」——单步其实没有独立超时，一次上游请求的空档由 `AI_AGENT_READ_TIMEOUT_MS` 管、整轮由 `AI_AGENT_TOTAL_TIMEOUT_MS` 管）；`AI_AGENT_ENABLED` **接上了**：`AgentLoop::run()` 开头 `#if !AI_AGENT_ENABLED` 直接回 `err`+`end`，`/api/agent` 与到点的工单都停在同一处。同一批还删了 `AI_CHAT_TOOL_FETCH_MAX`（联网抓取与 `/agent` 共用 `AI_AGENT_FETCH_MAX`）、`CLOUD_NAME_MAX`、`WEB_PROXY_CACHE_MS`（代理缓存是按条数淘汰的 LRU，没有时间上限）、`RELAY_PRELOAD_MAX`、`C5LINK_TASK_CORE/STACK/PRIO`（链路没有专用任务，`C5Link::poll()` 在 loop 里跑）；`AI_CHAT_TOOLS` 也接上了——置 0 时 `/ai` 页面上那个「联网抓取」勾不再生效。
- **`/ai` 的工具表**：`catalogFetchOnly()` 放 `web_search` + `fetch_url`（`src/AgentTools.cpp:1141-1142`）；`README.md:167`、`:318` 原来只写 `fetch_url`，已按代码改过。
- **`README.md` 关于上下文上限**：`AI_AGENT_CONTEXT_BYTES` 是 **512 KB**（`include/Config.h:357`）；README 那两处（`README.md:372`、`:643`）已统一，原来是「为 0、不截」。
- **`/api/agent/pause` 不解析 JSON**：`body.indexOf("true") >= 0 || query.indexOf("on=1") >= 0`（`src/HttpPortal.cpp:892-898`），body 里任何位置出现 `true` 就算「暂停」。
- **`admin_only_mask()` 是全局的，不按会话、不按工作区**：`AI_MAX_RUNS` 是 1，工具掩码是 `AgentTools` 里的一个静态变量。`GOAL.md` 要求的「按会话/按工作区独立工具权限」没有实现。
- **工具结果没有 `blob://` 引用**：`ARCHITECTURE.md:136` 写的是「大于 512 B 落 `blob://`」，实际只有 `context_clip()` 的头+标记+尾截断。
- **系统提示词只描述了页面那一路**：`AI_AGENT_SYSTEM_PROMPT`（`include/Config.h:369-375`）只提 `page_read`/`page_write` 与 `/p/<名字>`，没提 workspace、file、kb、workflow、`skill_load`、`ui_render`。模型的这些能力全靠工具 schema 里的英文描述自解释。
- **沙箱应用的文件配额没有在写入路径强制**：`ROADMAP.md:141` 自己写着「24 文件 / 96 KB 只是提醒不是保险箱」。实际硬拦的是 `WS_MAX_FILES 24` 与单文件 32 KB。

## 未确认

- `/api/agent` 记不记账：**记了（2026-12-09 修）**。`AgentLoop::run()` 自己读 SSE、不走 `AiClient`，原来确实没人调 `chargeRun`（占了 run 槽却不记账）；现在每轮把 `content.length()` 累加、步数用尽补跑的那次 `tail` 也算、收尾 `UserService::chargeRun(chargedChars)`（`src/AgentLoop.cpp`）。仍未确认的是「字符数 ÷ 3」与上游真实 token 的偏差量级。
- ~~`AI_AGENT_STEP_TIMEOUT_MS` 是「预留」还是「删漏」~~：**已定，是删漏**。全仓只有定义、没有读点，README 的配置表却把它写成"单步上限"。2026-12-09 删除宏并把那一行改成事实（没有单步超时）。
- `docs/ROUTES.md:61` 写「`/api/ai` 的 `fetchOnly` 走 `/api/ai/ping`」：与代码（复用 `AgentLoop::run(..., fetchOnly=true)`）不符，哪边是期望值未确认。
- `/a/` 的 CSP 绕过没有系统性研究（`docs/SECURITY-AUDIT.md:176` 自述），所以「沙箱用户应用不能做什么」只能按 CSP 语义声明，不能按已测结论声明。
- `/api/agent/pause` 的误判在真实前端里是否会触发：`/agent` 页面发的是 `{"on":true|false}`，`false` 时不含 `true` 字样，但任何第三方客户端都可能踩到；未实测。
