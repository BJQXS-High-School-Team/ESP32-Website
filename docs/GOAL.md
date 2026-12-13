## 重要前提

本项目的目的是通过DNS劫持，给予被设备MDM策略阻止的设备访问外部互联网的机会，这是本项目的初衷。因此，请保留项目中DNS劫持的部分，尽可能将各种网页塞在www.iflytek.com这个已验证过可访问的域名下
目前项目请优先适配该设备https://github.com/xiaoblackmi/Blackmi-os/blob/main/tests/Blackmi_PAD_Lab_mwzt8gbr.json（由该项目的hardware lab导出的报告）

以下是正文

# ESP32-Website V2.0 — 双 SoC AI Application Platform

## 1. 项目背景

项目仓库：

https://github.com/BJQXS-High-School-Team/ESP32-Website

本项目已经具有较为完整的 ESP32-S3 Web 应用生态，包括：

- DNS 网络教学演示模块；
- 本地 Web 服务；
- AI 多模型对话；
- SSE 流式输出；
- 板载 Agent；
- Function Calling 工具系统；
- 网页生成与发布；
- 云端网页存储；
- 局域网聊天室；
- 内置网页游戏；
- 图片输入；
- OTA 固件更新；
- 网络配置与系统管理。

现计划从单 ESP32-S3 架构升级为 ESP32-S3 + ESP32-C5 双 SoC 架构，同时全面升级 AI、Agent、存储和 Web 应用能力。

本次开发属于现有项目的架构演进，不是从零创建一个与原项目无关的新项目。

核心目标是在尽可能保留原有功能和成熟代码的基础上，充分利用双独立射频、双 SoC、S3 双核 CPU、8MB PSRAM、浏览器计算能力及现有云端服务器。

## 2. 最高优先级开发原则

1. 禁止未经必要性论证进行全量重写。
2. 优先复用现有业务代码、网页资源、API 接口和已经验证的实现。
3. 对耦合严重的模块进行渐进式重构。
4. 保留原项目 Git 历史。
5. 每个开发阶段均应具有可编译、可测试、可回退的版本。
6. 不得为了实现新功能随意删除原有功能。
7. 不得将所有功能集中在少数巨型源文件中。
8. 优先使用官方驱动和成熟的轻量级组件。
9. 不得虚构 SDK API、硬件测试结果或性能数据。
10. 实际性能、稳定性、资源消耗优先于形式上的架构复杂度。
11. 允许多个子 Agent 并行开发独立模块，但必须事先统一接口和数据协议。
12. 所有主要功能必须具有真实实现，不得使用 Mock 数据冒充完成。
13. 重要技术问题应记录在项目文档中。
14. 除非遇到真实硬件限制、不可逆操作或重大功能取舍，否则自主推进开发。

## 3. 硬件配置

### ESP32-S3

- 模组：ESP32-S3-WROOM-1-N16R8。
- Flash：16MB。
- PSRAM：8MB。
- 双核 Xtensa LX7。
- 作为主要应用处理器。
- 使用自身原生 2.4GHz Wi-Fi。
- 负责本地 AP、Web 服务、Agent Runtime、数据管理和应用调度。

### ESP32-C5

- 模组：ESP32-C5-12E-H4。
- Flash：4MB。
- 无外部 PSRAM。
- 支持 2.4GHz / 5GHz Wi-Fi 6。
- 作为独立网络协处理器。
- 使用自身原生 Wi-Fi STA。
- 承担经过资源和性能验证适合卸载的网络任务。

### 硬件变化

新版本已移除 TFT 屏幕及触摸模块。

需要清理：

- Adafruit TFT 驱动依赖；
- 显示初始化；
- 触摸初始化；
- 屏幕渲染任务；
- 触摸校准逻辑；
- 背光控制；
- 不再使用的显示相关配置。

原有屏幕展示的信息，应尽可能迁移至 Web 系统监控界面。

不得因删除屏幕模块误删其他业务逻辑。

### SDIO 引脚映射

