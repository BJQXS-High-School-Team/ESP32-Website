# 板载路由表

这张表是给"我要改这个页面 / 这个接口"的人看的：每个路径做什么、谁能打开、失败时通常回什么。
来源是 `src/PortalRoutes.cpp`（路由分发）、`src/HttpPortal.cpp`（两道门：登录门与管理员门）、`src/PortalPages.cpp`（导航）。**改路由时一起改这张表**，否则下一个人只能靠读 3000 行分发代码。

## 三道门

| 门 | 判据 | 打不开时 |
| --- | --- | --- |
| 公开 | `HttpPortal::serveOne()` 的 `openPath` 包含 `/login`、`/api/login`、`/api/setup`、`/ca.crt`、`/favicon.ico`、`/favicon.svg`、`/ui.css`、`/a` 与 `/a/…`、`/api/appdata`、`/api/apps/error` | — |
| 登录 | 其余全部：请求头 `Cookie: sid=<令牌>` 能换到一个账号（`UserService::check`） | 页面 303 到 `/login`；API 回 `401 {"ok":false,"need_login":true}` |
| 管理员 | `HttpPortal::adminOnlyPath()`：`/config`、`/setup`、`/accounts`、`/skills`、`/studio`、`/workflows`、`/apps`、`/backup`，以及 `/api/setup`、`/api/aikey`、`/api/wipe`、`/api/clear`、`/api/ota*`、`/api/wifi*`、`/api/ap`、`/api/scan`、`/api/users*`、`/api/audit*`、`/api/skills*`、`/api/apps*`（`/api/apps/error` 除外）、`/api/kb`、`/api/sync*`、`/api/backup*`、`/api/cloud*`、`/api/workflows*`、`/api/ai/base`、`/api/ai/ping`、`/api/ai/verify-key`、`/api/workspace*` | 页面 403 页；API 回 `403 {"ok":false,"forbidden":true,"message":"这个操作需要管理员"}` |
| 应用令牌 | `/api/appdata` 自己验：`token` 必须等于该项目的 `WorkspaceStore::appToken(index)` | `403 应用的令牌不对` |
| 设备令牌 | 出板子的（同步、备份推送）：`X-Device-Token`，签发在 `cloud/main.py device-add` | 云端 401；板子侧先看 `/api/cloud` 的 `configured` |
| 无 | 还没有任何账号（首次开机）时，所有非公开路径都指向 `/setup` 的建号表单 | `403 {"ok":false,"need_setup":true}` |

## 页面

| 路径 | 作用 | 门 |
| --- | --- | --- |
| `/`、`/index.html` | 桌面工作区，含应用启动器、任务栏和 AI 草稿入口 | 登录 |
| `/dashboard` | 旧诊断看板 | 登录 |
| `/chat`、`/chat/`、`/chat.html` | 局域网聊天室（SSE 流式）。后两个是旧链接的别名 | 登录 |
| `/ai` | AI 对话（SSE 流式、图片附件、工具调用） | 登录 |
| `/agent` | agent 控制台：31 个工具、回合记录、运行队列 | 登录 |
| `/monitor` | 网络监视（STA/AP、中继、DNS 应答） | 登录 |
| `/setup`、`/config` | 设备配置：Wi-Fi、上游、AI key、站点名 | 管理员 |
| `/accounts` | 账号与审计尾巴 | 管理员 |
| `/skills` | 技能开关（改的是每个账号的 agent 提示词） | 管理员 |
| `/studio` | 应用工作台：项目、文件、版本、发布、草稿预览 | 管理员 |
| `/knowledge` | 导入或粘贴 TXT、Markdown、JSON，按关键词检索，查看引用片段和删除资料 | 管理员 |
| `/workflows` | 定时任务：创建/启停/立即运行/看结果页 | 管理员 |
| `/apps` | 应用统计：文件数、字节、版本、数据键、最近错误 | 管理员 |
| `/backup` | 导出整机备份、上传并预演恢复、确认恢复 | 管理员 |
| `/cloud`、`/cloud/edit?name=`、`/cloud/load?name=`、`/cloud/save` | 板载网页仓库：书架、编辑器（`edit`，从云端或 PSRAM 取原文）、载入（`load`，落地到 `/p/<名字>` 后 302）、保存（`save` 收表单 POST）。名字为空时 `edit` 302 回 `/cloud` | 登录 |
| `/play` | 街机厅（遗留演示） | 登录 |
| `/ota` | 在线升级已停用（410） | 管理员 |
| `/web`、`/web/r` | 站内代理/重写（遗留） | 登录 |
| `/p/<名字>` | 已发布的页面（工作流结果、云端书架） | 登录 |
| `/a/<项目>/<文件>` | 应用沙箱（CSP `sandbox`），`?draft=1` 取草稿 | 公开（草稿仅管理员） |
| `/ca.crt`、`/favicon.ico`、`/favicon.svg`、`/ui.js` | CA 证书、图标（`.ico` 与 `.svg` 各一份）、UI 运行时脚本 | 公开 / 登录 |
| `/ui.css` | 共享主题、应用壳与组件样式 | 公开 |
| `/shell.js` | 侧栏、抽屉、主题切换与设备状态 | 登录 |
| `/openui.js`、`/copilot.js`、`/temml-0.14.1.js` | 预构建的第三方脚本束（gzip，直接由 flash 发出）：`openui`/`copilot` 来自 `vendor/intelligent-ui`，`temml` 负责公式排版 | 公开 |

