# 文档索引

这个仓库的文档按"读它要回答什么问题"分类。先读 `README.md` 了解这是什么，再按下面的表找细节。

## 先读这四份

| 文档 | 回答什么 |
| --- | --- |
| [`README.md`](../README.md) | 这是什么、能截到什么、怎么编译烧录、板上有哪些页面 |
| [`ARCHITECTURE.md`](../ARCHITECTURE.md) | 双 SoC 怎么分工、SDIO 线协议、数据契约、任务与内存分布 |
| [`ROADMAP.md`](../ROADMAP.md) | 每个阶段做到哪一步：实测数字、哪些没做（`❌`）、下一步 |
| [`GOAL.md`](../GOAL.md) | 目标的原始表述与验收条件（阶段划分、§24 的 Phase 表） |

## 审计与预算（"为什么是这个选择"）

| 文档 | 回答什么 |
| --- | --- |
| [`SECURITY-AUDIT.md`](SECURITY-AUDIT.md) | 谁能攻击这块板子、每道门挡得住什么、哪些风险是**接受**的以及为什么（无 `Secure` cookie、`setInsecure()`、共享 key…） |
| [`MEMORY-BUDGET.md`](MEMORY-BUDGET.md) | 静态 RAM 花在哪、一次 HTTPS 握手要多少堆、哪些缓冲搬到了 PSRAM、还能搬什么 |
| [`STORAGE-AUDIT.md`](STORAGE-AUDIT.md) | 为什么不引入 SQLite：板上真实数据量、LittleFS 的能力边界、什么条件下结论会翻转 |
| [`CLOUD-AUDIT.md`](CLOUD-AUDIT.md) | 服务器上原来有什么（页面中继）、工具链与容量、七条会咬人的地方、部署后验证过的内容 |

## 契约与映射（"两边怎么对上"）

| 文档 | 回答什么 |
| --- | --- |
| [`CLOUD-SYNC-PROTOCOL.md`](CLOUD-SYNC-PROTOCOL.md) | 板子 ↔ 服务器唯一的接口约定：对象命名、两种密钥的寿命、`base` 版本冲突语义、墓碑、版本窗口、备份包不解包 |
| [`ROUTES.md`](ROUTES.md) | 每一个板载路径：做什么、属于哪道门（公开/登录/管理员/应用令牌/设备令牌）、失败时回什么、改路由时的约定 |
| [`LEGACY_INVENTORY.md`](../LEGACY_INVENTORY.md) | Phase 0 的旧代码盘点：哪些留、哪些删、为什么 |

## 固件与子系统

| 文档 | 回答什么 |
| --- | --- |
| [`../firmware/c5/README.md`](../firmware/c5/README.md) | C5 独立工程怎么编、SDIO 从机引脚（硅片固定）、烧录方式 |
| [`../cloud/README.md`](../cloud/README.md) | 云后端怎么装、怎么开账号与设备令牌、有哪些子命令、数据和备份放在哪 |

## 交付与参考（`GOAL.md` §26 要求的六份）

| 文档 | 回答什么 |
| --- | --- |
| [`SDIO-PROTOCOL.md`](SDIO-PROTOCOL.md) | S3 ↔ C5 的线协议：8 字节帧头与 CRC16、9 字节分片头与 8 槽重组、16 条消息全表、三张时钟表、数据面为什么是中继而不是转发 |
| [`UI-SCHEMA.md`](UI-SCHEMA.md) | Intelligent UI 的 schema：27 个组件、绑定与三个冒泡事件、32 KB / 128 节点 / 深度 6 这些上限从哪来、状态只在浏览器里 |
| [`AGENT-TOOLS.md`](AGENT-TOOLS.md) | Agent 工具参考：一回合怎么跑、31 个工具的参数与权限、哪些参数不做校验、安全边界按代码写在哪一行 |
| [`PROVIDERS.md`](PROVIDERS.md) | 上游通道怎么配：provider 表、四个配方、SSE 生命周期、token 记账（`usage_core` 之后 `tok_in` 是上游报的） |
| [`FLASH-AND-OTA.md`](FLASH-AND-OTA.md) | 烧录与升级：两份真分区表、写槽只在 `Update::end()`、回滚是关的、C5 烧完为什么要人去复位 |
| [`PERFORMANCE.md`](PERFORMANCE.md) | 性能实测报告：两条出口的吞吐与延迟、SDIO 链路与复位、内存水位、以及没量到的部分 |

