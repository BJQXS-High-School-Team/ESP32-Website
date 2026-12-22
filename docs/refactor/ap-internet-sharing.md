# S3 热点共享上网修复

日期：2026-12-19（Asia/Shanghai），2026-12-20 增补门户别名映射。修改前 S3 显式关闭 IP_FORWARD，热点客户端只能访问 S3 本地服务。当前代码已补齐 IPv4 共享上网；尚未完成整板验收。

## 网络路径

热点客户端（192.168.4.x，网关 192.168.4.1）→ S3 AP NAPT → S3 SDIO（10.7.0.2）→ C5 SDIO（10.7.0.1）NAPT → C5 STA DHCP 地址 → 上级网络。回包在两片芯片上依次反向转换，最终经 S3 AP 返回客户端。

S3 使用 WIFI_MODE_APSTA：AP 负责本地热点，STA 是可选的板上主动出站第二出口；AP 客户端的上网数据面仍经 S3 NAPT 和 C5。C5 保持 WIFI_MODE_STA。使用两端现有 lwIP 数据通道；客户端的大流量走协议栈转发，不为 AP 客户端逐连接建立 HTTP/TCP 代理。S3 本机默认路由仍由 C5 保持，本地门户流量直接留在 S3。

## 实现与恢复

- 两种 S3 配置均启用 IP_FORWARD/IPV4_NAPT，禁用 S3 主动端口映射。构建策略同时核对无线角色、NAT 和 DHCP 接口引用。
- `ap_router.cpp` 在 AP 启动前配置 DHCP 网关/DNS。C5 有有效租约和默认路由后启用 AP NAPT；上行断开或 DHCP 地址变化时撤销旧 NAPT，再按新状态启用。`link_service` 以 C5 ready、租约和链路 started 判断能否提供 NAPT，不因 S3 STA 事件借走默认路由而误关闭转发；STA 事件与 `C5Netif::refreshRoute` 会把默认路由归还 C5。
- 状态/DNS 每 500ms 快照时更新，稳定状态不重复创建 NAT 表，也不增加每包的应用任务调用。
- 捕获服务成功启动且劫持启用时，DHCP 通告 S3 AP 自己的 `192.168.4.1` 作为主/备 DNS，使客户端查询进入 `CaptureDns`；默认只把 `www.iflytek.com` A 查询指回热点。管理员在 2026-12-21 网关版本开启可选 `DomainPolicy` 域名白名单后，最多 32 条白名单后缀中命中的非 quiet A 查询也返回 AP 地址；未命中查询仍经本地转发器送往 C5 学到的 DNS（失败回退 `223.5.5.5`）。日志不可用、DNS/TLS 监听或任务启动失败时，撤销劫持并恢复公共 DNS。不使用劫持时，DHCP 优先通告 C5 学到的 IPv4 主/备用 DNS，过滤 AP 本地子网、SDIO 私网、回环、链路本地与组播等不可用地址；缺失时用 1.1.1.1/8.8.8.8。公共解析器的可达性取决于上级网络。
- DHCP 租约为 120 秒（当前 IDF 的单位是 60 秒，因此设置值为 2），让已连接终端在续租时获得新 DNS。DNS 更新不会主动断开 Wi-Fi；新固件首次使用或换上级网络后，终端重新连接热点可立即获取当前配置。
- 暂时掉线时保留最近通告的 DNS；NAT API 或 DHCP DNS 更新失败会在后续轮询重试。API 状态 `c5link.ap_internet` 表示 S3 已启用转发，不代表上游互联网探测成功。

实现入口：`firmware/s3/main/ap_router.cpp`、`main.cpp`、`link_service.cpp`、`capture_service.cpp`，以及 `src/CaptureDns.cpp`、`src/DomainPolicy.cpp`。捕获开启时默认仅针对 `www.iflytek.com` 劫持与本地转发，不是默认全域名劫持；管理员可选择开启白名单，使列名域名在 DNS 指回 AP 并通过 HTTP 网关或（在无原生 HTTPS 凭证、旧 TLS 嗅探拥有 443 时）SNI 原始中继访问。`www.iflytek.com/<path>` 与 `192.168.4.*/<path>` 由 `PortalHost` 统一归到同一鉴权门户，根 `/` 是桌面，`/web` 是登录后的同源网关输入页。HTTP/HTTPS 的端口占用、旧同步 TLS 栈限制和流式/兼容边界见 [捕获、代理和多出口](capture-proxy-egress.md) 与 [网关与域名白名单](gateway-domain-whitelist.md)。AP 共享本身仍是 IPv4 NAT；IPv6 共享、上级网关额外限制和全部隧道协议兼容性没有验收。S3 STA 是独立第二出口，不参与此 AP NAT 路径，也不为 AP 客户端提供独立 DNS。

## 本机验证

```powershell
./build.ps1 s3
./build.ps1 s3-ab
./build.ps1 c5
python tests/host/run_tests.py
python tests/host/run_tests.py --sanitize ap_router sdio_transport proto_codec c5link_core proto_data essl_credit
python tests/host/test_ap_lwip.py
python tests/host/test_ap_lwip.py --sanitize
```

历史基线：最初三镜像构建和无线策略检查通过（当时 39/39）；捕获/多出口增补后 40/40；2026-12-20 门户别名修正后 41/41。2026-12-21 加入网关、Cookie 和域名白名单后全量 **43/43 组**通过（`host-gateway-full.log`），重点 sanitizer 6/6；其中 `ap_router` 仍为 85 项，覆盖 DNS 通告/恢复，`domain_policy` 覆盖白名单归一化、后缀边界、容量、删除/往返。此轮没有重跑独立的 lwIP 包往返实验，也没有实板验收。所有新增网络路径仍按实板清单验收，不能由主机结果替代。

`test_ap_lwip.py` 使用本机安装的 IDF 5.5 实际 lwIP 源码，以两个隔离进程分别保存 S3/C5 路由和 NAT 表。通过 324 项检查验证 TCP SYN/SYN-ACK、UDP、ICMP Echo 的两跳转换和回程、校验和、TTL、未请求入站包及 NAT 重建。同一测试的 ASan/UBSan 检查也通过。该测试不经过 Wi-Fi/SDIO，不能作为实板联网或性能结论。主机专用配置中的上游 `tcp.c` 有一处 type-limits 警告，已保留在日志中。

镜像、摘要与日志见 [native-validation.json](native-validation.json)。本轮未修改原有 factory/LittleFS 布局，未写入或擦除设备。

## 实板验收

1. 核实固件与分区布局，使用对应 S3 镜像和匹配的 C5 SDIO 固件。factory 设备不能直接刷入 A/B 分区表。
2. 连接 S3 热点，确认客户端获得 192.168.4.x、网关 192.168.4.1，以及可达 DNS；保留本地门户访问。
3. 在门户配置 C5 上级 Wi-Fi。确认 C5 获取 DHCP，`/api/status` 的 `sta.connected` 和 `c5link.ap_internet` 为 true。关闭客户端移动数据、VPN 或其它外网出口，避免误判。
4. 在热点客户端分别测试 DNS、外网 IPv4 和真实 HTTPS 下载。记录客户端、目标、耗时和错误；只测 S3 本地页面不覆盖此路径。
5. 断开 C5 上行，本地门户仍应可用；恢复连接和更换上级 Wi-Fi 后重试 DNS/HTTPS。必要时重新连接热点以更新 DHCP DNS。
6. 多终端持续下载并保留监控数据，检查丢包、复位、堆余量及 20 MHz/4-bit 实际吞吐。本轮没有实测网速或硬件上限结论。
