#include <esp_attr.h>
#include "ChatStore.h"

#include <string.h>
#include <time.h>

#include "EventBus.h"
#include "PortalPages.h"  // jsonEscape()
#include "StorageService.h"

EXT_RAM_BSS_ATTR ChatStore gChat;

namespace {

// On-disk record inside the "chat" stream:
//
//   u32 id | u32 ts | u8 name_len | u8 text_len | name | text
//
// That is 10 bytes of header and then the two strings, nothing else.
//
// The offsets are written out as constants rather than as a struct + sizeof(),
// because a struct would be padded: {u32,u32,u8,u8} is 12 bytes with 2 bytes of
// tail padding, and writing sizeof() would both put two uninitialised bytes into
// every flash record and make the format depend on the compiler's alignment
// rules. A fixed 10 keeps the file readable from any toolchain that ever has to
// inspect it.
//
// `ms` is deliberately absent: it is millis() since boot, so it means nothing
// after a reboot, and storing it would only invite the page to render a wrong
// "5 s ago".
constexpr size_t kOffId = 0;
constexpr size_t kOffTs = 4;
constexpr size_t kOffNameLen = 8;
constexpr size_t kOffTextLen = 9;
constexpr size_t kHeaderLen = 10;
constexpr size_t kRecordMax = kHeaderLen + CHAT_NAME_MAX + CHAT_TEXT_MAX;

void putU32(uint8_t* out, uint32_t value) {
  out[0] = static_cast<uint8_t>(value & 0xFF);
  out[1] = static_cast<uint8_t>((value >> 8) & 0xFF);
  out[2] = static_cast<uint8_t>((value >> 16) & 0xFF);
  out[3] = static_cast<uint8_t>((value >> 24) & 0xFF);
}

uint32_t getU32(const uint8_t* in) {
  return static_cast<uint32_t>(in[0]) | (static_cast<uint32_t>(in[1]) << 8) |
         (static_cast<uint32_t>(in[2]) << 16) | (static_cast<uint32_t>(in[3]) << 24);
}

// Wall-clock seconds, or 0 when NTP has not answered yet. A persisted 0 tells
// restore() "this message has no date", which is honest; inventing one from
// millis() would put every record at 1970.
uint32_t epochSeconds() {
  const time_t now = time(nullptr);
  // Anything before 2020 means the clock was never set.
  return now > 1577836800 ? static_cast<uint32_t>(now) : 0;
}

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

#if CHAT_PERSIST

// StorageService is a singleton and the forwarders take its recursive mutex, so
// a failed write here cannot deadlock the chat path: the lock is released long
// before this is called.
bool appendRecord(const ChatMessage& msg) {
  StorageService& store = StorageService::instance();
  if (!store.mounted()) return false;

  uint8_t record[kRecordMax];
  const uint8_t name_len = static_cast<uint8_t>(strnlen(msg.name, CHAT_NAME_MAX));
  const uint8_t text_len = static_cast<uint8_t>(strnlen(msg.text, CHAT_TEXT_MAX));
  putU32(record + kOffId, msg.id);
  putU32(record + kOffTs, msg.ts);
  record[kOffNameLen] = name_len;
  record[kOffTextLen] = text_len;
  memcpy(record + kHeaderLen, msg.name, name_len);
  memcpy(record + kHeaderLen + name_len, msg.text, text_len);
  const size_t len = kHeaderLen + name_len + text_len;

  return store.logAppend(CHAT_LOG_STREAM, record, len) == STORAGE_OK;
}

// Walks the stream and fills `out` as a RING of capacity `max`: record number
// `k` lands at `out[k % max]`, so once `*filled_out > max` the oldest entry sits
// at `*filled_out % max`. That is exactly the layout ChatStore's own ring uses
// (oldest at `next_` once full), which is what lets restore() memcpy the buffer
// in instead of rotating it — and rotating in place would have needed a second
// ChatMessage[48] on the caller's stack, 13 KB that the 8 KB Arduino loop task
// cannot spare.
size_t replayNewest(ChatMessage* out, size_t max, size_t* filled_out, uint32_t* max_id) {
  StorageService& store = StorageService::instance();
  if (filled_out != nullptr) *filled_out = 0;
  if (!store.mounted() || out == nullptr || max == 0) return 0;

  size_t records = 0;
  size_t bytes = 0;
  if (store.logStats(CHAT_LOG_STREAM, &records, &bytes) != STORAGE_OK) return 0;
  if (records == 0) return 0;

  // Read in chunks. 512 bytes holds four max-size records, so a chunk boundary
  // never splits one on a full read; the resumable cursor handles the rest.
  uint8_t chunk[512];
  size_t from = 0;
  size_t filled = 0;   // messages currently in `out`
  uint32_t last_id = 0;
  for (;;) {
    size_t got = 0;
    size_t next = from;
    const storage_status_t status =
        store.logRead(CHAT_LOG_STREAM, from, chunk, sizeof(chunk), &got, &next);
    if (status != STORAGE_OK) break;
    // The cursor is byte-based and only advances past whole records; a chunk
    // that returned nothing but did not reach the end means the reader is stuck,
    // which happens only if the file shrank underneath us. Stop rather than spin.
    if (got == 0 && next == from) break;

    size_t offset = 0;
    while (offset + 4 <= got) {
      const uint32_t len = getU32(chunk + offset);
      offset += 4;
      if (len < kHeaderLen || len > kRecordMax || offset + len > got) {
        // Framing is the storage layer's job and it only hands back whole
        // records, so reaching here means the payload is a record this build
        // does not understand (an older or newer schema). Skip the rest of the
        // chunk: the cursor already points past what was consumed.
        offset = got;
        break;
      }
      const uint8_t* payload = chunk + offset;
      const uint8_t name_len = payload[kOffNameLen];
      const uint8_t text_len = payload[kOffTextLen];
      if (kHeaderLen + name_len + text_len != len) {
        offset += len;
        continue;
      }
      ChatMessage& slot = out[filled % max];
      slot.id = getU32(payload + kOffId);
      slot.ts = getU32(payload + kOffTs);
      slot.ms = 0;
      slot.restored = true;
      const size_t name_copy = name_len < CHAT_NAME_MAX ? name_len : CHAT_NAME_MAX;
      const size_t text_copy = text_len < CHAT_TEXT_MAX ? text_len : CHAT_TEXT_MAX;
      memcpy(slot.name, payload + kHeaderLen, name_copy);
      slot.name[name_copy] = '\0';
      memcpy(slot.text, payload + kHeaderLen + name_len, text_copy);
      slot.text[text_copy] = '\0';
      if (slot.id > last_id) last_id = slot.id;
      ++filled;
      offset += len;
    }

    if (next <= from) break;  // no forward progress: end of stream
    from = next;
    if (got < sizeof(chunk)) break;  // short read means the tail was reached
  }

  if (max_id != nullptr) *max_id = last_id;
  if (filled_out != nullptr) *filled_out = filled;
  // `filled` is how many records were seen; the window keeps the newest `max`.
  return filled < max ? filled : max;
}

#endif  // CHAT_PERSIST

}  // namespace

