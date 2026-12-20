#pragma once
#include "NativeText.h"

// 二维码生成器（qrcode-generator 1.4.4，Kazuhiko Arase，MIT），原样打包进固件：
// 扫码登录要在页面上画二维码，而热点里的设备没有公网，引不了 CDN。
// 只用了 qrcode(typeNumber, level) / addData / make / isDark / getModuleCount。
extern const char kQrScript[];
