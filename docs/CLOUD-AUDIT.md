# 云服务端审计（`esp32.zuoqirun.top`）

GOAL §13.4 要求：动服务器之前先审查现有服务端代码和 API。这份文档是那次审查的记录，以及**每条结论带来的具体决定**——不是"我们看过了"，而是"看到这个，所以那样做"。

审查时间 2026-12-06，只读。原始证据（每条命令与输出）在 `tools/cloud_audit_raw.md`。

## 1. 现有服务是什么

- 代码 `/opt/esp32-pages/app.py`，901 行，**只用 Python 标准库**（`http.server.ThreadingHTTPServer`），跑在 **Python 3.14.4**。不是 Node，不是 php-fpm，不是 pm2。
- 单元 `/etc/systemd/system/esp32-pages.service`：`User=zuoqirun`、`WorkingDirectory=/opt/esp32-pages`、`Restart=always`、`NoPrivileges=true`，监听 **`127.0.0.1:8093`**（端口硬编码在 `app.py:20-21`）。
- vhost `/www/server/panel/vhost/nginx/esp32.zuoqirun.top.conf`（150 行）。`root /www/wwwroot/esp32` 只放落地页；`^~ /api/` 与 `= /healthz` 反代到 8093；`/api/fw` 与 `/api/fw/publish` 各自有独立 location（`client_max_body_size` 9m / 4m）。
- **`/p/<name>` 根本不经过 Python**：nginx `alias /opt/esp32-pages/pages/$1.html` 直接从磁盘读（`esp32.zuoqirun.top.conf` 93-108 行）。`/fw/` → `alias /opt/esp32-fw/`。
- 除页面中转外还有：`/api/duel/{join,state,blob}`（**公开、不要 key**、内存里的联机对战）与 `/api/fw/latest|list|result|publish`。

决定：
1. **端口用 8094。** 8093 被中转占用，8090/8091/8092/8099 也已占；8094–8098 自由（bind 实测过）。我原本写的 8093 会直接起不来。
2. **不新建宝塔站点。** 域名已有站点（id 24），只需要在它 vhost 里加一个 location。这样避开了 `AddSite` 会把同名 vhost 覆盖成默认模板的坑，也不用碰 thinking `site.db`。
3. **前缀 `/api/v1/`，不挤 `/api/`。** `/api/`（`^~`）的 `client_max_body_size` 是 1m，我的备份包上限 512 KB 但请求体要有余量，于是自己的 location 写 2m。nginx 前缀匹配取最长，`^~ /api/v1/` 稳定胜出。

## 2. 存储与鉴权

- 页面是平铺文件：`/opt/esp32-pages/pages/<name>.html`，**28 个页面、796 KB**，没有数据库也没有索引。写入是 `tmp = target + ".tmp-<pid>"` → `fsync` → `os.replace`（原子）。
- `MAX_BODY = 512 KB`，`NAME_RE = ^[a-z0-9._-]{1,24}$`。
- 鉴权：`BOARD_KEY` **硬编码在 `app.py:19`**，检查是 `self.headers.get("X-Board-Key","") == BOARD_KEY`（`app.py:313-315`）——普通 `==`、无速率限制、无防重放；401 时 `close_connection = True`。
- **这把 key 被编译进了每一份固件**（`/opt/esp32-fw/` 下 13 个 `.bin` 里都能 grep 到 `X-Board-Key`）。

决定：
4. **`X-Board-Key` 不能当同步凭据。** 它是"读公开页面"的共享秘密，且无法轮换（轮换要重刷全部设备）。同步能写能删，必须是**按设备签发、可单独吊销**的令牌——`cloud/authz.py` 里存 sha256，`devices` 表一行一台。
5. **账号密码用 PBKDF2-SHA256 120,000 轮 + 每账号盐**，与那把 `==` 比较的 key 形成对比；`check_login` 在账号不存在时也跑一次哈希，避免用响应时间枚举账号名。

## 3. 工具链

`sqlite3` **命令行不在**；Python 3.14.4 自带 sqlite **3.46.1** 模块（可用）。Node **v22.22.1**，`better-sqlite3` 没装。gcc 15.2.0，**没有 go**。Flask/FastAPI/uvicorn 都没有，且 PEP 668 `EXTERNALLY-MANAGED` —— 用 pip 必须建 venv。

决定：
6. **只用标准库。** 这样不需要 venv、不碰 PEP 668、升级系统 python 不会把服务弄挂。代价是没有异步——一块板加一个浏览器，`ThreadingHTTPServer` 够。
7. **`sqlite3` CLI 不在，所以运维动作全走 `main.py` 子命令**（`account-list`、`device-*`、`gc`），文档里不写"进去手动敲 SQL"。

