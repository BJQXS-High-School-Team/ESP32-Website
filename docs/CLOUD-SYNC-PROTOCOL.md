# 云同步协议 v1

板子和 `esp32.zuoqirun.top` 之间的契约。写这份文档的原因很实际：板子是 C，服务器是 Python，中间隔着 HTTP；两个实现只要对"谁该动、什么时候算冲突、删掉的东西怎么记"有一处理解不同，数据就会在没人看的时候丢。

所有端点都在 `/api/v1/` 下。**现有页面中转（`/api/pages`、`/api/search`、`/healthz`、`/p/<name>`）一个字节都没动**——它们是已经在服役的接口，新协议必须能加进去而不惊动它。

## 1. 对象是什么

一个**对象**就是一个字节串加一个名字。名字即种类，没有单独的 kind 字段：

| 板子上的名字 | 内容 | 谁写 |
| --- | --- | --- |
| `page.<名>` | 一个 HTML 页面 | 页面/应用 |
| `sess.<id>` | 一次会话的记录 | 聊天 |
| `wsp` `wsb` `wsm` | 工作区索引、文件体、元数据 | 应用工作台 |
| `wst<项目>` | 应用令牌 | 应用数据 |
| `wad<项目>-<键>` | 应用数据键 | 应用数据 |
| `kbi<账号>` `kbc<账号><文档><块>` | 知识库索引与分块正文 | 知识库 |
| `wfp<名>` `wfstate` | 工作流提示词与索引 | 工作流 |

名字规则与板子的 `protocol/storage_core.c` 一致：1..96 字节，可打印 ASCII（0x21..0x7e），禁止 `/`、`\`、空格、`*`，禁止以 `.` 或 `/` 开头，禁止出现 `..`。**两边用同一套规则不是为了整齐，是为了让"板子上存得下的东西"和"云上存得下的东西"是同一个集合**——否则备份会成功、恢复会静默少几条。

名字里带 `@conflict-` 的是冲突存档，不是正常对象（见 §5）。

## 2. 鉴权

- 人：`POST /api/v1/login {"name","password"}` → `{"token","account":{"name","role"}}`。密码由人输一次，服务端存 PBKDF2-SHA256（120,000 轮，随机盐）。
- 设备：`POST|GET /api/v1/devices` 生成一次性令牌，**返回时明文一次，之后只存 sha256**。之后所有请求带 `Authorization: Bearer <令牌>` 或 `X-Device-Token: <令牌>`。
- 板子只持有设备令牌，不持有账号密码。理由：板子可能被抱走、可能刷机、可能贴在网上问问题，而一台设备的令牌吊销不影响另一台。
- **页面中转的 `X-Board-Key` 在这里无效。** 那把 key 的用途是"读公开页面"，把它升格成能写能删全部同步对象的凭据，是权限事故，不是便利。

## 3. 同步状态（只读元数据）

```
GET /api/v1/sync
→ {"ok":true,"server":"esp32-cloud","now":…,"account":"…",
   "objects":[{"key":"page.home","version":3,"hash":"…","bytes":812,"mtime":…,"deleted":false}, …],
   "count":12,"truncated":false}
```

**这条端点永远不读正文。** 47 个对象读一遍正文要十几秒（板子侧实测过，见 `docs/PERF.md`），而决定"谁该动"只需要哈希和版本号。板子拿到清单后自己用 `sync_decide()` 算，不用把判断逻辑搬到服务器。

`deleted: true` 是墓碑：这个东西被删了，但"删了"这件事本身要同步。

**`truncated` 必须当错误处理。** 一页最多 400 条（服务器 `LIST_LIMIT`，板子 `CL_REMOTE_MAX` 与它对齐）。
装不下时服务器仍然回 200，但 `truncated:true` —— 那不是"云端只有这些"，而是"还有，我没给你"。
板子于是会认定缺失的那些对象在云端不存在，把自己那几份推上去、把别的设备的删掉。所以两边都拒绝：
服务器说实话，板子 `cl_parse_list()` 见到 `truncated:true` 直接整轮不做，理由是"云端一页装不下，先在服务器上清掉不用的对象"。
运维手段是 `tools/cloud_prune.py`（按板子的记录清单收拢云端）加 `main.py gc`。

## 4. 取 / 写 / 删

```
GET /api/v1/sync/object?key=<名>
→ 200 正文（application/octet-stream）
   X-Object-Version: 3
   X-Object-Hash: <sha256 前 16 位>
   X-Object-Mtime: 1700000000
   X-Object-Deleted: 0|1
