#include "MusicApi.h"
#include "MusicJson.h"
#include "Config.h"
#include "StorageService.h"

#if STORAGE_FLASH_ENABLED
#include <unistd.h>
#endif
#include <cJSON.h>
#include "native_io.h"
#include <esp_random.h>
#include <memory>
#include <mutex>
#include <mbedtls/aes.h>
#include <mbedtls/base64.h>
#include <mbedtls/md5.h>
#include <mbedtls/rsa.h>

#include "PsramJson.h"

// ---- 网易云 web 端的 weapi 约定（公开算法，网页端自己也是这么发的） ----
//
// JSON → AES-CBC(key="0CoJUm6Qyw8W8jud", iv="0102030405060708") → base64
//      → AES-CBC(key=secret, iv) → base64 = params
//      RSA-1024(N, e=65537) 加密 secret 的反序 = encSecKey
// POST https://music.163.com/weapi/<path>?csrf_token=…
//
// 每次请求换一个 secret：16 位随机可打印字符，只活在这一条请求里。
namespace {

constexpr const char* kHost = "music.163.com";
constexpr uint16_t kPort = 443;
constexpr const char* kAesKey = "0CoJUm6Qyw8W8jud";
constexpr const char* kIv = "0102030405060708";

// 网易云首页那对公开的 RSA 参数，服务端只拿它护住 secret，不做身份校验。
constexpr const char* kRsaN =
    "00e0b509f6259df8642dbc35662901477df22677ec152b5ff68ace615bb7b725152b3ab17a876aea8a5aa76d2e41762"
    "9ec4ee341f56135fccf695280104e0312ecbda92557c93870114af6c9d05c4f7f0c3685b7a46bee255932575cce10b"
    "424d813cfe4875d3e82047b97ddef52741d546b8e289dc6935b3ece0462db0a22b8e7";
constexpr const char* kRsaE = "010001";

constexpr const char* kCookieFile = "mucookie";
// 音频只放 PSRAM，不再落 flash：一首 4.7 MB 的歌写 LittleFS 要擦页、要
// 同步，光落盘就吃掉一截下载时间，单分区也经不起几首。这两个名字留着，
// 是为了把老固件写下的文件清掉。
constexpr const char* kLegacyCacheFile = "/music.bin";
constexpr const char* kLegacyMetaFile = "musicmeta";
constexpr const char* kUserAgent =
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) "
    "Chrome/131.0 Safari/537.36";

struct Reply {
  int status = 0;
  String headerBlock;  // 原样保留，登录要从这里捞 Set-Cookie
  PsramString body;
  size_t declared = 0;
  bool chunked = false;
};

enum CacheState { kIdle = 0, kDownloading, kReady, kError };

struct CacheJob {
  CacheState state = kIdle;
  TlsStream* client = nullptr;
  String host;
  String path;
  String title;
  String id;
  size_t total = 0;
  size_t got = 0;
  uint32_t started = 0;
  uint32_t progressed = 0;
  uint32_t reads = 0;
  uint8_t retries = 0;  // 断流重连次数
  String error;
};

String g_cookie, g_uid, g_nick, g_qrKey, g_qrCookies, g_trackId, g_trackUrl;
bool g_stored = false;
uint32_t g_verifiedAt = 0;
using Json = std::unique_ptr<cJSON, decltype(&cJSON_Delete)>;
Json parse(const PsramString& body) {
  return Json(cJSON_ParseWithOpts(body.c_str(), nullptr, true), cJSON_Delete);
}
const cJSON* member(const cJSON* obj, const char* key) {
  return cJSON_GetObjectItemCaseSensitive(obj, key);
}
String str(const cJSON* item) {
  return cJSON_IsString(item) ? String(item->valuestring) : String();
}
bool digits(const String& s) {
  if (!s.length() || s.length() > 15 || s[0] == '0') return false;
  for (size_t i = 0; i < s.length(); ++i) if (s[i] < '0' || s[i] > '9') return false;
  return true;
}
String decimalId(const cJSON* v) {
  String s = cJSON_IsNumber(v) ? String(v->valuedouble, 0) : str(v);
  return digits(s) ? s : String();
}
int resultCode(const cJSON* doc) {
  const auto* code = member(doc, "code");
  return cJSON_IsNumber(code) ? code->valueint : str(code).toInt();
}
// QR polling must never replace a working account until the candidate is verified.
struct CookieScope {
  String saved;
  explicit CookieScope(const String& candidate) : saved(g_cookie) { g_cookie = candidate; }
  ~CookieScope() { g_cookie = saved; }
};
CacheJob g_job;
// HTTP owns selection and file serving. loop() advances TLS downloads independently.
std::recursive_mutex g_cacheMutex;
using CacheLock = std::lock_guard<std::recursive_mutex>;

// 整首歌躺在 PSRAM 里。ps_malloc 走外部 SPIRAM 堆，internal RAM 留给 TLS
// 和 socket；拿不到连续块就报错，绝不退化回写 flash。
std::shared_ptr<uint8_t> g_audio;
uint32_t g_generation = 0;
size_t g_audioCap = 0;
uint32_t lastAudioUse = 0;

void freeAudio() {
  g_audio.reset();
  g_audioCap = 0;
}

// 只增不减：断点续传时缓冲里已经有前半段，重新分配会把它们冲掉。
bool allocAudio(size_t bytes) {
  if (g_audio && g_audioCap >= bytes) return true;
  freeAudio();
  // Keep room for a maximum portal upload, JSON and task-owned snapshots.
  const size_t available = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
  if (bytes > heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) || bytes > available || available - bytes < 512 * 1024) return false;
  g_audio.reset(static_cast<uint8_t*>(ps_malloc(bytes)), free);
  if (!g_audio) return false;
  g_audioCap = bytes;
  return true;
}

void ensureCookieLoaded();  // 定义在 loadCookie 旁边


// ------------------------------- 小工具 ------------------------------------

String md5Hex(const String& text) {
  unsigned char digest[16];
  mbedtls_md5(reinterpret_cast<const unsigned char*>(text.c_str()), text.length(), digest);
  static const char* kHex = "0123456789abcdef";
  String out;
  out.reserve(32);
  for (unsigned char c : digest) {
    out += kHex[c >> 4];
    out += kHex[c & 0x0f];
  }
  return out;
}

String base64Encode(const uint8_t* data, size_t len) {
  size_t cap = 0;
  mbedtls_base64_encode(nullptr, 0, &cap, data, len);
  if (cap == 0) return String();
  std::unique_ptr<uint8_t[]> buf(new (std::nothrow) uint8_t[cap]);
  if (!buf) return String();
  size_t written = 0;
  if (mbedtls_base64_encode(buf.get(), cap, &written, data, len) != 0) return String();
  return String(reinterpret_cast<const char*>(buf.get()), written);
}

// AES-128-CBC + PKCS#7，和网页端使用的 CryptoJS 默认模式一致。
bool aesCbc(const char* key, const uint8_t* in, size_t len, String& out) {
  mbedtls_aes_context ctx;
  mbedtls_aes_init(&ctx);
  const int rc = mbedtls_aes_setkey_enc(&ctx, reinterpret_cast<const unsigned char*>(key), 128);
  if (rc != 0) {
    mbedtls_aes_free(&ctx);
    return false;
  }
  const size_t outLen = ((len / 16) + 1) * 16;
  std::unique_ptr<uint8_t[]> buf(new (std::nothrow) uint8_t[outLen]);
  if (!buf) {
    mbedtls_aes_free(&ctx);
    return false;
  }
  memcpy(buf.get(), in, len);
  const uint8_t pad = static_cast<uint8_t>(outLen - len);
  memset(buf.get() + len, pad, pad);
  uint8_t iv[16];
  memcpy(iv, kIv, 16);
  const int a = mbedtls_aes_crypt_cbc(&ctx, MBEDTLS_AES_ENCRYPT, outLen, iv,
                                      buf.get(), buf.get());
  mbedtls_aes_free(&ctx);
  if (a != 0) return false;
  out = base64Encode(buf.get(), outLen);
  return !out.isEmpty();
}

