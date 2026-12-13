# Intelligent UI

`/ai` 与 `/agent` 共用两套上游声明。固件内置按需加载的脚本，来源和重建方法见 [vendor/intelligent-ui](../vendor/intelligent-ui/README.md)。

## OpenUI Lang

整个回答可以直接是程序。与 Markdown 混排时用 `openui` 围栏。每行一个赋值，组件按位置传参，`root` 是入口，`$变量` 可双向绑定。智能体可用 `ui_render({})` 查参数表。

```openui
root = Col([Title("电平示意"),Slider($y,20,80,1,"位置"),diagram])
$y = 40
diagram = Svg([Line(40,$y,240,$y,"#10a452",4),SvgText("D+",140,$y-8,12,"ink","middle")],"0 0 280 100","电平线")
```

工作区的「电平对比」示例用 Grid 和两幅 Svg 组合。浏览器保存面板声明和 OpenUI 状态。发送给助手的动作需要在外层页面点击确认。

## CopilotKit Open Generative UI

可用 `open-generative-ui` 围栏放入上游 activity 的 content 对象，或直接返回完整的 activity。html 和 jsExpressions 为字符串数组，css 和 jsFunctions 为字符串。脚本在回答结束后于独立沙箱中执行，外部依赖被禁用。工作区保存声明，重新打开时会重建脚本状态。

```open-generative-ui
{"html":["<button>计数 0</button>"],"css":"button{padding:10px}","jsFunctions":"let count=0","jsExpressions":["document.querySelector('button').onclick=e=>e.target.textContent='计数 '+(++count)"]}
```

地图和标记组件未打包。联网图片、图片搜索和视频取决于浏览器网络和第三方站点限制。面板声明上限为 32768 个 JavaScript 字符单元。

---

## 旧版 UI Schema v1（仅用于历史面板兼容）

以下章节描述旧版协议和旧工具行为。新回答请采用上面的上游声明。

这是一份**写 schema 和审 schema 的人**用的参考手册：一个「界面文档」长什么样、每一层有什么限制、哪个组件叫什么名字、哪些 prop 会被真的读、状态怎么绑、事件怎么回到 agent、出错时板子和浏览器各做什么。文中每个数字、组件名和路由都从当前代码读出并标了位置；标「未确认」的地方是代码里没有答案、或者需要上板才能定论。

它**不是**使用说明（怎么跟 agent 说话见 [`README.md`](../README.md)），**不是**设计稿（[`ARCHITECTURE.md`](../ARCHITECTURE.md):150-158 那一节写的是一个从未落地的旧版本，见 §7），也**不是**渲染器的实现文档——渲染器在浏览器里跑，板子自己从不画像素（[`CHANGELOG.md`](../CHANGELOG.md):1413）。

一句话定位：schema 是**板子只校验、浏览器才渲染**的 JSON 文档；板子负责「这份文档值不值得寄出去」，浏览器负责「它长什么样」。

## 一、schema 从哪来，到哪去

当前的 schema 只有两条到达浏览器的通路，**没有 `/ui` 页面，也没有 `/api/ui/*` 路由**（全仓搜索 `api/ui` 零命中；`ui_core` 也没有被任何页面路由引用，唯一的对外接口是 `ui_render` 工具与 `/ui.js`）：

| 通路 | 谁发起 | schema 怎么传 | 结果 |
| --- | --- | --- | --- |
| `ui_render` 工具 | 模型在一次工具调用中 | 作为工具参数 `document`（嵌套 JSON 对象，不是转义字符串） | 只回一份校验报告，不渲染 |
| ` ```ui ` 围栏代码块 | 模型在回答正文里 | 直接写在回答文本中 | `/ai` 或 `/agent` 页面前端把围栏内容交给 `window.UIRender` |

`ui_render` 的设计意图写在工具描述里（[`src/AgentTools.cpp`](../src/AgentTools.cpp):85-90）：先校验、成功后把**同一份**文档放进回答的 ` ```ui ` 围栏、失败就改用返回的 Markdown 作答而不要重试同一份文档。它不渲染，也不保存。

渲染器是一段编译进 flash 的 JavaScript（[`src/UiRuntime.cpp`](../src/UiRuntime.cpp)，正文是 `kScript[] = R"JS(...)JS"`，:21-1256），由 [`src/PortalRoutes.cpp`](../src/PortalRoutes.cpp):896 起在 `/ui.js` 上以 `application/javascript; charset=utf-8` 发出，直接指向 flash 数组、不占堆。该路由属于「公开 / 登录」门（[`docs/ROUTES.md`](ROUTES.md):39）。

## 二、一个 schema 是什么

### 2.1 顶层形状

```json
{"v":1, "title":"…", "root": { "t":"…", "id":"…", "props":{}, "children":[], "when":"…" }}
```

- 顶层只认三个键：`v`、`title`、`root`；多一个就整份拒绝（[`protocol/ui_core.c`](../protocol/ui_core.c):859）。
- 节点字段为 `t`、`id`、`props`、`children`、`when`。可分别用 `type`、`p`、`c` 代替 `t`、`props`、`children`。同一字段只写一种形式。
- `v` 不是「版本号 ≥ 1」，而是**恰好一个字符 `1`**（protocol/ui_core.c:841-845）。`1.0`、`"1"`、`2` 都拒，报 `version`。
- `root` 必须是对象，层级从 **1** 开始计（protocol/ui_core.c:856 的 `validate_node(&c, &v, 1)`）。
- `t` 必填（protocol/ui_core.c:707 的「组件缺少 t」）；`id`、`props`、`children`、`when` 都可省略。

头文件把这条原则写死了（[`protocol/ui_core.h`](../protocol/ui_core.h):29-31）：「Anything else at any level is a rejection, not a silent ignore」——**没有宽松模式**，拼错的键不会被忽略。

### 2.2 上限

