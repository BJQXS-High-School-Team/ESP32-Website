#include "AiServer.h"

#include <WiFi.h>

#include "AgentLoop.h"
#include "AiKey.h"
#include "AiProvider.h"
#include "PsramJson.h"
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

// Reads a JSON boolean without a parser: find the key, skip the colon and any
// spaces, then look at the first character. Covers true/1/"true"/"on".
bool jsonFlag(const String& body, const char* quotedKey) {
  const int at = body.indexOf(quotedKey);
  if (at < 0) return false;
  int i = body.indexOf(':', at + static_cast<int>(strlen(quotedKey)));
  if (i < 0) return false;
  ++i;
  while (i < static_cast<int>(body.length()) && (body[i] == ' ' || body[i] == '\t')) ++i;
  if (i >= static_cast<int>(body.length())) return false;
  const char c = body[i];
  if (c == '"') {
    const char next = i + 1 < static_cast<int>(body.length()) ? body[i + 1] : 0;
    return next == 't' || next == 'T' || next == '1' || next == 'o' || next == 'O';
  }
  return c == 't' || c == 'T' || c == '1';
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

  bool alive() const override { return inner_.alive(); }

 private:
  StreamSink& inner_;
};

// Same story as AgentServer: the answer streams from its own task so the portal
// can still serve /api/agent/stop (the /ai page has a stop button too).
struct Job {
  WiFiClient* client;
  String method;
  String body;
  NetManager* net;
};

class ClientSink : public StreamSink {
 public:
  explicit ClientSink(WiFiClient& client) : client_(client) {}

  size_t write(const uint8_t* data, size_t len) override {
    size_t sent = 0;
    const uint32_t deadline = millis() + 8000;
    while (sent < len) {
      if (!client_.connected()) break;
      const size_t n = client_.write(data + sent, len - sent);
      if (n == 0) {
        if (static_cast<int32_t>(millis() - deadline) > 0) break;
        vTaskDelay(pdMS_TO_TICKS(2));
        continue;
      }
      sent += n;
    }
    return sent;
  }

  bool alive() const override { return client_.connected(); }

 private:
  WiFiClient& client_;
};

void taskBody(void* arg) {
  Job* job = static_cast<Job*>(arg);
  ClientSink sink(*job->client);
  AiServer::stream(sink, job->method, job->body, job->net);
  job->client->stop();
  delete job->client;
  delete job;
  AiClient::runEnd();
  vTaskDelete(nullptr);
}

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
  String providerId;
  bool tools = false;
  bool image = false;
  if (body.startsWith("{")) {
    if (!AiClient::jsonString(body, "\"prompt\"", prompt)) prompt = "";
    if (!AiClient::jsonString(body, "\"model\"", model)) model = "";
    if (!AiClient::jsonString(body, "\"provider\"", providerId)) providerId = "";
    tools = jsonFlag(body, "\"tools\"");
    image = jsonFlag(body, "\"image\"");
  } else {
    prompt = formValue(body, "prompt");
    model = formValue(body, "model");
    providerId = formValue(body, "provider");
    const String flag = formValue(body, "tools");
    tools = flag == "1" || flag.equalsIgnoreCase("true") || flag.equalsIgnoreCase("on");
  }
  // The page sends its transcript back so the model keeps the thread; the
  // board copies it into PSRAM on the way out (see AiClient::stream).
  String history;
  {
    PsramJson::Span span;
    if (PsramJson::containerSpan(body.c_str(), body.length(), "\"history\"", span) &&
        span.length > 2 && span.length <= AI_CHAT_CONTEXT_BYTES) {
      history.reserve(span.length + 1);
      for (size_t i = span.start; i < span.start + span.length; ++i) history += body[i];
    }
  }

  const AiProvider::Info& provider = AiProvider::find(providerId);
  if (prompt.length() == 0) {
    sendPlain(sink, 400, "Bad Request", F("{\"ok\":false,\"message\":\"prompt 不能为空\"}"));
    return;
  }
  if (net == nullptr || !net->staConnected()) {
    sendPlain(sink, 503, "Service Unavailable",
              F("{\"ok\":false,\"message\":\"上游 WiFi 未连接，请先在 /setup 配网\"}"));
    return;
  }
  if (!AiProvider::chatEnabled(provider)) {
    String message = F("{\"ok\":false,\"message\":\"");
    message += provider.label;
    message += F(" 的对话通道暂时关着（AI_OFFICIAL_CHAT 0），它只留给联网搜索用。换个通道，或者把 include/Config.h 里那个开关改成 1\"}");
    sendPlain(sink, 503, "Service Unavailable", message);
    return;
  }
  if (!AiProvider::ready(provider)) {
    String message = F("{\"ok\":false,\"message\":\"还没有 ");
    message += provider.label;
    message += F(" 的 API key：打开 /setup 粘贴一个，或写进 include/Secrets.h\"}");
    sendPlain(sink, 503, "Service Unavailable", message);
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
  if (tools) {
    // 联网抓取：模型可以先抓一页再回答。循环发的还是同一套 SSE，
    // 所以页面不需要第二条代码路径。
    Serial.printf("[ai] provider=%s model=%s tools=1\n", provider.id, model.c_str());
    AgentLoop::run(provider, prompt, model, chunks, true, history, image);
  } else {
    Serial.printf("[ai] provider=%s model=%s tools=0\n", provider.id, model.c_str());
    AiClient::stream(provider, prompt, model, chunks, image, history);
  }
  chunks.finish();
}

bool streamAsync(WiFiClient* client, const String& method, const String& body, NetManager* net) {
  if (client == nullptr) return false;
  if (AgentLoop::running() || !AiClient::runBeginWait(AI_QUEUE_WAIT_MS)) return false;
  Job* job = new Job{client, method, body, net};
  if (xTaskCreatePinnedToCore(taskBody, "aichat", 12288, job, 1, nullptr, 1) != pdPASS) {
    AiClient::runEnd();
    delete job->client;
    delete job;
    return false;
  }
  return true;
}

}  // namespace AiServer