**下表是 2026-12-12 在成品 PCB 上实测出来的接线，不再是"设计稿"。** 原稿按 WT0132C5 的
焊盘排列写（S3 侧 11/12/10/9/13/14），实板走的是 DOIT ESPC5-12E-H4 排列：按原稿烧录时
`sdmmc_init_ocr` 在 400 kHz 到 20 MHz 六档全是 `ESP_ERR_TIMEOUT`，从机早就 `slave up` 了却
连 CMD5 都不应答；换成下表后 1-bit 与 4-bit @ 20 MHz 一次通过（`[c5] SDIO ready 20000 kHz
4-bit tx=39 rx=78 tx_drop=0 rx_drop=0 errors=0`）。

| 信号  | ESP32-S3 | ESP32-C5（硅片固定） |
| ----- | -------- | -------------------- |
| CLK   | GPIO12   | GPIO9                |
| CMD   | GPIO11   | GPIO10               |
| D0    | GPIO13   | GPIO8                |
| D1    | GPIO14   | GPIO7                |
| D2    | GPIO9    | GPIO14               |
| D3    | GPIO10   | GPIO13               |
| RESET | GPIO42   | EN                   |
| GND   | GND      | GND                  |

工作电平为 3.3V，使用 4-bit SDIO（`src/C5Link.cpp` 的阶梯从 20 MHz 4-bit 起步，四位数
据线在实板上已验证）。C5 控制台是芯片自带的 UART0（GPIO 12/11，115200），**与 S3 侧
的 SDIO 引脚号无关**——两边是两颗芯片各自的编号，别把 `GPIO12` 当成同一根线。

C5 EN 为低电平有效的硬件复位控制端。

## 4. 技术路线

### 4.1 S3 软件框架

优先保留现有 PlatformIO + Arduino 业务代码。

考虑到原项目已经存在 Arduino + ESP-IDF 混合编译环境，应优先评估现有混合框架及其升级路径。

允许：

- 升级 Arduino Core；
- 升级 ESP-IDF；
- 使用 Arduino as ESP-IDF Component；
- 在 Arduino 业务模块中调用 ESP-IDF 底层 API；
- 迁移确实存在性能瓶颈的模块。

不要求将所有 Arduino 代码重新编写为纯 ESP-IDF。

### 4.2 C5 软件框架

采用独立 ESP-IDF 固件。

选择经过验证支持实际 C5 芯片、SDIO Slave 和 Wi-Fi 功能的稳定版本。

不默认使用 master 开发分支，不通过强行修改依赖版本检查掩盖兼容性问题。

S3 和 C5 允许使用不同 SDK 版本。

### 4.3 双独立射频

S3 和 C5 分别使用自己的原生 Wi-Fi 驱动。

不使用会将 S3 全部 Wi-Fi 调用重定向至 C5 的架构。

双芯片的设计目标是减少本地服务与获准的上游网络通信之间的射频资源竞争，实现真正的硬件并行。

### 4.4 SDIO 通信框架

优先参考官方 SDMMC Host、SDIO Slave 和 ESP Serial Slave Link 组件。

提供：

- 协议版本协商；
- 设备握手；
- 心跳；
- 双向消息传递；
- 异步请求与响应；
- 请求 ID；
- 事件通知；
- DMA 数据传输；
- 流量控制；
- 缓冲区管理；
- 错误检测；
- 自动恢复；
- C5 硬件复位；
- 吞吐量与延迟统计。

应用层不得直接依赖底层 SDIO 寄存器操作。

## 5. 原项目功能兼容与保留

正式开发前，对现有全部源码进行审查，生成 LEGACY_INVENTORY.md。

至少记录：

- 每个模块的职责；
- 现有 API 接口；
- 模块之间的依赖关系；
- 当前编译配置；
- 硬件依赖；
- 当前已知问题；
- 可直接复用的代码；
- 需要适配的代码；
- 确实需要重构的代码。

重点保留现有：

- AiProvider；
- AiClient；
- AiServer；
- AgentLoop；
- AgentTools；
- AgentServer；
- AgentSession；
- SSE 相关实现；
- PortalPages；
- 网页生成和发布模块；
- 云端网页管理模块；
- 聊天室；
- 网页游戏；
- OTA；
- 用户配置；
- 网络教学演示模块。

以上模块名称以实际仓库为准，不得因为名称变化而创建重复实现。

### DNS 网络教学演示模块

