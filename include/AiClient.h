#pragma once

#include <Arduino.h>

#include "AiProvider.h"

// Destination for streamed bytes. HTTP sends them straight to a socket, TLS
// encrypts them, and the SSE layer wraps them in chunked framing.
class StreamSink {
 public:
  virtual ~StreamSink() {}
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
};

// Streaming proxy for the OpenAI-compatible providers in AiProvider.h. Keys are
// never sent to the browser: the board holds them and dials upstream itself.
namespace AiClient {

bool modelAllowed(const String& model);
String defaultModel();

// Up to AI_MAX_RUNS AI runs at once, one ticket each: every run has its own TLS
// client and its own session slot, so two browsers can talk to the board without
// one getting a 503. Beyond that the request is parked in a queue (parked, not
// refused) and the heap floor decides when it may start. /api/ai and /api/agent
// both take a ticket before spawning their task.
bool runBegin();
bool runBeginWait(uint32_t ms);
void runEnd();
bool runBusy();
int runCount();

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
            StreamSink& sink, bool useImage = false, const String& historyJson = String());

}  // namespace AiClient