## API

读写约定：读用 `GET`，写用 `POST`/`PUT`/`PATCH`，删用 `DELETE`；同一路径接受多种方法时下表写明。所有 JSON 响应都有 `"ok"` 字段，出错还有 `"message"`（中文，直接可以显示给用户）。

### 认证与账号

| 路径 | 方法 | 说明 |
| --- | --- | --- |
| `/api/session` | GET | 当前身份：`{ok,user,role,setup}`，未登录 401 |
| `/api/login` | POST | `{"user","pass"}` → `Set-Cookie: sid`；错密码 401；**一个账号只保留一个会话**（`protocol/auth_core.c` 的 `auth_login()` 会先释放同账号的旧会话，新登录踢掉旧的，所以第二次登录后旧 cookie 立刻 401） |
| `/api/setup` | POST | 首次开机建管理员；已有账号时 403 |
| `/api/logout` | POST | 作废当前令牌 |
| `/api/users` | GET/POST/PUT/DELETE | 账号表（管理员）；`PUT ?name=` 带上限，`{"tokens":2000000,"cost":0.5}` 与 `{"tokens":"2000000","cost":"0.5"}` 都认，写错（`"abc"`）回 400 而不是把上限静默清零（0 = 不限） |

### 聊天、AI 与 agent

| 路径 | 方法 | 说明 |
| --- | --- | --- |
| `/api/chat` | GET/POST/DELETE | 聊天室消息；POST 走 SSE |
| `/api/chat/clear` | POST | 清空聊天室 |
| `/api/ai` | POST | 一问一答（SSE） |
| `/api/agent` | POST | agent 回合（SSE，工具调用、会话 id）。body 里 `fetchOnly` 为真时换成聊天形态：小工具集（`AgentTools::catalogFetchOnly()`）、聊天提示词、步数与时长按 `AI_CHAT_*` 走——**不是**跳到 `/api/ai/ping` |
| `/api/agent/state` | GET/POST | 当前回合状态、运行队列位置 |
| `/api/agent/approve` | POST | 3.4 待确认操作：`?s=<会话 id>&allow=1` 允许、`allow=0` 拒绝（也可以放在 body 里）。破坏性工具（`page_remove`、`log_clear`、`workspace_remove`、`workspace_rollback`、`ota_pull`、`app_unpublish`）执行前会停下来等这里的一句话；没在等的时候回 409（多半是已经回答过，或者那一轮已经结束）。等待期间答案流每 2 秒发一个 SSE 注释帧，免得中继把静默当死连接 |
| `/api/agent/reset` | POST | 中止当前回合 |
| `/api/agent/stop` | POST/PUT | 同 reset，但 `?s=<会话 id>` 只停那个客户端的那一轮（不带 `s` 全停）。回合在独立任务里跑，所以这条在它说话时也能被服务 |
| `/api/agent/pause` | POST/PUT | 暂停/继续：`{"paused":true}` 或 `?on=1` 开、`?on=0` 关，`?s=` 限定会话。回 `{ok,paused}` |
| `/api/sessions`、`/api/sessions/turns` | GET/DELETE | 会话与回合记录 |

