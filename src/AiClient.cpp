#include "AiClient.h"

#include "ImageStore.h"
#include "PsramJson.h"

#include <WiFiClientSecure.h>

#include "Config.h"
#include "AiKey.h"
#include "AiProvider.h"
#include "PortalPages.h"

namespace {

void emitEvent(StreamSink& sink, const char* type, const String& data) {
  String line;
  line.reserve(data.length() + 40);
  line += F("data: {\"t\":\"");
  line += type;
  line += F("\",\"d\":\"");
  line += PortalPages::jsonEscape(data);
  line += F("\"}\n\n");
  sink.print(line);
}

// Appends one UTF-8 code point for a \uXXXX escape, pairing surrogates.
void appendUtf8(String& out, uint32_t code) {
  if (code <= 0x7F) {
    out += static_cast<char>(code);
  } else if (code <= 0x7FF) {
    out += static_cast<char>(0xC0 | (code >> 6));
    out += static_cast<char>(0x80 | (code & 0x3F));
  } else if (code <= 0xFFFF) {
    out += static_cast<char>(0xE0 | (code >> 12));
    out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (code & 0x3F));
  } else {
    out += static_cast<char>(0xF0 | (code >> 18));
    out += static_cast<char>(0x80 | ((code >> 12) & 0x3F));
    out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (code & 0x3F));
  }
}

// Pulls the JSON string that follows "key": from `blob`. Returns false for
// null/absent values. Only what the SSE delta needs, no general parser.
bool scanJsonString(const String& blob, const char* key, String& out) {
  out = "";
  const int keyLen = static_cast<int>(strlen(key));
  int from = 0;
  while (true) {
    const int at = blob.indexOf(key, from);
    if (at < 0) return false;
    const int afterKey = at + keyLen;
    if (afterKey < static_cast<int>(blob.length()) && blob[afterKey] == '"') {
      from = afterKey + 1;
      continue;  // matched a prefix of a longer key
    }
    int i = afterKey;
    while (i < static_cast<int>(blob.length()) && (blob[i] == ' ' || blob[i] == '\t')) ++i;
    if (i >= static_cast<int>(blob.length()) || blob[i] != ':') {
      from = afterKey;
      continue;
    }
    ++i;
    while (i < static_cast<int>(blob.length()) && (blob[i] == ' ' || blob[i] == '\t')) ++i;
    if (i >= static_cast<int>(blob.length())) return false;
    if (blob[i] == 'n') return false;  // null
    if (blob[i] != '"') return false;

    ++i;
    bool escaped = false;
    while (i < static_cast<int>(blob.length())) {
      const char c = blob[i];
      if (escaped) {
        escaped = false;
        switch (c) {
          case 'n': out += '\n'; break;
          case 't': out += '\t'; break;
          case 'r': break;
          case 'b': out += '\b'; break;
          case 'f': out += '\f'; break;
          case 'u': {
            if (i + 4 < static_cast<int>(blob.length())) {
              const uint32_t code = strtoul(blob.substring(i + 1, i + 5).c_str(), nullptr, 16);
              appendUtf8(out, code);
              i += 4;
            }
            break;
          }
          case '"': out += '"'; break;
          case '\\': out += '\\'; break;
          case '/': out += '/'; break;
          default: out += c; break;
        }
        ++i;
        continue;
      }
      if (c == '\\') {
        escaped = true;
        ++i;
        continue;
      }
      if (c == '"') return true;
      out += c;
      ++i;
    }
    return true;  // unterminated but we keep what we have
  }
}

// Reads one CRLF-terminated line; returns false on idle timeout / disconnect.
bool readLine(WiFiClientSecure& client, String& line, uint32_t idleMs) {
  line = "";
  const uint32_t deadline = millis() + idleMs;
  while (true) {
    if (client.available() > 0) {
      const int c = client.read();
      if (c < 0) return false;
      if (c == '\n') {
        if (line.endsWith("\r")) line.remove(line.length() - 1);
        return true;
      }
      if (line.length() < 8192) line += static_cast<char>(c);
      continue;
    }
    if (!client.connected()) return line.length() > 0;
    if (static_cast<int32_t>(millis() - deadline) > 0) return line.length() > 0;
    vTaskDelay(pdMS_TO_TICKS(2));
  }
}

}  // namespace