## 4. 容量

- 磁盘 `/` 885 G，已用 235 G，**可用 606 G**。内存 18 Gi，**空闲 862 Mi**，swap 8 Gi 已用 5.6 Gi。`nproc 16`，Ryzen 7 8845HS。
- 端口占用：8090、8091、8092、8093、8099。宝塔站点最大 id 27（`scope.zuoqirun.top`），**下一个空闲 siteId = 28**；`esp32.zuoqirun.top` 是 id 24。

决定：
8. 新服务挂着不动、RSS 十几 MB，对这台机器可以忽略；但**没人用的常驻进程也不该多**，所以只有这一个，且不拉 venv、不装依赖。

## 5. 会咬人的地方

1. **这台域名没有证书**（`/etc/letsencrypt/renewal/` 只有 bt、dsh、folia、go-fast、scope）。DNS 是 `CNAME → esp32.zuoqirun.top.eo.dnse4.com`，响应带 `EO-LOG-UUID`/`EO-Cache-Status`：**TLS 由 Tencent EdgeOne 终结，回源是明文 HTTP :80**。在 vhost 上加 `listen 443 ssl`、自签证书或无条件 `return 301 https` 会直接把回源掐断；ACME HTTP-01 也会被 EdgeOne 拦掉。
2. **`$remote_addr` 是 EdgeOne 的边缘节点**（日志里非 loopback 全是 `240d:c010:*`）。任何按 IP 的限流、配额、计数都会把所有板子算成一个地址。真实 IP 只在 `X-Forwarded-For` 里，而 `app.py` 从来不读它。
3. `^~ /api/` 的 `client_max_body_size` 是 **1m**——大一点的正文会被 413，除非像 `/api/fw` 那样单独开 location。
4. `/www/wwwroot/esp32` 的 `.user.ini` 是 `chattr +i`，往站点根 `rsync` 会失败（`open_basedir=/www/wwwroot/esp32/:/tmp/`）。
5. **`/p/<name>` 是纯 nginx alias**，`app.py` 里加什么都管不到那些 URL。
6. `BOARD_KEY` 是编译进固件的静态共享秘密，**无法轮换**，也不适合当账号/租户的凭据。
7. 别直接写 `/www/server/panel/data/db/site.db`，那是活着的宝塔库。

决定：
9. **服务只听 `127.0.0.1:8094`，TLS 交给 EdgeOne。** vhost 一行 `listen 443` 都没加。
10. 代码树放 `/opt`（不在站点根），完全避开 `.user.ini` 与 `open_basedir`。
11. 云服务**不做按 IP 的限制**（在这台机器上做等于给 EdgeOne 一个配额）；要限就按账号/设备，那才是真实的边界。这条写进 `cloud/README.md` 的待办里。
12. `/p/` 与页面中转**保持原样**：新 API 全部在 `/api/v1/`，不与页面共享命名空间。

## 6. 部署后验证过的

- `systemctl status esp32-cloud`：active，`127.0.0.1:8094`，RSS ~14 MB。
- `curl -H 'Host: esp32.zuoqirun.top' http://127.0.0.1/api/v1/healthz` → `{"ok":true,...}`。
- 公网 `https://esp32.zuoqirun.top/api/v1/healthz` → 200（EdgeOne → nginx → 8094 全链路）。
- `tools/cloud_smoke.py` 24 项全 PASS：登录规则、设备令牌、PUT/GET 字节一致、过期 base 409、`on_conflict=archive` 归档、列表只给元数据、版本历史与历史正文、备份原始字节、tar.gz 导出、墓碑来回。
- **中转的三个老接口同时复验**：`/healthz` 200、`/api/pages` 仍要 key（401）、`/p/` 目录列表 200。

## 7. 还没做的（写清楚，不假装）

- **没有速率限制**：登录失败可以无限重试。nginx 层加 `limit_req` 是正确的位置，但要按 `X-Forwarded-For`（见 §5.2），这件事没做。
- **没有 CSRF 保护**：这是给板子和脚本用的 API（令牌在头里，不走 cookie），但 `/api/v1/login` 若将来改成 cookie 会话就必须补。
- **备份不做内容去重**：同一个包上传两次占两份空间（对象层有 `unchanged` 短路，备份层没有）。
- **journald 已经在 768 MB**，新服务也会往里写；没有给这个 vhost 配 logrotate。
- 服务器上那份 `/opt/esp32-cloud` 是 `install.sh` 从仓库 `cloud/` 复制过去的，**不是 git 仓库**：改代码必须在本地改、再跑一次 `install.sh`。这条写进 `cloud/README.md`。