保留原有 DNS 模块及相关历史代码，不进行无关删除或破坏。

应将其与 AI、Agent、Web 服务以及新系统管理框架解耦。

该模块仅作为经过授权的隔离测试网络教学功能维护：

- 默认不启用演示模式；
- 使用明确的测试环境和自有测试域名；
- 用户明确知情；
- 不冒充真实第三方服务；
- 不采集私人通信内容；
- 不将绕过 MCM、MDM 或其他设备管理策略作为开发目标。

正常 AI 应用和本地 Web 服务不依赖 DNS 教学演示模块才能运行。

## 6. 系统架构重构

建立模块化服务架构。

建议划分为：

- Hardware Abstraction Layer；
- Network Service；
- SDIO Transport；
- HTTP Server；
- Storage Service；
- Model Provider Service；
- AI Chat Runtime；
- Agent Runtime；
- Tool Registry；
- Skill Registry；
- Task Scheduler；
- Event Bus；
- Intelligent UI Engine；
- Artifact Runtime；
- Workspace Manager；
- User Service；
- Cloud Sync Service；
- System Monitor。

参考轻量级 Harness、依赖注入和插件化架构的设计思想。

不要求直接移植 Node.js、Cordis 或其他不适合 ESP32 的大型运行时。

所有模块应当具有清晰的生命周期和接口定义。

## 7. AI Chat 2.0

在原有 AI 对话功能基础上进行升级。

### 对话管理

实现：

- 多轮对话；
- 多会话；
- 会话持久化；
- 会话重命名；
- 会话归档；
- 会话删除；
- 历史消息搜索；
- 编辑历史消息；
- 重新生成；
- 对话分支；
- 对话自动标题；
- 对话导入导出；
- 跨设备历史同步。

### 消息类型

统一消息数据结构，支持：

- 普通文本；
- Markdown；
- LaTeX；
- Mermaid；
- 代码块；
- 图片；
- 文件附件；
- 工具调用；
- 工具执行结果；
- 模型提供的可展示推理摘要；
- Intelligent UI；
- Artifact；
- 系统通知；
- 错误信息。

### 流式通信

保留并改进现有 SSE 实现。

支持：

- 增量输出；
- 请求取消；
- 断线重连；
- 基于事件序号的恢复；
- 独立任务 ID；
- 客户端断开后的受控任务生命周期；
- 错误恢复；
- 背压；
- 多会话事件隔离。

### 前端渲染

Markdown、LaTeX、Mermaid、代码高亮、图片处理等尽可能由客户端浏览器完成。

禁止在每个流式增量到达时重新渲染整个会话。

实现高效的增量渲染。

### 模型功能

支持：

- 模型切换；
- 自定义系统提示词；
- 推理参数；
- 多模型对比；
- 图片与文件输入；
- Token 使用统计；
- 费用估算；
- 缓存命中统计；
- 首 Token 延迟；
- Token 输出速度。

## 8. Agent Harness 2.0

在现有 AgentLoop 基础上演进为轻量级 Agent Harness。

### 8.1 Session

支持：

- 多 Agent 实例；
- 独立会话；
- 独立任务状态；
- 独立工具权限；
- 独立上下文；
- 独立工作区；
- 会话持久化；
- 任务检查点；
- 会话恢复；
- 任务取消和暂停。

禁止继续依赖整个设备唯一的全局 Agent 会话。

### 8.2 Context Engine

实现：

- 上下文长度预算；
- 上下文自动压缩；
- 历史摘要；
- 工具结果去重；
- 大型结果的引用机制；
- Prompt Cache 友好的消息组织；
- 稳定系统提示词；
- 稳定工具定义；
- 工作区级记忆；
- 可选跨会话记忆。

不得默认无限追加完整工具结果。

上下文容量应同时考虑模型限制、PSRAM 使用量和 API 成本。

### 8.3 Agent 调度器

支持：

- 任务队列；
- 优先级；
- 最大并发数；
- 单用户配额；
- 动态内存准入；
- 任务超时；
- 最大步数；
- Token 预算；
- 费用预算；
- 自动错误恢复；
- 重试与退避；
- 检查点持久化。

所有任务应受到合理预算约束，不得默认无限消耗 API 额度。