| 宏 | 值 | 约束什么 | 错误名 | 出处 |
| --- | --- | --- | --- | --- |
| `UI_DOC_MAX_BYTES` | 32768（32 KB） | 整份文档字节数，**先于任何语法检查** | `size` | protocol/ui_core.h:51 / protocol/ui_core.c:795-799 |
| `UI_MAX_NODES` | 128 | 带 `t` 的对象个数 | `nodes` | protocol/ui_core.h:49 / protocol/ui_core.c:701 |
| `UI_MAX_DEPTH` | 6 | 从 root 起算的层级 | `depth` | protocol/ui_core.h:50 / protocol/ui_core.c:700 |
| `UI_STRING_MAX` | 512 | 单个字符串字节数 | `string` | protocol/ui_core.h:52 |
| `UI_SERIES_MAX` | 8192 | **仅** `series` / `labels` 两个 prop | `string` | protocol/ui_core.h:57 / protocol/ui_core.c:590 |
| `UI_PROPS_MAX` | 16 | 一个节点的 props 键数 | `prop` | protocol/ui_core.h:58 |
| `UI_CHILDREN_MAX` | 32 | 一个节点的直接子节点数 | `children` | protocol/ui_core.h:59 / protocol/ui_core.c:682-697 |
| `UI_ARRAY_MAX` | 16 | 一个字符串数组 prop 的项数 | `prop` | protocol/ui_core.h:60 / protocol/ui_core.c:641 |
| `UI_ID_MAX` | 24 | `id` 长度 | `id` | protocol/ui_core.h:61 |
| `UI_PROP_NAME_MAX` | 24 | props 键名、`bind` 状态名长度 | `prop` | protocol/ui_core.h:62 |
| `UI_EXPR_MAX` | 96 | `when` 表达式字节数 | `expr` | protocol/ui_core.h:63 |

（`UI_WHY_MAX` 96 是错误原因缓冲区，protocol/ui_core.h:65，不属于 schema。）

`series` 单独放宽的理由写在 protocol/ui_core.h:54-56：一条曲线整串装在一个 prop 里，512 字节只够四个数。浏览器端有同一组数字（`CAP_NODES=128, CAP_DEPTH=6`，[`src/UiRuntime.cpp`](../src/UiRuntime.cpp):23；`caps()` 回报 `{nodes:128, depth:6, expr:96, points:2000}`，:1254）。

`id` 的形状是 `[a-z][a-z0-9_-]{0,23}`（protocol/ui_core.c:309-317）；**props 键名不允许短横线和大写**，只允许 `[a-z][a-z0-9_]{0,23}`（protocol/ui_core.c:319-326）。

### 2.3 prop 值的类型

`validate_prop_value()`（protocol/ui_core.c:572-654）只接受五种：

| 写法 | 限制 |
| --- | --- |
| 字符串 | ≤ 512 字节（`series`/`labels` ≤ 8192） |
| 数字 | 严格 JSON 数字（protocol/ui_core.c:218-243） |
| `true` / `false` / `null` | 原样通过 |
| 字符串数组 | ≤ 16 项、每项 ≤ 512 字节，**只能是字符串** |
| `{"bind":"名字"}` | **恰好一个键**，值是小写字母开头的 `[a-z0-9_]*`（protocol/ui_core.c:602-628） |

对象只认 `{"bind":…}` 这一种形状，第二个键就报「bind 对象只能有一个键」（protocol/ui_core.c:626）。嵌套对象、布尔数组、数字数组都不支持。

## 三、组件表

### 数值计算和函数图

在 `/ai` 和 `/agent` 点「工作区 → 面板」，可以直接打开科学计算器和函数绘图。以下文档可以在回答中用 `ui` 围栏展示。

```json
{
  "v": 1,
  "title": "正弦波",
  "root": {"t": "column", "c": [
    {"t": "slider", "p": {"label": "振幅", "bind": "a", "min": 0, "max": 3, "step": 0.1, "value": 1}},
    {"t": "metric", "p": {"label": "峰峰值", "calc": "2*state.a"}},
    {"t": "chart", "p": {"fn": "state.a*sin(x);cos(x)", "xmin": -6.28, "xmax": 6.28, "labels": "信号,参考"}}
  ]}
}
```

`metric`、`progress`、`gauge` 支持 `calc`。`chart.fn` 可引用自变量 `x`。算式只读取显式的 `state.变量`，支持常数 `pi` 和 `e`，运算符 `+ - * / ^`、括号以及 `sin cos tan sqrt abs log exp round floor ceil`。角度使用弧度，`log` 为自然对数。每条算式最多 192 字符、64 个操作数或子表达式、16 层嵌套。浏览器解析并计算，板端只检查声明结构。函数图每条曲线均匀采样 121 点，间断点或变化过快的区间可能失真。

| chart 属性 | 示例 | 行为 |
|---|---|---|
| `fn` | `sin(x);cos(x)` | 多函数图，默认 x 范围为 -5 至 5 |
| `type: multi` | `series: "1,2,3;2,4,6"` | 最多 6 条曲线，每组最多 256 点 |
| `type: scatter` | `series: "0:3,1:5,4:2"` | 显式坐标散点。单列旧数据继续使用实时画布 |
| `type: pie` | `series: "2,3,5"` | 最多 32 个非负值，总数须大于零 |

`labels` 用英文逗号分隔。曲线和散点支持触摸、指针或方向键查看数值。饼图支持聚焦或轻触扇区。新图表根据绑定值重新绘制，旧画布的 `push` 接口保持独立。

### 工作区与会话

