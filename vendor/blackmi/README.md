# Blackmi OS 内置客户端

来源为 [Blackmi-os 6cae1f5 的 Workspace 2 单文件](https://github.com/xiaoblackmi/Blackmi-os/blob/6cae1f53e50107029be9a254ce7fde5aaad3e077/client/Blackmi_ESP_Workspace_2.html)。原文件 SHA-256 为 `25cd25d7e774d7e6a7f212f8241cc4fbf1d4b2af50df0494bfd66267c22f787b`，gzip 后占 230863 字节。原始内容及许可声明保留。

两个原生 S3 构建都通过 ESP-IDF EMBED_FILES 链接此文件。设备不解压，也不写入 LittleFS。登录后访问 `/api/html?id=0&action=info`，`builtin: true` 表示读取固件，`false` 表示优先读取管理员安装的版本。不存在 0 号索引时才回退。索引损坏、读盘失败仍报错，请保留数据并检查存储。

管理员可以继续用 `tools/workspace.py` 部署审核过的 HTML，只有存储中的版本参与历史回滚。删除该槽的所有已安装版本后会重新使用固件内置版。应用菜单的 1 至 7 号普通槽与此独立。

## 更新固件默认版本

此客户端具有热点联机桥权限。先审核来源及代码，在仓库根目录从已审核的同级检出生成，更新本页来源与摘要，并执行触摸测试。启动时不从网络获取更新。

```sh
python - <<'PY'
from pathlib import Path
import gzip, hashlib
data = Path('../Blackmi-os/client/Blackmi_ESP_Workspace_2.html').read_bytes()
assert 0 < len(data) <= 2097152
packed = gzip.compress(data, compresslevel=9, mtime=0)
assert gzip.decompress(packed) == data
print(hashlib.sha256(data).hexdigest(), len(packed))
Path('vendor/blackmi/blackmi.html.gz').write_bytes(packed)
PY
python tests/workspace_touch.py
```

编译并核对目标分区容量。空槽启动、安装自定义版本、两版间回滚和清除自定义版本后的恢复需在测试板验收。
