# cloud/ — 板子外面的那一半

一个只依赖 Python 3 标准库的服务，跑在 `esp32.zuoqirun.top` 上，端口 `127.0.0.1:8094`，由 nginx 的 `/api/v1/` 反代出去。

它替板子做板子做不了的事：

| 能力 | 为什么板上做不了 |
| --- | --- |
| 多账号 | 板子是单机设备，账号存在 flash 里没有意义（拆了 flash 就没了），也挡不住"谁拿到板子谁就是管理员" |
| 跨设备同步 | 同步的"另一边"必须有个一直在线的地址 |
| 版本历史 | 8 版 × 每版最多 96 KB，一块 4 MB flash 装不下 |
| 备份包离开板子 | 板子烧了、丢了、刷机了，存在它自己身上的备份也一起没了 |
| 可吊销的设备令牌 | 板上没有能安全保管私钥的地方，也没有撤销列表的共享介质 |

它**不**做的事：不跑模型、不检索知识库、不解析 HTML、不改备份包的字节。板子仍然是那台会思考的设备；服务器是抽屉。

## 目录

```
cloud/
  schema.sql            表结构（WAL、外键、blob 按内容哈希分桶）
  db.py                 Store：sqlite 连接、blob 存取、配额、gc
  authz.py              密码/令牌/名字规则（key 规则镜像板子的 storage_core.c）
  service.py            HTTP 层 + 全部端点
  main.py               CLI：init / serve / account-add / device-add / gc / selftest
  tests/test_service.py 23 项端到端测试（真起服务、真发 HTTP）
  deploy/
    esp32-cloud.service systemd 单元（127.0.0.1 监听、只读代码树、数据目录单写）
    nginx-api-v1.conf   vhost 里要加的 location（与页面中转并存）
    install.sh          幂等安装脚本
```

## 本地跑

```sh
python3 cloud/tests/test_service.py          # 23 项，全绿才算数
python3 cloud/main.py --data /tmp/c init
python3 cloud/main.py --data /tmp/c account-add admin --role admin --password '只在这台机器上输一次'
python3 cloud/main.py --data /tmp/c device-add admin --name board1
python3 cloud/main.py --data /tmp/c serve --host 127.0.0.1 --port 8094
```

`account-add` 不带 `--password` 时会交互式提问。**没有默认密码**——默认密码就是公开密码，这个项目里已经有一条"默认管理员密码"的安全审计项，不能在同一天再添一条。

## 部署

```sh
# 在服务器上
sh /opt/esp32-cloud/cloud/deploy/install.sh
python3 /opt/esp32-cloud/cloud/main.py account-add <名字> --role admin
python3 /opt/esp32-cloud/cloud/main.py device-add <名字> --name board1
```

然后把 `deploy/nginx-api-v1.conf` 的内容贴进 `/www/server/panel/vhost/nginx/esp32.zuoqirun.top.conf` 的 `server` 块里，`nginx -t && nginx -s reload`。

`install.sh` 的每一步都是幂等的：用户已存在就跳过，代码树整目录换成新的（先 `mv` 再 `mv`，不会出现"复制到一半的树在服役"），数据库已存在就不 `init`。

## 运维

```sh
systemctl status esp32-cloud
journalctl -u esp32-cloud -n 50 --no-pager
sqlite3 /var/lib/esp32-cloud/cloud.db 'select name,role,objects_max from accounts'
python3 /opt/esp32-cloud/cloud/main.py --data /var/lib/esp32-cloud gc --dry-run
curl -fsS http://127.0.0.1:8094/api/v1/healthz
```

数据只有两处：`/var/lib/esp32-cloud/cloud.db` 和 `/var/lib/esp32-cloud/blobs/`。备份这两样就是备份了全部——包括"谁有账号、谁有设备"。

## 安全边界

- 监听 `127.0.0.1`，公网只能经 nginx 进来；systemd 单元里 `ProtectSystem=strict`、`ProtectHome=yes`、`NoNewPrivileges=yes`，写权限只开数据目录。
- 密码 PBKDF2-SHA256 120,000 轮 + 随机盐；设备令牌 24 字节随机、只存 sha256、可单独吊销。
- 页面中转的 `X-Board-Key` 在这里**不认**（见 `docs/CLOUD-SYNC-PROTOCOL.md` §2）。
- 对象名与板子同一套规则，避免"备份成功、恢复静默少几条"。
- 单对象 96 KB、单备份 512 KB、单请求 1 MB，配额 2000 条 / 64 MB，先拒后写（不会写到一半再报错）。
- 已知没做的：没有 CSRF token（这是给板子和脚本用的 API，不是浏览器表单；但 `/api/v1/login` 用 cookie 的话要重新考虑）、没有速率限制（nginx 那层应加 `limit_req`）、没有两次备份之间的去重（同内容重复上传会占两份空间）。

## 协议

`docs/CLOUD-SYNC-PROTOCOL.md` 是板子与服务器之间唯一的契约，包含对象命名、冲突语义、墓碑、版本窗口、备份包"服务器不解包"的原则。
