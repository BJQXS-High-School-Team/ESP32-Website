#pragma once

#include <Arduino.h>

#include "AiProvider.h"

// Destination for streamed bytes. HTTP sends them straight to a socket, TLS
// encrypts them, and the SSE layer wraps them in chunked framing.
class StreamSink {
 public:
  virtual ~StreamSink() {}
  virtual size_t write(const uint8_t* data, size_t len) = 0;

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

// Pulls the JSON string following "key": out of `blob` (handles \uXXXX and the
// usual escapes). Shared with the request parser so the board needs no JSON
// library. Returns false for absent or null values.
bool jsonString(const String& blob, const char* key, String& out);

// Streams a completion to `sink` as Server-Sent Events shaped
//   data: {"t":"think|text","d":"..."}
//   data: {"t":"end"}
// so the page can render thinking and answer tokens as they arrive.
bool stream(const AiProvider::Info& provider, const String& prompt, const String& model,
            StreamSink& sink);

}  // namespace AiClient
