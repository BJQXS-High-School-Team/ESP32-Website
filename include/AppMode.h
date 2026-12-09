// 板子的运行模式（DNS 劫持 / 局域网直连），以及"清空全部板内存储"。
//
// 两种模式的差别不只是 DNS：AP 的网段跟着模式走（192.168.4.1 与
// 192.168.40.1），页面里的绝对链接也跟着走 —— 劫持模式下链接写成
// http://www.iflytek.com（地址栏看起来就是那个网站），局域网模式下必须写成
// 板子真实的 IP，否则你直接敲板子 IP 打开页面，点任何链接都会走到一个
// 解析不出来的域名上。
//
// 模式存在 NVS 的 netcfg 命名空间（键 mode）。切换一律重启：AP 网段换掉要
// 重新 softAPConfig，DNS 要换应答策略，而半途状态是"AP 在新网段、DHCP 还在
// 老网段"这类最难查的东西。
#pragma once

#include <Arduino.h>

#include "mode_core.h"

namespace AppMode {

// 读 NVS，落定本次开机的模式。必须在 NetManager::begin() 之前调用。
void begin();

app_mode_t mode();
const char* name();  // "hijack" / "lan"
const char* cn();    // 一句中文说明

inline bool lan() { return mode() == APP_MODE_LAN; }

// 写 NVS（不改网络）。返回是否写成功；模式没变也返回 true。
bool set(app_mode_t m);

// 从 "hijack"/"lan"（大小写不敏感）解析后设置。看不懂就不动，返回 false。
bool setFromText(const String& text);

// 短按 BOOT：存盘 + 打印，然后重启由调用方决定。
app_mode_t toggle();

// 页面上那些绝对链接实际该指向哪儿：
//   劫持模式  -> SITE_ORIGIN（www.iflytek.com，靠 DNS 落到 AP）
//   局域网    -> 已连上游时的真实 IP；没连上游时用 AP 地址
String origin();

// 清空全部板内存储：NVS 整块擦掉 + LittleFS 格式化，然后重启。
// 调用前会先把要说的话写进日志，因为重启之后它就不在了。
void wipeAllAndRestart(const char* why);

// 同一个动作，但先让出一条路：/api/mode 得先把 JSON 写回浏览器，擦完盘那块
// socket 也跟着没了。延迟 1 s 执行，主循环里由 poll() 兑现。
void wipeSoon(const char* why);
void restartSoon(const char* why);

// 主循环里调。没有挂起的动作时就是一次比较。
void poll();

}  // namespace AppMode