### 8.4 子 Agent

实现轻量级 Subagent 机制。

子 Agent 应拥有独立上下文、任务目标及工具权限。

支持：

- 并行分析；
- 并行生成独立文件；
- 任务分解；
- 结果汇总；
- 依赖关系；
- 父任务取消传播。

子 Agent 不必对应独立的 FreeRTOS 线程。

实际模型并发度由资源调度器决定，而不是固定创建大量任务。

### 8.5 Agent 工作模式

支持：

- Ask：普通问答；
- Plan：制定计划；
- Agent：执行获准的工具；
- Build：创建网页应用；
- Study：学习辅助；
- Research：基于获准资料进行研究；
- 自定义 Agent。

每种模式可独立配置模型、系统提示词、Skills、工具权限和预算。

## 9. Intelligent UI Engine

Intelligent UI 是本项目的重要核心功能。

AI 和 Agent 不应仅能生成纯 Markdown 文本，还应能够在消息内部生成真正可交互的界面。

### 9.1 双模式生成

实现两种不同机制：

A. Declarative UI：

- 轻量级 JSON Schema；
- 标准化组件；
- 安全表达式；
- 响应式状态；
- 快速生成；
- 低 Token 消耗。

B. Artifact：

- HTML；
- CSS；
- JavaScript；
- 完整的交互应用；
- 浏览器沙箱。

普通小型交互优先使用 Declarative UI，复杂应用使用 Artifact。

### 9.2 基础组件

支持：

- Card；
- Row；
- Column；
- Grid；
- Tabs；
- Text；
- Title；
- Markdown；
- Table；
- Metric；
- Progress；
- Badge；
- Accordion；
- Timeline；
- CodeBlock。

### 9.3 交互组件

支持：

- Button；
- Slider；
- Input；
- Textarea；
- Select；
- Checkbox；
- RadioGroup；
- SegmentedControl；
- Form；
- DatePicker。

组件应具备独立状态、事件回调和数据绑定能力。

### 9.4 数据与科学可视化

支持：

- 折线图；
- 柱状图；
- 饼图；
- 散点图；
- SVG 图形；
- 数学函数曲线；
- 几何图形；
- 流程图；
- 思维导图；
- 数据仪表盘；
- 交互式计算器；
- 物理实验模拟；
- 知识卡片；
- 交互式测验。

### 9.5 运行机制

实现：

- UI Schema 版本管理；
- 组件注册表；
- Schema 校验；
- 受限表达式解析；
- 数据绑定；
- 状态更新；
- 事件分发；
- 条件渲染；
- 动态列表；
- 组件错误处理；
- 不支持组件的文本回退。

Intelligent UI 应作为消息内容的一部分持久化。

历史对话重新打开时，能够恢复组件和必要的交互状态。

### 9.6 Agent 与 UI 联动

允许 Agent 生成：

- 参数选择表单；
- 任务进度界面；
- 工具调用卡片；
- 配置编辑界面；
- 用户审批界面；
- 数据分析仪表盘；
- 文件预览；
- 工作区状态；
- 应用预览。

用户操作组件后，可向 Agent 返回结构化事件。

任何涉及文件修改、发布、费用消耗或敏感操作的事件，必须经过服务端权限和参数校验。

### 9.7 安全与资源要求

Declarative UI 不允许直接执行任意 JavaScript。

禁止使用 eval 或 Function 直接运行模型生成的表达式。

限制组件数量、嵌套深度、数据长度和计算复杂度。

所有渲染、交互和数学计算尽量在客户端浏览器完成。

## 10. AI Artifacts 与 App Studio

在现有 page_write、page_read、page_list 等能力基础上升级。

保留已有单页面应用兼容能力，同时提供完整的多文件项目工作区。

### 工作区功能

支持：

- 创建项目；
- 文件列表；
- 文件创建；
- 文件读取；
- 文件编辑；
- 局部 Patch；
- 文件删除；
- 文件重命名；
- 内容搜索；
- 目录管理；
- 项目快照；
- 项目回滚；
- 项目导入导出。

### 应用类型

支持：

- 单文件 HTML；
- 多文件 HTML/CSS/JS；
- SVG；
- Markdown；
- 交互式数据应用；
- 学习工具；
- 网页游戏；
- 数学计算工具。