- **面板**支持独立预览、铺满浏览器视口、保存、重开和删除。最多保存 16 个。操作按钮仍会将消息交给当前会话。
- **计划**按会话保存最多 12 步，每步最多 96 字符。模型用 `plan` 围栏逐行返回 `- [ ] 准备材料` 或 `- [x] 选定主题`，点击「加入计划」后才合并。可手动添加、移除和勾选。
- **记忆**由用户主动填写，最多 600 字符。面板、记忆和计划使用当前站点的浏览器本地存储，按登录名区分。数据不会自动同步到另一台设备，同一浏览器的本地存储不适合保管秘密。
- **项目**仅向管理员显示。先在 `/studio` 创建项目并保存根目录 `AGENTS.md`（最多 1200 字符），项目技能可放在 `SKILL.md` 或 `skills/<名称>/SKILL.md`（每份最多 1800 字符）。选项目后自动读取规则和列出技能，每次可选择一份技能。核对预览后点「应用到本页」。读取的是当时的文本，编辑后重新应用，刷新或切换已有会话时解除关联。
- 已保存的记忆、当前计划和已应用的项目资料随提问发给模型，作为用户级参考资料，合计最多 16 KiB。会话转录只写原始问题及回答。Agent 的断点恢复沿用之前的上下文。历史回放在约 6000 字节正文预算内给旧轮次预留摘录空间，再优先给最近轮次补足。截短时保留首尾并标注省略，原始会话文件不变。

### 紧凑声明与本地联动

以下面板可以直接放进回答的 `ui` 围栏。修改章节数时，环形仪表跟着更新。打开提示开关后才显示提示。

```json
{
  "v": 1,
  "title": "学习计划",
  "root": {"t": "column", "c": [
    {"t": "stepper", "p": {"label": "章节", "bind": "n", "value": 3, "max": 10}},
    {"t": "gauge", "p": {"label": "已完成", "bind": "n", "max": 10, "unit": "章"}},
    {"t": "divider", "p": {"text": "提示设置"}},
    {"t": "switch", "p": {"label": "显示提示", "bind": "hint", "value": false}},
    {"t": "callout", "when": "state.hint == true", "p": {"tone": "ok", "text": "记得复习上一章。"}}
  ]}
}
```

`p.bind` 把组件的 `value` 绑定到同名状态，沿用 `{"value":{"bind":"n"}}` 的读写机制。需要初值时，在一个控件上写 `value`，已保存的状态优先。滑块拖动时显示数值，松手再更新面板。`switch` 写入布尔值，`stepper` 支持 `min/max/step/unit`，`gauge` 按 `min/max` 绘制进度，`callout` 支持 `ok/warn/bad`，`divider` 可附带 `text`。这些变化都在浏览器本地完成。



服务端枚举 32 个组件（protocol/ui_core.h:71-100，名字表 protocol/ui_core.c:18-33，折叠规则见 protocol/ui_core.c:8-11），浏览器端同样 32 个（[`src/UiRuntime.cpp`](../src/UiRuntime.cpp):73-76 的 `KINDS`）。**名字匹配忽略 `-`/`_` 并折叠大小写**（protocol/ui_core.c:41-54 的 `name_eq()`；前端对应 src/UiRuntime.cpp:78 的 `key()`），所以 `RadioGroup`、`radio-group`、`radiogroup` 是同一个组件。

下面每张表都核对过 parser 与 renderer 两侧。props 一栏是渲染器**实际读取**的键；没列出的键不会被拒绝、也不会生效（见 §4.3）。

### 3.1 容器（CONTAINER）

| `t` | 接受的 props | 渲染成什么 | 行为 / 事件 |
| --- | --- | --- | --- |
| `card` | `title` | `div.uir-card`，`title` 变成一条 `div.uir-cap`（src/UiRuntime.cpp:560-565） | 无 |
| `column`（也接受 `col` / `cols` / `stack`） | — | `div.uir-col`（:566-570） | 无 |
| `row` | — | `div.uir-row`，每个子节点包一层 `div.uir-cell`（:571-579） | 无 |
| `grid` | `cols` | `div.uir-grid`，`grid-template-columns: repeat(n,minmax(0,1fr))`，`cols` 夹到 1–6、默认 2（:580-586） | 无 |
| `tabs` | `tabs`（字符串数组） | 标签条 `div.uir-tabs` + 每个子节点一个 pane（:587-608） | 点标签发 `uir-change` `{id, tab:i}`；标签名缺省为「选项 N」；无子节点时显示「（tabs 没有内容）」 |
| `accordion` | — | `div` 包一组 `<details class="uir-details">`（:609-629） | 折叠标题取子节点 `title` 组件的文字，否则「第 N 项」；第一个默认展开，`title` 子节点不再重复正文 |
| `timeline` | — | `ul.uir-timeline`，每子节点一个 `li`（:630-642） | 时间戳取**子节点**的 `time` prop，渲染成 `<time>` |
| `form` | `submit` | `div.uir-col`；`submit` 为真值才追加提交按钮（:643-652） | 点按钮发 `uir-submit` `{id}`；`submit:true` 文案是「提交」，否则是 `submit` 的值 |

### 3.2 文本（TEXT）

| `t` | 接受的 props | 渲染成什么 |
| --- | --- | --- |
| `text` | `text` | `div.uir-text`（:1108） |
| `title` | `text` | `div.uir-title`（:1107），同时被 accordion 当作折叠标题 |
| `markdown` | `text` | `div.uir-md`，只认段落、`<ul>`/`<ol>`、`**粗体**`、`` `代码` ``（:1109，`md()` 在 :147-179） |
| `codeblock` | `code` 或 `text`（二选一）、`lang` | `pre.uir-pre > code`，`lang` 变成 `language-<名字>` 类名（:1110-1114） |
| `math` | `expr` 或 `text` 或 `value` | 见 §5.3（:1077-1086） |

### 3.3 数据（DATA）

