#include "ChatStore.h"

#include "PortalPages.h"  // jsonEscape()

ChatStore gChat;

namespace {

// Trims ASCII whitespace and collapses runs of blank lines so a pasted blob
// cannot eat the whole ring slot with newlines.
String tidy(const String& input, size_t limit) {
  String out;
  out.reserve(input.length() < limit ? input.length() : limit);
  bool pendingBreak = false;
  for (size_t i = 0; i < input.length() && out.length() < limit; ++i) {
    const char c = input[i];
    if (c == '\r') continue;
    if (c == '\n') {
      if (out.length() > 0) pendingBreak = true;
      continue;
    }
    if (c == ' ' || c == '\t') {
      if (out.length() == 0 || out[out.length() - 1] == ' ') continue;
    } else if (pendingBreak) {
      if (out.length() + 1 < limit) out += '\n';
      pendingBreak = false;
    }
    if (static_cast<unsigned char>(c) < 0x20) continue;  // drop control bytes
    out += c;
  }

  // Never cut a multi-byte UTF-8 sequence in half.
  while (out.length() > 0 && static_cast<unsigned char>(out[out.length() - 1]) >= 0x80) {
    const size_t len = out.length();
    size_t back = 0;
    while (back < 4 && back < len &&
           (static_cast<unsigned char>(out[len - 1 - back]) & 0xC0) == 0x80) {
      ++back;  // continuation bytes
    }
    if (back >= len) {
      out = "";
      break;
    }
    const unsigned char lead = static_cast<unsigned char>(out[len - 1 - back]);
    size_t need = 1;
    if ((lead & 0xE0) == 0xC0) need = 2;
    else if ((lead & 0xF0) == 0xE0) need = 3;
    else if ((lead & 0xF8) == 0xF0) need = 4;
    if (back + 1 >= need) break;  // complete sequence, keep it
    out.remove(len - 1 - back);
  }

  while (out.length() > 0 && out[out.length() - 1] == ' ') out.remove(out.length() - 1);
  return out;
}

void copyInto(char* dst, size_t cap, const String& src) {
  const size_t n = src.length() < cap - 1 ? src.length() : cap - 1;
  memcpy(dst, src.c_str(), n);
  dst[n] = '\0';
}

}  // namespace

void ChatStore::begin() {
  if (mutex_ == nullptr) mutex_ = xSemaphoreCreateMutex();
  used_ = 0;
  next_ = 0;
  nextId_ = 1;
}

uint32_t ChatStore::add(const String& name, const String& text) {
  const String body = tidy(text, CHAT_TEXT_MAX);
  if (body.length() == 0) return 0;
  String who = tidy(name, CHAT_NAME_MAX);
  if (who.length() == 0) who = F("匿名");

  if (mutex_ == nullptr) begin();
  if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(200)) != pdTRUE) return 0;

  ChatMessage& slot = ring_[next_];
  slot.id = nextId_++;
  slot.ms = millis();
  copyInto(slot.name, sizeof(slot.name), who);
  copyInto(slot.text, sizeof(slot.text), body);

  next_ = (next_ + 1) % CHAT_CAPACITY;
  if (used_ < CHAT_CAPACITY) ++used_;

  const uint32_t id = slot.id;
  xSemaphoreGive(mutex_);
  return id;
}

size_t ChatStore::snapshot(ChatMessage* out, size_t max) const {
  if (out == nullptr || max == 0) return 0;
  if (mutex_ == nullptr) return 0;
  if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(200)) != pdTRUE) return 0;

  const size_t total = used_ < max ? used_ : max;
  const size_t start = (next_ + CHAT_CAPACITY - total) % CHAT_CAPACITY;
  for (size_t i = 0; i < total; ++i) {
    out[i] = ring_[(start + i) % CHAT_CAPACITY];
  }

  xSemaphoreGive(mutex_);
  return total;
}

size_t ChatStore::since(uint32_t sinceId, ChatMessage* out, size_t max) const {
  if (out == nullptr || max == 0) return 0;
  if (mutex_ == nullptr) return 0;
  if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(200)) != pdTRUE) return 0;

  size_t n = 0;
  const size_t total = used_ < CHAT_CAPACITY ? used_ : CHAT_CAPACITY;
  const size_t start = (next_ + CHAT_CAPACITY - total) % CHAT_CAPACITY;
  for (size_t i = 0; i < total && n < max; ++i) {
    const ChatMessage& m = ring_[(start + i) % CHAT_CAPACITY];
    if (m.id > sinceId) out[n++] = m;
  }

  xSemaphoreGive(mutex_);
  return n;
}

uint32_t ChatStore::lastId() const {
  if (mutex_ == nullptr) return 0;
  if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(100)) != pdTRUE) return 0;
  const uint32_t id = used_ == 0 ? 0 : ring_[(next_ + CHAT_CAPACITY - 1) % CHAT_CAPACITY].id;
  xSemaphoreGive(mutex_);
  return id;
}

size_t ChatStore::count() const {
  if (mutex_ == nullptr) return 0;
  if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(100)) != pdTRUE) return 0;
  const size_t n = used_;
  xSemaphoreGive(mutex_);
  return n;
}

void ChatStore::clear() {
  if (mutex_ == nullptr) return;
  if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(200)) != pdTRUE) return;
  used_ = 0;
  next_ = 0;
  xSemaphoreGive(mutex_);
}

String ChatStore::json(uint32_t sinceId) const {
  static ChatMessage buffer[CHAT_CAPACITY];
  const size_t n = since(sinceId, buffer, CHAT_CAPACITY);

  String out;
  out.reserve(64 + n * 220);
  out += F("{\"total\":");
  out += String(static_cast<unsigned long>(lastId()));
  out += F(",\"messages\":[");
  for (size_t i = 0; i < n; ++i) {
    if (i > 0) out += ',';
    out += F("{\"id\":");
    out += String(static_cast<unsigned long>(buffer[i].id));
    out += F(",\"name\":\"");
    out += PortalPages::jsonEscape(String(buffer[i].name));
    out += F("\",\"text\":\"");
    out += PortalPages::jsonEscape(String(buffer[i].text));
    out += F("\",\"ago\":");
    out += String(static_cast<unsigned long>(millis() - buffer[i].ms));
    out += F("}");
  }
  out += F("]}");
  return out;
}