### App Studio 前端

提供：

- 文件树；
- 代码编辑器；
- 实时预览；
- Agent 对话区域；
- 应用版本管理；
- 发布管理；
- 错误日志；
- 应用资源使用统计。

### 应用工具

建议在现有工具基础上扩展：

- workspace_create；
- workspace_list；
- file_list；
- file_read；
- file_write；
- file_patch；
- file_search；
- workspace_snapshot；
- workspace_rollback；
- app_preview；
- app_publish；
- app_unpublish。

同一功能不得同时存在多个互不兼容的实现。

### 应用隔离

生成的应用必须运行在受限环境。

禁止生成的应用直接访问：

- 系统管理接口；
- API Key；
- 其他用户的会话；
- 其他应用的私有数据；
- 未授权的网络资源；
- 固件更新接口。

提供独立、受配额控制的应用数据存储接口。

## 11. Model Provider Engine

将现有硬编码模型提供商升级为统一模型抽象。

支持：

- OpenAI Compatible API；
- DeepSeek；
- Command Code；
- 自定义 Base URL；
- 自定义 Model ID；
- 自定义请求参数；
- 安全存储 API Key；
- Provider 连通性测试；
- 模型列表管理；
- 模型能力声明；
- Tool Calling；
- 多模态；
- 流式输出；
- Usage 统计；
- 缓存使用量统计。

支持按用途选择不同模型：

- 普通问答；
- Agent；
- 代码生成；
- 上下文压缩；
- 摘要；
- 分类；
- 任务规划；
- 结果检查。

模型自动切换必须遵循用户配置及费用预算。

不得未经用户授权自动切换至昂贵的模型。

实现统一错误分类、请求超时、限流和指数退避机制。

## 12. Skills 与插件系统

参考现代 AI Harness 的 Skills 系统。

建议结构：

skills/
web-development/
SKILL.md
study-assistant/
SKILL.md
document-analysis/
SKILL.md
scientific-visualization/
SKILL.md

支持：

- Skills 在线创建；
- Skills 编辑；
- Skills 导入导出；
- Skills 启用禁用；
- Agent 专属 Skills；
- 工作区专属 Skills；
- 按任务加载必要 Skills。

插件系统应具备：

- 服务注册；
- 工具注册；
- 生命周期管理；
- 配置管理；
- 依赖声明；
- 权限声明；
- 参数 Schema；
- 事件订阅。

优先采用静态编译插件和运行时配置。

不要为了插件化引入不适合 MCU 的大型运行环境。

## 13. 持久化存储架构

采用 PSRAM、S3 Flash、浏览器 IndexedDB、云端服务器四级存储体系。

### 13.1 PSRAM

用于：

- 运行中的 AI 对话；
- Agent 上下文；
- 活动工作区；
- SSE 缓冲；
- 临时文件；
- 缓存；
- Intelligent UI 中间数据。

不得无限占用 PSRAM。

实现软预算和资源回收。

### 13.2 S3 Flash

利用 N16R8 的 16MB Flash。

保留双 OTA 分区，并新增合理大小的 LittleFS 文件系统。

初步参考容量预算：

- OTA App 0：约 4MiB；
- OTA App 1：约 4MiB；
- LittleFS：约 7MiB；
- 系统分区和预留：约 1MiB。

这只是容量规划，不是可以直接烧录的最终分区表。

根据实际固件大小、分区对齐要求、NVS、OTA 元数据及 coredump 需求生成正式分区表。

LittleFS 用于保存：

- 近期对话；
- 用户配置；
- Agent 检查点；
- 小型应用项目；
- Skills；
- 未同步的数据；
- 系统日志。

避免每个 Token 到达时写入 Flash。

采用批量写入、追加记录、原子更新及合理的检查点策略。

### 13.3 浏览器 IndexedDB

用于：

- 用户草稿；
- 本地会话缓存；
- UI 状态；
- 前端应用缓存；
- 离线编辑；
- 临时附件。

浏览器缓存不是唯一的持久化数据来源。

### 13.4 云端服务器

复用现有服务器：

esp32.zuoqirun.top

先审查现有服务端代码和 API。