| `t` | 接受的 props | 渲染成什么 |
| --- | --- | --- |
| `table` | `columns`、`rows` | `table.uir-table`；`columns` 是字符串数组或 `[{title}]` → `<thead>`，`rows` 是行数组、单元可以是字符串或 `{value}`（:384-410）；两者都缺时显示「（表格缺少 columns / rows）」 |
| `metric` | `label`、`value`、`unit`、`delta` | `div.uir-metric`：标签 + 大号 `<b>` 数值 + 单位；`delta` 渲染成「较上次 …」（:352-361） |
| `progress` | `label`、`value`、`max`、`text` | `div.uir-metric` + `div.uir-bar`；`max` 默认 100、百分比夹在 0–100（:363-375） |
| `badge` | `text` 或 `label`、`tone`（或 `kind`） | `span.uir-badge`，`tone` 变成类名（:377-382）；样式表定义了 `ok`/`warn`/`bad`（:24-71） |
| `chart` | `type`、`series`、`window`、`height`、`width`、`min`、`max`、`label` | Canvas，见 §5.2（:672-930） |

### 3.4 输入（INPUT）

| `t` | 接受的 props | 渲染成什么 | 发出的事件 |
| --- | --- | --- | --- |
| `input` | `label`、`placeholder`、`value` | `div.uir-field` + `input[type=text]`（:420-437） | `uir-change` `{id, value}` |
| `textarea` | `label`、`placeholder`、`value`、`rows` | 同上，`textarea`，`rows` 默认 3（:424-426） | `uir-change` |
| `select` | `label`、`options`（或 `items`）、`value` | `select.uir-in`；选项可以是字符串或 `{value,label}`（:461-473，`:412-418`） | `uir-change` |
| `checkbox` | `label` 或 `text`、`value` | `input[type=checkbox]`；`value` 为 `true` 或 `"true"` 时勾选（:474-487） | `uir-change` `{value: 布尔}` |
| `radiogroup` | `label`、`options`（或 `items`）、`value` | 一组 `input[type=radio]`；`value` 不匹配时选第一个（:488-504） | `uir-change` |
| `segmented` | `options`（或 `items`）、`value` | `div.uir-seg` 按钮组，`aria-pressed` 表示选中（:505-522） | `uir-change` |
| `slider` | `label`、`min`、`max`、`step`、`value`、`unit` | `input[type=range]`；`min`/`max`/`step` 默认 0/100/1（:446-460） | `uir-change` `{value: 数字}` |
| `datepicker` | `label`、`value` | `div.uir-field` + `input[type=date]`（:523-533） | `uir-change` |
| `button` | `text` 或 `label`、`value`、`action` | `button.uir-btn`（:440-445） | `uir-action` `{id, value, action}` |

**没有任何组件会自己往板子发请求。** 输入类组件在派发事件之前先写状态（`writeBind`），所以「控件动了」和「状态变了」是同一件事（[`CHANGELOG.md`](../CHANGELOG.md):1339）。

## 四、状态模型

### 4.1 状态存在哪里

状态是浏览器里的一个普通对象，**不在板子上**。`window.UIRender.mount(doc, host, state)` 收第三参数当初始状态（src/UiRuntime.cpp:1174），页面的 `mountUi()` 从 `localStorage` 读回来交给它。

两个聊天页用的键是 `uir:<会话 id>:<文档 hash>`（[`src/AiPage.cpp`](../src/AiPage.cpp):386，[`src/AgentPage.cpp`](../src/AgentPage.cpp):210），hash 是 djb2 变体（src/AiPage.cpp:373-377）。运行时唯一的持久化钩子是 `ctl.onSet(state)`（src/UiRuntime.cpp:1184），页面把它接到 `localStorage.setItem`（src/AiPage.cpp:391-393）。

板子侧**不保存任何 schema 或状态**。protocol/ui_core.h:9-16 写的理由：板子「has no reason to hold the tree」，它只是门。

### 4.2 节点怎么绑到状态

一个 prop 的值写成 `{"bind":"名字"}` 就是绑定（src/UiRuntime.cpp:101-105，状态名必须匹配 `^[a-z][a-z0-9_]*$`，同 :100）。

- 挂载时 `detectBinds()` 把每个绑定记进 `node.__uirBind[prop] = 名字`（:107-115），由 `annotate()` 一次性走完整棵树（:1128-1146）。
- 每次重绘前 `resolveBinds()` 把状态里的值写回 `props`，**缺值写 `null`**（:120-132）。
- 控件变化时 `writeBind()` **只写 `__uirBind.value` 这一个 prop**（:137-142）——控件只回写 `value`，不会回写 `label`、`min` 之类。
- `ctl.set(name, value)` 校验名字后重绘，再调 `onSet`（:1178-1186）；名字不合法则静默忽略（:1179）。

### 4.3 未知组件、未知 prop

- **未知组件**：服务端先拒（protocol/ui_core.c:722-723，报 `component`：「不认识的组件：<名字>」），正常路径上浏览器见不到。真见到了（缓存过期，或绕过工具直接写围栏），渲染器画一个红色虚线框 `div.uir-unknown`，文字是「未支持的组件 <名字>」（src/UiRuntime.cpp:344-350）。
- **未知 prop**：两端都**不报错**，但服务端从 2026-12-09 起数得出来。`validate_props()`（protocol/ui_core.c:656-683）只校验键名的形状和数量；等组件名与 props 都读到之后（`t` 完全可以写在 props 后面），`validate_node()` 用一张按渲染函数整理的键表（protocol/ui_core.c:561-660 的 `kPropSets` 与 `kPropsShared`）逐个数，不认识的计进 `ui_report_t.unknown_props`（protocol/ui_core.h:139-147），第一个不认识的键在正文里的位置记进 `unknown_off`/`unknown_len`。`ui_render` 的成功回包把它交给模型（src/AgentTools.cpp:1095-1116）：`{"ok":true,"nodes":…,"unknown_props":1,"unknown_prop":"txt","unknown_hint":"这个组件不读这个键…"}`。渲染器仍然静默忽略这些键——见 §7。

### 4.4 事件怎么到 agent

三个 CustomEvent 都冒泡，由页面监听（src/UiRuntime.cpp:86-89 的 `signal()`）：

