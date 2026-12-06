# 安全检查（Phase 7.6）

这份文档回答一个问题：**这块板子被别人碰到的时候，最坏能坏到哪里？**
它不是"我们很安全"的声明，而是一张按威胁排好序的清单，每条都写清
现状、代价和为什么这么选。

日期：2026-12-06　固件：`esp32-s3-n16r8`，静态 RAM 167,716 B（51.2%），flash 2,333,248 B（55.6%）

---

## 1. 谁可能攻击它

| 攻击者 | 手上有什么 | 能做什么 |
| --- | --- | --- |
| 同一 Wi-Fi 上的人 | 网络位置 | 抓明文 HTTP、试密码、打 `/api/*` |
| 拿到板子的人 | 物理接触 + USB | 读整个 flash（`esptool read_flash`）、串口进 bootloader |
| 浏览器里的第三方页面 | 一个被访问的网页 | 跨站请求、读 `/a/` 与 `/p/` 里的应用 |
| 应用作者（含 AI 生成的应用） | 被沙箱执行的 JS | 读写自己的应用数据、发网络请求 |
| 中转机 `esp32.zuoqirun.top` | 共享的 `X-Board-Key` | 读写公开页面空间 |
| 链路上的中间人 | 上游 TLS 的对端 | 冒充 `api.commandcode.ai` |

**不在威胁模型里的**：拿到 root 权限的操作系统级攻击者、能改固件的人、
以及能物理拆 flash 的人——最后这一条**无法防御**，只能让"拆出来之后能
猜出什么"变少（见第 3 节的第一条）。

---

## 2. 逐条现状

### 2.1 密码哈希：从"一次 SHA-256"改成"4096 轮拉伸"（本轮已修）

**原来的问题**：`protocol/auth_core.c` 的 `auth_hash()` 是
`salted SHA-256` 的单轮实现。板子被人拿走、`esptool read_flash` 读出
`/cfg/users`，16 条用户记录就是 16 个可以直接喂显卡的哈希：8 位密码在
单卡上是"几小时"的量级。

**现在的做法**：`auth_hash_stretched(salt, plain, rounds, out)` 把摘要反复
喂回去（`digest = H(salt || digest)`），`AUTH_HASH_ROUNDS = 4096`。
新密码一律用拉伸版写（`auth_set_password`）。老记录用"先试拉伸、再试单轮"
的方式兼容，**登录成功的那一刻**就地把这条记录升级成拉伸版
（`src/UserService.cpp` 的 `auth_hash_is_legacy()` 分支）。

**实测**：`tools/security_probe.py` 登录 3 次 → 325 / 387 / 342 ms（含
HTTP 往返与首屏），也就是哈希本身约 250–300 ms，约 65 µs/轮。
轴上代价换算：离线暴力猜解的成本乘 4096，在线爆破被压到每秒个位数，
再加上每账号"5 次失败锁 60 秒"（`AUTH_MAX_FAILURES` / `AUTH_LOCKOUT_MS`）。

**修这一条时踩到的坑**：`auth_set_password` 会作废该账号所有会话
（这是有意设计：改密码就该踢掉别人），于是"登录成功 → 升级 → 刚发的
token 立刻失效"，表现为第一次登录成功后一刷新就掉线。修法是升级完
重新签发一次 token。

### 2.2 响应头：`nosniff` 与 `X-Frame-Options`（本轮已加）

`src/HttpPortal.cpp` 的 `sendResponseData()` 现在对每个响应都发
`X-Content-Type-Options: nosniff`；HTML 响应（且没有自带 CSP 的）再发
`X-Frame-Options: SAMEORIGIN`。后者**故意跳过** `/a/` 与 `/p/`：那些页面带
`Content-Security-Policy: sandbox ...`，框不框由沙箱决定，工作台里的预览
iframe 需要它。

实测：`tools/security_probe.py` 对 `/` 读到 `nosniff` 与 `SAMEORIGIN`。

### 2.3 会话 cookie：没有 `Secure`（接受）

`Set-Cookie: sid=...; Path=/; HttpOnly; SameSite=Lax; Max-Age=43200`。
有 `HttpOnly`（脚本读不到，也就不可能被发布出去的页面偷走），有
`SameSite=Lax`。

没有 `Secure`，因为板子只讲 HTTP——加了这个标记浏览器就再也不会带上它，
等于把自己锁在门外。想让 cookie 有 `Secure`，先得让板子有 HTTPS
（本地自签证书 + 一个可信的 CA 导入流程），这是一个功能而不是一个补丁。
**同 Wi-Fi 的攻击者能看到明文会话令牌**，这是当前最大的现实风险，写在这里
而不是假装不存在。

### 2.4 CSRF：没有 token，但改状态的操作都不是 GET（接受）

门户的每个写操作都是 `POST`/`PUT`/`PATCH`/`DELETE`（`/api/login`、
`/api/workspace/*`、`/api/kb`、`/api/sync`、`/api/workflows`、`/api/backup`、
`/api/cloud/*`、`/api/apps/*`）。`SameSite=Lax` 意味着跨站 POST 不会带
cookie，所以"第三方页面替你按下删除"这条路是断的。

代价：如果哪天有人加了一个用 GET 改状态的接口，这条防线立刻失效。
`tools/regress.py` 里没有任何 GET 写操作的检查——**下次加路由的人必须自己记得。**

### 2.5 上游与云端的 TLS：`setInsecure()`（接受，写明理由）