→ 404 {"ok":false,"message":"没有这个对象"}
```

```
PUT /api/v1/sync/object?key=<名>&base=<版本>&mtime=<秒>&on_conflict=archive|reject
Content-Type: application/octet-stream
<正文>
→ 200 {"ok":true,"key":…,"version":4,"hash":…,"bytes":…,"unchanged":false}
→ 409 {"ok":false,"conflict":true,"message":"这个对象在云上已经被改过","remote":{…元数据…}}
→ 413 {"ok":false,"message":"一个对象最多 96 KB"}
→ 413 {"ok":false,"message":"云端空间用完了","quota":{…}}
→ 400 {"ok":false,"message":"key 不合法（…）"}
```

- `base` 是**这次写入所依据的版本号**，不是"我要它变成几号"。首次写入传 `base=0`。
- `base` 与云端当前版本不一致 = 冲突。默认 409，让调用方决定；`on_conflict=archive` 时把来件另存为 `<名>@conflict-<base36 时间戳>`，原名不动，回 200 并带 `"archived":"<存档名>"`。
- 内容与云端当前一致 → `unchanged:true`，**不烧版本号**。否则每隔几分钟同步一次会把手写的历史淹掉。
- `mtime` 只用于展示与给人看的时间线。**决策一律比 `version` 和 `hash`**：板子没拿到 SNTP 时报的是"开机第几秒"，拿它当顺序会把新旧倒过来（Phase 5.4 真踩过）。

```
DELETE /api/v1/sync/object?key=<名>&base=<版本>
→ 200 {"ok":true,"deleted":true,"version":5}
```

删除写墓碑（`deleted=1, hash="", bytes=0, version+1`），不真删行，也不回收 blob（`gc` 才回收，且只回收没人引用的）。理由：另一台设备下次同步时看到的是"它被删了"，而不是"它从来没存在过"——后者会把自己手里的旧副本当成新东西推回去。

## 5. 冲突：谁存档，存成什么名字

- 云端存档名使用 `<名>@conflict-<base36(服务器时间)>`，同秒不同内容追加序号。名称接近上限时只裁剪原名前缀，保留存档后缀。响应提供实际名称 `key` 和 `archived`。
- 板子存档名：`<名>@conflict-<base36(板子 mtime)>`。
- 形状一样、时间来源不同。文档写清楚，是为了让人在列表里一眼认出这是存档，而不是去追查为什么两个名字只差几位。

云端在同一 SQLite 写事务核对 `base` 和配额，再提交对象、版本和用量。替换已有对象按净增加字节计算，恢复墓碑则重新占用一个对象名额。

冲突永远不静默选边。板子手里的那份保持原名（在用户手上的设备就是这块板子），云上的旧副本改名归档；反过来也一样。**删掉别人的新改动是最坏的结果**，所以墓碑要让位于更晚的编辑：一边删、另一边改，改的那边赢。

## 6. 版本历史

```
GET /api/v1/versions?key=<名>
→ {"ok":true,"key":…,"versions":[{"version":3,"bytes":812,"hash":"…","created":…}, …]}   最新在前

GET /api/v1/versions/blob?key=<名>&version=<n>
→ 200 那一版正文（application/octet-stream）
```

每次 PUT 成功后写一条历史，只保留最近 8 条（`VERSIONS_KEEP`）。这是"手滑改了"唯一的退路，也是备份之外唯一能回看的东西。

## 7. 备份包

```
POST /api/v1/backups?label=<标签>       Content-Type: application/octet-stream
→ {"ok":true,"id":7,"bytes":10293,"sha256":"…","entries":47}