| 事件 | 来自 | `detail` 形状 | 页面接住之后做什么 |
| --- | --- | --- | --- |
| `uir-change` | 所有输入组件、`tabs` | `{id, value}`（tabs 是 `{id, tab}`） | 页面**没有监听它**——状态已由 `writeBind` 写进 `ctl.state` 并存进 `localStorage` |
| `uir-action` | `button` | `{id, value, action}` | `action` 非空就把它当作用户消息发出去（src/AiPage.cpp:394-397） |
| `uir-submit` | `form` 的提交按钮 | `{id}`（**不含 action**，所以页面里那个 `d.action` 恒为 `undefined`） | 拼成「表单提交：<状态 JSON>」整条发出去（src/AiPage.cpp:398-405；`form` 的按钮不带 `action`，见 src/UiRuntime.cpp:649） |

`/ai` 页面走 `/api/ai`（src/AiPage.cpp:423），`/agent` 页面走 `/api/agent`；两者最终都是一条普通用户消息进入模型上下文。**schema 里的 `action` 是给 agent 读的自然语言指令，不是路由**——板子不会因为它去调任何 URL。

### 4.5 `when`：条件渲染

`when` 是受限表达式，服务端和前端各实现一遍。

- 服务端（protocol/ui_core.c:353-437）：`state.<名字>[.<字段>]` + 可选比较（`== != < > <= >=`）+ 右侧字符串/数字/`true`/`false`，用 `&&`/`||` 连接，**最多 7 个连接符**（:427、:432）；长度 ≤ 96；**不接受前导 `!`，不接受括号**。
- 前端（src/UiRuntime.cpp:188-342）自己写了词法和语法，**没有 `eval`/`Function`**（注释在 :188-195，上限 `EXPR_MAX=96, EXPR_NODES=32, EXPR_DEPTH=8` 在 :196）；`(` `)` 只在词法层被识别、语法里没有对应产生式。
- 两端都按名拒绝同一批保留名：`__proto__`、`constructor`、`prototype`、`__definegetter__`、`__definesetter__`、`__lookupgetter__`、`hasownproperty`、`tostring`、`valueof`（protocol/ui_core.c:333-351，src/UiRuntime.cpp:203-204）。
- 条件为假时**节点整个消失**（src/UiRuntime.cpp:1098 返回 `null`，不是 `display:none`）；语法错误则在挂载前的 `annotate()` 里就抛出（:1137-1138，`when 表达式不合法：…`），整份文档退回代码块。
- **没传状态时 `when` 不生效**：`paint()` 用 `hasState = (state !== undefined)` 判断（:1160、:1098）。这条刻意设计留了副作用——`render(doc, host)` 两参数调用时条件形同不存在（CHANGELOG.md:1366）。

前端语法比服务端**宽**：`literal()` 接受前导 `!` 和裸字符串/数字/布尔字面量（src/UiRuntime.cpp:270-277）。后果是「页面能算、板子拒收」，不是「板子放行、页面炸」——方向安全，但两端不是同一套语法，见 §7。

## 五、表单、图表、公式

### 5.1 表单

`form` 只是一个 `div.uir-col` 加一个提交按钮（src/UiRuntime.cpp:643-652）。它**不做校验**：没有 required、没有类型检查、没有长度限制，`uir-submit` 带出去的就是当前状态对象的 JSON。要拦只能靠 `when` 藏掉按钮，或者让 agent 收到状态后自己判断。页面上从来没有生成 `<form>` 元素，也没有 `submit` 事件。

### 5.2 `chart`

`series` 是一串点：可以是数字（一个点），也可以是字符串，按 `[,\s]+` 切分、逐个 `Number()`，**遇到非数字就停**（src/UiRuntime.cpp:675-687；服务端 Markdown 兜底同一规则，protocol/ui_core.c:1181-1209）。

| prop | 默认 | 说明 |
| --- | --- | --- |
| `type` | `line` | 绘制分支只识别 `bar`/`scatter`/`area`，其余都按折线画（src/UiRuntime.cpp:880、:757、:770、:784） |
| `series` | — | 见上；硬上限 2000 点（`CHART_POINTS`，:672） |
| `window` | 200 | 增量 push 时保留的点数，夹在 2–2000（:888） |
| `height` | 160 | 夹在 60–480（:881） |
| `width` | 320 | **只在拿不到布局宽度时**用作回退宽度（`:891`） |
| `min` / `max` | 自动 | 固定纵轴范围 |
| `label` | — | 图表左上角的说明文字 |

没有 Canvas 时显示「图表（N 点）」。`ctl.chart(sel)` 提供 `push`、`set`、`data`、`type` 和 `size`。未填满实时窗口时，`push` 只在右侧追加。填满后，坐标比例保持且每点至少占一像素时，平移数据位图并补画新点。坐标范围变化或采样点更密时重绘整图。绑定的 `series` 改变时替换数据，其他属性重绘保留实时样本。

### 5.3 `math`

`math` 依次读取 `expr`、`text`、`value`，内容直接写 TeX 公式，JSON 字符串中的反斜杠需要转义。普通回答与 `markdown` 组件可用 `$...$`、`\(...\)`、`$$...$$`、`\[...\]` 及 `math` 或 `latex` 代码围栏。普通代码块和行内代码保持原样。

首次遇到公式时，浏览器从板上加载 gzip 压缩的 Temml 0.14.1，用系统数学字体显示 MathML。支持分式、矩阵、求和等数学排版。单个公式超过 4096 个字符或解析失败会保留源码。缺少 MathML 的旧浏览器使用内置简化排版。更新本地资源可运行 `python tools/pack_temml.py <node_modules/temml>`，许可证在 `vendor/temml/LICENSE`。桌面回归测试使用 Node 和 Playwright，运行 `node tools/answer_browser_test.js`，可用 `CHROME_PATH` 指定 Chromium。

## 六、生命周期