## 验证与运维脚本（`tools/`）

这些不是单元测试，是"对着这块真板子问一遍"的脚本；每一个都自己造数据、自己收拾。

| 脚本 | 回答什么 |
| --- | --- |
| `regress.py` | 87 项功能回归：公共面、认证、工作区、应用数据、知识库、同步、工作流、备份、应用管理、七个页面 |
| `stability.py` / `stability_report.py` | 长跑采样（每 60 s 一行 CSV）与读成结论（时长、重启、free 斜率、最低水位） |
| `after_run_check.py` | 两串检查，一张表收尾。**板子串**（页面巡检 → `/a/` 沙箱 → C5 复位链 → 技能正文与 C5 告警 → 回归 → 云端恢复页 → 云端耗时）：`stability.csv` 三分钟内还在写就拒绝运行（会和 regress 抢 bob 会话），`--force` 才放行。**静态串**（`--static`，只读文件、不碰板子，约 7 s，8 步）：14 个页面的内联脚本 → 路由表对账 → 文档引用 → 三个"写了但没接上"的扫描器 → 管理员门与路由对账 → README 配置表与 `Config.h` 对账；长稳占着板子的那几个小时里随时能跑 |
| `board_features_check.py` | 只查"合成了但还没上板验过"的那两项：技能正文改/恢复与三种拒绝、C5 自己的告警行是否真到了 S3（`host` 是 `c5`）。OTA 工具、Agent 扣费、keep-alive 计时要 LLM 或云端一轮，故意留手工 |
| `cloudsync_check.py` | 云同步六个场景：推、改、拉、冲突、墓碑、备份 |
| `conflict_resolve_check.py` | 冲突清单与两种解决方向，外加四种拒绝路径 |
| `autosync_check.py` / `cloud_page_check.py` | 定时同步的开关语义（含重启后不丢）与 `/cloud` 页上的控件 |
| `backup_check.py` / `backup_page_check.py` | 备份导出 → 改文件 → 恢复 → 读回；以及 `/backup` 页的四个按钮 |
| `cloud_restore_check.py` / `cloud_restore_page_check.py` | 从云端取回备份（含预演与拒绝路径）；以及 `/backup` 页上的「从云端恢复」卡片 |
| `cloud_smoke.py` | 公网全链路 24 项（服务器侧，不需要板子） |
| `cloud_prune.py` | 云端对象收拢到板子真的在跟踪的那些键（默认只看，`--apply` 才动手） |
| `powerloss_check.py` | 断电实验：写到一半断电，读回来只能是完整旧值或完整新值 |
| `route_timing.py` / `mem_probe.py` / `security_probe.py` | 路由耗时、堆水位归因、登录耗时与响应头 |
| `c5_probe.py` / `c5_build.py` / `c5_flash.py` | C5 链路探测（`high/low/float/pulse/trace/climb/climb4/opwalk`）、编 C5 固件、烧 C5（**烧完自己把复位线交回并脉冲复位，等到 `c5link.ready` 才说成功**；`--check` 只做复位那一半） |
| `egress_check.py` | 出口选择真的生效吗：PC 上起一个记源地址的对端，比对"默认出口看到 `192.168.1.53`、C5 出口看到 `192.168.1.63`" |
| `throughput_check.py` | 两条出口各多快：大块吞吐（kB/s）与小请求延迟，并用对端日志核对源地址 |
| `pages_browser_check.py` | 真浏览器巡检：把 15 个页面放进 headless Chrome，逐页判"不是登录页、正文有字、没有 JS 异常/console error"，`/backup` 还会真点一次「刷新清单」。假 DOM 测试抓不到的错，它能抓到。`--mobile [WxH]` 换个 390×844 的触摸视口再跑一遍，另判"文档不横向滚动、`button/select/input/textarea` 不小于 24×24 CSS px、带 `<meta name=viewport>`"（纯文本行内链接按 WCAG 2.2 豁免，不算） | 会话探针等 6 次 × 2 s、列表探针在页面里等占位符消失、DOM 下限 15 个元素——板子忙不等于页面坏（2026-12-09 验收时 `PAGES OK (22 checks)`）。
| `cloud_timing.py` | 云端请求的板侧耗时：连打 N 次 `GET /api/cloud/backups`（可换 `--path`），逐条报毫秒数；烧板前后各跑一次，比「每条请求一次 TLS 握手」与「一条会话发完」差多少。输出里固定带一行与 **3,303 ms**（2026-12-08 老镜像的均值）的对比与「首次 / 其余均值」，加了 `--budget-ms 2800` 就是一道闸门：均值超了以 1 退出（`after_run_check.py` 用的就是这个数） |
| `app_sandbox_check.py` | `/a/<项目>/<页>` 是不是真在沙箱里：用一个活会话打开探针页，`self.origin` 必须是 `"null"`、`localStorage` 与 `document.cookie` 必须抛 `SecurityError`、`fetch('/api/status')` 必须被挡；页面自己的脚本仍要能跑。草稿（`?draft=1`）与发布后的公开地址各跑一遍，并验证发布是冻结的（发完再改文件，公开页不能变）。收尾把项目**和**它的 `/apps` 记录一起删掉（`DELETE /api/apps?name=`），再确认列表里不再出现它。36 项 | 收尾把 `DELETE /api/apps` 的 404 当成功（记录只在 RAM 里，重启过就没得删）。
| `page_js_check.py` | 不用板子、不用浏览器，先把每个页面内联脚本过一遍 `node --check`，并把 `getElementById('x')` 与 `id="x"` 对差集。`--all` 扫整个 `src/*Page.cpp`，**14 个页面全部能查**：三种写法（raw string、`out += "…"` 拼接、`kScript[]` 字面量块）各走一条抽取路径，字面量之间只有注释时不算"重建不了"（2026-12-09 把旧的 `check_page_js.py` 并进来了） |
| `docs_link_check.py` | 文档里的每一条 `path:line` 引用都还指得到东西吗：652 条全过（只读，秒级） |
| `dead_export_scan.py` | `protocol/*.h` 里导出了却没被任何固件代码调用的函数。12 月两次最值钱的发现都是这个形状（`noteAiCache()`、`ota_status`/`ota_pull`）：声明了、实现了、没人调。宿主测试单独计数——只在测试里出现的名字在固件里仍然是死的（只读，秒级） |
| `config_knob_scan.py` | `include/Config.h` 里没人读的宏。一个没人读的 `#define` 比缺一个更糟：README 的配置表会把它写成"改了有用"（2026-12-09 扫出 11 个，其中一个被写成"单步上限 60 s"，而代码里没有单步超时）（只读，秒级） |
| `dead_method_scan.py` | `include/*.h` 里声明了、定义了、`src/` 里没有调用点的类方法（回调与 Arduino 重写会有假阳性，逐条看一眼）。扫描前先把 raw string 剥掉，否则 `BuiltinGamesData.h` 里的 JS 会被当成方法声明（只读，秒级） |
| `admin_gate_scan.py` | 管理员门（`src/HttpPortal.cpp:261` 的 `adminOnlyPath()`，30 条相等 + 13 条前缀）与实际服务的 124 条路径对账：每条**能改东西**（分支里看得见 POST/PUT/DELETE）的路由，要么被门守住，要么在 `PUBLIC_WRITES`/`INLINE_ADMIN` 里写清理由；反向也查"守着但没有任何路由匹配"的死条目。道理解释见文件头（只读，0.1 s） |
| `config_doc_check.py` | `README.md` 配置表的第二列是纯整数/纯字符串时，与 `include/Config.h` 的 `#define` 比一遍；表里写了但 `Config.h` 里没有的宏也报（改名/删掉后的幽灵），同一个宏出现两次也报。中文说明的行不判（机器判不了）。只读，0.1 s |
| `routes_doc_check.py` | 固件真的在服务的每一条路径，`docs/ROUTES.md` 都写了吗；反过来，表里的每一行代码还认吗。两个方向都为空才打 `ROUTES DOC OK`，否则逐条列出（只读，秒级） |
| `page_route_check.py` | 页面脚本里每个 `/api/` 路径都真有路由在服务。只管「存在」不管方法：`fetch("/api/zz")` 这种点了才死的按钮，只有它能在提交前抓住。路径后面挂 `?query` 的会先切掉再比；用变量拼出来的路径列成 `built at runtime`、不猜。14 个页面、73 条路径，0.1 s（只读）。⚠ `src/PortalRoutes.cpp:3346` 的 `if (path.startsWith("/api/"))` 是登录门不是路由，已排除——不排除的话任何 `/api/x` 都被当成「已服务」（植入式自测第一条就是这么漏过去的） |