不得未经分析直接覆盖现有网页存储、固件管理或 OTA 服务。

建议新增 SQLite 数据库及文件存储模块，用于：

- 用户账户；
- 对话；
- 消息；
- Agent 会话；
- Agent 任务；
- 工作区；
- 项目文件；
- 版本快照；
- 附件；
- Skills；
- 知识库；
- 使用量记录。

云端存储应当是可选功能。

支持：

- 本地优先；
- 经用户同意后同步；
- 离线数据队列；
- 增量同步；
- 数据版本；
- 冲突处理；
- 数据导出；
- 数据删除；
- 存储配额；
- 自动备份。

不要默认上传用户的全部会话和附件。

## 14. 知识库与文档助手

实现轻量级知识库。

支持：

- TXT；
- Markdown；
- JSON；
- PDF；
- DOCX；
- 图片。

优先在浏览器或获准的服务器环境完成大型文档解析、OCR 和复杂计算。

ESP32 主要负责：

- 文件索引；
- 元数据管理；
- 文档分块管理；
- 检索任务；
- 上下文组织；
- 引用管理。

优先采用 BM25、关键词搜索和轻量级全文索引。

向量检索、Embedding 和重排序作为可选扩展。

回答时应提供实际资料来源，不得虚构文档引用。

## 15. 浏览器端计算

充分利用客户端设备的算力。

尽可能将下列任务交给浏览器：

- Markdown 渲染；
- LaTeX 渲染；
- Mermaid 渲染；
- SVG；
- Canvas；
- 图表；
- 数学计算；
- 文档预处理；
- 图片压缩；
- 文件预览；
- Artifact 执行；
- 代码编辑。

使用 Web Worker 处理耗时前端任务，避免阻塞页面交互。

在硬件、浏览器环境和安全上下文支持的情况下，可选使用 WebAssembly。

不要盲目将所有计算放在 ESP32 或云端。

## 16. 用户、权限与配额

从单用户演示项目升级为具备多用户隔离能力的应用平台。

支持：

- 用户认证；
- 管理员；
- 普通用户；
- 独立会话；
- 独立工作区；
- 独立文件空间；
- 独立应用数据；
- Token 配额；
- 每日费用预算；
- 并发限制；
- 工具权限；
- 敏感操作审批；
- 用户操作审计；
- 会话注销。

API Key 必须留在受保护的服务端环境中，不得出现在前端资源、普通接口响应或日志中。

## 17. 内置 Web 应用

保留现有聊天室和网页游戏。

逐步增加：

- AI 对话；
- Agent 工作台；
- Intelligent UI；
- App Studio；
- 文件管理；
- Markdown 笔记；
- 在线代码编辑器；
- 数学工具；
- 函数绘图；
- 物理交互实验；
- 学习资料管理；
- 错题本；
- Flashcards；
- 课程表；
- 待办事项；
- 局域网 Wiki；
- 授权文件共享；
- 应用管理；
- 系统监控。

新增应用尽量复用 Intelligent UI、Artifact 和 Agent 工作区能力。

不要将每一个小型应用都作为独立大型 C++ 模块实现。

## 18. Web 前端重构

将现有分散页面逐渐整合为统一 Web 应用平台。

保留已有 URL 路径兼容性，避免无故破坏原有书签和接口。

实现：

- 统一导航；
- 应用桌面；
- 统一组件库；
- 模块化页面；
- SPA 路由；
- 深色模式；
- 浅色模式；
- 移动端适配；
- 平板适配；
- 桌面端适配；
- 通知中心；
- 任务中心；
- 设置中心；
- 用户中心。

前端资源尽量本地化，并使用：

- Tree Shaking；
- 按需加载；
- 静态资源预压缩；
- Gzip；
- ETag；
- 内容哈希；
- 版本化缓存。

不要将大型前端框架的开发环境直接部署到 ESP32。

使用构建工具在开发阶段完成前端打包。

根据实际资源大小决定是否采用 React、Vue、Preact 或轻量级原生实现。

## 19. 性能优化

性能优化必须有实测数据作为依据。

### S3

重点优化：

