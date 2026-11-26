#include "AiServer.h"

#include "AiKey.h"
#include "Config.h"
#include "NetManager.h"
#include "PortalRoutes.h"

namespace {

// Percent-decodes one application/x-www-form-urlencoded field.
String formValue(const String& body, const char* key) {
  const size_t keyLen = strlen(key);
  size_t pos = 0;
  while (pos <= body.length()) {
    const int amp = body.indexOf('&', pos);
    const String field = amp < 0 ? body.substring(pos) : body.substring(pos, amp);
    const int eq = field.indexOf('=');
    const String name = eq < 0 ? field : field.substring(0, eq);
    if (name.length() == keyLen && name == key) {
      String value = eq < 0 ? String() : field.substring(eq + 1);
      String decoded;
      decoded.reserve(value.length());
      for (size_t i = 0; i < value.length(); ++i) {
        if (value[i] == '+' ) {
          decoded += ' ';
        } else if (value[i] == '%' && i + 2 < value.length()) {
          char hex[3] = {value[i + 1], value[i + 2], 0};
          char* end = nullptr;
          const long v = strtol(hex, &end, 16);
          if (end != nullptr && *end == '\0') {
            decoded += static_cast<char>(v);
            i += 2;
          } else {
            decoded += value[i];
          }
        } else {
          decoded += value[i];
        }
      }
      return decoded;
    }
    if (amp < 0) break;
    pos = static_cast<size_t>(amp) + 1;
  }
  return String();
}

void sendPlain(StreamSink& sink, int code, const char* reason, const String& body) {
  String head;
  head.reserve(180);
  head += F("HTTP/1.1 ");
  head += String(code);
  head += ' ';
  head += reason;
  head += F("\r\nServer: esp32-trace\r\nContent-Type: application/json; charset=utf-8\r\n");
  head += F("Content-Length: ");
  head += String(body.length());
  head += F("\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n");
  head += body;
  sink.print(head);
}

// Wraps every write in HTTP/1.1 chunked framing so the browser can render
// tokens before the answer is finished.
class ChunkSink : public StreamSink {
 public:
  explicit ChunkSink(StreamSink& inner) : inner_(inner) {}

  size_t write(const uint8_t* data, size_t len) override {
    if (len == 0) return 0;
    char head[12];
    const int n = snprintf(head, sizeof(head), "%x\r\n", static_cast<unsigned>(len));
    inner_.write(reinterpret_cast<const uint8_t*>(head), static_cast<size_t>(n));
    inner_.write(data, len);
    inner_.write(reinterpret_cast<const uint8_t*>("\r\n"), 2);
    return len;
  }

  void finish() { inner_.write(reinterpret_cast<const uint8_t*>("0\r\n\r\n"), 5); }

 private:
  StreamSink& inner_;
};

}  // namespace

namespace AiServer {

void stream(StreamSink& sink, const String& method, const String& body, NetManager* net) {
  if (!method.equalsIgnoreCase("POST")) {
    sendPlain(sink, 405, "Method Not Allowed", F("{\"ok\":false,\"message\":\"POST only\"}"));
    return;
  }
  // The page sends JSON (compact for Chinese); curl-style form posts also work.
  String prompt;
  String model;
  if (body.startsWith("{")) {
    if (!AiClient::jsonString(body, "\"prompt\"", prompt)) prompt = "";
    if (!AiClient::jsonString(body, "\"model\"", model)) model = "";
  } else {
    prompt = formValue(body, "prompt");
    model = formValue(body, "model");
  }
  if (prompt.length() == 0) {
    sendPlain(sink, 400, "Bad Request", F("{\"ok\":false,\"message\":\"prompt 不能为空\"}"));
    return;
  }
  if (net == nullptr || !net->staConnected()) {
    sendPlain(sink, 503, "Service Unavailable",
              F("{\"ok\":false,\"message\":\"上游 WiFi 未连接，请先在 /setup 配网\"}"));
    return;
  }
  if (!AiKey::present()) {
    sendPlain(sink, 503, "Service Unavailable",
              F("{\"ok\":false,\"message\":\"还没有 API key：打开 /setup 粘贴一个，或写进 include/Secrets.h\"}"));
    return;
  }

  const uint32_t freeHeap = ESP.getFreeHeap();
  const uint32_t minHeap = ESP.getMinFreeHeap();
  Serial.printf("[ai] heap free=%u min=%u\n", freeHeap, minHeap);
  if (freeHeap < AI_MIN_FREE_HEAP) {
    sendPlain(sink, 503, "Service Unavailable",
              F("{\"ok\":false,\"message\":\"内存不足，请稍后重试\"}"));
    return;
  }

  String head;
  head.reserve(240);
  head += F("HTTP/1.1 200 OK\r\nServer: esp32-trace\r\n");
  head += F("Content-Type: text/event-stream; charset=utf-8\r\n");
  head += F("Cache-Control: no-store\r\nX-Accel-Buffering: no\r\nConnection: close\r\n");
  head += F("Transfer-Encoding: chunked\r\n\r\n");
  sink.print(head);

  ChunkSink chunks(sink);
  AiClient::stream(prompt, model, chunks);
  chunks.finish();
}

}  // namespace AiServer