namespace AiClient {

namespace {
// A counter rather than a lock: the hotspot is shared, so a phone and a laptop
// may both be talking to the board. AI_MAX_RUNS is the memory ceiling (each run
// owns a TLS client), and the heap floor stops one more handshake from pushing
// the board into a reboot.
volatile int gRuns = 0;
}

bool runBegin() {
  if (gRuns >= AI_MAX_RUNS) return false;
  ++gRuns;
  return true;
}

// Visitors beyond AI_MAX_RUNS are queued instead of refused: their request stays
// open and starts as soon as somebody finishes. The heap check means a genuinely
// tight board waits too, rather than failing in the middle of a handshake.
bool runBeginWait(uint32_t ms) {
  const uint32_t deadline = millis() + ms;
  // The real limit is one contiguous block big enough for an mbedTLS session,
  // not the total: after one run the free heap still looks fine while the
  // largest block is too small for a second handshake.
  while (gRuns >= AI_MAX_RUNS || ESP.getMaxAllocHeap() < AI_RUN_MIN_HEAP) {
    if (static_cast<int32_t>(millis() - deadline) >= 0) return false;
    vTaskDelay(pdMS_TO_TICKS(250));
  }
  ++gRuns;
  return true;
}

void runEnd() {
  if (gRuns > 0) --gRuns;
}

bool runBusy() { return gRuns > 0; }

int runCount() { return gRuns; }

bool jsonString(const String& blob, const char* key, String& out) {
  return scanJsonString(blob, key, out);
}

String defaultModel() { return AiProvider::defaultModel(AiProvider::fallbackDefault()); }

bool modelAllowed(const String& model) {
  return AiProvider::modelAllowed(AiProvider::fallbackDefault(), model);
}

bool stream(const AiProvider::Info& provider, const String& prompt, const String& model,
            StreamSink& sink, bool useImage, const String& historyJson) {
  const String useModel = AiProvider::modelAllowed(provider, model)
                              ? model
                              : AiProvider::defaultModel(provider);
  const String apiKey = AiProvider::key(provider);

  if (apiKey.length() < 16) {
    emitEvent(sink, "err", String("还没有 ") + provider.label +
                              " 的 API key：打开 /setup 粘贴一个，或写进 include/Secrets.h");
    emitEvent(sink, "end", "");
    return false;
  }
  if (WiFi.status() != WL_CONNECTED) {
    emitEvent(sink, "err", "板子没有连上上游 WiFi，先去 /setup 配网");
    emitEvent(sink, "end", "");
    return false;
  }

  // The whole request body lives in PSRAM: forty turns of chat plus a picture is
  // far more than the internal heap would ever hold.
  PsramString payload;
  if (!payload.reserve(static_cast<size_t>(prompt.length()) +
                       static_cast<size_t>(historyJson.length()) + 640)) {
    emitEvent(sink, "err", "内存不够，拼不出这次请求");
    emitEvent(sink, "end", "");
    return false;
  }
  payload += F("{\"model\":\"");
  payload += useModel;
  payload += F("\",\"stream\":true");
  if (AI_MAX_TOKENS > 0) {
    payload += F(",\"max_tokens\":");
    payload += String(AI_MAX_TOKENS);
  }
  payload += F(",\"messages\":[{\"role\":\"system\",\"content\":\"");
  PsramJson::escapeAppend(payload, AI_SYSTEM_PROMPT, strlen(AI_SYSTEM_PROMPT));
  payload += F("\"}");

  // Earlier turns as the browser remembers them: keep the newest ones that still
  // fit the budget, drop the oldest, so a long chat degrades instead of blowing up.
  size_t historyTurns = 0;
  if (historyJson.length() > 2) {
    PsramJson::Span items[AI_CHAT_HISTORY_TURNS];
    const size_t found = PsramJson::objectSpans(historyJson.c_str(), historyJson.length(), items,
                                                AI_CHAT_HISTORY_TURNS);
    size_t spent = 0;
    size_t first = found;
    while (first > 0 && spent + items[first - 1].length <= AI_CHAT_CONTEXT_BYTES) {
      spent += items[first - 1].length;
      --first;
    }
    for (size_t i = first; i < found; ++i) {
      payload += ',';
      payload.append(historyJson.c_str() + items[i].start, items[i].length);
      ++historyTurns;
    }
  }

  payload += F(",{\"role\":\"user\",\"content\":");
  if (useImage && ImageStore::present()) {
    // Same multimodal shape the agent loop uses: text part + data: URL.
    PsramString parts;
    if (!parts.reserve(ImageStore::length() * 2 + 256)) {
      emitEvent(sink, "err", "图片太大，内存不够");
      emitEvent(sink, "end", "");
      return false;
    }
    parts += F("[{\"type\":\"text\",\"text\":\"");
    PsramJson::escapeAppend(parts, prompt.c_str(), prompt.length());
    parts += F("\"},{\"type\":\"image_url\",\"image_url\":{\"url\":\"");
    if (!ImageStore::appendDataUrl(parts)) {
      emitEvent(sink, "err", "图片太大，base64 塞不进内存");
      emitEvent(sink, "end", "");
      return false;
    }
    parts += F("\"}}]");
    payload += parts.c_str();
  } else {
    payload += '"';
    PsramJson::escapeAppend(payload, prompt.c_str(), prompt.length());
    payload += '"';
  }
  payload += F("}]}");

  WiFiClientSecure client;
  client.setInsecure();  // no RTC on the board, so no certificate validation
  client.setTimeout(AI_READ_TIMEOUT_MS);
  client.setHandshakeTimeout(15);

  const uint32_t started = millis();
  if (!client.connect(provider.host, provider.port)) {
    Serial.printf("[ai] history=%u turns\n", static_cast<unsigned>(historyTurns));
  Serial.printf("[ai] connect %s:%u failed\
", provider.host, provider.port);
    emitEvent(sink, "err", String("连不上 ") + provider.host + "（检查上游网络）");
    emitEvent(sink, "end", "");
    return false;
  }

  String head;
  head.reserve(320);
  head += F("POST ");
  head += provider.path;
  head += F(" HTTP/1.1\r\nHost: ");
  head += provider.host;
  head += F("\r\nAuthorization: Bearer ");
  head += apiKey;
  head += F("\r\nContent-Type: application/json\r\nAccept: text/event-stream\r\n");
  head += F("Content-Length: ");
  head += String(payload.length());
  head += F("\r\nConnection: close\r\n\r\n");
  client.print(head);
  client.write(reinterpret_cast<const uint8_t*>(payload.c_str()), payload.length());
  client.flush();

  String line;
  int status = 0;
  if (!readLine(client, line, AI_READ_TIMEOUT_MS)) {
    emitEvent(sink, "err", "没有收到 API 响应");
    emitEvent(sink, "end", "");
    client.stop();
    return false;
  }
  const int firstSpace = line.indexOf(' ');
  if (firstSpace > 0) status = line.substring(firstSpace + 1, firstSpace + 4).toInt();

  // Skip headers.
  while (readLine(client, line, AI_READ_TIMEOUT_MS)) {
    if (line.length() == 0) break;
  }

  if (status != 200) {
    String detail;
    while (readLine(client, line, 2500) && detail.length() < 500) {
      detail += line;
      detail += ' ';
    }
    detail.trim();
    if (detail.length() == 0) detail = String("HTTP ") + String(status);
    Serial.printf("[ai] provider %d: %s\n", status, detail.c_str());
    emitEvent(sink, "err", detail.substring(0, 300));
    emitEvent(sink, "end", "");
    client.stop();
    return false;
  }

  size_t emitted = 0;
  bool sawDone = false;
  while (true) {
    if (static_cast<int32_t>(millis() - (started + AI_TOTAL_TIMEOUT_MS)) > 0) {
      emitEvent(sink, "err", "上游超时，已断开");
      break;
    }
    if (!readLine(client, line, AI_READ_TIMEOUT_MS)) break;
    if (!sink.alive()) {
      Serial.println("[ai] browser hung up, stopping");
      break;
    }
    if (line.length() == 0) continue;
    if (!line.startsWith("data:")) continue;

    String chunk = line.substring(5);
    chunk.trim();
    if (chunk.length() == 0) continue;
    if (chunk == "[DONE]") {
      sawDone = true;
      break;
    }
    if (chunk.indexOf("\"error\"") >= 0) {
      String message;
      if (!scanJsonString(chunk, "\"message\"", message) || message.isEmpty()) {
        message = chunk.substring(0, 200);
      }
      emitEvent(sink, "err", message);
      continue;
    }

    String think;
    if (scanJsonString(chunk, "\"reasoning_content\"", think) && think.length() > 0) {
      emitEvent(sink, "think", think);
    }
    String text;
    if (scanJsonString(chunk, "\"content\"", text) && text.length() > 0) {
      emitEvent(sink, "text", text);
      emitted += text.length();
    }
  }

  emitEvent(sink, "end", "");
  client.stop();
  Serial.printf("[ai] %s %s %u bytes in %lums\n", sawDone ? "done" : "ended", useModel.c_str(),
                static_cast<unsigned>(emitted),
                static_cast<unsigned long>(millis() - started));
  return sawDone;
}

}  // namespace AiClient