- 双核任务调度；
- HTTP 服务并发；
- Agent 任务调度；
- JSON 解析；
- PSRAM 分配；
- 固定内存池；
- 缓存管理；
- 静态文件发送；
- SSE 增量输出；
- DMA 缓冲；
- 内存拷贝次数；
- FreeRTOS 栈占用。

### C5

重点优化：

- 独立射频稳定性；
- SDIO 数据传输；
- 网络连接管理；
- 内部 SRAM 使用；
- DMA；
- 缓冲区；
- 重连；
- 网络任务调度。

由于 C5 无 PSRAM，不应默认承担全部 TLS、HTTP 和复杂业务处理任务。

通过基准测试决定合理的网络任务卸载比例。

### 通用要求

- 避免阻塞式主循环；
- 避免频繁创建和销毁任务；
- 避免大规模 String 重复拼接；
- 避免不必要的内存拷贝；
- 避免无限队列；
- 避免固定过高并发；
- 优先使用流式处理；
- 使用有界并发；
- 根据剩余内存动态准入；
- 充分利用硬件加速能力。

CPU 使用率高不等于性能优化成功。

应以实际任务完成时间、吞吐量、延迟、稳定性及资源余量作为判断标准。

## 20. 性能监控系统

新增统一系统监控页面。

提供：

- S3 Core 0 使用率；
- S3 Core 1 使用率；
- C5 CPU 使用率；
- S3 内部 SRAM；
- C5 内部 SRAM；
- PSRAM；
- 最大连续空闲内存；
- Flash 使用量；
- LittleFS 使用量；
- SDIO 频率；
- SDIO 吞吐量；
- SDIO 延迟；
- SDIO 错误计数；
- Wi-Fi RSSI；
- Wi-Fi 频段；
- HTTP 并发；
- TLS 连接数；
- Agent 活动任务；
- 队列长度；
- 模型响应时间；
- TTFT；
- Token/s；
- Token 使用量；
- 缓存命中率；
- 系统运行时间；
- 崩溃日志；
- 任务栈余量。

历史监控数据采用有界环形缓冲区。

不得因为系统监控功能消耗大量资源。

## 21. OTA 与系统维护

保留现有 OTA 功能及服务端固件管理能力。

实现：

- S3 独立 OTA；
- C5 独立固件更新；
- 固件版本识别；
- 双芯片协议兼容性检查；
- 固件完整性验证；
- 更新失败恢复；
- 回滚；
- 更新状态展示；
- 配置备份；
- 恢复出厂设置；
- 系统自检。

双芯片更新应考虑协议版本不匹配问题。

在确认两端存在兼容路径之前，不得自动执行可能导致设备无法通信的更新。

## 22. 测试与验收

建立自动化测试及实机测试体系。

至少包括：

### 功能回归

- 原有 AI 对话；
- SSE；
- Agent 工具调用；
- 网页发布；
- 云端网页管理；
- 聊天室；
- 网页游戏；
- OTA；
- 配置保存；
- 授权网络教学演示。

### 新功能测试

- 多用户会话隔离；
- 对话持久化；
- Agent 任务恢复；
- 并行工具调度；
- Intelligent UI 组件；
- Intelligent UI 状态恢复；
- Artifact 沙箱；
- 工作区文件编辑；
- 项目回滚；
- 云端同步；
- 配额限制；
- Provider 切换。

### 性能测试

- 单芯片和双芯片基准对照；
- SDIO 不同频率下的吞吐量；
- SDIO 延迟；
- 本地 Web 请求响应时间；
- AI 首 Token 延迟；
- 并发 AI 请求；
- 并发 Agent 任务；
- 长时间运行；
- 内存碎片；
- 内存泄漏；
- 断电恢复；
- 网络故障恢复；
- C5 重启恢复。

实测结果和理论估算必须明确区分。

不得虚构硬件测试结果。

## 23. 建议的仓库组织

在审查现有结构后，渐进式调整。

ESP32-Website/
firmware/
s3/
c5/
shared/
protocol/
schemas/
web/
src/
components/
intelligent-ui/
artifacts/
apps/
server/
api/
storage/
database/
skills/
tests/
tools/
docs/
GOAL.md
ARCHITECTURE.md
ROADMAP.md
LEGACY_INVENTORY.md
CHANGELOG.md
README.md