1. **谁写**：只有模型写。人在 `/studio` 里编排的是**应用**（项目、文件、版本、发布，路由见 [`src/PortalRoutes.cpp`](../src/PortalRoutes.cpp):1490-1493，管理员门），不是 schema；`/studio` 的 API 全是 `/api/workspace*`（[`src/StudioPage.cpp`](../src/StudioPage.cpp):200、:219、:240、:258、:267、:276、:303、:313、:335 全是 `/api/workspace*` 调用），与 schema 无关。schema 的写入门就是 `ui_render` 工具自己——先校验，通过才让模型把同一份文档放进回答。
2. **存在哪**：**没有「schema 仓库」这种东西**——`ui_core` 不落盘、不缓存、没有 `/api/ui/*`，一份文档只在两个地方以「文字」的形式存在：浏览器手里的回答正文，和（`/ai` 上的）会话转录。**但会话转录是落盘的**：`src/AiServer.cpp:385` 把回答当一轮对话交给 `SessionStore`，进 LittleFS，单轮截 4 KB、整份 48 KB（`src/SessionStore.cpp:556-559`、`include/Config.h:193`）——细节与后果见 §7「schema 会被存下来」。`/agent` 的转录只在内存（`AI_AGENT_CONTEXT_BYTES`）。
3. **怎么到浏览器**：` ```ui ` 围栏 → 页面 `md()` 识别 `lang==='ui'` → 调 `mountUi(box, body)` → `JSON.parse` → `window.UIRender.mount()`（src/AiPage.cpp:288-300、:379-407）。
4. **渲染失败时**：页面把原文退回成 `<pre><code>`，下面加一行「UI 没能渲染：<原因>」（src/AiPage.cpp:295-299，颜色 `#d29922`）。运行时保证「不留半张卡片」：整棵树先在游离节点上建好，成功才挂进文档（src/UiRuntime.cpp:1151-1168）；重绘失败时保留上一张好面板并置 `ctl.error`（:1213-1219）。
5. **`ui_render` 拒绝时**：返回 `{"ok":false,"error":"<错误名>","message":"<中文原因>","markdown":"<等价 Markdown>","hint":"…"}`（[`src/AgentTools.cpp`](../src/AgentTools.cpp):1088-1099），并在串口打一行 `[agent] ui_render refused: <名字> (<原因>)`（:1100）。`markdown` 是同一棵树的宽松遍历（`ui_to_markdown()`，protocol/ui_core.c:1464-1512），上限 `AI_AGENT_UI_MARKDOWN_MAX` = 6 KB（[`include/Config.h`](../include/Config.h):317-321）；装不下就返回空串，让模型明说而不是给半份。
6. **成功时**：`{"ok":true,"schema":1,"nodes":N,"depth":D,"bytes":B,"hint":"…"}`（src/AgentTools.cpp:1077-1082）——**故意不回显原文**，省 token。

`ui_error_t` 一共 14 个值（protocol/ui_core.c:82-100）：`ok` 加上 13 个拒绝码 `syntax`、`size`、`root`、`version`、`component`、`node-key`、`prop`、`depth`、`nodes`、`string`、`children`、`id`、`expr`。除 `ok` 外每个都配一句中文（protocol/ui_core.c:102-120），例如 `version` 是「只认 schema v1：把 "v" 写成 1」，`nodes` 是「组件太多：一屏放不下，先说重点」。

## 七、限制与已知缺口

**schema 表达不出来的东西**

- 没有布局原语：没有宽高、间距、对齐、颜色、字体、主题。样式全在 src/UiRuntime.cpp:24-71 那段固定 CSS 里。

**颜色不是 schema 的一部分（2026-12-12 明确）**

- 模型没有 `color` / `class` / `style` 这类键，任何颜色都从页面主题推出来：正文用 `currentColor`，状态色映射页面的 `--ok` / `--warn` / `--bad`，主色（进度条、选中态、图表系列、仪表环）取 `var(--accent)`，中性层是 `color-mix(currentColor 7/11/17/20/55/76%)`。同一份文档因此在深色和浅色主题下都成立，模型也不用猜配色。
- 这条规则有闸门：`tools/uir_contrast_check.py` 用真 Chrome 把组件全集在两套配色下各渲染一遍，沿祖先链复合半透明背景与 `opacity`，按 WCAG 公式算对比度（正文 ≥ 4.5:1、大字 ≥ 3:1、控件边缘 ≥ 3:1），低于 AA 就逐条打印选择器、两种颜色和比值；`tools/after_run_check.py --static` 里的 `uirc` 那一步跑它（找不到 Chrome 时算 skip）。
- 已知取舍：`--uir-acc` 以前写死 `#4c8dff`，在白底上只有 2.6:1；现在按页面 `--accent` 混合（深色青、浅色墨绿）。图表系列色也走这条路——`chartInk()` 现在解析 `color(srgb …)`，之前 `color-mix()` 的计价值解析不了，系列在任何配色下都退回蓝色。
- 没有图片、图标、链接、iframe、自定义组件。渲染器一律用 `textContent`，模型文本永远不进 `innerHTML`（src/UiRuntime.cpp:1-14 的设计规则）。
- 没有循环/列表渲染：重复内容只能一个个展开成 `children`，受 128 节点、32 子节点限制。
- 没有算术：`when` 只做比较和逻辑连接，不能写 `state.a + 1`。
- 没有多屏：一份文档就是一屏，多画面只能靠 `tabs` 或 `when` 假装。

**没有校验的地方**