`src/AiClient.cpp` 与 `src/Cloud.cpp` 都用 `WiFiClientSecure::setInsecure()`，
即**不校验证书**。理由：板子没有可靠的时钟（第一次上电时 `time()` 是开机秒数），
没有 CA 根证书包（约 200 KB flash），也没有更新它们的通道；一个错的时钟会让
校验证书变成"永远连不上"。代价是链路上的中间人可以冒充上游，看到提示词
与回答，甚至伪造工具调用。

能做的下一步（写在这里，不是本轮）：内置一张只含 `api.commandcode.ai` 与
`esp32.zuoqirun.top` 的证书钉扎（pinning）表，并且在 SNTP 没同步前拒绝
而不是降级。这需要先解决"证书到期之后怎么更新"。

### 2.6 应用沙箱与 CORS（有意为之）

`/a/` 与 `/p/` 的响应带 `Content-Security-Policy: sandbox allow-scripts
allow-forms allow-popups allow-modals allow-downloads`，实测过：去掉这个头，
应用页面能读到 `/api/status` 的 401 正文并抛 `SecurityError`（`docs` 里
Phase 5.5 的 A/B 记录）。`/api/appdata` 回 `Access-Control-Allow-Origin: *`，
因为沙箱页面的 origin 是 `null`，不放开就取不到自己的数据；它靠 16 字节
应用令牌（`__APP_TOKEN__` 注入）而不是 cookie 鉴权，所以 `*` 不会把会话
借给第三方页面。

**局限**：`*` 意味着任何网页都能带着它知道的令牌发请求；令牌一旦泄漏
（例如应用把令牌写进了公开页面），攻击面就是那个应用的数据，不是整块板子。

### 2.7 中转机的共享 `X-Board-Key`（服务端问题，已在 CLOUD-AUDIT 记录）

`/opt/esp32-pages/app.py:19` 的 key 被编译进每一份固件，无法轮换；它只够
读写公开页面空间。**同步与备份已经改用按设备签发的 `X-Device-Token`**
（`Cloud::apiGet/apiPut/...` 只发这个），所以"拿到固件里的 key"不再等于
"能读别人的备份"。

### 2.8 没有匿名健康探针（有意，记录在案）

`/api/status` 匿名 401（`tools/regress.py` 把这一条当契约来测）。没有
`/healthz`，因为任何匿名端点都会多一个可被扫描的面。代价：外部监控只能
用"登录后取状态"，或者看 TCP 端口通不通。如果以后要接监控，加一个只回
`{"ok":true}` 的 `/healthz` 是安全的（不含版本、不含内存、不含主机名）。

### 2.9 会话只在 RAM（有意）

重启后所有人掉线。这是安全上的优点（flash 里没有可被偷走的有效令牌），
代价是"断电一次所有人要重新登录"。`docs/MEMORY-BUDGET.md` 里记的
47 KB 内部 RAM 数字包含了这块。

### 2.10 物理访问 = 全部数据（无法防御）

拿到板子的人可以读 flash：用户记录（现在是 4096 轮拉伸的哈希）、页面、
会话、工作区、知识库、备份包、`include/Secrets.h` 里的 **AI API key**。
API key 在 flash 里是明文的——它能被加密，但密钥也得放在同一块 flash 上，
所以那只是换个说法。真正的防线是：**这块板子上的 key 应该是一个可以随时
吊销、额度受限的 key**。

---

## 3. 排序后的清单

| # | 项 | 严重度 | 状态 |
| --- | --- | --- | --- |
| 1 | 密码哈希单轮，离线可爆破 | 高 | ✅ 已修（4096 轮 + 登录时就地升级） |
| 2 | 同 Wi-Fi 明文 HTTP，会话可被旁听 | 高 | ⛔ 接受（需要先有 HTTPS） |
| 3 | 上游 TLS 不校验证书 | 中 | ⛔ 接受（写明了原因与下一步） |
| 4 | API key 明文在 flash | 中 | ⛔ 接受（只能靠"key 可吊销、额度受限"） |
| 5 | 响应可被嗅探类型 / 可被框起来 | 低 | ✅ 已修（`nosniff` + `SAMEORIGIN`） |
| 6 | 无 CSRF token（靠 SameSite + 非 GET 写操作） | 低 | ⛔ 接受（有前提条件，见 2.4） |
| 7 | `/api/appdata` 的 `Access-Control-Allow-Origin: *` | 低 | ⛔ 有意（沙箱 origin 是 `null`） |
| 8 | 中转机共享 key 无法轮换 | 低 | ⛔ 服务端事项（同步已改用设备令牌） |
| 9 | 无匿名健康探针 | 信息 | ⛔ 有意（需要时加最小 `/healthz`） |

---

## 4. 怎么复验

```powershell
# 登录耗时（拉伸哈希的代价）、响应头、升级日志
python tools/security_probe.py

# 全站回归（87 项，包括"匿名访问 /api/status 必须 401"）
python tools/regress.py

# 宿主测试里的 auth_core 套件（174 项，含拉伸与老记录兼容）
tests\host\run_tests.bat auth
```

---

## 5. 这份文档没有回答的

- **没有做过渗透测试**：上面的结论来自读代码 + 上板实测，不是来自攻击演练。
- **没有量化过在线爆破速率**：只知道每账号 5 次失败锁 60 秒，没测过
  "多账号并行猜"的下限（只有 16 个账号槽位，这一点帮了忙）。
- **`/a/` 沙箱的绕过**没有系统性研究：CSP 是我们自己写的，不是浏览器厂商
  的成熟默认值。
