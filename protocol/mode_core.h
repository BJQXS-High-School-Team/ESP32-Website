// 两种运行模式（BOOT 键切换），以及它们各自的 AP 第三段。
//
// 出厂行为是「DNS 劫持」：板子起 AP，DNS 把 www.iflytek.com 指到 AP 地址，
// 页面里的链接也都写成那个域名 —— 演示时地址栏看不出是一块板子。
//
// 另一种是「局域网直连」：板子接进上游路由器，你和板子在同一网段，直接敲
// 它的 IP 就能用；DNS 不再通配，所有查询照实转给上游解析器。这时 AP 网段
// 也要换掉（192.168.40.0/24），否则它会和家用的 192.168.4.0/24 撞车。
//
// 为什么这段是纯 C 且单独一个文件：模式的取值、文本、第三段号码三者必须
// 对得上，而对不上的后果是"切了模式、网段没变"这种要么看不出、要么很难
// 复核的现象。宿主测试把它钉死，固件两端（S3 与 C5）都能编。
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  APP_MODE_HIJACK = 0,  // DNS 通配 + AP 192.168.4.1（出厂）
  APP_MODE_LAN = 1,     // DNS 转上游 + AP 192.168.40.1
} app_mode_t;

#define APP_MODE_AP_OCTET_HIJACK 4
#define APP_MODE_AP_OCTET_LAN 40

// "hijack" / "lan"：写进 NVS、写进 /api/mode，也是页面上的 value。
const char* app_mode_text(app_mode_t m);

// 一句话中文说明，给串口日志和页面用。
const char* app_mode_cn(app_mode_t m);

// 解析 "hijack"/"lan"（大小写不敏感、允许首尾空白）。越界、空、未知一律
// 返回 false 且不写 *out：调用方宁可保留旧值，也不要被半个词改掉模式。
bool app_mode_parse(const char* text, size_t len, app_mode_t* out);

// AP 地址的第三段。取值只由模式决定，不接受"随便给个数"。
uint8_t app_mode_ap_octet(app_mode_t m);

// 短按 BOOT 做的事：来回切。未知值当作劫持（出厂状态）。
app_mode_t app_mode_toggle(app_mode_t m);

#ifdef __cplusplus
}  /* extern "C" */
#endif