- **`id` 已经查重（2026-12-09）**。以前 `protocol/ui_core.h:127` 的注释说 `UI_ERR_ID` 覆盖「malformed or duplicate id」，而 `protocol/ui_core.c` 里只有形状校验、没有查重：两个节点用同一个 `id` 会同时通过，浏览器那边 `getElementById` 只认第一个，第二个永远收不到状态。现在校验器把见过的 `id` 记成「源串偏移 + 长度」（最多 `UI_MAX_NODES` 条，384 B，不复制字符），重名当场回 `UI_ERR_ID` 并说明是重名。`ui_report_t.unknown_props` 也在 2026-12-09 接上了（只报告、不拒绝），见下一条。
- **props 没有按组件类型的白名单，但错键现在数得出来（2026-12-09）**。`validate_props()`（protocol/ui_core.c:656-683）仍然只查键名形状与数量；紧跟着的 `validate_node()` 拿一张按 `src/UiRuntime.cpp` 渲染函数整理出来的键表比一遍（`kPropSets` 23 张非空表 + `kPropsShared` 里的 `time`，timeline 读的是子节点的 `time`），不认识就计数。`{"t":"text","props":{"series":"…","max":5}}` 照样通过，只是回包里会出现 `"unknown_props":2` 与 `"unknown_prop":"series"`。**为什么不拒**：渲染器本来就不读这些键，一份少了一个 props 的文档仍然画得出来；整份拒掉只会让用户什么都拿不到。报出来是让模型自己改，改不改由它。宿主 `tests/host/ui_core_test.cpp` 的 `test_unknown_props()` 钉住七件事：干净文档 0、拼错计数与切片位置、props 写在 `t` 前面、chart 八个键、`slider` 六个键、嵌套子节点的错键、没有报告指针时不崩；另有 18 组「组件 → 它的一个键」确认每个组件在表里都有名字（漏一个的后果是它所有的键都被当成不认识）。
- **数组元素沿用字符串上限**：protocol/ui_core.c:641 对数组元素用的是 `max_string`（512），8192 只对「值是字符串」的 `series`/`labels` 生效。想把长数据塞进数组会被 512 拦住。
- **数值范围不校验**：`max < min`、`height: 999999`、`cols: -3` 都能过校验，只在前端被 `Math.max/min` 夹一下。
- 表达式两端语法不一致（§4.5）：服务端窄、前端宽。

**schema 会被存下来（2026-12-09 补）**

- `/ai` 上 schema 是模型的回答，回答会被当成一轮对话存进 LittleFS（`src/AiServer.cpp:385` → `src/SessionStore.cpp:270`），**单轮硬截 4 KB**（`SESS_TURN_BYTES`，`src/SessionStore.cpp:556-559`）、整份会话 48 KB（`SESS_TRANSCRIPT_BYTES`，`include/Config.h:193`）。所以：① 一份 4 KB 以上的文档**在重新打开的会话里是残缺的**，界面也重建不出来（渲染那一屏时用的是浏览器手里的完整文本，不读存档）；② **不要往 schema 里放密钥、令牌、隐私**——它和普通回答一样落盘回放。
- `/agent` 那条路不一样：`AgentLoop` 的转录只在内存里（上限 `AI_AGENT_CONTEXT_BYTES` 512 KB），不经过 `SessionStore`；页面刷新后拿不回上一次的文档。

**没在真机 / 真浏览器上跑过**

- [`ROADMAP.md`](../ROADMAP.md):109（那一轮的记录）写着「❌ 未在真实浏览器里看过（只有假 DOM 与线上字节，没跑过真机截图）」。真机证据目前只到「`ui_render` 回 ok + 用板子发出的 `/ui.js` 字节在 headless Chrome 里画出内容」（[`CHANGELOG.md`](../CHANGELOG.md):1319 的 `tools/check_ui45.py`，`UI45 OK`）。
- `chart` 的性能数字来自 headless Chrome（2000 点首帧 7.9 ms、增量 p95 0.2 ms、整幅 p95 0.4 ms，ROADMAP.md:112），**目标设备上没测**（同处）。
- `form` 提交、`accordion`/`timeline` 的折叠与时间戳，只有假 DOM 断言（`UI RENDER DOM OK 234 checks`，CHANGELOG.md:1317），没有真实交互记录。
- `math` 从未在真机上被渲染过，只在 `ui_render` 校验和 Markdown 兜底路径里出现。

**文档与代码的漂移（读旧文档会被误导）**

- [`ARCHITECTURE.md`](../ARCHITECTURE.md):150-158 的「UI schema v1 摘要」是另一套设计：节点用 `"type":"Card"` 而不是 `"t":"card"`，`"bind":"state.temp"` 是节点级字段，按钮用 `on.click[].emit` 声明事件（:152-154）；白名单里 `SegmentedControl`、`Line`、`Bar`、`Pie`、`Scatter`、`Svg` 在代码里都不存在（:156，代码里对应的是 `segmented`，且没有 `Svg`/`Pie`）；上限写「深度 ≤ 12，节点 ≤ 200，单字符串 ≤ 4 KB，总序列化 ≤ 24 KB」（:157，实际 6 / 128 / 512 B / 32 KB）；表达式写「`state.x`、`item`、`index`、四则、白名单函数 `len round min max abs`」（:158，实际只比较，无算术无函数）。**以本文和代码为准。**
- ARCHITECTURE.md:62、:150、:372、:373 引用的 `/schemas/ui.v1.json`、`/web/ui/**`、`/src/uiengine/**` 在本仓库不存在。
- src/UiRuntime.cpp:1-14 的文件头最后一条说「wiring those to the Agent is Phase 4.4」，实际两个聊天页已经接上了（src/AiPage.cpp:394-405、src/AgentPage.cpp:214-218）。
- ROADMAP.md:108 写「16 个拒绝码」，代码里是 13 个拒绝码 + `ok`（protocol/ui_core.c:82-100）。

## 八、未确认

以下几条读代码读不出来，或者需要硬件/浏览器才能定：

