#include "HarnessStore.h"

#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "CaptureLog.h"
#include "EventBus.h"
#include "PortalPages.h"
#include "StorageService.h"
#include "auth_core.h"
#include "harness_core.h"

namespace {

CaptureLog* gLog = nullptr;
harness_checkpoint_t gCheckpoints[AUTH_MAX_USERS];
int gLoadedUsers = 0;
bool gRestored = false;

uint32_t epochSeconds() {
  const time_t now = time(nullptr);
  // Anything before 2020 means SNTP has not landed yet; a checkpoint stamped 0
  // reads as "never", which is worse than a slightly wrong wall clock.
  return now > 1577836800 ? static_cast<uint32_t>(now) : 0;
}

void logLine(const char* fmt, ...) {
  if (gLog == nullptr) return;
  char buf[160];
  va_list args;
  va_start(args, fmt);
  vsnprintf(buf, sizeof(buf), fmt, args);
  va_end(args);
  gLog->add(CAP_HTTP, String("harness"), String("checkpoint"), 0, String(buf), 0);
}

bool storeName(int user, char* out, size_t cap) {
  if (user < 0 || user >= AUTH_MAX_USERS) return false;
  snprintf(out, cap, "chk%d", user);
  return true;
}

// One place that turns a checkpoint into a value and back, so the two cannot
// drift. Failure is logged, never propagated: a lost checkpoint must not stop
// a run.
void save(int user) {
  if (!StorageService::instance().mounted()) return;
  if (user < 0 || user >= AUTH_MAX_USERS) return;
  harness_checkpoint_t& cp = gCheckpoints[user];
  if (!cp.used) return;
  char text[512];
  const size_t len = harness_checkpoint_serialize(&cp, text, sizeof(text));
  if (len == 0) {
    logLine("account %d: checkpoint did not serialise", user);
    return;
  }
  char name[8];
  if (!storeName(user, name, sizeof(name))) return;
  const storage_status_t st = StorageService::instance().put(name, text, len);
  if (st != STORAGE_OK) {
    logLine("account %d: checkpoint not saved (%s)", user,
            storage_status_name(st));
  }
}

void load(int user) {
  if (!StorageService::instance().mounted()) return;
  char name[8];
  if (!storeName(user, name, sizeof(name))) return;
  char text[512];
  size_t got = 0;
  const storage_status_t st = StorageService::instance().get(name, text, sizeof(text) - 1, &got);
  if (st == STORAGE_ERR_NOT_FOUND) return;
  if (st != STORAGE_OK || got == 0) {
    logLine("account %d: checkpoint unreadable (%s)", user, storage_status_name(st));
    return;
  }
  text[got] = '\0';
  char why[64] = {0};
  harness_checkpoint_t back;
  if (!harness_checkpoint_parse(text, got, &back, why, sizeof(why))) {
    // A checkpoint this build cannot read is not worth rewriting: keep the file
    // so a later build (or a human with a serial console) can still see it.
    logLine("account %d: checkpoint ignored (%s)", user, why);
    return;
  }
  const bool wasLive = harness_state_is_live(static_cast<harness_state_t>(back.state));
  harness_checkpoint_adopt(&back);
  gCheckpoints[user] = back;
  if (wasLive) {
    logLine("account %d: run interrupted at step %u", user, (unsigned)back.step);
  }
}

bool ensureLoaded() {
  if (gRestored) return true;
  gRestored = true;
  for (int i = 0; i < AUTH_MAX_USERS; ++i) load(i);
  return true;
}

}  // namespace