上述目录是目标结构，不要求开发开始时立即移动全部文件。

原有工程应继续能够正常构建，直至新结构经过验证。

## 24. 开发阶段

### Phase 0：代码审计与兼容性基线

- 完整阅读现有代码。
- 梳理模块依赖。
- 建立功能清单。
- 保存现有可构建版本。
- 建立基准测试。
- 制定迁移路线。
- 确认最终硬件连接。

### Phase 1：双 SoC 基础

- 移除 TFT。
- 建立 C5 独立工程。
- 完成 SDIO 通信。
- 验证独立射频。
- 建立网络抽象。
- 实现错误恢复。
- 进行性能基准测试。

### Phase 2：系统服务重构

- Storage Service；
- Task Scheduler；
- Event Bus；
- HTTP Server；
- System Monitor；
- 用户认证和权限。

### Phase 3：AI 与 Agent 升级

- Provider Engine；
- 多会话；
- 持久化；
- Agent Harness；
- 上下文管理；
- Skills；
- 任务检查点；
- 并发调度。

### Phase 4：Intelligent UI

- UI Schema；
- 组件渲染器；
- 表单；
- 状态系统；
- 图表；
- 数学组件；
- Agent UI 事件。

### Phase 5：Artifacts 与 App Studio

- 工作区；
- 文件管理；
- Patch；
- 代码编辑；
- 实时预览；
- 版本管理；
- 应用发布。

### Phase 6：云端与应用生态

- SQLite；
- 数据同步；
- 知识库；
- 工作流；
- 应用管理；
- 数据备份。

### Phase 7：全面优化

- 内存优化；
- 网络性能；
- 多任务并发；
- 长时间稳定性；
- 功能回归；
- 安全检查；
- 完整文档。

所有阶段应按依赖关系推进。

独立模块可以通过多个子 Agent 并行开发。

## 25. Git 与多 Agent 协作

保持现有 Git 历史。

建议建立以下开发分支或独立 worktree：

- refactor/system；
- hardware/dual-soc；
- feature/storage；
- feature/agent-harness；
- feature/intelligent-ui；
- feature/artifact-studio；
- feature/web-platform；
- feature/cloud-backend；
- test/performance。

为并行子 Agent 提前定义各模块的接口、Schema 和文件所有权。

避免多个子 Agent 同时无协调修改同一个核心文件。

每完成一个具有独立价值且通过验证的模块后，进行 Git 提交。

定期整合、解决冲突并运行回归测试。

不要直接覆盖稳定版本，不要强制推送破坏历史。

提交和推送应遵守仓库现有权限及用户授权。

## 26. 最终交付要求

最终交付：

- 可独立编译的 S3 固件；
- 可独立编译的 C5 固件；
- Web 前端；
- 云端后端；
- SDIO 协议文档；
- Intelligent UI Schema 文档；
- Agent 工具 API 文档；
- Provider 配置文档；
- Flash 分区表；
- 烧录说明；
- 升级说明；
- 系统架构文档；
- 功能迁移清单；
- 自动化测试；
- 性能测试报告；
- 用户使用说明；
- 已知问题与后续规划。

## 27. 最终产品目标

本项目不是简单的 ESP32 网页服务器，也不是将桌面级 AI Harness 生硬移植至 MCU。

最终应构建一个具备以下核心引擎的双 SoC AI 应用平台：

1. Dual-SoC Engine；
2. Agent Harness；
3. Intelligent UI Engine；
4. Artifact Runtime；
5. Storage Engine；
6. Model Provider Engine。

充分利用：

- ESP32-S3 的双核 CPU；
- ESP32-S3 的 8MB PSRAM；
- ESP32-S3 的 16MB Flash；
- ESP32-C5 的独立双频 Wi-Fi；
- 4-bit SDIO；
- 客户端浏览器计算能力；
- 现有云端服务器；
- 云端大模型能力。

在保留原项目有价值的功能与技术积累的基础上，实现更强的 AI 能力、更丰富的交互体验、更高的系统并发度和更稳定的硬件运行表现。

现在开始执行。

第一步必须完成原有项目的代码审计、功能基线和架构迁移计划，而不是直接删除并重写所有源文件。