## 截图

`docs/*.png` 是各页面的实拍（`chat-page.png`、`ai-page.png`、`agent-page*.png`、`config-page.png`、`web-proxy*.png`、`ota-page.png`、`ui-preview.png`），
用来对照"这个页面应该长什么样"。它们由 headless Chrome 截图脚本生成，不是设计稿。

## 写文档的约定

1. **数字要能复现**：写"实测"就要给出命令或输出（`ROADMAP.md` 里 `实测` 与 `计划` 是两种状态）。
2. **没做到的事写成 `❌`**，不要省略——下一轮的人靠这些行决定先做什么。
3. **改了行为就改对应文档**：路由变了改 `ROUTES.md`，内存结构变了改 `MEMORY-BUDGET.md`，接口变了改 `CLOUD-SYNC-PROTOCOL.md`。
4. **引用要指得到**：写 `src/Ota.cpp:283` 这种仓库相对路径，别写裸文件名；写完跑 `python -X utf8 tools\docs_link_check.py`，它会把指不到文件和行号越界的地方列出来。仓库外的东西（Arduino 核心里的 `Updater.cpp` 之类）在正文里写清在哪，脚本认得这一个例外。
5. **路由表要跟代码对得上**：加了 `path == "/api/..."` 这种分支就补 `ROUTES.md` 一行，删了就删行；跑 `python -X utf8 tools\routes_doc_check.py`，它会同时报"在服务但没写"与"写了但没人服务"两个方向。路径里的尾斜杠与 `?query` 不算差别（`/chat/`、`/cloud/edit?name=` 都算同一条）。
6. **别写"配好了但没人读"的开关**：加一个 `#define` 就要有人读它，否则 README 的配置表会变成愿望清单。两个脚本是这个约定的检查器：`python -X utf8 tools\config_knob_scan.py`（宏有没有读点）与 `python -X utf8 tools\dead_export_scan.py`（`protocol/*.h` 的导出函数有没有调用点），两者发现问题都以 1 退出。
7. **别给被 gitignore 的文件标行号**：`sdkconfig.esp32-s3-napt`、`firmware/c5/sdkconfig`、`.pio/` 下的东西都会在 `git clean -xfd` 之后消失，新克隆的人顺着行号什么也找不到。要引就引受版本控制的那份（`sdkconfig.defaults`、`partitions_ota.csv`），或者把全文写进正文并说明"这是构建产物，想要就自己生成"。`docs_link_check.py` 现在会做三次检查：文件在不在、行号有没有越界、**这份文件是不是被 git 忽略**（`.pio/` 下的 SDK 源码算例外，正文里写明位置即可）。
8. **页面里写的路径也要真有路由**：页面脚本里 `fetch("/api/...")` 的每个路径，先确认 `src/*.cpp` 里有分支在服务它——写错的后果是"按钮点了没反应"，只有浏览器里点一下才发现。`python -X utf8 tools\page_route_check.py` 一秒钟验完（`tools/page_js_check.py` 查的是另一半：取用的 id 存不存在）。
