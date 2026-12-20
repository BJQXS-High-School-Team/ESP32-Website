#pragma once

#include "NativeText.h"

// /music —— 网易云播放器页面：登录、搜索、播放、歌词。
//
// 音频不是从浏览器直接去 CDN 取，而是板子先缓存到 LittleFS、再由 /api/music/file
// 直出：成品固件的 AP 客户端没有公网出口（CAPTURE_NAPT=0），浏览器连不上网易。
namespace MusicPage {
String html();
}
