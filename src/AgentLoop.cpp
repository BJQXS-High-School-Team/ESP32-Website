#include "AgentLoop.h"

#include <WiFi.h>
#include <WiFiClientSecure.h>

#include "AgentTools.h"
#include "AiClient.h"
#include "AiKey.h"
#include "AiProvider.h"
#include "Config.h"
#include "esp_heap_caps.h"
#include "PortalPages.h"
#include "PsramJson.h"
#include "PsramString.h"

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
// Lines are short (a chunk size, a header), so a normal String is fine here.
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

// Copies `count` bytes of chunk payload, then eats the trailing CRLF. The
// payload goes straight into the PSRAM buffer the caller will parse.
bool readExact(WiFiClientSecure& client, size_t count, PsramString& out, uint32_t idleMs) {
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
    char buffer[512];
    const size_t want = min(sizeof(buffer), count - got);
    const int n = client.read(reinterpret_cast<uint8_t*>(buffer), want);
    if (n <= 0) continue;
    if (!out.append(buffer, static_cast<size_t>(n))) return false;
    got += static_cast<size_t>(n);
  }
  return true;
}

// The provider answers application/json; some deployments still use chunked
// framing, so both paths land in `body` as plain JSON - in PSRAM, so a 96 KB
// answer costs the internal heap nothing.
bool readBody(WiFiClientSecure& client, bool chunked, uint32_t idleMs, PsramString& body) {
  body.clear();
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
      char buffer[512];
      const size_t want = min(sizeof(buffer), static_cast<size_t>(AI_AGENT_RESP_MAX) - body.length());
      const int n = client.read(reinterpret_cast<uint8_t*>(buffer), want);
      if (n <= 0) continue;
      if (!body.append(buffer, static_cast<size_t>(n))) break;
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
bool writeAll(WiFiClientSecure& client, const char* data, size_t total, uint32_t deadlineMs) {
  size_t sent = 0;
  const uint8_t* bytes = reinterpret_cast<const uint8_t*>(data);
  const uint32_t started = millis();
  while (sent < total) {
    const size_t n = client.write(bytes + sent, total - sent);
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
bool postOnce(const AiProvider::Info& provider, const PsramString& payload,
               PsramString& body, int& status) {
  status = 0;
  const String apiKey = AiProvider::key(provider);
  if (apiKey.length() < 16) return false;

  WiFiClientSecure client;
  client.setInsecure();
  client.setTimeout(AI_AGENT_READ_TIMEOUT_MS);
  client.setHandshakeTimeout(15);
  Serial.printf("[agent] dial %s:%u heap=%u int=%u psram=%u\n", provider.host, provider.port,
                ESP.getFreeHeap(),
                heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
  const uint32_t dialStart = millis();
  if (!client.connect(provider.host, provider.port)) {
    Serial.printf("[agent] connect %s:%u failed in %ums int=%u\
", provider.host, provider.port,
                  static_cast<unsigned>(millis() - dialStart),
                  heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    return false;
  }
  Serial.printf("[agent] tls up in %ums, sending %u B\n",
                static_cast<unsigned>(millis() - dialStart), static_cast<unsigned>(payload.length()));

  String head;
  head.reserve(320);
  head += F("POST ");
  head += provider.path;
  head += F(" HTTP/1.1\r\nHost: ");
  head += provider.host;
  head += F("\r\nAuthorization: Bearer ");
  head += apiKey;
  head += F("\r\nContent-Type: application/json\r\nAccept: application/json\r\n");
  head += F("Content-Length: ");
  head += String(payload.length());
  head += F("\r\nConnection: close\r\n\r\n");
  if (!writeAll(client, head.c_str(), head.length(), AI_AGENT_WRITE_TIMEOUT_MS) ||
      !writeAll(client, payload.c_str(), payload.length(), AI_AGENT_WRITE_TIMEOUT_MS)) {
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
bool postChat(const AiProvider::Info& provider, const PsramString& payload, PsramString& body,
              int& status) {
  const uint32_t t0 = millis();
  if (postOnce(provider, payload, body, status)) return true;
  Serial.printf("[agent] attempt 1 failed in %ums (status=%d body=%u heap=%u)\n",
                static_cast<unsigned>(millis() - t0), status,
                static_cast<unsigned>(body.length()), ESP.getFreeHeap());
  delay(400);
  body.clear();
  // Only retry blips: a 30 s+ read means the upstream is thinking, not broken.
  if (millis() - t0 > 8000) {
    Serial.println("[agent] slow read, not retrying");
    return false;
  }
  const uint32_t t1 = millis();
  const bool ok = postOnce(provider, payload, body, status);
  Serial.printf("[agent] attempt 2 %s in %ums (status=%d body=%u heap=%u)\n",
                ok ? "ok" : "failed", static_cast<unsigned>(millis() - t1), status,
                static_cast<unsigned>(body.length()), ESP.getFreeHeap());
  return ok;
}

// Signature of a tool call, so a model that repeats itself does not run the
// same tool twice. A hash keeps a 48 KB page_write argument out of the heap.
uint32_t callSignature(const char* name, size_t nameLen, const char* args, size_t argsLen) {
  uint32_t hash = 2166136261u;
  for (size_t i = 0; i < nameLen; ++i) {
    hash = (hash ^ static_cast<uint8_t>(name[i])) * 16777619u;
  }
  hash = (hash ^ '|') * 16777619u;
  for (size_t i = 0; i < argsLen; ++i) {
    hash = (hash ^ static_cast<uint8_t>(args[i])) * 16777619u;
  }
  return hash;
}

}  // namespace

bool run(const AiProvider::Info& provider, const String& prompt, const String& model,
         StreamSink& sink, bool fetchOnly) {
  if (prompt.length() == 0) {
    emit(sink, "err", "prompt 不能为空");
    emit(sink, "end", "");
    return false;
  }
  if (!AiProvider::ready(provider)) {
    emit(sink, "err", String("还没有 ") + provider.label +
                          " 的 API key：打开 /setup 粘贴一个，或写进 include/Secrets.h");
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

  const String useModel = AiProvider::modelAllowed(provider, model)
                              ? model
                              : AiProvider::defaultModel(provider);
  // A chat turn only needs a couple of web fetches; the agent page gets the
  // full budget. Same loop, two budgets.
  const int maxSteps = fetchOnly ? AI_CHAT_TOOL_STEPS : AI_AGENT_MAX_STEPS;
  const uint32_t totalBudget = fetchOnly ? AI_CHAT_TOOL_TOTAL_MS : AI_AGENT_TOTAL_TIMEOUT_MS;
  const char* systemPrompt = fetchOnly ? AI_CHAT_SYSTEM_PROMPT : AI_AGENT_SYSTEM_PROMPT;
  const uint32_t started = millis();

  // system + user, then every assistant/tool turn is appended verbatim. This
  // buffer is the one that grows without a natural bound, so it lives in PSRAM.
  PsramString messages;
  if (!messages.reserve(8192)) {
    emit(sink, "err", "PSRAM 分配失败，没法开始这一轮");
    emit(sink, "end", "");
    return false;
  }
  messages += F("{\"role\":\"system\",\"content\":\"");
  PsramJson::escapeAppend(messages, systemPrompt, strlen(systemPrompt));
  messages += F("\"},{\"role\":\"user\",\"content\":\"");
  PsramJson::escapeAppend(messages, prompt.c_str(), prompt.length());
  messages += F("\"}");

  uint32_t lastSig = 0;
  bool haveSig = false;

  for (int step = 1; step <= maxSteps; ++step) {
    const uint32_t spent = millis() - started;
    if (spent + AI_AGENT_STEP_FLOOR_MS > totalBudget) {
      emit(sink, "err", "整轮只剩 " + String((totalBudget - spent) / 1000) +
                            " s，先停在这里（可以问得更具体一点）");
      break;
    }
    if (ESP.getFreeHeap() < AI_AGENT_MIN_FREE_HEAP) {
      emit(sink, "err", "内存不足，提前结束");
      break;
    }
    if (messages.length() > AI_AGENT_CONTEXT_BYTES) {
      emit(sink, "err", "这一轮的上下文已经到 " +
                            String(static_cast<unsigned>(messages.length() / 1024)) +
                            " KB，先停在这里（问得更具体一点，或换个任务）");
      break;
    }

    emit(sink, "step", String(step));

    PsramString payload;
    payload.reserve(messages.length() + 2600);
    payload += F("{\"model\":\"");
    payload += useModel;
    payload += F("\",\"stream\":false,\"max_tokens\":");
    payload += String(AI_MAX_TOKENS);
    payload += F(",\"tools\":");
    payload += fetchOnly ? AgentTools::catalogFetchOnly() : AgentTools::catalog();
    payload += F(",\"messages\":[");
    payload += messages;
    payload += F("]}");

    Serial.printf("[agent] step %d payload=%u heap=%u psram=%u\n", step,
                  static_cast<unsigned>(payload.length()), ESP.getFreeHeap(),
                  static_cast<unsigned>(Psram::freeBytes()));
    PsramString body;
    body.reserve(16384);
    int status = 0;
    if (!postChat(provider, payload, body, status)) {
      Serial.printf("[agent] step %d gave up: status=%d body=%u heap=%u\n", step, status,
                    static_cast<unsigned>(body.length()), ESP.getFreeHeap());
      emit(sink, "err", "上游没有响应（连接或读取超时）");
      break;
    }
    if (status != 200) {
      String detail(body.c_str());
      if (detail.length() > 180) detail = detail.substring(0, 180);
      detail.replace("\n", " ");
      emit(sink, "err", "上游返回 HTTP " + String(status) + "：" + detail);
      break;
    }

    PsramJson::Span msg;
    if (!PsramJson::containerSpan(body.c_str(), body.length(), "\"message\"", msg)) {
      emit(sink, "err", "响应里没有 message");
      break;
    }
    const char* rawMessage = body.c_str() + msg.start;

    PsramString think;
    if (PsramJson::stringValue(rawMessage, msg.length, "\"reasoning_content\"", think) &&
        think.length() > 0) {
      emit(sink, "think", think.toString());
    }
    PsramString content;
    if (PsramJson::stringValue(rawMessage, msg.length, "\"content\"", content) &&
        content.length() > 0) {
      emit(sink, "text", content.toString());
    }
    messages += ',';
    messages.append(rawMessage, msg.length);

    PsramJson::Span calls;
    if (!PsramJson::containerSpan(rawMessage, msg.length, "\"tool_calls\"", calls)) {
      // No tool call means the model thinks it is done. If it produced no text
      // either, the token budget went into reasoning_content and the turn ends
      // blank - say that out loud instead of closing with an empty bubble.
      if (content.length() == 0 && think.length() > 0) {
        Serial.printf("[agent] step %d returned reasoning only (%u B)\n", step,
                      static_cast<unsigned>(think.length()));
        emit(sink, "err",
             "上游只返回了思考过程，正文是空的：这一轮的 max_tokens 被推理用完了，"
             "把要求拆小一点（或者让它先说结论）再试");
      }
      break;  // plain answer, we are done
    }
    const char* callsArray = rawMessage + calls.start;
    PsramJson::Span callSpans[4];
    const size_t callCount = PsramJson::objectSpans(callsArray, calls.length, callSpans, 4);
    if (callCount == 0) break;

    for (size_t i = 0; i < callCount; ++i) {
      const char* call = callsArray + callSpans[i].start;
      const size_t callLen = callSpans[i].length;
      PsramString name;
      PsramString args;
      PsramString id;
      PsramJson::stringValue(call, callLen, "\"name\"", name);
      PsramJson::stringValue(call, callLen, "\"arguments\"", args);
      PsramJson::stringValue(call, callLen, "\"id\"", id);
      if (name.empty() || id.empty()) continue;

      const uint32_t sig = callSignature(name.c_str(), name.length(), args.c_str(), args.length());
      PsramString result;
      if (haveSig && sig == lastSig) {
        result += F("{\"ok\":false,\"error\":\"\u91cd\u590d\u8c03\u7528\u5df2\u8df3\u8fc7"
                    "\uff1a\u4e0a\u4e00\u6b65\u5df2\u7ecf\u7528\u76f8\u540c\u53c2\u6570"
                    "\u8c03\u7528\u8fc7\u8fd9\u4e2a\u5de5\u5177\uff0c\u8bf7\u6362\u53c2"
                    "\u6570\u6216\u76f4\u63a5\u7ed9\u7ed3\u8bba\u3002\"}");
        Serial.printf("[agent] tool %s repeated, skipped\n", name.c_str());
      } else {
        lastSig = sig;
        haveSig = true;
        const uint32_t toolStarted = millis();
        AgentTools::run(name.c_str(), name.length(), args.c_str(), args.length(), result);
        Serial.printf("[agent] tool %s(%s) -> %u B in %ums\n", name.c_str(), args.c_str(),
                      static_cast<unsigned>(result.length()),
                      static_cast<unsigned>(millis() - toolStarted));
      }

      // The UI only shows a preview: keep the copy small even when the tool
      // handed back 16 KB or the model sent a whole page.
      String preview;
      preview.reserve(1000);
      preview += name.toString();
      preview += '(';
      preview.concat(args.c_str(), static_cast<unsigned>(args.length() < 200 ? args.length() : 200));
      preview += ") -> ";
      preview.concat(result.c_str(),
                     static_cast<unsigned>(result.length() < 700 ? result.length() : 700));
      emit(sink, "tool", preview);

      messages += F(",{\"role\":\"tool\",\"tool_call_id\":\"");
      PsramJson::escapeAppend(messages, id.c_str(), id.length());
      messages += F("\",\"content\":\"");
      PsramJson::escapeAppend(messages, result.c_str(), result.length());
      messages += F("\"}");
    }

    if (step == maxSteps) {
      messages += F(",{\"role\":\"user\",\"content\":\"\u6b65\u9aa4\u5df2\u7528\u5b8c"
                    "\uff0c\u8bf7\u76f4\u63a5\u6839\u636e\u4e0a\u9762\u7684\u5de5\u5177"
                    "\u7ed3\u679c\u7ed9\u51fa\u6700\u7ec8\u7ed3\u8bba\uff0c\u4e0d\u8981"
                    "\u518d\u8c03\u7528\u5de5\u5177\u3002\"}");
      PsramString wrap;
      wrap.reserve(messages.length() + 400);
      wrap += F("{\"model\":\"");
      wrap += useModel;
      wrap += F("\",\"stream\":false,\"max_tokens\":");
      wrap += String(AI_MAX_TOKENS);
      wrap += F(",\"messages\":[");
      wrap += messages;
      wrap += F("]}");
      PsramString tail;
      int tailStatus = 0;
      if (postChat(provider, wrap, tail, tailStatus) && tailStatus == 200) {
        PsramJson::Span finalMsg;
        if (PsramJson::containerSpan(tail.c_str(), tail.length(), "\"message\"", finalMsg)) {
          PsramString c;
          if (PsramJson::stringValue(tail.c_str() + finalMsg.start, finalMsg.length, "\"content\"",
                                     c) &&
              c.length() > 0) {
            emit(sink, "text", c.toString());
          }
        }
      } else {
        emit(sink, "err", "到达步数上限，先给你已拿到的结果");
      }
    }
  }

  Serial.printf("[agent] done heap=%u psram=%u\n", ESP.getFreeHeap(),
                static_cast<unsigned>(Psram::freeBytes()));
  emit(sink, "end", "");
  return true;
}

}  // namespace AgentLoop
