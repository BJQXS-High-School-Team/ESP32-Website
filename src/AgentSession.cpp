#include "AgentSession.h"

#include <esp_heap_caps.h>

#include "AgentLoop.h"
#include "Config.h"
#include "EventBus.h"
#include "PortalPages.h"
#include "PsramJson.h"
#include "PsramString.h"

namespace {

// 32 KB of history is plenty for the page (it renders the last few turns) and
// two slots of it still leave the 8 MB PSRAM to the proxy cache and page store.
constexpr size_t kTranscriptCap = 32 * 1024;
constexpr size_t kAnswerCap = 24 * 1024;
// The state response is polled every 2 s by every tab: hand out only the tail of
// the transcript instead of all 32 KB, or the internal heap pays for it.
constexpr size_t kStateMessagesMax = 12 * 1024;

struct Slot {
  String id;
  PsramString messages;
  PsramString answer;
  // The answer of the last finished turn. The stream that carried it is gone by
  // the time the run returns, so this copy is what the board's session store
  // archives — without it the stored thread would keep the questions only.
  PsramString lastAnswer;
  String prompt;
  uint32_t started = 0;
  int step = 0;
  bool running = false;
  bool ok = true;
  bool used = false;
};

const int SESSION_SLOTS = AI_SESSION_SLOTS;
Slot gSlots[SESSION_SLOTS];

String keyOf(const String& id) { return id.length() > 0 ? id : String("main"); }

Slot* findSlot(const String& id) {
  const String key = keyOf(id);
  for (int i = 0; i < SESSION_SLOTS; ++i) {
    if (gSlots[i].used && gSlots[i].id == key) return &gSlots[i];
  }
  return nullptr;
}

// Buffers are reserved up front: an append that has to grow the PSRAM block can
// move it while another task is reading, and reserved capacity never moves.
void prepare(Slot& slot) {
  if (slot.messages.capacity() < kTranscriptCap) slot.messages.reserve(kTranscriptCap);
  if (slot.answer.capacity() < kAnswerCap) slot.answer.reserve(kAnswerCap);
  if (slot.lastAnswer.capacity() < 1024) slot.lastAnswer.reserve(4096);
}

Slot& slotFor(const String& id) {
  if (Slot* found = findSlot(id)) return *found;
  const String key = keyOf(id);
  for (int i = 0; i < SESSION_SLOTS; ++i) {
    if (gSlots[i].used) continue;
    gSlots[i].used = true;
    gSlots[i].id = key;
    prepare(gSlots[i]);
    return gSlots[i];
  }
  // Every slot is taken: reuse an idle one rather than refusing the client that
  // just showed up. A running slot is never touched.
  for (int i = 0; i < SESSION_SLOTS; ++i) {
    if (gSlots[i].running) continue;
    gSlots[i].id = key;
    gSlots[i].messages.clear();
    gSlots[i].answer.clear();
    gSlots[i].prompt = "";
    gSlots[i].step = 0;
    gSlots[i].ok = true;
    prepare(gSlots[i]);
    return gSlots[i];
  }
  return gSlots[0];
}

void appendMessage(Slot& slot, const char* role, const char* text, size_t len) {
  PsramString item;
  item.reserve(len + 48);
  item += F("{\"role\":\"");
  item += role;
  item += F("\",\"content\":\"");
  PsramJson::escapeAppend(item, text, len);
  item += F("\"}");
  if (slot.messages.length() > 0) slot.messages += ',';
  if (slot.messages.length() + item.length() > kTranscriptCap) {
    // Oldest first: drop everything rather than splice a JSON array in place.
    // Losing deep history beats losing the turn that is running now.
    slot.messages.clear();
    slot.messages += F("{\"role\":\"assistant\",\"content\":\"(更早的对话已经从板上滚掉了)\"}");
    slot.messages += ',';
  }
  slot.messages += item;
}

void resetSlot(Slot& slot) {
  slot.messages.clear();
  slot.answer.clear();
  slot.lastAnswer.clear();
  slot.prompt = "";
  slot.step = 0;
  slot.running = false;
  slot.ok = true;
}

// Doorbell for the agent page. `id` is the session the event belongs to, so a
// browser watching a different thread can ignore it instead of refetching.
void announce(const char* id, const char* what) {
  char payload[128];
  snprintf(payload, sizeof(payload), "{\"session\":\"%s\",\"what\":\"%s\"}", id, what);
  EventBus::publish(EVENT_TOPIC_AGENT, payload, strlen(payload));
}

}  // namespace

