#include "ImageStore.h"

#include <esp_heap_caps.h>

#include "Config.h"

namespace ImageStore {
namespace {

uint8_t* gData = nullptr;
size_t gLen = 0;
const char* gMime = "image/jpeg";

uint8_t* allocBytes(size_t bytes) {
  uint8_t* p = static_cast<uint8_t*>(heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (p == nullptr) p = static_cast<uint8_t*>(heap_caps_malloc(bytes, MALLOC_CAP_8BIT));
  return p;
}

}  // namespace

void begin() { clear(); }

void clear() {
  if (gData != nullptr) {
    free(gData);
    gData = nullptr;
  }
  gLen = 0;
  gMime = "image/jpeg";
}

bool put(const uint8_t* data, size_t len, const char* mime, String& id, String& err) {
  if (len == 0) {
    err = "图片是空的";
    return false;
  }
  if (len > IMAGE_MAX_BYTES) {
    err = String(F("图片太大了（上限 ")) + String(IMAGE_MAX_BYTES / 1024) + F(" KB）");
    return false;
  }
  // Header sniffing, not the Content-Type header: the page may post a Blob with
  // no type at all, and a truncated JPEG is worth rejecting before it wastes a
  // 30 KB base64 round trip.
  const bool jpeg = len > 3 && data[0] == 0xFF && data[1] == 0xD8;
  const bool png = len > 8 && data[0] == 0x89 && data[1] == 'P' && data[2] == 'N' && data[3] == 'G';
  if (!jpeg && !png) {
    err = "只认 JPEG 或 PNG";
    return false;
  }
  uint8_t* copy = allocBytes(len);
  if (copy == nullptr) {
    err = "内存不够放这张图";
    return false;
  }
  memcpy(copy, data, len);
  clear();
  gData = copy;
  gLen = len;
  gMime = jpeg ? "image/jpeg" : "image/png";
  (void)mime;  // the sniffed type wins
  id = F("img1");
  Serial.printf("[image] stored %u B %s\n", static_cast<unsigned>(len), gMime);
  return true;
}

bool present() { return gData != nullptr && gLen > 0; }
const uint8_t* data() { return gData; }
size_t length() { return gLen; }
const char* mime() { return gMime; }

bool appendDataUrl(PsramString& out) {
  if (!present()) return false;
  static const char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  const size_t need = 5 + strlen(gMime) + 8 + ((gLen + 2) / 3) * 4 + 1;
  if (!out.reserve(out.length() + need)) return false;
  out += F("data:");
  out += gMime;
  out += F(";base64,");
  char quad[4];
  size_t i = 0;
  while (i + 2 < gLen) {
    const uint32_t v = (static_cast<uint32_t>(gData[i]) << 16) |
                       (static_cast<uint32_t>(gData[i + 1]) << 8) | gData[i + 2];
    quad[0] = kAlphabet[(v >> 18) & 63];
    quad[1] = kAlphabet[(v >> 12) & 63];
    quad[2] = kAlphabet[(v >> 6) & 63];
    quad[3] = kAlphabet[v & 63];
    out.append(quad, 4);
    i += 3;
  }
  const size_t rest = gLen - i;
  if (rest == 1) {
    const uint32_t v = static_cast<uint32_t>(gData[i]) << 16;
    quad[0] = kAlphabet[(v >> 18) & 63];
    quad[1] = kAlphabet[(v >> 12) & 63];
    quad[2] = '=';
    quad[3] = '=';
    out.append(quad, 4);
  } else if (rest == 2) {
    const uint32_t v = (static_cast<uint32_t>(gData[i]) << 16) | (static_cast<uint32_t>(gData[i + 1]) << 8);
    quad[0] = kAlphabet[(v >> 18) & 63];
    quad[1] = kAlphabet[(v >> 12) & 63];
    quad[2] = kAlphabet[(v >> 6) & 63];
    quad[3] = '=';
    out.append(quad, 4);
  }
  return true;
}

}  // namespace ImageStore