namespace HarnessStore {

bool begin(CaptureLog* log) {
  gLog = log;
  memset(gCheckpoints, 0, sizeof(gCheckpoints));
  gLoadedUsers = 0;
  gRestored = false;
  // The files are read on first use rather than here: at boot nobody has logged
  // in, and a checkpoint belongs to an account that may never come back.
  return StorageService::instance().mounted();
}

bool persistent() { return StorageService::instance().mounted(); }

void noteStart(int user, const String& session, const String& prompt) {
  if (user < 0 || user >= AUTH_MAX_USERS) return;
  ensureLoaded();
  harness_checkpoint_t& cp = gCheckpoints[user];
  harness_checkpoint_reset(&cp);
  cp.used = true;
  cp.account = static_cast<uint8_t>(user);
  cp.state = HARNESS_RUNNING;
  cp.step = 0;
  cp.turns = 0;
  cp.started_s = epochSeconds();
  cp.saved_s = cp.started_s;
  const size_t idLen = session.length() < HARNESS_ID_LEN ? session.length() : HARNESS_ID_LEN;
  memcpy(cp.session, session.c_str(), idLen);
  cp.session[idLen] = '\0';
  const size_t qLen = prompt.length() < HARNESS_PROMPT_MAX - 1 ? prompt.length()
                                                               : HARNESS_PROMPT_MAX - 1;
  memcpy(cp.prompt, prompt.c_str(), qLen);
  cp.prompt[qLen] = '\0';
  save(user);
  EventBus::publish(EVENT_TOPIC_AGENT, String("{\"what\":\"checkpoint\",\"state\":\"running\"}"));
}

void noteStep(int user, int step, const char* lastTool) {
  if (user < 0 || user >= AUTH_MAX_USERS) return;
  ensureLoaded();
  harness_checkpoint_t& cp = gCheckpoints[user];
  if (!cp.used || cp.state != HARNESS_RUNNING) return;
  if (step > 0 && step < 1000) cp.step = static_cast<uint8_t>(step);
  if (lastTool != nullptr && lastTool[0] != '\0') {
    size_t n = strlen(lastTool);
    if (n > HARNESS_TOOL_NAME_MAX - 1) n = HARNESS_TOOL_NAME_MAX - 1;
    memcpy(cp.last_tool, lastTool, n);
    cp.last_tool[n] = '\0';
  }
  cp.saved_s = epochSeconds();
  // Every step writes: the point of the record is the step the board died on,
  // and one 300-byte value per step is nothing next to the model round trip.
  save(user);
}

void noteEnd(int user, bool ok) {
  if (user < 0 || user >= AUTH_MAX_USERS) return;
  ensureLoaded();
  harness_checkpoint_t& cp = gCheckpoints[user];
  if (!cp.used) return;
  cp.state = ok ? HARNESS_DONE : HARNESS_FAILED;
  cp.saved_s = epochSeconds();
  save(user);
}

String jsonFor(int user) {
  if (user < 0 || user >= AUTH_MAX_USERS) return String("{}");
  ensureLoaded();
  const harness_checkpoint_t& cp = gCheckpoints[user];
  if (!cp.used) return String("{}");
  String json = F("{\"state\":\"");
  json += harness_state_name(static_cast<harness_state_t>(cp.state));
  json += F("\",\"step\":");
  json += String((unsigned)cp.step);
  json += F(",\"session\":\"");
  json += PortalPages::jsonEscape(String(cp.session));
  json += F("\",\"tool\":\"");
  json += PortalPages::jsonEscape(String(cp.last_tool));
  json += F("\",\"started\":");
  json += String((unsigned long)cp.started_s);
  json += F(",\"saved\":");
  json += String((unsigned long)cp.saved_s);
  json += F(",\"prompt\":\"");
  json += PortalPages::jsonEscape(String(cp.prompt));
  json += F("\"}");
  return json;
}

String allJson() {
  ensureLoaded();
  String json = F("[");
  bool first = true;
  for (int i = 0; i < AUTH_MAX_USERS; ++i) {
    if (!gCheckpoints[i].used) continue;
    if (!first) json += ',';
    first = false;
    json += F("{\"account\":");
    json += String(i);
    json += F(",\"checkpoint\":");
    json += jsonFor(i);
    json += '}';
  }
  json += ']';
  return json;
}

String attachCheckpoint(const String& stateJson, int user) {
  // A state document that does not end in a brace is not ours to fix: returning
  // it untouched keeps a broken transcript readable instead of corrupting it
  // further.
  if (stateJson.length() < 2 || !stateJson.endsWith("}")) return stateJson;
  String out = stateJson.substring(0, stateJson.length() - 1);
  out += F(",\"checkpoint\":");
  out += jsonFor(user);
  out += '}';
  return out;
}

}  // namespace HarnessStore