namespace AgentSession {

void begin() {
  for (int i = 0; i < SESSION_SLOTS; ++i) {
    gSlots[i].used = false;
    gSlots[i].id = "";
    resetSlot(gSlots[i]);
  }
  prepare(gSlots[0]);
}

void startRun(const String& id, const String& prompt) {
  Slot& slot = slotFor(id);
  slot.prompt = prompt;
  slot.started = millis();
  slot.step = 0;
  slot.running = true;
  slot.ok = true;
  slot.answer.clear();
  appendMessage(slot, "user", prompt.c_str(), prompt.length());
  Serial.printf("[agent] session %s start (%u B prompt, %u B history)\n", slot.id.c_str(),
                static_cast<unsigned>(prompt.length()),
                static_cast<unsigned>(slot.messages.length()));
  announce(slot.id.c_str(), "start");
}

void noteStep(const String& id, int step) {
  if (Slot* slot = findSlot(id)) slot->step = step;
}

void appendAnswer(const String& id, const char* delta, size_t len) {
  if (len == 0) return;
  Slot* slot = findSlot(id);
  if (slot == nullptr) return;
  if (slot->answer.length() + len > kAnswerCap) return;  // one turn, not the log
  slot->answer.append(delta, len);
}

void endRun(const String& id, bool ok) {
  Slot* slot = findSlot(id);
  if (slot == nullptr) return;
  slot->running = false;
  slot->ok = ok;
  if (slot->answer.length() > 0) {
    appendMessage(*slot, "assistant", slot->answer.c_str(), slot->answer.length());
    slot->lastAnswer.assign(String(slot->answer.c_str(), slot->answer.length()));
  }
  slot->answer.clear();
  // The streamed answer arrives over /api/agent's own SSE, but a SECOND browser
  // only ever saw that run through its timer. One frame per turn boundary is
  // enough: the page calls /api/agent/state either way.
  announce(slot->id.c_str(), ok ? "end" : "failed");
}

String stateJson(const String& id) {
  String out;
  Slot* slot = findSlot(id);
  if (slot == nullptr) {
    out.reserve(160);
    out += F("{\"running\":0,\"paused\":0,\"ok\":1,\"step\":0,\"uptime_ms\":0,\"prompt\":\"\",");
    out += F("\"live\":\"\",\"ask\":\"\",\"messages\":[]}");
    return out;
  }
  out.reserve(360 + (slot->messages.length() < kStateMessagesMax ? slot->messages.length()
                                                                : kStateMessagesMax) +
              (slot->answer.length() < 1200 ? slot->answer.length() : 1200));
  out += F("{\"session\":\"");
  out += PortalPages::jsonEscape(slot->id);
  out += F("\",\"running\":");
  out += slot->running ? '1' : '0';
  out += F(",\"paused\":");
  out += AgentLoop::paused(slot->id) ? '1' : '0';
  out += F(",\"ok\":");
  out += slot->ok ? '1' : '0';
  out += F(",\"step\":");
  out += String(slot->step);
  out += F(",\"uptime_ms\":");
  out += String(static_cast<unsigned long>(slot->started));
  out += F(",\"prompt\":\"");
  // Only the tail: the page shows it in a one-line banner.
  const int keep = slot->prompt.length() > 160 ? slot->prompt.length() - 160 : 0;
  out += PortalPages::jsonEscape(slot->prompt.substring(keep));
  out += F("\",\"live\":\"");
  const size_t liveLen = slot->answer.length();
  const size_t liveStart = liveLen > 1200 ? liveLen - 1200 : 0;
  out += PortalPages::jsonEscape(String(slot->answer.c_str() + liveStart, liveLen - liveStart));
  // 3.4 待确认操作: a reload while the run waits must still show the card, and
  // the SSE frame that announced it is long gone by then.
  out += F("\",\"ask\":\"");
  out += PortalPages::jsonEscape(AgentLoop::confirmationWait(slot->id));
  out += F("\",\"messages\":[");
  const size_t total = slot->messages.length();
  if (total > 0) {
    size_t start = total > kStateMessagesMax ? total - kStateMessagesMax : 0;
    // Cut on an object boundary so the array stays valid JSON.
    while (start < total && slot->messages[start] != '{') ++start;
    out += String(slot->messages.c_str() + start, total - start);
  }
  out += F("]}");
  return out;
}

size_t messageCount(const String& id) {
  Slot* slot = findSlot(id);
  return slot == nullptr ? 0 : slot->messages.length();
}

String lastAnswer(const String& id) {
  Slot* slot = findSlot(id);
  if (slot == nullptr || slot->lastAnswer.empty()) return String();
  return String(slot->lastAnswer.c_str(), slot->lastAnswer.length());
}

void clear(const String& id) {
  if (id.length() == 0) {
    for (int i = 0; i < SESSION_SLOTS; ++i) {
      resetSlot(gSlots[i]);
      gSlots[i].used = false;
      gSlots[i].id = "";
    }
    return;
  }
  Slot* slot = findSlot(id);
  if (slot != nullptr) resetSlot(*slot);
}

int runningCount() {
  int total = 0;
  for (int i = 0; i < SESSION_SLOTS; ++i) total += gSlots[i].running ? 1 : 0;
  return total;
}

}  // namespace AgentSession
