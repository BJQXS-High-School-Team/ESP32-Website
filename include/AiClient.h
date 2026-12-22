#pragma once

#include "NativeText.h"

#include "AiProvider.h"
#include "PsramJson.h"

// Destination for streamed bytes. HTTP sends them straight to a socket, TLS
// encrypts them, and the SSE layer wraps them in chunked framing.
class StreamSink {
  PsramString frame_;
 public:
  virtual ~StreamSink() {}
  virtual void start(int,const char*,const char*) {}
  virtual size_t write(const uint8_t* data, size_t len) = 0;

  // False once the browser has gone away. The agent loop asks between deltas so
  // closing the tab (or the page's 停止 button) really ends the run instead of
  // burning tokens into a dead socket.
  virtual bool alive() const { return true; }

  size_t writeAll(const char* text, size_t len) {
    return write(reinterpret_cast<const uint8_t*>(text), len);
  }
  size_t print(const String& text) { return writeAll(text.c_str(), text.length()); }
  size_t print(const char* text) { return writeAll(text, strlen(text)); }
  // One reusable buffer per response. Type is a firmware-defined event name.
  bool event(const char* type, const char* data, size_t length) {
    frame_.clear();
    if (!frame_.reserve(length + 48) || !frame_.append("data: {\"t\":\"") ||
        !frame_.append(type) || !frame_.append("\",\"d\":\"") ||
        !PsramJson::escapeAppend(frame_, data, length) || !frame_.append("\"}\n\n"))
      return false;
    return writeAll(frame_.c_str(), frame_.length()) == frame_.length();
  }
  bool event(const char* type, const String& data) {
    return event(type, data.c_str(), data.length());
  }
};

// Streaming proxy for the OpenAI-compatible providers in AiProvider.h. Keys are
// never sent to the browser: the board holds them and dials upstream itself.
class TlsStream;
namespace AiClient {

bool writeRequest(TlsStream& client, const char* data, size_t total,
                  uint32_t deadlineMs, size_t* sentOut = nullptr);

bool modelAllowed(const String& model);
String defaultModel();

// Each stream checks the heap after its task starts and before opening SSE.
// A queued stream holds one ticket until admission, cancellation or timeout.
//
// The policy behind these calls now lives in protocol/sched_core.{h,c} so it can
// be tested on a PC: FIFO by queue time, a slot AND a memory floor are both
// required for admission, runs have a wall-clock budget, and a session that
// timed out serves a doubling retry delay before it may queue again.
//
// One FIFO ticket per request, including all progress notifications.
bool runBegin();
bool beginOrExplain(StreamSink& sink, void (*event)(StreamSink&, const char*, const String&));
String admissionError();
void runEnd();
bool runBusy();
int runCount();

// Position in line for a waiting session, 0 when it is running or unknown, plus
// the queue depth. Used for the "前面还有 N 个对话" frame.
int runQueuePosition();
int runQueueDepth();

// Pulls the JSON string following "key": out of `blob` (handles \uXXXX and the
// usual escapes). Shared with the request parser so the board needs no JSON
// library. Returns false for absent or null values.
bool jsonString(const String& blob, const char* key, String& out);

// Streams a completion to `sink` as Server-Sent Events shaped
//   data: {"t":"think|text","d":"..."}
//   data: {"t":"end"}
// so the page can render thinking and answer tokens as they arrive.
// historyJson is the browser's own transcript: a JSON array of {role,content}
// objects it sends back with every question so /ai can hold a real conversation.
bool stream(const AiProvider::Info& provider, const String& prompt, const String& model,
            StreamSink& sink, bool useImage = false, const String& historyJson = String(), bool openUi = true,
            const String& conversation = String());

// One explicit, minimal request to the built-in Command Code endpoint.
bool verifyCommandKey(String& message, int& status);

// --- the answer as it is being streamed (Phase 3.2) ---
// The device keeps the transcript now, so somebody has to hold the answer until
// the run ends. The alternative was reading the SSE frames back out of the
// socket and un-escaping them, which is the same information twice removed from
// where it is known to be correct. captureBegin() arms one run; every "text"
// delta appends; captureTake() hands the finished answer over and disarms.
// One slot is exact rather than approximate because AI_MAX_RUNS is 1.
void captureBegin();
String captureTake();
// Used by AgentLoop, which emits its own frames.
void captureAppend(const char* text, size_t length);

}  // namespace AiClient
