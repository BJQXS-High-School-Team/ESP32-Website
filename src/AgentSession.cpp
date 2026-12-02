#include "AgentSession.h"

#include <esp_heap_caps.h>

#include "AgentLoop.h"
#include "Config.h"
#include "PortalPages.h"
#include "PsramJson.h"
#include "PsramString.h"

namespace {

// The transcript is a stream of JSON objects we append to as the run goes; the
// array brackets are added when it is handed out. Keeping it as one PSRAM buffer
// means a reload costs nothing and no String grows on the internal heap.
PsramString gMessages;

PsramString gAnswer;     // assistant text of the run in progress
String gPrompt;          // what this run was asked
uint32_t gStarted = 0;
int gStep = 0;
bool gRunning = false;
bool gOk = true;

// 32 KB of history is plenty for the page (it renders the last few turns) and
// leaves the 8 MB PSRAM to the proxy cache and the page store.
constexpr size_t kTranscriptCap = 32 * 1024;

void appendMessage(const char* role, const char* text, size_t len) {
  PsramString item;
  item.reserve(len + 48);
  item += F("{\"role\":\"");
  item += role;
  item += F("\",\"content\":\"");
  PsramJson::escapeAppend(item, text, len);
  item += F("\"}");
  if (gMessages.length() > 0) gMessages += ',';
  if (gMessages.length() + item.length() > kTranscriptCap) {
    // Oldest first: drop everything rather than try to splice a JSON array in
    // place. Losing deep history is better than losing the current turn.
    gMessages.clear();
    gMessages += F("{\"role\":\"assistant\",\"content\":\"(更早的对话已经从板上滚掉了)\"}");
    gMessages += ',';
  }
  gMessages += item;
}

}  // namespace

namespace AgentSession {

void begin() {
  gMessages.clear();
  gAnswer.clear();
  gMessages.reserve(4096);
  gAnswer.reserve(2048);
}

void startRun(const String& prompt) {
  gPrompt = prompt;
  gStarted = millis();
  gStep = 0;
  gRunning = true;
  gOk = true;
  gAnswer.clear();
  appendMessage("user", prompt.c_str(), prompt.length());
  Serial.printf("[agent] session start (%u B prompt, %u B history)\n",
                static_cast<unsigned>(prompt.length()),
                static_cast<unsigned>(gMessages.length()));
}

void noteStep(int step) { gStep = step; }

void appendAnswer(const char* delta, size_t len) {
  if (len == 0) return;
  if (gAnswer.length() + len > 24 * 1024) return;  // one turn, not the whole log
  gAnswer.append(delta, len);
}

void endRun(bool ok) {
  gRunning = false;
  gOk = ok;
  if (gAnswer.length() > 0) appendMessage("assistant", gAnswer.c_str(), gAnswer.length());
  gAnswer.clear();
}

String stateJson() {
  String out;
  out.reserve(320 + gMessages.length() + gAnswer.length());
  out += F("{\"running\":");
  out += gRunning ? '1' : '0';
  out += F(",\"paused\":");
  out += AgentLoop::paused() ? '1' : '0';
  out += F(",\"ok\":");
  out += gOk ? '1' : '0';
  out += F(",\"step\":");
  out += String(gStep);
  out += F(",\"uptime_ms\":");
  out += String(static_cast<unsigned long>(gStarted));
  out += F(",\"prompt\":\"");
  // Only the tail: the page shows it in a one-line banner.
  const int keep = gPrompt.length() > 160 ? gPrompt.length() - 160 : 0;
  out += PortalPages::jsonEscape(gPrompt.substring(keep));
  out += F("\",\"live\":\"");
  // What the running turn has produced so far, so a second client sees progress
  // instead of an empty bubble.
  const size_t liveLen = gAnswer.length();
  const size_t liveStart = liveLen > 1200 ? liveLen - 1200 : 0;
  out += PortalPages::jsonEscape(String(gAnswer.c_str() + liveStart, liveLen - liveStart));
  out += F("\",\"messages\":[");
  if (gMessages.length() > 0) out += String(gMessages.c_str(), gMessages.length());
  out += F("]}");
  return out;
}

const char* transcriptJson() { return gMessages.c_str(); }

size_t messageCount() { return gMessages.length(); }

void clear() {
  gMessages.clear();
  gAnswer.clear();
  gPrompt = "";
  gStep = 0;
  gRunning = false;
}

}  // namespace AgentSession
