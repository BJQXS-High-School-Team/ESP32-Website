# S3 原生 ESP-IDF 固件

本目录包含可编译的原生应用，入口是 `main/main.cpp`。模型 HTTPS、AI/Agent 流式服务和云同步已接入；不再是仅启动和打印状态的骨架。完整功能与证据见 [原生移植状态](../../docs/refactor/native-idf-status.md)。

## Blackmi OS 启动

首次安装后，登录桌面并点击 Blackmi OS 即可。S3 在 0 号槽为空时使用[内置客户端](../../vendor/blackmi/README.md)，不依赖另一个仓库或首次联网下载。若已使用管理员工具部署过客户端，仍以该版本为准。无需重刷 C5。

## 构建与主机验证

在工作区根目录使用 PowerShell：

```powershell
./build.ps1 s3
./build.ps1 c5
./build.ps1 s3-ab
python tests/host/run_tests.py
python tests/host/test_ap_lwip.py
python tests/host/run_tests.py --sanitize http_chunk http_range monitor_core music_json
python tests/host/test_s3_http_bench.py
```

构建脚本使用本机 ESP-IDF 5.5 环境，并核对最终应用组件的无线模式。主机 C++ 测试需要支持 C++20 的 GCC；检测到旧 Windows GCC 时，运行器使用已经安装的 WSL GCC。未安装 WSL/新编译器时会报错，跳过不能算通过。

| 配置 | 镜像 | 存储布局 |
|---|---|---|
| s3 | build/website_s3_native.bin | 5 MiB factory，LittleFS 从 0x520000 开始，USB 更新 |
| s3-ab | build-ab/website_s3_ab.bin | 双 5 MiB app 槽，签名上传与回滚，LittleFS 改偏移 |
| c5 | ../c5/build/esp32c5_coproc.bin | C5 独立固件 |

旧 4 MiB 机型升级到 5 MiB 布局或从 factory 切换 A/B 都会移动 LittleFS；必须先备份并准备恢复，不能直接把分区表刷到现有数据上。本次工作没有执行烧录、重分区或擦除。

## 运行

S3 仅运行 AP，默认本机地址为 `192.168.4.1`；C5 负责上行 Wi-Fi，S3 的外连经过 SDIO netif。首次启动随机生成 AP 密码并只在串口打印一次。连接 AP 后访问门户，首次创建管理员，在设置中配置 C5 上行和所需服务凭据。

- 在线音乐：`/music`，支持登录、二维码/Cookie、搜索、歌单、歌词、PSRAM 缓存和 HTTP Range 播放。音乐账户修改需要管理员权限。
- 浏览器本地文件播放器：`/music/local`。
- 模型 HTTPS：需要有效配置、C5 上行、SNTP 时间和有效服务端证书；不跳过证书校验。
- 门户 HTTPS：离线向 `portal_tls` NVS 命名空间 provision `cert` 与 `key`。配置后不自动降级为 HTTP。管理员访问 `/ca.crt` 可下载本机公开证书。
- A/B OTA：离线将 P-256 公钥 provision 到 `desktop/ota_pub`，使用 `tools/sign_s3_ota.py` 为 A/B 镜像生成签名，再通过 `/ota` 上传。私钥由镜像签发者离线保存。

## 硬件验收

本机编译和主机测试不等于实板成功。尚需同板确认 S3/C5 身份、现有分区、SDIO、配网、模型与音乐服务、存储恢复、OTA 回滚及长期稳定性。吞吐、P95/P99、PSRAM/DMA 余量和 40 MHz 的收益需要实测，具体步骤见 [性能与硬件验收](../../docs/refactor/native-hardware-validation.md)。

20 MHz/4-bit 的能力协商、批量传输、信用背压与配对升级限制见 [性能优化记录](../../docs/refactor/sdio-20mhz-performance.md)。最新镜像摘要和本机验证见 [native-validation.json](../../docs/refactor/native-validation.json)。AP 客户端访问本地 S3 不经过 SDIO；已接入 AP 客户端经 SDIO/C5 共享 IPv4 上网，含 DHCP DNS 和断线撤销；见 [热点共享上网](../../docs/refactor/ap-internet-sharing.md)。实板上网仍待验证。