GET  /api/v1/backups                    → 列表（最新在前）
GET  /api/v1/backups/<id>               → 那一份原始字节（application/octet-stream）
DELETE /api/v1/backups/<id>
```

包的内容由板子决定：就是 `protocol/backup_core.c` 产出的 `iflytek-backup/1` 格式（`created`/`board`/`entries`/`bytes` 头 + 每条 `B|名字|字节数|哈希` + 正文）。**服务器不解包、不改包、不重新序列化**——它只负责存好和还回同一串字节。任何"帮你整理一下"的动作都会让板子那边的逐条校验变成一句空话。

服务器侧上限：单份 512 KB，每账号保留最近 8 份（`BACKUPS_KEEP`）。

## 8. 用量、导出、删号

```
GET /api/v1/quota   → {"objects":12,"bytes":10293,"objectsMax":2000,"bytesMax":67108864}
GET /api/v1/usage   → 按天按种类的计数
GET /api/v1/export  → application/gzip，一个 tar.gz（manifest.json + objects/<名> + backups/<id>.bin）
POST /api/v1/accounts  {"name","password"}   建号（管理员）
DELETE /api/v1/accounts {"name"}             删号，连带对象、版本、备份、设备、用量
```

`/api/v1/export` 用 tar 而不是 base64 塞进 JSON：正文本来就是字节，base64 会把 47 MB 变成 63 MB，而这个包是要被人下载到手里的。

## 9. 板子这一侧（6.8 已落地）

1. `protocol/sync_core.h` 的 `sync_record_t` 加了 `remote_version`，序列化行是第 10 个字段；旧索引只有 9 个字段时按 0 读、不拒绝（现场已有板子在跑）。云端版本号必须记在本地：下一次 `PUT`/`DELETE` 要拿它当 `base`，否则为问一个已经见过的号码再下载一次。
2. `src/CloudSync.cpp`：`GET /api/v1/sync` → `cl_plan()`（内部是唯一那张 `sync_decide()` 表）→ 逐个 `GET`/`PUT`/`DELETE`，把 `version` 记回记录里；云端有、本地表里没有的对象单独补一轮（那是别的设备写的）。
3. `/api/cloud`（状态，含 `running`/`queued` 与 `last`）、`/api/cloud/sync`（排一轮，202）、`/api/cloud/backup`（推当前备份包）、
   `/api/cloud/backups`（云端有哪几份）、`/api/cloud/restore?id=N[&dry=1]`（取回来落地）；五条都是管理员限定。
   恢复走的是和页面上传同一条通道：整包先进内存、`bk_parse` 校验通过才开始写 flash，任何一条不对就整体拒绝——
   "尽量恢复"不是恢复，是一半旧一半新。`apply()` 只写不删，所以恢复不会清掉备份之后新建的对象。
4. 失败都写进 `/api/log?stream=http`（`host=cloud`），并且**离线不是错误**：拿不到云就继续当本地设备用，下次再同步——`/api/cloud` 里 `last.ok=false` 只是陈述，不影响本地任何功能。
5. **哈希必须和云端同一个口径**：`src/SyncStore.cpp` 的 `hashOf()` 是 `sha256` 的 32 字节再走一遍 FNV-1a 折成 32 位，`protocol/cloudlink_core.c` 的 `cl_parse_list()` 把云端的 64 位十六进制摘要按同一规则折叠。算法不一致会让一次成功的同步被下一轮读成"两边都改过"，变成永久冲突。

冲突的界面已经有了（2026-12-08）：`GET /api/cloud/conflicts` 列出"两边都改过、谁也没覆盖"的键，
`POST|PUT /api/cloud/resolve` 逐条选「用本地」或「用云端」，带 `{"all":1}` 时按同一个选择一次解完
（一次最多 16 条，逐条失败不中断），`/cloud` 页「同步冲突」卡片就是它的入口。两条要点：
① 判定用的是**云端清单里的版本号**，不是上一轮同步时表里存的那个 —— 后者会让界面说"有冲突"
而点开是空的；② 冲突记录本身不区分账号（同步的单位是设备、凭据是 `X-Device-Token`），
多账号共用一块板子时这块是边界，不是缺陷清单上的下一项。

## 10. 不做什么（明确的边界）

- 不做多账号共享对象：每个账号一个命名空间，没有 ACL。
- 不做实时推送/长连接：板子只会轮询，长连接在断电和 NAT 面前不划算。这里说的是"服务器往里推"；
  一次同步内部的连续请求是**共享一条连接**的（2026-12-09 起，`protocol/http_core.c` 判能不能复用，
  `CLOUD_KEEPALIVE_S` 10 s 窗口），因为每条请求都重新握手在 `4.3 s` 一条响应量级的网络上很亏。
- 不做云端执行：模型回合、知识库检索都在板子上，服务器只存字节。
- 不做"服务端合并"：冲突一律交给人（存档 + 409），服务器不猜。
