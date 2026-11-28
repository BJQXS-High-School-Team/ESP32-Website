#include "AgentLoop.h"

#include <WiFi.h>
#include <WiFiClientSecure.h>

#include "AgentTools.h"
#include "AiKey.h"
#include "Config.h"
#include "esp_heap_caps.h"
#include "PortalPages.h"

namespace AgentLoop {
namespace {

void emit(StreamSink& sink, const char* type, const String& data) {
  String frame;
  frame.reserve(data.length() + 40);
  frame += F("data: {\"t\":\"");
  frame += type;
  frame += F("\",\"d\":\"");
  frame += PortalPages::jsonEscape(data);
  frame += F("\"}\n\n");
  sink.print(frame);
}

// Reads one CRLF/LF terminated line. Returns false on timeout or disconnect.
bool readLine(WiFiClientSecure& client, String& line, uint32_t idleMs) {
  line = "";
  const uint32_t started = millis();
  while (millis() - started < idleMs) {
    if (!client.available()) {
      if (!client.connected()) return line.length() > 0;
      delay(5);
      continue;
    }
    const int c = client.read();
    if (c < 0) break;
    if (c == '\n') {
      if (line.endsWith("\r")) line.remove(line.length() - 1);
      return true;
    }
    if (line.length() < 4096) line += static_cast<char>(c);
  }
  return false;
}

// Copies `count` bytes of chunk payload, then eats the trailing CRLF.
bool readExact(WiFiClientSecure& client, size_t count, String& out, uint32_t idleMs) {
  size_t got = 0;
  uint32_t last = millis();
  while (got < count) {
    if (!client.available()) {
      if (!client.connected()) return false;
      if (millis() - last > idleMs) return false;
      delay(2);
      continue;
    }
    last = millis();
    char buffer[256];
    const size_t want = min(sizeof(buffer), count - got);
    const int n = client.read(reinterpret_cast<uint8_t*>(buffer), want);
    if (n <= 0) continue;
    out.concat(buffer, static_cast<unsigned>(n));
    got += static_cast<size_t>(n);
  }
  return true;
}

// The provider answers application/json; some deployments still use chunked
// framing, so both paths land in `body` as plain JSON.
bool readBody(WiFiClientSecure& client, bool chunked, uint32_t idleMs, String& body) {
  body = "";
  if (!chunked) {
    uint32_t last = millis();
    while (body.length() < AI_AGENT_RESP_MAX) {
      if (!client.available()) {
        if (!client.connected()) break;
        if (millis() - last > idleMs) break;
        delay(2);
        continue;
      }
      last = millis();
      char buffer[256];
      const int n = client.read(reinterpret_cast<uint8_t*>(buffer), sizeof(buffer));
      if (n <= 0) continue;
      body.concat(buffer, static_cast<unsigned>(n));
    }
    return body.length() > 0;
  }

  while (body.length() < AI_AGENT_RESP_MAX) {
    String sizeLine;
    if (!readLine(client, sizeLine, idleMs)) return body.length() > 0;
    sizeLine.trim();
    const int semi = sizeLine.indexOf(';');
    if (semi >= 0) sizeLine = sizeLine.substring(0, semi);
    if (sizeLine.length() == 0) continue;
    const long size = strtol(sizeLine.c_str(), nullptr, 16);
    if (size <= 0) {
      String tail;
      readLine(client, tail, idleMs);  // closing CRLF after the last chunk
      return true;
    }
    if (!readExact(client, static_cast<size_t>(size), body, idleMs)) return body.length() > 0;
    String crlf;
    readLine(client, crlf, idleMs);
  }
  return body.length() > 0;
}

// `print()` on WiFiClientSecure hands the whole string to mbedTLS in one call
// and silently drops whatever the socket refused. Loop until every byte is
// accepted, otherwise the server waits for the rest of the body and the
// connection dies without an answer.
bool writeAll(WiFiClientSecure& client, const String& text, uint32_t deadlineMs) {
  size_t sent = 0;
  const size_t total = text.length();
  const uint8_t* data = reinterpret_cast<const uint8_t*>(text.c_str());
  const uint32_t started = millis();
  while (sent < total) {
    const size_t n = client.write(data + sent, total - sent);
    if (n > 0) {
      sent += n;
      continue;
    }
    if (millis() - started > deadlineMs) {
      Serial.printf("[agent] short write %u/%u\n", static_cast<unsigned>(sent),
                    static_cast<unsigned>(total));
      return false;
    }
    delay(5);
  }
  return true;
}

// One non-streaming completion. `status` is the HTTP code (0 = no answer).
bool postOnce(const String& payload, String& body, int& status) {
  status = 0;
  const String apiKey = AiKey::load();
  if (apiKey.length() < 16) return false;

  WiFiClientSecure client;
  client.setInsecure();
  client.setTimeout(AI_AGENT_READ_TIMEOUT_MS);
  client.setHandshakeTimeout(15);
  Serial.printf("[agent] dial %s:%u heap=%u int=%u psram=%u\n", AI_API_HOST, AI_API_PORT,
                ESP.getFreeHeap(),
                heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
  const uint32_t dialStart = millis();
  if (!client.connect(AI_API_HOST, AI_API_PORT)) {
    Serial.printf("[agent] connect %s:%u failed in %ums int=%u\n", AI_API_HOST, AI_API_PORT,
                  static_cast<unsigned>(millis() - dialStart),
                  heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    return false;
  }
  Serial.printf("[agent] tls up in %ums, sending %u B\n",
                static_cast<unsigned>(millis() - dialStart), payload.length());

  String head;
  head.reserve(320);
  head += F("POST ");
  head += AI_API_PATH;
  head += F(" HTTP/1.1\r\nHost: ");
  head += AI_API_HOST;
  head += F("\r\nAuthorization: Bearer ");
  head += apiKey;
  head += F("\r\nContent-Type: application/json\r\nAccept: application/json\r\n");
  head += F("Content-Length: ");
  head += String(payload.length());
  head += F("\r\nConnection: close\r\n\r\n");
  if (!writeAll(client, head, AI_AGENT_WRITE_TIMEOUT_MS) ||
      !writeAll(client, payload, AI_AGENT_WRITE_TIMEOUT_MS)) {
    client.stop();
    return false;
  }
  client.flush();

  String line;
  if (!readLine(client, line, AI_AGENT_READ_TIMEOUT_MS)) {
    client.stop();
    return false;
  }
  const int firstSpace = line.indexOf(' ');
  if (firstSpace > 0) status = line.substring(firstSpace + 1, firstSpace + 4).toInt();

  bool chunked = false;
  while (readLine(client, line, AI_AGENT_READ_TIMEOUT_MS)) {
    if (line.length() == 0) break;
    String lower = line;
    lower.toLowerCase();
    if (lower.startsWith("transfer-encoding:") && lower.indexOf("chunked") >= 0) chunked = true;
  }

  const bool ok = readBody(client, chunked, AI_AGENT_READ_TIMEOUT_MS, body);
  client.stop();
  return ok;
}

// Two attempts: a TLS handshake blip on this chip is common enough that a
// silent retry is cheaper than making the user press the button again.
bool postChat(const String& payload, String& body, int& status) {
  const uint32_t t0 = millis();
  if (postOnce(payload, body, status)) return true;
  Serial.printf("[agent] attempt 1 failed in %ums (status=%d body=%u heap=%u)\n",
                static_cast<unsigned>(millis() - t0), status, body.length(),
                ESP.getFreeHeap());
  delay(400);
  body = "";
  // Only retry blips: a 30 s+ read means the upstream is thinking, not broken.
  if (millis() - t0 > 8000) {
    Serial.println("[agent] slow read, not retrying");
    return false;
  }
  const uint32_t t1 = millis();
  const bool ok = postOnce(payload, body, status);
  Serial.printf("[agent] attempt 2 %s in %ums (status=%d body=%u heap=%u)\n",
                ok ? "ok" : "failed", static_cast<unsigned>(millis() - t1), status,
                body.length(), ESP.getFreeHeap());
  return ok;
}

// Finds the value that follows `"key"`, skipping whitespace, then returns the
// span of the object/array that starts there. String aware: braces inside a
// JSON string do not count.
bool spanAfterKey(const String& text, const char* quotedKey, int& start, int& end) {
  const int key = text.indexOf(quotedKey);
  if (key < 0) return false;
  int i = key + static_cast<int>(strlen(quotedKey));
  // After the key comes ":", then optional whitespace, then the value. `start`
  // is the first character of the value itself, not the key.
  while (i < static_cast<int>(text.length()) && isspace(static_cast<unsigned char>(text[i]))) ++i;
  if (i < static_cast<int>(text.length()) && text[i] == ':') ++i;
  while (i < static_cast<int>(text.length()) && isspace(static_cast<unsigned char>(text[i]))) ++i;
  if (i >= static_cast<int>(text.length())) return false;
  const char open = text[i];
  if (open != '{' && open != '[') return false;
  const char close = open == '{' ? '}' : ']';
  start = i;
  int depth = 0;
  bool inString = false;
  for (; i < static_cast<int>(text.length()); ++i) {
    const char c = text[i];
    if (inString) {
      if (c == '\\') {
        ++i;
        continue;
      }
      if (c == '"') inString = false;
      continue;
    }
    if (c == '"') {
      inString = true;
      continue;
    }
    if (c == open) ++depth;
    if (c == close) {
      --depth;
      if (depth == 0) {
        end = i + 1;
        return true;
      }
    }
  }
  return false;
}

// Splits a JSON array into its object elements (string aware).
void splitObjects(const String& array, String* out, size_t max, size_t& count) {
  count = 0;
  bool inString = false;
  int depth = 0;
  int start = -1;
  for (int i = 0; i < static_cast<int>(array.length()); ++i) {
    const char c = array[i];
    if (inString) {
      if (c == '\\') {
        ++i;
        continue;
      }
      if (c == '"') inString = false;
      continue;
    }
    if (c == '"') {
      inString = true;
      continue;
    }
    if (c == '{') {
      if (depth == 0) start = i;
      ++depth;
    } else if (c == '}') {
      --depth;
      if (depth == 0 && start >= 0 && count < max) {
        out[count++] = array.substring(start, i + 1);
        start = -1;
      }
    }
  }
}

String jsonStringOrEmpty(const String& blob, const char* key) {
  String value;
  if (!AiClient::jsonString(blob, key, value)) return String();
  return value;
}

}  // namespace

bool run(const String& prompt, const String& model, StreamSink& sink) {
  if (prompt.length() == 0) {
    emit(sink, "err", "prompt 不能为空");
    emit(sink, "end", "");
    return false;
  }
  if (!AiKey::present()) {
    emit(sink, "err", "还没有 API key：打开 /setup 粘贴一个，或写进 include/Secrets.h");
    emit(sink, "end", "");
    return false;
  }
  if (WiFi.status() != WL_CONNECTED) {
    emit(sink, "err", "板子没有连上上游 WiFi，先去 /setup 配网");
    emit(sink, "end", "");
    return false;
  }
  if (ESP.getFreeHeap() < AI_AGENT_MIN_FREE_HEAP) {
    emit(sink, "err", "内存不足（" + String(ESP.getFreeHeap()) + " B），稍后再试");
    emit(sink, "end", "");
    return false;
  }

  const String useModel = AiClient::modelAllowed(model) ? model : AiClient::defaultModel();
  const uint32_t started = millis();

  // system + user, then every assistant/tool turn is appended verbatim.
  String messages;
  messages.reserve(4096);
  messages += F("{\"role\":\"system\",\"content\":\"");
  messages += PortalPages::jsonEscape(String(AI_AGENT_SYSTEM_PROMPT));
  messages += F("\"},{\"role\":\"user\",\"content\":\"");
  messages += PortalPages::jsonEscape(prompt);
  messages += F("\"}");

  String lastSig;

  for (int step = 1; step <= AI_AGENT_MAX_STEPS; ++step) {
    const uint32_t spent = millis() - started;
    if (spent + AI_AGENT_STEP_FLOOR_MS > AI_AGENT_TOTAL_TIMEOUT_MS) {
      emit(sink, "err", "整轮只剩 " + String((AI_AGENT_TOTAL_TIMEOUT_MS - spent) / 1000) +
                            " s，先停在这里（可以问得更具体一点）");
      break;
    }
    if (ESP.getFreeHeap() < AI_AGENT_MIN_FREE_HEAP) {
      emit(sink, "err", "内存不足，提前结束");
      break;
    }

    emit(sink, "step", String(step));

    String payload;
    payload.reserve(messages.length() + 2600);
    payload += F("{\"model\":\"");
    payload += useModel;
    payload += F("\",\"stream\":false,\"max_tokens\":");
    payload += String(AI_MAX_TOKENS);
    payload += F(",\"tools\":");
    payload += AgentTools::catalog();
    payload += F(",\"messages\":[");
    payload += messages;
    payload += F("]}");

    Serial.printf("[agent] step %d payload=%u heap=%u\n", step, payload.length(),
                  ESP.getFreeHeap());
    String body;
    int status = 0;
    if (!postChat(payload, body, status)) {
      Serial.printf("[agent] step %d gave up: status=%d body=%u heap=%u\n", step, status,
                    body.length(), ESP.getFreeHeap());
      emit(sink, "err", "上游没有响应（连接或读取超时）");
      break;
    }
    if (status != 200) {
      String detail = body;
      detail.replace("\n", " ");
      if (detail.length() > 180) detail = detail.substring(0, 180);
      emit(sink, "err", "上游返回 HTTP " + String(status) + "：" + detail);
      break;
    }

    int msgStart = 0;
    int msgEnd = 0;
    if (!spanAfterKey(body, "\"message\"", msgStart, msgEnd)) {
      emit(sink, "err", "响应里没有 message");
      break;
    }
    const String rawMessage = body.substring(msgStart, msgEnd);
    const String think = jsonStringOrEmpty(rawMessage, "\"reasoning_content\"");
    if (think.length() > 0) emit(sink, "think", think);
    const String content = jsonStringOrEmpty(rawMessage, "\"content\"");
    if (content.length() > 0) emit(sink, "text", content);
    messages += ',';
    messages += rawMessage;

    int callsStart = 0;
    int callsEnd = 0;
    if (!spanAfterKey(rawMessage, "\"tool_calls\"", callsStart, callsEnd)) {
      break;  // plain answer, we are done
    }
    const String callsArray = rawMessage.substring(callsStart, callsEnd);
    String calls[4];
    size_t callCount = 0;
    splitObjects(callsArray, calls, 4, callCount);
    if (callCount == 0) break;

    for (size_t i = 0; i < callCount; ++i) {
      const String name = jsonStringOrEmpty(calls[i], "\"name\"");
      const String args = jsonStringOrEmpty(calls[i], "\"arguments\"");
      const String id = jsonStringOrEmpty(calls[i], "\"id\"");
      if (name.length() == 0 || id.length() == 0) continue;

      String sig = name;
      sig += args;
      String result;
      if (sig == lastSig) {
        result = F("{\"ok\":false,\"error\":\"\u91cd\u590d\u8c03\u7528\u5df2\u8df3\u8fc7"
                   "\uff1a\u4e0a\u4e00\u6b65\u5df2\u7ecf\u7528\u76f8\u540c\u53c2\u6570"
                   "\u8c03\u7528\u8fc7\u8fd9\u4e2a\u5de5\u5177\uff0c\u8bf7\u6362\u53c2"
                   "\u6570\u6216\u76f4\u63a5\u7ed9\u7ed3\u8bba\u3002\"}");
        Serial.printf("[agent] tool %s repeated, skipped\n", name.c_str());
      } else {
        lastSig = sig;
        const uint32_t toolStarted = millis();
        result = AgentTools::run(name, args);
        Serial.printf("[agent] tool %s(%s) -> %u B in %ums\n", name.c_str(), args.c_str(),
                      static_cast<unsigned>(result.length()),
                      static_cast<unsigned>(millis() - toolStarted));
      }

      emit(sink, "tool", name + "(" + args + ") -> " + result);

      messages += F(",{\"role\":\"tool\",\"tool_call_id\":\"");
      messages += id;
      messages += F("\",\"content\":\"");
      messages += PortalPages::jsonEscape(result);
      messages += F("\"}");
    }

    if (step == AI_AGENT_MAX_STEPS) {
      messages += F(",{\"role\":\"user\",\"content\":\"\u6b65\u9aa4\u5df2\u7528\u5b8c"
                    "\uff0c\u8bf7\u76f4\u63a5\u6839\u636e\u4e0a\u9762\u7684\u5de5\u5177"
                    "\u7ed3\u679c\u7ed9\u51fa\u6700\u7ec8\u7ed3\u8bba\uff0c\u4e0d\u8981"
                    "\u518d\u8c03\u7528\u5de5\u5177\u3002\"}");
      String wrap;
      wrap.reserve(messages.length() + 400);
      wrap += F("{\"model\":\"");
      wrap += useModel;
      wrap += F("\",\"stream\":false,\"max_tokens\":");
      wrap += String(AI_MAX_TOKENS);
      wrap += F(",\"messages\":[");
      wrap += messages;
      wrap += F("]}");
      String tail;
      int tailStatus = 0;
      if (postChat(wrap, tail, tailStatus) && tailStatus == 200) {
        int s0 = 0;
        int e0 = 0;
        if (spanAfterKey(tail, "\"message\"", s0, e0)) {
          const String c = jsonStringOrEmpty(tail.substring(s0, e0), "\"content\"");
          if (c.length() > 0) emit(sink, "text", c);
        }
      } else {
        emit(sink, "err", "到达步数上限，先给你已拿到的结果");
      }
    }
  }

  emit(sink, "end", "");
  return true;
}

}  // namespace AgentLoop
