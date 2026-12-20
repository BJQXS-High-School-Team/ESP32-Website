#include "native_io.h"
#include "ImageStore.h"

#include <esp_heap_caps.h>

#include "Config.h"
#include "PsramJson.h"

namespace ImageStore {
namespace {

struct Slot {
  uint8_t* data = nullptr;
  size_t len = 0;
  const char* mime = nullptr;
};

Slot gSlots[IMAGE_MAX_COUNT];
String gIds[IMAGE_MAX_COUNT];

uint8_t* allocBytes(size_t bytes) {
  uint8_t* p = static_cast<uint8_t*>(heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (p == nullptr) p = static_cast<uint8_t*>(heap_caps_malloc(bytes, MALLOC_CAP_8BIT));
  return p;
}

void release(Slot& slot) {
  if (slot.data != nullptr) {
    free(slot.data);
    slot.data = nullptr;
  }
  slot.len = 0;
  slot.mime = nullptr;
}

// "img3" / "3" / " 3 " -> 2. Returns IMAGE_MAX_COUNT when the text is not one of
// ours, which is out of range for every caller and so needs no second test.
size_t slotOf(const String& id) {
  String digits = id;
  digits.trim();
  if (digits.startsWith("img")) digits = digits.substring(3);
  if (digits.isEmpty()) return IMAGE_MAX_COUNT;
  for (size_t i = 0; i < digits.length(); ++i) {
    if (digits[i] < '0' || digits[i] > '9') return IMAGE_MAX_COUNT;
  }
  const long n = digits.toInt();
  if (n < 1 || n > static_cast<long>(IMAGE_MAX_COUNT)) return IMAGE_MAX_COUNT;
  return static_cast<size_t>(n - 1);
}

size_t base64Len(size_t bytes) { return ((bytes + 2) / 3) * 4; }

// One "data:<mime>;base64,<...>" into `out`. Shared by the single-image path and
// the multimodal array so there is only one encoder to get right.
bool appendOne(PsramString& out, const Slot& slot) {
  static const char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  if (slot.data == nullptr || slot.len == 0 || slot.mime == nullptr) return false;
  if (!out.reserve(out.length() + 5 + strlen(slot.mime) + 8 + base64Len(slot.len) + 1)) return false;
  out += F("data:");
  out += slot.mime;
  out += F(";base64,");
  char quad[4];
  size_t i = 0;
  while (i + 2 < slot.len) {
    const uint32_t v = (static_cast<uint32_t>(slot.data[i]) << 16) |
                       (static_cast<uint32_t>(slot.data[i + 1]) << 8) | slot.data[i + 2];
    quad[0] = kAlphabet[(v >> 18) & 63];
    quad[1] = kAlphabet[(v >> 12) & 63];
    quad[2] = kAlphabet[(v >> 6) & 63];
    quad[3] = kAlphabet[v & 63];
    out.append(quad, 4);
    i += 3;
  }
  const size_t rest = slot.len - i;
  if (rest == 1) {
    const uint32_t v = static_cast<uint32_t>(slot.data[i]) << 16;
    quad[0] = kAlphabet[(v >> 18) & 63];
    quad[1] = kAlphabet[(v >> 12) & 63];
    quad[2] = '=';
    quad[3] = '=';
    out.append(quad, 4);
  } else if (rest == 2) {
    const uint32_t v = (static_cast<uint32_t>(slot.data[i]) << 16) | (static_cast<uint32_t>(slot.data[i + 1]) << 8);
    quad[0] = kAlphabet[(v >> 18) & 63];
    quad[1] = kAlphabet[(v >> 12) & 63];
    quad[2] = kAlphabet[(v >> 6) & 63];
    quad[3] = '=';
    out.append(quad, 4);
  }
  return true;
}

}  // namespace

void begin() { clear(); }

void clear() {
  for (size_t i = 0; i < IMAGE_MAX_COUNT; ++i) {
    release(gSlots[i]);
    gIds[i] = "";
  }
}

size_t count() {
  size_t n = 0;
  for (size_t i = 0; i < IMAGE_MAX_COUNT; ++i) {
    if (gSlots[i].len > 0) ++n;
  }
  return n;
}

bool present() { return count() > 0; }

bool put(const uint8_t* data, size_t len, const char* mime, String& id, String& err) {
  if (len == 0) {
    err = "图片是空的";
    return false;
  }
  if (len > IMAGE_MAX_BYTES) {
    err = String(F("单张图太大了（上限 ")) + String(IMAGE_MAX_BYTES / 1024) + F(" KB）");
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
  size_t slot = IMAGE_MAX_COUNT;
  for (size_t i = 0; i < IMAGE_MAX_COUNT; ++i) {
    if (gSlots[i].len == 0) {
      slot = i;
      break;
    }
  }
  if (slot == IMAGE_MAX_COUNT) {
    err = String(F("一次最多 ")) + String(IMAGE_MAX_COUNT) + F(" 张图，先删一张");
    return false;
  }
  uint8_t* copy = allocBytes(len);
  if (copy == nullptr) {
    err = "内存不够放这张图";
    return false;
  }
  memcpy(copy, data, len);
  gSlots[slot].data = copy;
  gSlots[slot].len = len;
  // The sniffed type wins over the header: a canvas Blob often arrives untyped.
  gSlots[slot].mime = jpeg ? "image/jpeg" : "image/png";
  (void)mime;
  gIds[slot] = String(F("img")) + String(static_cast<unsigned>(slot + 1));
  id = gIds[slot];
  deviceTrace("[image] stored %u B %s as %s (%u/%u slots)\n", static_cast<unsigned>(len),
                gSlots[slot].mime, id.c_str(), static_cast<unsigned>(count()),
                static_cast<unsigned>(IMAGE_MAX_COUNT));
  return true;
}

bool drop(const String& id) {
  const size_t slot = slotOf(id);
  if (slot >= IMAGE_MAX_COUNT || gSlots[slot].len == 0) return false;
  release(gSlots[slot]);
  gIds[slot] = "";
  deviceTrace("[image] dropped %s (%u left)\n", id.c_str(), static_cast<unsigned>(count()));
  return true;
}

const char* mimeOf(const String& id) {
  const size_t slot = slotOf(id);
  if (slot >= IMAGE_MAX_COUNT || gSlots[slot].mime == nullptr) return "image/jpeg";
  return gSlots[slot].mime;
}

const uint8_t* dataAt(size_t i) { return i < IMAGE_MAX_COUNT ? gSlots[i].data : nullptr; }size_t lengthAt(size_t i) { return i < IMAGE_MAX_COUNT ? gSlots[i].len : 0; }
const char* mimeAt(size_t i) {
  if (i >= IMAGE_MAX_COUNT || gSlots[i].mime == nullptr) return "image/jpeg";
  return gSlots[i].mime;
}

size_t bytes() {
  size_t total = 0;
  for (size_t i = 0; i < IMAGE_MAX_COUNT; ++i) total += gSlots[i].len;
  return total;
}

bool appendDataUrl(PsramString& out) {
  for (size_t i = 0; i < IMAGE_MAX_COUNT; ++i) {
    if (gSlots[i].len > 0) return appendOne(out, gSlots[i]);
  }
  return false;
}

bool appendParts(PsramString& out, const char* text, size_t textLen) {
  // Reserve the text plus every image up front: a provider that gets half a JSON
  // array answers with a 400 that reads like our bug.
  size_t need = 72 + textLen + 32;
  for (size_t i = 0; i < IMAGE_MAX_COUNT; ++i) {
    if (gSlots[i].len > 0) need += 96 + base64Len(gSlots[i].len);
  }
  if (!out.reserve(out.length() + need)) return false;
  out += F("[{\"type\":\"text\",\"text\":\"");
  PsramJson::escapeAppend(out, text, textLen);
  out += F("\"}");
  for (size_t i = 0; i < IMAGE_MAX_COUNT; ++i) {
    if (gSlots[i].len == 0) continue;
    out += F(",{\"type\":\"image_url\",\"image_url\":{\"url\":\"");
    if (!appendOne(out, gSlots[i])) return false;
    out += F("\"}}");
  }
  out += ']';
  return true;
}

}  // namespace ImageStore