// 浏览器每次访问 music.163.com 都带一个 __csrf，登录时 URL 里的 csrf_token
// 必须和它一致，否则服务端直接按"环境异常"拒掉。板子第一次上来没有这个 Cookie，
// 这里先造一个：之后服务端在响应头里给真的，patchCookieFromHeaders 会换掉它。
String ensureCsrf() {
  const int at = g_cookie.indexOf("__csrf=");
  if (at >= 0) {
    const int end = g_cookie.indexOf(';', at);
    return g_cookie.substring(at + 7, end < 0 ? g_cookie.length() : end);
  }
  static const char* kHex = "0123456789abcdef";
  String csrf;
  csrf.reserve(32);
  for (int i = 0; i < 4; ++i) {
    uint32_t word = esp_random();
    for (int b = 0; b < 8; ++b) {
      csrf += kHex[(word >> 28) & 0x0f];
      word <<= 4;
    }
  }
  g_cookie += g_cookie.isEmpty() ? String("__csrf=") + csrf : String("; __csrf=") + csrf;
  return csrf;
}

String randomSecret() {
  static const char kAlphabet[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
  String out;
  out.reserve(16);
  for (int i = 0; i < 16; ++i) out += kAlphabet[esp_random() % (sizeof(kAlphabet) - 1)];
  return out;
}

// 网易云首页那对公开参数的模数是 1024 位：反序的 secret 放在 128 字节块的最后
// 16 字节，前面补零，再做裸 RSA 公钥运算（PKCS#1 v1.5 填充位为 0）。
// 注意块长必须正好等于密钥长度：mbedtls 的 rsa_public 按密钥长度读输入，多给
// 或少给都会失败或被截断。
String rsaEncryptSecret(const String& secret) {
  if (secret.length() != 16) return String();
  constexpr size_t kBlock = 128;
  uint8_t message[kBlock];
  memset(message, 0, sizeof(message));
  for (size_t i = 0; i < 16; ++i) message[kBlock - 1 - i] = static_cast<uint8_t>(secret[i]);

  mbedtls_rsa_context rsa;
  mbedtls_rsa_init(&rsa);
  mbedtls_mpi n;
  mbedtls_mpi e;
  mbedtls_mpi_init(&n);
  mbedtls_mpi_init(&e);
  bool ok = false;
  uint8_t output[kBlock];
  do {
    if (mbedtls_mpi_read_string(&n, 16, kRsaN) != 0) break;
    if (mbedtls_mpi_read_string(&e, 16, kRsaE) != 0) break;
    if (mbedtls_rsa_import(&rsa, &n, nullptr, nullptr, nullptr, &e) != 0) break;
    if (mbedtls_rsa_complete(&rsa) != 0) break;
    if (mbedtls_rsa_get_len(&rsa) != kBlock) break;
    if (mbedtls_rsa_public(&rsa, message, output) != 0) break;
    ok = true;
  } while (false);
  mbedtls_mpi_free(&n);
  mbedtls_mpi_free(&e);
  mbedtls_rsa_free(&rsa);
  if (!ok) return String();

  static const char* kHex = "0123456789abcdef";
  String hex;
  hex.reserve(kBlock * 2);
  for (uint8_t byte : output) {
    hex += kHex[byte >> 4];
    hex += kHex[byte & 0x0f];
  }
  return hex;
}

// 表单值里要放中文歌名，按 UTF-8 字节做百分号转义（只放过 RFC 3986 的 unreserved）。
String urlEncode(const String& in) {
  static const char* kHex2 = "0123456789ABCDEF";
  String out;
  out.reserve(in.length() * 3);
  for (size_t i = 0; i < in.length(); ++i) {
    const unsigned char c = static_cast<unsigned char>(in[i]);
    const bool keep = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                      (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~';
    if (keep) {
      out += static_cast<char>(c);
    } else {
      out += '%';
      out += kHex2[c >> 4];
      out += kHex2[c & 0x0f];
    }
  }
  return out;
}

// application/x-www-form-urlencoded 里 base64 只需要转义这三个字符。
String formEncode(const String& in) {
  String out;
  out.reserve(in.length() + 8);
  for (size_t i = 0; i < in.length(); ++i) {
    const char c = in[i];
    if (c == '+') out += "%2B";
    else if (c == '/') out += "%2F";
    else if (c == '=') out += "%3D";
    else out += c;
  }
  return out;
}

// ---------------------------------------------------------------------------
// 一条最小 HTTP/1.1 客户端。TlsStream 只给字节流，这里自己读状态行、
// 头、正文（Content-Length 或 chunked），因为登录要原样拿到 Set-Cookie。
// ---------------------------------------------------------------------------

bool readLine(TlsStream& client, String& line, uint32_t deadline) {
  line = "";
  while (int32_t(deadline - millis()) > 0) {
    if (!client.connected() && !client.available()) return false;
    if (!client.available()) {
      vTaskDelay(pdMS_TO_TICKS(2));
      continue;
    }
    const int c = client.read();
    if (c < 0) continue;
    if (c == '\n') {
      if (line.endsWith("\r")) line.remove(line.length() - 1);
      return true;
    }
    if (line.length() < 2048) line += static_cast<char>(c);
  }
  return false;
}

bool readBody(TlsStream& client, Reply& reply, size_t cap, uint32_t deadline) {
  reply.body.clear();
  if (reply.declared > cap) return false;
  char buf[768];
  for (;;) {
    size_t left = reply.declared;
    if (reply.chunked) {
      String line;
      if (!readLine(client, line, deadline)) return false;
      char* end;
      left = strtoul(line.c_str(), &end, 16);
      if (end == line.c_str()) return false;
      if (!left) return true;
      if (left > cap - reply.body.length()) return false;
    }
    const bool untilClose = !reply.chunked && !left;
    if (untilClose) left = cap;
    while (left) {
      if (int32_t(millis() - deadline) >= 0) return false;
      int avail = client.available();
      if (avail <= 0) {
        if (!client.connected()) return untilClose;
        delay(2);
        continue;
      }
      size_t want = left < sizeof(buf) ? left : sizeof(buf);
      if (size_t(avail) < want) want = avail;
      int got = client.read(reinterpret_cast<uint8_t*>(buf), want);
      if (got <= 0 || !reply.body.append(buf, got)) return false;
      left -= got;
    }
    if (!reply.chunked) return !untilClose;
    String crlf;
    if (!readLine(client, crlf, deadline) || crlf.length()) return false;
  }
}

bool httpRequest(const char* method, const String& path, const String& headers, const String& body,
                 Reply& reply, String& err, size_t cap = MUSIC_JSON_MAX) {
  TlsStream client;
  client.setTimeout(8);
  const uint32_t deadline = millis() + MUSIC_TIMEOUT_MS;
  // 上行（C5 的站点）在开机后的头几秒常还没起：第一次握手会直接失败，过一会
  // 就好。重试一次比让人怀疑整页坏了有用，也不需要页面加个重试按钮。
  bool connected = false;
  for (int attempt = 0; attempt < 2 && !connected; ++attempt) {
    if (attempt) delay(400);
    connected = client.connect(kHost, kPort);
  }
  if (!connected) {
    err = F("连不上网易云");
    return false;
  }
  client.printf("%s %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: %s\r\nAccept: */*\r\n"
                "Referer: https://music.163.com/\r\nAccept-Encoding: identity\r\n"
                "%s"
                "Content-Length: %u\r\nConnection: close\r\n\r\n",
                method, path.c_str(), kHost, kUserAgent, headers.c_str(),
                static_cast<unsigned>(body.length()));
  if (body.length() > 0) client.write(reinterpret_cast<const uint8_t*>(body.c_str()), body.length());

  String statusLine;
  if (!readLine(client, statusLine, deadline)) {
    err = F("没有响应");
    client.stop();
    return false;
  }
  if (statusLine.length() < 12) { err = F("网易云响应异常"); return false; }
  reply.status = atoi(statusLine.c_str() + 9);
  reply.headerBlock = "";
  reply.declared = 0;
  reply.chunked = false;
  for (;;) {
    String line;
    if (!readLine(client, line, deadline) || line.length() == 0) break;
    reply.headerBlock += line;
    reply.headerBlock += "\n";
    line.toLowerCase();
    if (line.startsWith("content-length:")) reply.declared = strtoul(line.c_str() + 15, nullptr, 10);
    else if (line.startsWith("transfer-encoding:") && line.indexOf("chunked") > 0) reply.chunked = true;
  }
  if (reply.status >= 400) {
    err = String(F("HTTP ")) + String(reply.status);
    client.stop();
    return false;
  }
  if (!readBody(client, reply, cap, deadline)) { err = F("网易云响应过大或传输中断"); return false; }
  client.stop();
  return true;
}

// 头的名字大小写没有保证（nginx 发 "Set-Cookie"，别处有 "set-cookie"），按
// ASCII 比一次前缀就够。
bool headerNamed(const String& line, const char* name) {
  const size_t len = strlen(name);
  if (line.length() <= len) return false;
  for (size_t i = 0; i < len; ++i) {
    const char a = line[i];
    const char b = name[i];
    if (a == ':' || b == ':') return false;
    if ((a | 0x20) != (b | 0x20)) return false;
  }
  return line[len] == ':' || line[len] == ' ';
}

// 从响应头里捡 Cookie。登录、刷新、登出都可能改写同一个名字，后来的覆盖先前的。
void patchCookieFromHeaders(const String& headerBlock) {
  int pos = 0;
  while (pos < static_cast<int>(headerBlock.length())) {
    int eol = headerBlock.indexOf('\n', pos);
    if (eol < 0) eol = headerBlock.length();
    String line = headerBlock.substring(pos, eol);
    pos = eol + 1;
    if (!headerNamed(line, "set-cookie")) continue;
    const int colon = line.indexOf(':');
    String value = line.substring(colon + 1);
    value.trim();
    const int semi = value.indexOf(';');
    if (semi > 0) value = value.substring(0, semi);
    const int eq = value.indexOf('=');
    if (eq <= 0) continue;
    const String name = value.substring(0, eq);
    if (name != "MUSIC_U" && name != "MUSIC_A" && name != "MUSIC_R_U" &&
        name != "MUSIC_A_T" && name != "MUSIC_R_T" && name != "__csrf" &&
        name != "NMTID") {
      continue;
    }
    // 先在 Cookie 串里找同名项替换，找不到就追加。
    String next;
    int cursor = 0;
    bool replaced = false;
    while (cursor < static_cast<int>(g_cookie.length())) {
      int end = g_cookie.indexOf(';', cursor);
      if (end < 0) end = g_cookie.length();
      String part = g_cookie.substring(cursor, end);
      part.trim();
      if (part.startsWith(name + "=")) {
        part = value;
        replaced = true;
      }
      if (part.length() > 0) {
        if (next.length() > 0) next += "; ";
        next += part;
      }
      cursor = end + 1;
    }
    if (!replaced) {
      if (next.length() > 0) next += "; ";
      next += value;
    }
    g_cookie = next;
  }
}

// 一条 weapi 请求。失败时 err 给人看。
bool weapiReply(const char* api, const String& jsonBody, Reply& reply, String& err, size_t cap) {
  const String secret = randomSecret();
  String first64, params;
  if (!aesCbc(kAesKey, reinterpret_cast<const uint8_t*>(jsonBody.c_str()), jsonBody.length(), first64) ||
      !aesCbc(secret.c_str(), reinterpret_cast<const uint8_t*>(first64.c_str()), first64.length(), params)) {
    err = F("加密失败");
    return false;
  }
  const String encSecKey = rsaEncryptSecret(secret);
  if (params.isEmpty() || encSecKey.isEmpty()) {
    err = F("加密失败");
    return false;
  }

  const String csrf = ensureCsrf();

  String headers;
  // 网页端每个请求都带着 os=pc（服务端据此判断是不是它认的客户端），没有这个
  // 某些接口会回 "环境异常"。
  String cookieHeader = g_cookie;
  if (cookieHeader.indexOf("os=") < 0) {
    cookieHeader = "os=pc; appver=2.9.7; " + cookieHeader;
  }
  if (!cookieHeader.isEmpty()) {
    headers = "Cookie: ";
    headers += cookieHeader;
    headers += "\r\n";
  }
  headers += "Content-Type: application/x-www-form-urlencoded\r\n";

  const String path = String("/weapi/") + api + "?csrf_token=" + csrf;
  String body = "params=";
  body += formEncode(params);
  body += "&encSecKey=";
  body += encSecKey;

  if (!httpRequest("POST", path, headers, body, reply, err, cap)) return false;
  patchCookieFromHeaders(reply.headerBlock);
  return true;
}

bool weapi(const char* api, const String& jsonBody, PsramString& out, String& err) {
  Reply reply;
  if (!weapiReply(api, jsonBody, reply, err, MUSIC_JSON_MAX)) return false;
  if (!out.assign(reply.body.c_str(), reply.body.length())) { err = F("响应内存不足"); return false; }
  return true;
}

// 从 "{\"a\":\"…\"}" 里取一个字段，够用就好的那种解析。
String field(const PsramString& json, const char* quotedKey) {
  PsramString tmp;
  if (!PsramJson::stringValue(json.c_str(), json.length(), quotedKey, tmp)) return String();
  return String(tmp.c_str());
}

long fieldNumber(const PsramString& json, const char* quotedKey) {
  long value = 0;
  if (!PsramJson::numberValue(json.c_str(), json.length(), quotedKey, value)) return 0;
  return value;
}

bool saveCookie() {
  StorageService& storage = StorageService::instance();
  if (!storage.mounted()) return false;
  if (g_cookie.isEmpty()) return storage.erase(kCookieFile) == STORAGE_OK;
  return storage.put(kCookieFile, g_cookie.c_str(), g_cookie.length()) == STORAGE_OK;
}

bool g_cookieLoaded = false;

void loadCookie() {
  StorageService& storage = StorageService::instance();
  if (!storage.mounted()) return;
  std::unique_ptr<char[]> buf(new (std::nothrow) char[MUSIC_COOKIE_MAX]);
  if (!buf) { g_cookieLoaded = false; return; }
  size_t len = 0;
  const auto status = storage.get(kCookieFile, buf.get(), MUSIC_COOKIE_MAX - 1, &len);
  g_cookieLoaded = status == STORAGE_OK || status == STORAGE_ERR_NOT_FOUND;
  if (status != STORAGE_OK) return;
  buf[len] = '\0';
  g_cookie = String(buf.get());
  g_stored = len > 0;
}

// A temporary mount or read failure can be retried on the next request.
void ensureCookieLoaded() {
  if (!g_cookieLoaded && g_cookie.isEmpty()) loadCookie();
}

// 音频地址来自 CDN（m7.music.126.net 一类），把 host 与 path 拆出来。
bool splitUrl(const String& url, String& host, String& path) {
  int start = url.indexOf("://");
  if (start < 0) return false;
  start += 3;
  const int slash = url.indexOf('/', start);
  if (slash < 0) return false;
  host = url.substring(start, slash);
  path = url.substring(slash);
  host.toLowerCase();
  if (!url.startsWith("https://") && !url.startsWith("http://")) return false;
  for (size_t i = 0; i < host.length(); ++i)
    if (!isalnum((unsigned char)host[i]) && host[i] != '.' && host[i] != '-') return false;
  return (host.endsWith(".music.126.net") || host.endsWith(".music.163.com")) &&
         path.indexOf('\r') < 0 && path.indexOf('\n') < 0 && path.indexOf(' ') < 0;
}

void resetCache() {
  deviceTrace("[music] resetCache (state=%d id=%s)\n", static_cast<int>(g_job.state),
                g_job.id.c_str());
  if (g_job.client) {
    g_job.client->stop();
    delete g_job.client;
    g_job.client = nullptr;
  }
  g_job.state = kIdle;
  g_job.id = g_job.title = "";
  g_job.total = 0;
  g_job.got = 0;
  g_job.error = "";
}

void failCache(const char* why) {
  deviceTrace("[music] cache failed: %s\n", why);
  if (g_job.client) {
    g_job.client->stop();
    delete g_job.client;
    g_job.client = nullptr;
  }
  freeAudio();
  g_job.state = kError;
  g_job.error = why;
}

// 老固件把音频写在 LittleFS 的 /music.bin，还用 musicmeta 记标题。缓存搬进
// PSRAM 之后这两样只会占着单分区、挡下载，顺手清掉。仅在文件系统已挂载时清理。
bool g_legacyChecked = false;

void cleanupLegacyStorage() {
  if (g_legacyChecked) return;
#if STORAGE_FLASH_ENABLED
  StorageService& storage = StorageService::instance();
  if (!storage.mounted()) return;  // 还没挂上，下次再试
  g_legacyChecked = true;
  if (access("/littlefs/music.bin", F_OK) == 0) {
    unlink("/littlefs/music.bin");
    deviceTrace("%s\n", "[music] removed legacy /music.bin");
  }
  storage.erase(kLegacyMetaFile);
#else
  // This build has no filesystem at all (see StorageService.h): nothing to clean.
  g_legacyChecked = true;
#endif
}

}  // namespace

// ============================ 对外接口 =====================================

namespace MusicApi {

void begin() {
  loadCookie();
  cleanupLegacyStorage();
  deviceTrace("[music] cache %u B (psram, %u B free)\n", static_cast<unsigned>(g_job.total),
                static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
}

bool available() { return StorageService::instance().mounted(); }
bool loggedIn() {
  ensureCookieLoaded();
  return g_uid.length() > 0;
}

// One bounded, account-scoped snapshot of ordered decimal IDs. No song JSON retained.
static PsramString playlistIds;
static String playlistKey, playlistTitle;

void clearCookie() {
  playlistKey = playlistTitle = "";
  playlistIds.clear();
  g_cookie = g_uid = g_nick = g_trackId = g_trackUrl = g_qrKey = g_qrCookies = "";
  g_cookieLoaded = true;
  g_stored = false;
  dropCache();
  saveCookie();
}

void escapeString(String& out, const String& text);
bool verifySession(String& err, bool& invalid);

String accountJson() {
  ensureCookieLoaded();
  String err;
  if (!g_cookie.isEmpty() && (!loggedIn() || millis() - g_verifiedAt > 600000u)) {
    bool invalid = false;
    if (!verifySession(err, invalid) && invalid) clearCookie();
  }
  String out = F("{\"ok\":true,\"logged_in\":");
  out += loggedIn() ? "true" : "false";
  out += F(",\"stored\":");
  out += g_stored ? "true" : "false";
  out += F(",\"nick\":\"");
  escapeString(out, g_nick);
  out += F("\",\"msg\":\"");
  escapeString(out, err);
  out += F("\",\"cache\":");
  out += cacheStateJson();
  out += "}";
  return out;
}

bool loginPhone(const String& phone, const String& password, String& err) {
  if (!digits(phone) || phone.length() != 11 || password.isEmpty()) {
    err = F("手机号和密码都要填");
    return false;
  }
  String json = F("{\"phone\":\"");
  json += phone;
  json += F("\",\"password\":\"");
  json += md5Hex(password);
  json += F("\",\"countrycode\":\"86\",\"rememberLogin\":\"true\"}");
  String candidate;
  {
    CookieScope scope("");
    PsramString reply;
    if (!weapi("login/cellphone", json, reply, err)) return false;
    if (fieldNumber(reply, "\"code\"") != 200) {
      err = field(reply, "\"message\"");
      if (!err.length()) err = F("登录失败，请使用扫码登录");
      return false;
    }
    candidate = g_cookie;
  }
  return adoptCookie(candidate, err);
}

// 只留板子认识的几个字段：页面粘贴的整串 Cookie 里常有 _ntes_nuid、JSESSIONID
// 这些与登录无关的东西，带着它们请求只是把浏览器的指纹抄了一份，没有好处。
String normalizeCookie(const String& raw) {
  String src = raw;
  src.replace("\r", ";");
  src.replace("\n", ";");
  const int lower = src.indexOf("cookie:");
  const int upper = src.indexOf("Cookie:");
  const int prefix = upper >= 0 ? upper : lower;
  if (prefix >= 0) src = src.substring(prefix + 7);
  String out;
  int pos = 0;
  while (pos < static_cast<int>(src.length())) {
    int end = src.indexOf(';', pos);
    if (end < 0) end = src.length();
    String item = src.substring(pos, end);
    item.trim();
    pos = end + 1;
    if (item.isEmpty()) continue;
    const int eq = item.indexOf('=');
    if (eq <= 0) continue;
    const String name = item.substring(0, eq);
    // MUSIC_A 这一族是扫码/匿名登录的令牌：folia-major 的 credentialCookies
    // 就是这六个，只收 MUSIC_U 会把扫码成功的 Cookie 全丢掉。
    if (name != "MUSIC_U" && name != "MUSIC_A" && name != "MUSIC_R_U" &&
        name != "MUSIC_A_T" && name != "MUSIC_R_T" && name != "__csrf" && name != "NMTID" &&
        name != "os") {
      continue;
    }
    if (!out.isEmpty()) out += "; ";
    out += item;
  }
  return out;
}

bool verifySession(String& err, bool& invalid) {
  Reply reply;
  if (!httpRequest("GET", "/api/nuser/account/get", "Cookie: " + g_cookie + "\r\n", "", reply, err))
    return false;
  auto doc = parse(reply.body);
  const auto* account = member(doc.get(), "account");
  const auto* profile = member(doc.get(), "profile");
  String uid = decimalId(member(account, "id"));
  String profileId = decimalId(member(profile, "userId"));
  int code = resultCode(doc.get());
  if (uid.isEmpty()) uid = profileId;
  if (code != 200 || !uid.length() || (profileId.length() && uid != profileId)) {
    invalid = code == 301 || code == 401 || (code == 200 && cJSON_IsNull(account) && !uid.length());
    err = invalid ? F("网易云登录已失效，请重新扫码") : F("暂时无法验证网易云账号，请稍后重试");
    return false;
  }
  g_uid = uid;
  g_nick = str(member(profile, "nickname"));
  g_verifiedAt = millis();
  return true;
}

bool importCookie(const String& raw, String& err) { return adoptCookie(raw, err); }

// ---- 扫码登录 ----
//
// 手机号登录会被网易的风控（-460）挡在板子的出口地址上；扫码这条路把「确认」
// 交给手机，板子只负责拿编号、画码、轮询。
//   1. login/qrcode/unikey  {"type":1}      → {"code":200,"unikey":"..."}
//   2. 页面把它画成 https://music.163.com/login?codekey=<unikey>
//   3. login/qrcode/client/login {key,type} → 801 等扫 / 802 已扫待确认 /
//      803 成功（回应里带 cookie）/ 800 过期
bool qrCreate(String& key, String& err) {
  CookieScope scope("");
  g_qrKey = "";
  PsramString reply;
  if (!weapi("login/qrcode/unikey", F("{\"type\":1}"), reply, err)) return false;
  const long code = fieldNumber(reply, "\"code\"");
  if (code != 200) {
    err = field(reply, "\"message\"");
    if (err.isEmpty()) err = F("拿不到二维码");
    err += " (";
    err += String(code);
    err += ")";
    return false;
  }
  key = field(reply, "\"unikey\"");
  if (!key.length() || key.length() > 256 || key != urlEncode(key)) {
    err = F("拿不到二维码编号");
    return false;
  }
  g_qrKey = key;
  g_qrCookies = g_cookie;
  return true;
}

// 返回 800/801/802/803；-1 表示请求本身失败（此时 err 有话说）。803 时 cookie
// 里是待验证的登录凭据。
int qrPoll(const String& key, String& cookie, String& msg, String& err) {
  if (!key.length() || key != g_qrKey) { err = F("二维码已更新，请重新扫码"); return -1; }
  CookieScope scope(g_qrCookies);
  String body = F("{\"key\":\"");
  body += key;
  body += F("\",\"type\":1}");
  PsramString reply;
  if (!weapi("login/qrcode/client/login", body, reply, err)) return -1;
  msg = field(reply, "\"message\"");
  cookie = field(reply, "\"cookie\"");
  const int code = static_cast<int>(fieldNumber(reply, "\"code\""));
  if (code == 803 && cookie.indexOf("MUSIC_U=") < 0) {
    // Set-Cookie 才是网易真正放票的地方（weapi() 已经把响应头并进 g_cookie）：
    // 803 的响应体里这两年经常什么都没有，票却在响应头里。
    if (g_cookie.indexOf("MUSIC_U=") >= 0 || (cookie.isEmpty() && g_cookie.indexOf("MUSIC_A=") >= 0)) {
      cookie = g_cookie;
      deviceTrace("[music] qr 803: ticket came from Set-Cookie (%u bytes)\n",
                    static_cast<unsigned>(g_cookie.length()));
    }
  }
  if (code == 803 && cookie.indexOf("MUSIC_U=") < 0) {
    // 2026-12-14 实测：扫完码 weapi 版的 803 只回 code/message，Ticket 藏在
    // 明文接口里。同一个 key 再问一次 /api/... 就能拿到 Cookie（前端那些
    // 项目走的就是这条，只是它们默认它也在 weapi 里）。
    deviceTrace("[music] qr 803, weapi reply %u bytes, no cookie; asking /api\n",
                  static_cast<unsigned>(reply.length()));
    String path = F("/api/login/qrcode/client/login?csrf_token=");
    path += ensureCsrf();
    Reply plain;
    String fallbackErr;
    if (httpRequest("POST", path,
                    F("Content-Type: application/json\r\nCookie: os=pc\r\n"), body, plain,
                    fallbackErr)) {
      const String alt = field(plain.body, "\"cookie\"");
      patchCookieFromHeaders(plain.headerBlock);
      if (alt.indexOf("MUSIC_U=") >= 0 || alt.indexOf("MUSIC_A=") >= 0) {
        cookie = alt;
        deviceTrace("%s\n", "[music] qr cookie came from the plain /api endpoint");
      } else if (g_cookie.indexOf("MUSIC_U=") >= 0 || (cookie.isEmpty() && g_cookie.indexOf("MUSIC_A=") >= 0)) {
        cookie = g_cookie;
        deviceTrace("%s\n", "[music] qr cookie came from the plain /api Set-Cookie");
      } else {
        deviceTrace("[music] /api also gave no cookie (%u bytes)\n",
                      static_cast<unsigned>(plain.body.length()));
      }
    } else {
      deviceTrace("[music] /api fallback failed: %s\n", fallbackErr.c_str());
    }
  }
  g_qrCookies = g_cookie;
  if (code == 800 || code == 803) g_qrKey = g_qrCookies = "";
  if (code < 800 || code > 803) {
    err = String(F("扫码状态异常，网易云返回 ")) + code;
    return -1;
  }
  return code;
}

bool adoptCookie(const String& raw, String& err) {
  const String next = normalizeCookie(raw);
  if (next.length() >= MUSIC_COOKIE_MAX ||
      (next.indexOf("MUSIC_U=") < 0 && next.indexOf("MUSIC_A=") < 0)) {
    err = F("登录凭据缺失或过长，请重新扫码");
    return false;
  }
  {
    CookieScope scope(next);
    bool invalid = false;
    if (!verifySession(err, invalid)) return false;
  }
  dropCache();
  g_trackId = g_trackUrl = g_qrKey = g_qrCookies = "";
  g_cookie = next;
  g_cookieLoaded = true;
  g_stored = saveCookie();
  return true;
}

bool logout(String& err) {
  PsramString reply;
  weapi("logout", "{}", reply, err);  // 失败也照常清本地，登出不该被网络卡住
  clearCookie();
  return true;
}

// {"result":{"songs":[{…}],…},"code":200}  →  页面要的数组
// Escape into a String, for the few KB search/state replies. PsramString's
// escaper exists for the multi-MB replies the workspace proxies handle; the
// search result is a couple of KB and does not need the copy.
void escapeString(String& out, const String& text) {
  for (size_t i = 0; i < text.length(); ++i) {
    const char c = text[i];
    if (c == '"' || c == '\\') {
      out += '\\';
      out += c;
    } else if (c == '\n') {
      out += F("\\n");
    } else if (c == '\r') {
      out += F("\\r");
    } else if (c == '\t') {
      out += F("\\t");
    } else if (static_cast<unsigned char>(c) < 0x20) {
      char b[8];
      snprintf(b, sizeof(b), "\\u%04x", static_cast<unsigned>(static_cast<unsigned char>(c)));
      out += b;
    } else {
      out += c;
    }
  }
}

static void appendSong(String& json, const cJSON* obj) {
  String id = decimalId(member(obj, "id")), name = str(member(obj, "name"));
  if (!id.length() || !name.length()) return;
  auto* ar = member(obj, "ar");
  if (!ar) ar = member(obj, "artists");
  String artist;
  const cJSON* a;
  cJSON_ArrayForEach(a, ar) {
    String label = str(member(a, "name"));
    if (label.isEmpty()) continue;
    if (artist.length()) artist += " / ";
    artist += label;
  }
  auto* album = member(obj, "al");
  if (!album) album = member(obj, "album");
  auto* dur = member(obj, "dt");
  if (!dur) dur = member(obj, "duration");
  if (json.length() > 1) json += ',';
  json += F("{\"id\":\"");
  json += id;
  json += F("\",\"name\":\"");
  escapeString(json, name);
  json += F("\",\"artist\":\"");
  escapeString(json, artist);
  json += F("\",\"album\":\"");
  escapeString(json, str(member(album, "name")));
  json += F("\",\"dur\":");
  json += String(cJSON_IsNumber(dur) ? dur->valueint / 1000 : 0);
  json += "}";
}

// Keep only one song tree alive at a time. IDs can exceed signed 32-bit long.
bool parseSongs(const PsramString& body, int offset, bool& more, String& json, String& err) {
  PsramJson::Span songs;
  bool array = PsramJson::containerSpan(body.c_str(), body.length(), "\"songs\"", songs)
               && body.c_str()[songs.start] == '[';
  PsramString meta;
  if (array) {
    const size_t end = songs.start + songs.length;
    meta.append(body.c_str(), songs.start);
    meta.append("[]");
    meta.append(body.c_str() + end, body.length() - end);
  }
  auto doc = parse(array ? meta : body);
  int code = resultCode(doc.get());
  const auto* result = member(doc.get(), "result");
  if (code == 301 || code == 401) {
    clearCookie();
    err = F("登录已过期，请重新扫码");
    return false;
  }
  if (code == -462 || code == -460 || code == 50000005 || code == 429) {
    err = F("网易云暂时限制了搜索，请稍后重试");
    return false;
  }
  if ((member(doc.get(), "code") && code != 200) || !cJSON_IsObject(result)) {
    err = String(F("搜索响应异常，网易云返回 ")) + code;
    return false;
  }
  auto* total = member(result, "songCount");
  json = "[]";
  if (!array || !cJSON_IsArray(member(result, "songs"))) {
    if (cJSON_IsNumber(total) && total->valuedouble == 0) return true;
    err = F("网易云没有返回歌曲列表");
    return false;
  }
  PsramJson::Span spans[MUSIC_SEARCH_LIMIT];
  const char* list = body.c_str() + songs.start;
  size_t count = PsramJson::objectSpans(list, songs.length, spans, MUSIC_SEARCH_LIMIT);
  more = count == MUSIC_SEARCH_LIMIT && (!cJSON_IsNumber(total) || offset + int(count) < total->valueint);
  doc.reset();
  json = "[";
  for (size_t i = 0; i < count; ++i) {
    Json song(cJSON_ParseWithLength(list + spans[i].start, spans[i].length), cJSON_Delete);
    if (!song) { err = F("无法解析歌曲信息"); return false; }
    const auto* obj = song.get();
    appendSong(json, obj);
  }
  json += "]";
  if (count && json == "[]") { err = F("歌曲信息不完整"); return false; }
  return true;
}

bool sessionReady(String& err) {
  ensureCookieLoaded();
  if (loggedIn() && millis() - g_verifiedAt <= 600000u) return true;
  if (g_cookie.isEmpty()) { err = F("请先扫码登录"); return false; }
  bool invalid = false;
  if (verifySession(err, invalid)) return true;
  if (invalid) clearCookie();
  return false;
}

bool search(const String& keyword, int offset, bool& more, String& json, String& err) {
  if (!keyword.length() || keyword.length() > 256 || offset < 0 || offset > 10000) {
    err = F("请检查搜索词或页码");
    return false;
  }
  if (!sessionReady(err)) return false;
  String form = String("s=") + urlEncode(keyword) + "&type=1&offset=" + offset +
                "&total=true&limit=" + MUSIC_SEARCH_LIMIT;
  Reply reply;
  String headers = "Cookie: " + g_cookie + "\r\nContent-Type: application/x-www-form-urlencoded\r\n";
  if (!httpRequest("POST", "/api/cloudsearch/pc", headers, form, reply, err)) return false;
  return parseSongs(reply.body, offset, more, json, err);
}

// Parse just one object at a time. A full playlist tree can exceed internal RAM.
static bool musicArray(const PsramString& body, const char* key, PsramJson::Span& span, String& err,
                       bool invalidateSession = true) {
  long code = 0;
  const char* top = MusicJson::rootKey(body.data(), body.length(), "\"code\"");
  if (top) PsramJson::numberValue(top, body.length() - (top - body.data()), "\"code\"", code);
  if (code == 301 || code == 401) {
    if (invalidateSession) clearCookie();
    err = F("登录已过期，请重新扫码");
    return false;
  }
  if (code != 200 || !PsramJson::containerSpan(body.data(), body.length(), key, span) ||
      body[span.start] != '[') {
    err = String(F("无法读取歌单，请检查访问权限，网易云返回 ")) + code;
    return false;
  }
  return true;
}

static bool readPlaylistIds(const String& id, String& err) {
  Reply reply;
  const String body = String("{\"id\":") + id + ",\"n\":1,\"s\":0}";
  if (!weapiReply("v6/playlist/detail", body, reply, err, 1024 * 1024)) return false;
  PsramJson::Span ids;
  if (!musicArray(reply.body, "\"trackIds\"", ids, err)) return false;
  const char* cur = reply.body.data() + ids.start + 1;
  const char* end = cur + ids.length - 2;
  playlistKey = "";
  playlistIds.clear();
  while (cur < end) {
    while (cur < end && (*cur == ',' || isspace((unsigned char)*cur))) ++cur;
    if (cur == end) break;
    const char* next = nullptr;
    Json item(cJSON_ParseWithLengthOpts(cur, end - cur, &next, false), cJSON_Delete);
    String tid = decimalId(member(item.get(), "id"));
    if (!item || !next || next <= cur || !tid.length()) {
      err = F("歌单曲目编号解析失败");
      return false;
    }
    char slot[16] = {};
    tid.toCharArray(slot, sizeof(slot));
    if (playlistIds.length() >= 10000 * sizeof(slot) || !playlistIds.append(slot, sizeof(slot))) {
      err = F("歌单过大或内存不足");
      return false;
    }
    cur = next;
  }
  PsramJson::Span detail;
  PsramString title;
  if (PsramJson::containerSpan(reply.body.data(), reply.body.length(), "\"playlist\"", detail)) {
    const char* data = reply.body.data() + detail.start;
    const char* name = MusicJson::rootKey(data, detail.length, "\"name\"");
    if (name) PsramJson::stringValue(name, detail.length - (name - data), "\"name\"", title);
  }
  playlistTitle = title.c_str();
  playlistKey = g_uid + ":" + id;
  return true;
}

static void appendPlaylist(String& rows, const cJSON* obj, bool recommended) {
  String pid = decimalId(member(obj, "id"));
  if (!pid.length() || str(member(obj, "name")).isEmpty()) return;
  if (rows.length() > 1) rows += ',';
  rows += F("{\"id\":\"");
  rows += pid;
  rows += F("\",\"name\":\"");
  escapeString(rows, str(member(obj, "name")));
  rows += F("\",\"count\":");
  const auto* tracks = member(obj, "trackCount");
  rows += String(cJSON_IsNumber(tracks) ? tracks->valueint : 0);
  if (recommended) {
    rows += F(",\"reason\":\"");
    escapeString(rows, str(member(obj, "copywriter")));
    rows += '"';
  } else {
    rows += F(",\"saved\":");
    rows += cJSON_IsTrue(member(obj, "subscribed")) ? "true" : "false";
  }
  rows += '}';
}

// The daily endpoint requires a session. A rejection here alone should not
// sign the shared player out. The regular account check owns that decision.
static bool recommendationRows(bool daily, String& rows, String& err) {
  Reply reply;
  const char* endpoint = daily ? "v1/discovery/recommend/resource" : "personalized/playlist";
  const char* key = daily ? "\"recommend\"" : "\"result\"";
  const String body = daily ? String("{}") :
      String("{\"n\":1000,\"total\":true,\"limit\":") + MUSIC_SEARCH_LIMIT + "}";
  if (!weapiReply(endpoint, body, reply, err, MUSIC_JSON_MAX)) return false;
  PsramJson::Span list, entries[MUSIC_SEARCH_LIMIT];
  if (!musicArray(reply.body, key, list, err, false)) return false;
  const char* data = reply.body.data() + list.start;
  const size_t count = PsramJson::objectSpans(data, list.length, entries, MUSIC_SEARCH_LIMIT);
  rows = "[";
  for (size_t i = 0; i < count; ++i) {
    Json item(cJSON_ParseWithLength(data + entries[i].start, entries[i].length), cJSON_Delete);
    if (!item) { err = F("推荐歌单解析失败"); return false; }
    appendPlaylist(rows, item.get(), true);
  }
  rows += ']';
  return true;
}

bool recommendedPlaylists(String& json, String& err) {
  ensureCookieLoaded();
  String rows;
  const bool daily = !g_cookie.isEmpty() && sessionReady(err) &&
                     recommendationRows(true, rows, err) && rows != "[]";
  if (!daily) {
    err = "";
    CookieScope guest("");
    if (!recommendationRows(false, rows, err)) return false;
  }
  json = F("{\"ok\":true,\"more\":false,\"source\":\"");
  json += daily ? "daily" : "public";
  json += F("\",\"playlists\":");
  json += rows;
  json += '}';
  return true;
}

bool playlistPage(const String& id, int offset, String& json, String& err) {
  if (offset < 0 || offset > 10000 || (id.length() && !digits(id))) {
    err = F("请检查歌单编号或页码");
    return false;
  }
  if (!sessionReady(err)) return false;
  const bool library = id.isEmpty();
  Reply reply;
  int next = offset;
  const int totalLimit = MUSIC_SEARCH_LIMIT;
  int total = 0;
  if (library) {
    const String body = String("{\"uid\":") + g_uid + ",\"offset\":" + offset +
        ",\"limit\":" + totalLimit + ",\"includeVideo\":false}";
    if (!weapiReply("user/playlist", body, reply, err, MUSIC_JSON_MAX)) return false;
  } else {
    if ((!offset || playlistKey != g_uid + ":" + id) && !readPlaylistIds(id, err)) return false;
    total = playlistIds.length() / 16;
    next = std::min(total, offset + totalLimit);
    String c = "[";
    for (int i = offset; i < next; ++i) {
      if (i > offset) c += ',';
      c += F("{\\\"id\\\":");
      c += playlistIds.data() + i * 16;
      c += '}';
    }
    c += ']';
    if (next > offset && !weapiReply("v3/song/detail", String("{\"c\":\"") + c + "\"}",
                                     reply, err, MUSIC_JSON_MAX)) return false;
  }
  bool more = next < total;
  String rows = "[";
  if (library || next > offset) {
    PsramJson::Span list, spans[MUSIC_SEARCH_LIMIT + 1];
    if (!musicArray(reply.body, library ? "\"playlist\"" : "\"songs\"", list, err)) return false;
    const char* data = reply.body.data() + list.start;
    // The first page can include a pinned playlist outside the offset window.
    const size_t count = PsramJson::objectSpans(data, list.length, spans, totalLimit + 1);
    if (library) {
      next += std::min(int(count), totalLimit);
      more = count >= totalLimit;
      bool flag;
      const char* key = MusicJson::rootKey(reply.body.data(), reply.body.length(), "\"more\"");
      if (count && key && PsramJson::boolValue(key, reply.body.length() - (key - reply.body.data()), "\"more\"", flag))
        more = flag;
    }
    for (size_t i = 0; i < count; ++i) {
      Json item(cJSON_ParseWithLength(data + spans[i].start, spans[i].length), cJSON_Delete);
      if (!item) { err = F("歌单解析失败"); return false; }
      const auto* obj = item.get();
      if (!library) { appendSong(rows, obj); continue; }
      appendPlaylist(rows, obj, false);
    }
  }
  rows += ']';
  json = F("{\"ok\":true,\"next\":");
  json += String(next);
  json += F(",\"more\":");
  json += more ? "true" : "false";
  if (library) {
    json += F(",\"playlists\":");
  } else {
    json += F(",\"name\":\"");
    escapeString(json, playlistTitle);
    json += F("\",\"total\":");
    json += String(total);
    // Return the original order even if the detail service omits or reorders tracks.
    json += F(",\"order\":[");
    for (int i = offset; i < next; ++i) {
      if (i > offset) json += ',';
      json += '"';
      json += playlistIds.data() + i * 16;
      json += '"';
    }
    json += F("],\"songs\":");
  }
  json += rows;
  json += '}';
  return true;
}

bool prepare(const String& id, PsramString& out, String& err) {
  if (!sessionReady(err)) return false;
  if (!digits(id)) { err = F("歌曲编号不对"); return false; }
  PsramString reply;
  String body = String("{\"ids\":\"[") + id + "]\",\"level\":\"standard\",\"encodeType\":\"mp3\"}";
  if (!weapi("song/enhance/player/url/v1", body, reply, err)) return false;
  auto doc = parse(reply);
  const auto* track = cJSON_GetArrayItem(member(doc.get(), "data"), 0);
  const int code = resultCode(doc.get());
  if (code == 301 || code == 401) {
    clearCookie();
    err = F("登录已过期，请重新扫码");
    return false;
  }
  if (code != 200 || !track || decimalId(member(track, "id")) != id) {
    err = String(F("播放信息异常，网易云返回 ")) + code;
    return false;
  }
  String url = str(member(track, "url")), host, path;
  if (url.isEmpty() || (member(track, "code") && resultCode(track) != 200)) {
    err = resultCode(track) == 404 ? F("该歌曲已下架或暂无音源") : F("当前账号没有可用音源，请检查播放权限");
    return false;
  }
  if (!splitUrl(url, host, path)) { err = F("不支持的音频地址"); return false; }
  auto* bytes = member(track, "size");
  int size = cJSON_IsNumber(bytes) ? bytes->valueint : 0;
  if (size > MUSIC_CACHE_BYTES_MAX) { err = F("这首歌超过 6 MiB 缓存上限"); return false; }
  bool trial = cJSON_IsObject(member(track, "freeTrialInfo"));
  doc.reset();
  g_trackId = id;
  g_trackUrl = url;
  out.clear();
  out.append("{\"ok\":true,\"size\":");
  out.append(String(size));
  out.append(trial ? ",\"trial\":true" : ",\"trial\":false");
  out.append(",\"lrc\":\"");
  String ignored;
  String lyric = String("{\"id\":\"") + id + "\",\"lv\":-1,\"kv\":-1,\"tv\":-1}";
  if (weapi("song/lyric", lyric, reply, ignored)) {
    auto lyrics = parse(reply);
    String lrc = str(member(member(lyrics.get(), "lrc"), "lyric"));
    PsramJson::escapeAppend(out, lrc.c_str(), lrc.length());
  }
  out.append("\"}");
  return true;
}

String cacheStateJson() {
  CacheLock lock(g_cacheMutex);
  cleanupLegacyStorage();
  PsramString out;
  out.append("{\"state\":\"");
  switch (g_job.state) {
    case kDownloading:
      out.append("downloading");
      break;
    case kReady:
      out.append("ready");
      break;
    case kError:
      out.append("error");
      break;
    default:
      out.append("idle");
      break;
  }
  out.append("\",\"got\":");
  out.append(String(g_job.got).c_str());
  out.append(",\"elapsed_ms\":");
  out.append(String(g_job.got ? ((g_job.state == kDownloading ? millis() : g_job.progressed) - g_job.started) : 0));
  out.append(",\"reads\":");
  out.append(String(g_job.reads));
  out.append(",\"retries\":");
  out.append(String(g_job.retries));
  out.append(",\"total\":");
  out.append(String(g_job.total).c_str());
  out.append(",\"id\":\"");
  PsramJson::escapeAppend(out, g_job.id.c_str(), g_job.id.length());
  out.append("\"");
  out.append(",\"title\":\"");
  PsramJson::escapeAppend(out, g_job.title.c_str(), g_job.title.length());
  out.append("\"");
  if (!g_job.error.isEmpty()) {
    out.append(",\"error\":\"");
    PsramJson::escapeAppend(out, g_job.error.c_str(), g_job.error.length());
    out.append("\"");
  }
  // 缓存放在 PSRAM：报一下手头还剩多少，页面和串口都能确认音频没偷偷落盘。
  out.append(",\"psram_free\":");
  out.append(String(static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM))).c_str());
  out.append(",\"mem\":\"psram\"");
  out.append("}");
  return String(out.c_str());
}

AudioView audioView(const String& id) {
  CacheLock lock(g_cacheMutex);
  AudioView view;
  if ((g_job.state == kDownloading || g_job.state == kReady) &&
      (id.isEmpty() || g_job.id == id)) {
    lastAudioUse = millis();
    view.data = g_audio;
    view.received = g_job.got;
    view.total = g_job.total;
    view.generation = g_generation;
  }
  return view;
}

void dropCache() {
  CacheLock lock(g_cacheMutex);
  deviceTrace("%s\n", "[music] dropCache");
  resetCache();
  freeAudio();
}
// 连上音频服务器并发出 GET。带 Range，已经下过的字节不再重来：这条链路
// 从板子到网易的 CDN 会莫名其妙停住（实测 88% 处卡死），断了就从断点续。
// 成功返回时 g_job.total 是整首的字节数。
bool openStream(String& err) {
  g_job.client = new (std::nothrow) TlsStream();
  if (!g_job.client) {
    err = F("内存不够");
    return false;
  }
  g_job.client->setTimeout(8);
  if (!g_job.client->connect(g_job.host.c_str(), kPort)) {
    delete g_job.client;
    g_job.client = nullptr;
    err = F("连不上音频服务器");
    return false;
  }
  if (g_job.got == 0) {
    g_job.client->printf("GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: %s\r\nAccept: */*\r\n"
                         "Connection: close\r\n\r\n",
                         g_job.path.c_str(), g_job.host.c_str(), kUserAgent);
  } else {
    g_job.client->printf("GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: %s\r\nAccept: */*\r\n"
                         "Range: bytes=%u-\r\nConnection: close\r\n\r\n",
                         g_job.path.c_str(), g_job.host.c_str(), kUserAgent,
                         static_cast<unsigned>(g_job.got));
  }
  const uint32_t deadline = millis() + MUSIC_TIMEOUT_MS;
  String statusLine;
  if (!readLine(*g_job.client, statusLine, deadline)) {
    err = F("音频服务器没有响应");
    return false;
  }
  if (statusLine.length() < 12) { err = F("音频响应异常"); return false; }
  const int status = atoi(statusLine.c_str() + 9);
  size_t declared = 0;
  size_t rangeStart = SIZE_MAX;
  for (;;) {
    String line;
    if (!readLine(*g_job.client, line, deadline) || line.length() == 0) break;
    line.toLowerCase();
    if (line.startsWith("content-range: bytes ")) rangeStart = strtoul(line.c_str() + 21, nullptr, 10);
    if (line.startsWith("content-length:")) declared = strtoul(line.c_str() + 15, nullptr, 10);
  }
  if (status == 206) {
    if (rangeStart != g_job.got || declared > MUSIC_CACHE_BYTES_MAX - g_job.got ||
        (g_job.got && g_job.total != g_job.got + declared)) {
      err = F("续传位置或音频长度不匹配");
      return false;
    }
    if (declared == 0) {
      err = F("不知道这首歌有多大");
      return false;
    }
    g_job.total = g_job.got + declared;
  } else if (status == 200) {
    // An HTTP reader may already be using the published prefix.
    if (g_job.got) {
      err = F("音源不支持断点续传，请重新播放");
      return false;
    }
    g_job.total = declared;
  } else {
    err = String(F("音频服务器返回 ")) + String(status);
    return false;
  }
  if (g_job.total == 0 || g_job.total > MUSIC_CACHE_BYTES_MAX) {
    err = g_job.total == 0 ? F("不知道这首歌有多大") : F("这首歌太大，超过缓存上限");
    return false;
  }
  if (!allocAudio(g_job.total)) {
    err = F("PSRAM 不够放下这一首");
    return false;
  }
  return true;
}

bool startCache(const String& id, const String& title, String& err) {
  if (!loggedIn() || !digits(id) || g_trackId != id || !g_trackUrl.length()) {
    err = F("播放请求已更新，请重新选歌");
    return false;
  }
  CacheLock lock(g_cacheMutex);
  const String url = g_trackUrl;
  dropCache();
  ++g_generation;
  g_job.id = id;
  g_job.title = title;
  g_job.got = 0;
  g_job.reads = 0;
  g_job.retries = 0;
  g_job.started = millis();
  g_job.progressed = millis();
  if (!splitUrl(url, g_job.host, g_job.path)) {
    err = F("播放地址不对");
    g_job.state = kError;
    g_job.error = err;
    return false;
  }
  if (!openStream(err)) {
    failCache(err.c_str());
    return false;
  }
  g_job.progressed = millis();
  g_job.state = kDownloading;
  deviceTrace("[music] caching %.1f MB: %s\n", g_job.total / 1048576.0, title.c_str());
  return true;
}

// 断流后接着下：关掉旧连接，文件改成追加，带 Range 重连。
bool resumeCache() {
  if (g_job.client) {
    g_job.client->stop();
    delete g_job.client;
    g_job.client = nullptr;
  }
  String err;
  ++g_job.retries;
  if (!openStream(err)) {
    failCache(err.c_str());
    return false;
  }
  g_job.progressed = millis();
  deviceTrace("[music] resume at %u/%u (try %u)\n", static_cast<unsigned>(g_job.got),
                static_cast<unsigned>(g_job.total), g_job.retries);
  return true;
}

bool poll() {
  std::unique_lock<std::recursive_mutex> lock(g_cacheMutex, std::try_to_lock);
  if (!lock.owns_lock()) return false;
  // Active Range responses retain their shared_ptr across cache replacement.
  if (g_job.state == kReady && g_audio.use_count() == 1 &&
      millis() - lastAudioUse > 120000u) dropCache();
  if (g_job.state != kDownloading || !g_job.client) return false;
  if (!g_audio || g_job.total > g_audioCap) {
    failCache("缓存越界");
    return false;
  }
  // One TLS read can stop at a record boundary even if the TCP queue is full.
  // Drain several records, but yield to the portal and other loop work.
  const uint32_t start = micros();
  size_t budget = 32 * 1024;
  do {
    const int ready = g_job.client->available();
    if (ready <= 0) {
      if (millis() - g_job.progressed > 12000 || !g_job.client->connected()) {
        if (g_job.retries < 4) return resumeCache();
        failCache("下载中断，重试次数已用完");
        return false;
      }
      break;
    }
    size_t chunk = g_job.total - g_job.got;
    if (chunk > MUSIC_STREAM_CHUNK) chunk = MUSIC_STREAM_CHUNK;
    if (chunk > budget) chunk = budget;
    const int n = g_job.client->read(g_audio.get() + g_job.got, chunk);
    if (n <= 0) break;
    g_job.got += n;
    ++g_job.reads;
    g_job.progressed = millis();
    budget -= n;
    if (g_job.got == g_job.total) {
      g_job.client->stop();
      delete g_job.client;
      g_job.client = nullptr;
      lastAudioUse = millis();
      g_job.state = kReady;
      return false;
    }
  } while (budget && micros() - start < 3500);
  return true;
}

}  // namespace MusicApi