### 技能

| 路径 | 方法 | 说明 |
| --- | --- | --- |
| `/api/skills` | GET/POST | 目录与开关：`{ok,skills:[{id,name,summary,enabled,edited,bytes,tools}],block?,matched?}`（带 `?q=` 时多出"这个问题会命中哪几条"）；`POST {"id","enabled":false}` 关一条，掩码存 LittleFS 的 `skills`。**正文在这里改不了**，见下一条 |
| `/api/skills/body` | GET/POST/PUT | 正文：`?id=` 读，回 `{ok,id,name,edited,bytes,max,body}`；`{"id","text"}` 改（上限 1800 字节，存 LittleFS 的 `skb<序号>`），`{"id","reset":true}` 恢复固件里那份。**下一条消息就按新正文走，不用重启**；未知 id 或空正文 400 |


### 工作区、应用与数据

| 路径 | 方法 | 说明 |
| --- | --- | --- |
| `/api/workspace` | GET/POST/PATCH/DELETE | 项目列表/新建/改名/删除（最多 4 个） |
| `/api/workspace/files` | GET | 项目内文件列表 |
| `/api/workspace/file` | GET/PUT/DELETE | 读、写、删文件。PUT 的 `mode=create` 拒绝覆盖，`mode=patch` 局部替换并返回 `hits` |
| `/api/workspace/snapshot` | POST | 存一个版本，返回版本 id |
| `/api/workspace/publish` | POST | 发布某个版本为线上（`?draft=1` 取草稿时用） |
| `/api/workspace/restore` | POST | 把工作区回滚到某个版本：只改索引，正文是按哈希存的、没动过；线上页不动，要它跟着变得再 publish 一次 |
| `/api/appdata` | GET/PUT/POST/PATCH/DELETE | 每应用键值数据：8 KB/键、32 KB/应用、24 键；带应用令牌。CORS `*`。`?rev=N` 是条件写（版本对不上回 409 并带上当前 `rev`）；`PATCH` 一次改多个键，正文是一层键值对象、`?del=a,b` 删键，整份请求验完才动 flash；正文上限 PATCH 20 KB、其余 9 KB，超了先回 413 |

### 知识库、同步、备份、云

| 路径 | 方法 | 说明 |
| --- | --- | --- |
| `/api/kb` | GET/POST/PUT/DELETE | 管理员索引当前账号的文档，`?q=` 检索返回 BM25 结果和原文片段，`?id=` 删除文档 |
| `/api/sync` | GET | 同步表现状；`?scan=1` 才重算哈希（慢，约 5 s/32 条） |
| `/api/sync/export` | GET | 导出同步包（`#BODIES` 之后是原始正文） |
| `/api/sync/import` | POST/PUT | 导入同步包；冲突存档 `<key>@conflict-<stamp>` |
| `/api/backup` | GET | 备份能力：覆盖哪些前缀、跳过哪些、待恢复字节数 |
| `/api/backup/export` | GET | 整机备份包（`iflytek-backup/1`），以 `application/octet-stream` 原样下载 |
| `/api/backup/upload` | PUT/POST/DELETE | 分块上传到 RAM（`?ofs=`），DELETE 放弃 |
| `/api/backup/apply` | POST/PUT | 应用/预演（`?dry=1` 只报数）；写盘时索引最后写 |
| `/api/cloud` | GET | 云客户端状态：`configured`、上次结果、计数器 |
| `/api/cloud/sync` | POST/PUT | 排一轮同步：立刻回 **202** `{"ok":true,"queued":true}`，跑在板子的 cloud 任务里（每 5 秒一拍）；已在跑/已排上回 **409** 带 `running`/`queued`。结果看 `GET /api/cloud` 的 `last`（`at/pushed/pulled/deleted/conflicts/why`）|
| `/api/cloud/auto` | POST/PUT | 定时同步：`{"minutes":N}`（0 = 关，上限 1440，超了 400） |
| `/api/cloud/backup` | POST/PUT | 把当前备份推到云端，回 `backupId` |
| `/api/cloud/backups` | GET | 云端有哪几份包（服务器原样的 JSON：`id`/`label`/`bytes`/`created`） |
| `/api/cloud/restore` | POST/PUT | `?id=N[&dry=1]`：把云端某一份取回来落地；先整包校验，任何一条不对整体拒绝（`dry=1` 只报数） |
| `/api/cloud/conflicts` | GET | 两边都改过、等人决定的那几条：`{ok,waiting,items:[{key,bytes,local,remote,version}]}` |
| `/api/cloud/resolve` | POST/PUT | `{"key":…,"pick":"local"|"remote"}` 解一条；`{"all":1,"pick":…}` 解掉此刻列出的每一条（键由板子现取清单算，回 `{ok,kept,resolved,failed,message}`） |

