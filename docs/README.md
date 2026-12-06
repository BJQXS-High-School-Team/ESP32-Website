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

## 截图

`docs/*.png` 是各页面的实拍（`chat-page.png`、`ai-page.png`、`agent-page*.png`、`config-page.png`、`web-proxy*.png`、`ota-page.png`、`ui-preview.png`），
用来对照"这个页面应该长什么样"。它们由 headless Chrome 截图脚本生成，不是设计稿。

## 写文档的约定

1. **数字要能复现**：写"实测"就要给出命令或输出（`ROADMAP.md` 里 `实测` 与 `计划` 是两种状态）。
2. **没做到的事写成 `❌`**，不要省略——下一轮的人靠这些行决定先做什么。
3. **改了行为就改对应文档**：路由变了改 `ROUTES.md`，内存结构变了改 `MEMORY-BUDGET.md`，接口变了改 `CLOUD-SYNC-PROTOCOL.md`。