void ChatStore::begin() {
  if (mutex_ == nullptr) mutex_ = xSemaphoreCreateMutex();
  used_ = 0;
  next_ = 0;
  nextId_ = 1;
}

bool ChatStore::persistent() const {
#if CHAT_PERSIST
  return StorageService::instance().mounted();
#else
  return false;
#endif
}

void ChatStore::restore() {
#if CHAT_PERSIST
  if (mutex_ == nullptr) begin();
  // The replay buffer lives on this task's stack for the duration of the call:
  // 13 KB. restore() runs from setup() on the Arduino loop task, whose stack is
  // CONFIG_ARDUINO_LOOP_STACK_SIZE (8 KB by default), so this MUST NOT be a
  // local array. 48 * (4+4+4+1+17+241) = ~13 KB — it has to be static.
  static EXT_RAM_BSS_ATTR ChatMessage replay[CHAT_CAPACITY];
  uint32_t max_id = 0;
  size_t filled = 0;
  const size_t n = replayNewest(replay, CHAT_CAPACITY, &filled, &max_id);
  if (n == 0) return;

  if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(500)) != pdTRUE) return;
  // replayNewest leaves the newest `n` records in the same ring layout the store
  // uses (oldest at filled % capacity once full), so this is a straight copy:
  // no rotation, no scratch array.
  for (size_t i = 0; i < n; ++i) ring_[i] = replay[i];
  used_ = n;
  next_ = filled % CHAT_CAPACITY;
  if (max_id >= nextId_) nextId_ = max_id + 1;
  xSemaphoreGive(mutex_);

  printf("[chat] restored %u messages, next id %lu\n", static_cast<unsigned>(n),
                static_cast<unsigned long>(nextId_));