### 工作流与应用管理

| 路径 | 方法 | 说明 |
| --- | --- | --- |
| `/api/workflows` | GET/POST/PATCH/DELETE | 列表/创建（`trigger` 为 `manual`/`every`/`daily`）/启停/删除 |
| `/api/workflows/run` | POST | 立即运行一次，结果写成 `/p/wf-<名字>` |
| `/api/apps` | GET | 每个项目的文件数、字节、版本、发布状态、数据键、错误计数 |
| `/api/apps` | DELETE | 删掉一条应用记录：`?name=<应用>` 删指定那条（没有就 404），`?stale=1` 把所有"项目已经不存在"的记录一次删掉。回 `{"ok":true,"dropped":N}`。为什么要它：项目被删之后，一条 `errors > 0` 的记录会故意留着（那正是 `/apps` 该显示的），代价是它一直占着 `APMGR_MAX_APPS` 的一个槽 |
| `/api/apps/errors` | GET | 某个项目最近 8 条错误 |
| `/api/apps/error` | POST | 应用自报运行时错误（带应用令牌，沙箱页面用） |

### 系统

| 路径 | 方法 | 说明 |
| --- | --- | --- |
| `/api/status` | GET | 堆（free/min/block/psram）、存储、Wi-Fi、HTTP 计数、C5 链路。**需登录，没有匿名健康探针** |
| `/api/mode` | GET / POST | 运行模式：GET 回 `{ok,mode,cn,apIpC,origin}`；POST `{"mode":"hijack"\|"lan"}` 存盘后 1 s 重启，`{"wipe":true}` 擦 NVS + 格式化 LittleFS 后重启（管理员）。BOOT 键做的是同一件事 |
| `/api/monitor` | GET | 监视页数据（DNS/中继/STA） |
| `/api/audit` | GET | 认证审计尾巴（管理员） |
| `/api/log` | GET | 抓包事件（`?stream=http&n=200`），或 `{"stats":…,"events":[…]}` |
| `/api/events` | GET | 面板的事件流（SSE，认 `Last-Event-ID` 续传）。流比请求活得久，所以它不走缓冲式路由：socket 交给任务一直写到标签页关闭 |
| `/api/image` | POST | 上传一张图当附件：body 就是原始字节（`Content-Type` 记下来，JPEG/PNG 都行），1 B 到 320 KB（`IMAGE_MAX_BYTES`），超出 413、没收全 400；回 `{ok,id,bytes,type}`。板上只留最近一张，`/api/ai` 会把当前这张当附件带上 |
| `/api/clear`、`/api/wipe` | POST | 清日志 / 擦存储（管理员） |
| `/api/scan`、`/api/wifi`、`/api/wifi/forget`、`/api/ap` | GET/POST | Wi-Fi 扫描、STA 配置、忘记、AP 配置（管理员） |
| `/api/ai/verify-key` | POST | 管理员确认后验证当前 Command Code 密钥。仅限内置地址，发送一次可能计费的最小请求。详见 [通道说明](PROVIDERS.md)。 |
| `/api/ai/base`、`/api/ai/ping`、`/api/aikey` | POST | 上游地址（`{"provider","url"}`）、连通性探测（`{"provider"}`）、API key（`{"key"}`，上限 200 字节）。三个都是 **POST only**，GET 回 405（管理员） |
| `/api/ota`、`/api/ota/pull` | POST | 已停用（410），请使用 USB |
| `/api/c5/probe` | GET | `?mode=high|low|float|pulse|reset|climb|climb4|trace|pinmap|opwalk`：总线电平 + SDIO 建链 / 复位脉冲 / 逐级测速 / 引脚扫描（管理员）。链路已起时 409（`float`/`release`/`reset`/`climb`/`climb4` 例外——它们本来就要动链路） |
| `/api/net/routes` | GET / POST / PUT | 出口规则表：`{"host":"deepseek.com","egress":"c5"}` 增加或改写，`{"host":…,"clear":1}` 删一条；GET 看现状（`uplink.usable/addr` + 规则清单 + 每张 netif 的地址/默认标记）。域名后缀匹配，最多 8 条，存 flash 对象 `uroute`（管理员） |
| `/api/net/route` | GET | `?ip=1.1.1.1`：在 tcpip 线程里问 lwIP"这个目的地址会走哪个 netif"，回 `{"ok":true,"ip":…,"netif":"c5"|"st"|"lo"|null}`（管理员） |
| `/api/c5/fetch` | GET | `?url=http://<IPv4>[:port]/path&egress=c5|default|auto`：按指定的出口真的抓一次，回来头一行与耗时 —— 用来证明"这个请求确实从那条路出去了"。`c5` 走 C5 上的中继（`10.7.0.1:1080`），`auto` 按规则表选（管理员） |
| `/api/net/bench` | GET | 同一条路读到底：`url`、`egress=c5|default`、可选 `bytes`（默认 65536，上限 262144），回 `bytes`/`ms`/`kBps`（管理员） |
| `/api/c5/wifi` | GET | C5 眼里的世界：`sta`（阶段/SSID/RSSI/信道/频段）、`ip`、`remote`（C5 记的收发与链路错误）、`scan` 计数。缺哪个快照就在这次请求里补问一次 |
| `/api/c5/scan` | GET/POST | GET 读上一次扫描的快照（`count`/`at_ms`/`items`，最多 16 个 AP）；POST 让 C5 扫一次（链路非 READY 回 409） |
| `/api/c5/reconnect` | POST | 空 body：让 C5 用它自己 NVS 里存着的那一组凭据重新连（管理员）。换网络填错密码、或者某个测试故意弄断关联之后的恢复路径 —— 不需要任何人记得口令。链路非 READY 回 409，命令没发出去回 502 |
| `/api/c5/connect`、`/api/c5/disconnect` | POST | `{"ssid":"…","pass":"…"}` / 空 body：改 C5 的上行（管理员——改上行等于改网络层） |
| `/api/duel/join`、`/api/duel/state`、`/api/duel/blob` | POST | 街机厅联机（遗留演示） |

## 改动时的约定

1. **新路径先想清楚它属于哪道门**：会动的（写存储、改别人的东西、花额度）默认进 `adminOnlyPath()`，等有了真正的按账号隔离再放出来。
2. **页面 API 的形状**：`{"ok":true,…}` / `{"ok":false,"message":"中文原因"}`；原因要写"下一步该做什么"，不要只写"失败"。
3. **大正文不要过表单 String**（上限 512 B）：走 raw 读（`readRawInto`）或 `out.raw`，`/api/backup/upload`、`/api/workspace/file`、`/api/sync/import` 都是这么做的。
4. **响应头**：HTML 会自动带 `nosniff` 与 `X-Frame-Options: SAMEORIGIN`（`/a/`、`/p/` 故意不带后者，否则工作台预览被自己挡住）；`/api/appdata` 带 CORS，其余不带。
5. **改完跑 `tools/regress.py`**（87 项，覆盖门、权限、工作区/知识库/同步/工作流/备份/云的主链路）。它会真的写数据，用完自己删。
