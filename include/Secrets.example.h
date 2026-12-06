#pragma once

// Copy this file to include/Secrets.h and fill in your own values.
// Secrets.h is gitignored, so the key never reaches the repository.
//
//   copy include\Secrets.example.h include\Secrets.h     (Windows)
//   cp include/Secrets.example.h include/Secrets.h       (macOS / Linux)
//
// You can also skip this file entirely and paste the key into the device config
// page (/setup) - it is stored in NVS and overrides this compile-time default.
//
// Third option, no extra file: append -DAI_API_KEY=\"user_...\" to build_flags in
// platformio.ini. Config.h guards its empty default with #ifndef, so the flag
// wins. /api/status reports which source is in use as ai.source.

#define SECRET_AI_API_KEY "user_REPLACE_WITH_YOUR_OWN_KEY"

// DeepSeek 官方通道（/ai 的通道下拉里那一项）。和上面一样，只在没有 NVS key
// 时生效；NVS 里对应字段是 aikey/keyds（/setup 页写入）。
#define SECRET_DEEPSEEK_API_KEY "sk-REPLACE_WITH_YOUR_OWN_KEY"

// 云同步的设备令牌（Phase 6.8）。在服务器上用
//   python3 /opt/esp32-cloud/cloud/main.py --data /var/lib/esp32-cloud \
//       device-add <账号> --name board1
// 签发，只在签发那一次显示。板上只存这一串；服务器存的是它的 sha256，
// 所以它泄了只能吊销这一台（`device-revoke <id>`），不用改整台服务器。
// 留空时 /api/cloud 报 configured:false，其余功能照常当本地设备用。
#define SECRET_CLOUD_DEVICE_TOKEN ""
