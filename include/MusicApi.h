#pragma once

#include "NativeText.h"
#include <memory>

#include "PsramString.h"

// 网易云音乐的最小客户端：weapi 加密、Cookie 落盘、单槽音频缓存。
//
// 为什么要放在板子上：成品固件的 AP 客户端没有公网出口（见 pcb env 的
// CAPTURE_NAPT=0），浏览器既登录不了网易、也放不了 CDN 上的音频。所以整个
// 流程都由板子代跑——登录、搜索、解析播放地址、取歌词、把音频字节代取回来，
// 浏览器只跟板子说话。
//
// 持久化：只有 Cookie 落 LittleFS（"mucookie"），重启后仍是登录态。音频缓存
// 整首放在 PSRAM 里，不写 flash——写完就播，掉电即失，这是有意的取舍：
// 单分区 6 MB 装不下几首歌，而 LittleFS 的擦写会把下载时间拉长一倍。
namespace MusicApi {

void begin();   // 读回 Cookie，首次访问时验证账号
bool poll();    // 正在下载时让 loop 更快地再次调度
bool available();

// ---- 登录态 ----
bool loggedIn();
void clearCookie();         // 内存 + 磁盘一起清
String accountJson();       // {"logged_in":true,"nick":"…","uid":…}

// 手机号 + 密码。密码在板上 md5 之后再发，和网页端的行为一致。
bool loginPhone(const String& phone, const String& password, String& err);
bool logout(String& err);

  // 从浏览器粘贴 Cookie 登录（手机号登录被风控挡掉时的退路）。
  bool importCookie(const String& cookie, String& err);

// 扫码登录：拿编号 → 页面画码 → 轮询（800 过期 / 801 等扫 / 802 已扫待确认 /
// 803 成功）。803 后核对账号再保存。
bool qrCreate(String& key, String& err);
int qrPoll(const String& key, String& cookie, String& msg, String& err);
bool adoptCookie(const String& raw, String& err);
// ---- 检索 ----
// 返回页面直接能用的 JSON 数组：[{id,name,artist,album,dur}]
bool search(const String& keyword, int offset, bool& more, String& json, String& err);

bool recommendedPlaylists(String& json, String& err);
bool playlistPage(const String& id, int offset, String& json, String& err);

// ---- 播放准备 ----
// 解析播放地址与歌词，一并发给页面：
// {"ok":true,"size":N,"lrc":"[00:01.20]…","trial":false}
bool prepare(const String& id, PsramString& out, String& err);

// ---- 音频缓存（单槽，PSRAM）----
bool startCache(const String& id, const String& title, String& err);
String cacheStateJson();    // {"state":"idle|downloading|ready|error",…}
void dropCache();

// A response holds its own reference. Only bytes [0, received) are immutable.
struct AudioView {
  std::shared_ptr<const uint8_t> data;
  size_t received = 0;
  size_t total = 0;
  uint32_t generation = 0;
};
AudioView audioView(const String& id);

}  // namespace MusicApi