#endif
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
  slot.ts = epochSeconds();
  slot.restored = false;
  copyInto(slot.name, sizeof(slot.name), who);
  copyInto(slot.text, sizeof(slot.text), body);

  next_ = (next_ + 1) % CHAT_CAPACITY;
  if (used_ < CHAT_CAPACITY) ++used_;

  const uint32_t id = slot.id;
  const uint32_t count = used_;
  ChatMessage written = slot;  // copy out before the lock is released
  xSemaphoreGive(mutex_);
#if CHAT_PERSIST
  // The flash write happens OUTSIDE the ring lock. A chat message is accepted
  // once it is in RAM; a filesystem that takes 50 ms to write must not stall
  // every reader polling /api/chat.
  if (written.ts != 0) appendRecord(written);
#else
  (void)written;
#endif
  // Doorbell, not a feed: the page already knows how to fetch the room, so the
  // event carries only the newest id. That is enough for a reader to tell
  // "nothing new" from "catch up", and it keeps a busy room from serialising the
  // whole transcript once per message.
  {
    char payload[48];
    snprintf(payload, sizeof(payload), "{\"total\":%lu,\"count\":%lu}",
             static_cast<unsigned long>(id), static_cast<unsigned long>(count));
    EventBus::publish(EVENT_TOPIC_CHAT, payload, strlen(payload));
  }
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
  // Wiping the room is the one change no reader can infer from the newest id: the
  // counter goes backwards, so a page that only re-reads on "new message" would
  // sit on a transcript that no longer exists.
  const char* payload = "{\"total\":0,\"cleared\":true}";
  EventBus::publish(EVENT_TOPIC_CHAT, payload, strlen(payload));
}

String ChatStore::json(uint32_t sinceId) const {
  // Built while holding the lock, straight out of the ring. The previous version
  // snapshotted into a `static ChatMessage buffer[48]` first, which was wrong
  // twice over: 13 KB of permanently allocated RAM for a transient buffer, and a
  // shared scratch area written by whichever task called it last — the plain
  // portal runs on one task and the TLS portal on another, so two concurrent
  // GETs could interleave their snapshots into the same array.
  if (mutex_ == nullptr) return String(F("{\"total\":0,\"persistent\":false,\"messages\":[]}"));
  if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(300)) != pdTRUE) {
    return String(F("{\"total\":0,\"persistent\":false,\"messages\":[],\"busy\":true}"));
  }

  const size_t total = used_ < CHAT_CAPACITY ? used_ : CHAT_CAPACITY;
  const size_t start = (next_ + CHAT_CAPACITY - total) % CHAT_CAPACITY;
  const uint32_t newest = total == 0 ? 0 : ring_[(next_ + CHAT_CAPACITY - 1) % CHAT_CAPACITY].id;

  String out;
  out.reserve(64 + total * 220);
  out += F("{\"total\":");
  out += String(static_cast<unsigned long>(newest));
  out += F(",\"persistent\":");
#if CHAT_PERSIST
  out += StorageService::instance().mounted() ? F("true") : F("false");
#else
  out += F("false");
#endif
  out += F(",\"messages\":[");
  bool first = true;
  for (size_t i = 0; i < total; ++i) {
    const ChatMessage& m = ring_[(start + i) % CHAT_CAPACITY];
    if (m.id <= sinceId) continue;
    if (!first) out += ',';
    first = false;
    out += F("{\"id\":");
    out += String(static_cast<unsigned long>(m.id));
    out += F(",\"name\":\"");
    out += PortalPages::jsonEscape(String(m.name));
    out += F("\",\"text\":\"");
    out += PortalPages::jsonEscape(String(m.text));
    if (m.restored) {
      // A restored message has no comparable millis(): the counter it was stamped
      // with belonged to a previous boot. Emitting `ago` would make the page
      // render "9999m" for something written ten seconds before a reset. It gets
      // a wall-clock `ts` when the clock was set that time and nothing at all
      // otherwise, which the page shows as a bare name.
      out += F("\",\"restored\":true");
      if (m.ts != 0) {
        out += F(",\"ts\":");
        out += String(static_cast<unsigned long>(m.ts));
      }
    } else {
      out += F("\",\"ago\":");
      out += String(static_cast<unsigned long>(millis() - m.ms));
    }
    out += '}';
  }
  out += F("]}");

  xSemaphoreGive(mutex_);
  return out;
}