1. **目标设备上 2000 点 `chart` 的实际帧率**。要定论得在真机浏览器里跑 `tools/fps_bench.py` 同款测量——本次任务不允许碰硬件。
2. **`localStorage` 在目标设备上跨退出是否真保住** —— **桌面 Chrome 上量过了（2026-12-09，在 `http://192.168.1.53/` 这个源上写一个键再读）**：写完立刻读、刷新、开第二个标签页、**关掉整个浏览器再用同一个 profile 启动**，四次都读得到值（`v1`）。所以 `src/AiPage.cpp:386-393` 的恢复逻辑在桌面上是对的。**`ARCHITECTURE.md:387` 那句「localStorage 跨退出不保」不是矛盾，是另一台机器**：它引自 `LEGACY_INVENTORY.md:163`（Blackmi PAD 实测「64 Ki 字符可写，但重启后标记消失」），那台设备这一轮没有复测。结论按设备分开写：桌面 Chrome 保、旧 PAD 不保、**当前手机未验**（没有设备）。**陷阱**：`localStorage` 按源隔离，`http://192.168.1.53/`、`http://esp32.local/`、AP 模式下的 `http://192.168.4.1/` 是三个不同的仓库，换一种方式访问板子，界面状态就"丢了"（其实还在另一个源里）——换地址排查"状态丢了"之前先想这一条。
3. ~~`uir-submit` 在真实输入下的行为（键盘回车是否触发）~~ —— **定了（2026-12-09，读码即结论）**：不会触发。`form` 组件渲染的是 `div.uir-col` 加一个按钮（`src/UiRuntime.cpp:643-652`），**没有 `<form>` 元素**、也没有任何 `keydown`/`submit` 监听（全文件只有 `click`、`input`、`change`）；浏览器的隐式提交要求输入框有 form owner，没有 form 时回车不产生 submit 事件。也就是说：要提交只能点那个按钮，回车在输入框里什么都不会发生（也不会有副作用）。

4. **`accordion`/`timeline` 在真机上的实际表现**。CHANGELOG.md:1396 记过「标记挂在源节点上、却从元素上读」这个 bug，src/UiRuntime.cpp:609-642 现在遍历源节点，但修复后没有新的真机证据。
5. ~~同一份 schema 在 `/ai` 与 `/agent` 两个页面上是否渲染得完全一样~~ —— **定了（2026-12-12，同一个挂载器 + 真浏览器比对）**：两边不再各有一份拷贝，`UIPage.mount()` 在 `src/UiRuntime.cpp:1268` 之后（由 `/ui.js` 出货），两个页面各留一行桥（`src/AiPage.cpp:403`、`src/AgentPage.cpp:323`）。`tools/ui_browser_check.py` 把同一份文档（滑杆/输入框/绑定文本/复选框的表单）在两页各挂一次，比 DOM 签名（标签、class、值、文本），并要求动作变消息、提交带状态快照、滑杆写入 `localStorage`——`UI BROWSER OK (36 checks)`。~~仍没有比对的是两页的 Markdown 渲染器~~ —— **也定了（2026-12-12）**：两份渲染器留着（`/ai` 的 `render()` 与 `/agent` 的 `md()` 挂在不同容器上、样式本来就该不一样），但**行为**现在被逐节点比对：两页各把渲染器挂到 `window.AiMarkdown` / `window.AgentMarkdown` 上（只为这条检查，走一趟真模型回合去拿一份回答会让检查依赖网络），`tools/ui_browser_check.py` 的 `MARKDOWN` 电池把同一份 Markdown（两级标题、列表、粗体、行内代码、围栏）喂给两页，比**标签 + 文本**（class 只在标题上有意义，因为两页的容器前缀不同），并要求标题层级、列表条目、围栏成 `pre` —— `UI BROWSER OK (51 checks)`。电池一上线就抓到一个两页共有的缺陷：`## 一\n### 二`（中间没有空行）是一个 block，而标题分支把整个 block 吃掉了，于是第二个标题变成了第一个标题正文的一部分；现在标题分支按行展开。
6. ~~板子侧有没有把 schema 字节留在任何地方~~ —— **会留，而且会截断（2026-12-09 查到）**：`ui_core` 自己不落盘，但 schema 是**模型的回答**，`/ai` 在收到回答后把它当成一轮对话存起来——`src/AiServer.cpp:385` 的 `SessionStore::appendTurn(user, sessionId, "assistant", answer, 0)`，落盘在 `src/SessionStore.cpp:270` 的 `writeTranscript()`（LittleFS），再通过会话接口回放。两处上限要注意：**单轮 4 KB**（`SESS_TURN_BYTES`；`src/SessionStore.cpp:556` 起在裁剪后接一句「…（这一轮太长，只留下前 N 字节，原文 M 字节）」，所以存下来的那一轮会自己说它被截了，不会再看起来像模型中途断了）、**整份会话 48 KB**（`SESS_TRANSCRIPT_BYTES`，超了从头丢整条记录）。后果有两条：① 一份超过 4 KB 的 schema（本文件允许到 32 KB）**在存下来的会话里是被切断的**，重新打开那个会话看不到完整文档，界面也重建不出来——想在事后回看，就别把文档做那么大。**2026-12-12 补：围栏不再半截**。以前窗口正好落在 ```ui 块中间时，存下来的是"开着围栏、没有闭合、JSON 断在一半"的文本，页面重新渲染它只会说「这段 UI 不是合法 JSON」，把一个本来完好的文档说成坏的。现在 `session_keep_len()`（`protocol/session_core.{h,c}`，宿主 `session_core_test.cpp` 的 `test_keep_len` 12 条断言）先按 UTF-8 边界收口，再检查窗口是不是停在 ```ui 块里：**是就整块丢掉**，并让那条 `clipped a N B turn to M B, the ui block went with it` 日志说清楚。真机证据：一条 6,304 字节的问题（围栏在 3,252 字节处、正文 3,000 字节）存下来是 3,326 字节、`fences=0`；② **别在 schema 里放密钥或隐私**：它和普通回答一样进 flash。`/agent` 那条路不同：`AgentLoop` 有自己的转录（内存里，上限 `AI_AGENT_CONTEXT_BYTES` 512 KB），**不经过 `SessionStore`**，所以 agent 的 UI 文档只在本次运行的内存里。
