#include "AiClient.h"

#include <WiFiClientSecure.h>

#include "Config.h"
#include "AiKey.h"
#include "PortalPages.h"

namespace {

// The free tier is picky: only these answered with 200 during the probe (see
// tools/_models_probe.py). Anything else is rejected before we spend a socket.
const char* kModels[] = {
    "deepseek/deepseek-v4.1-flash", "Qwen/Qwen3.8-Flash",   "z-ai/glm-5.3-flash",
    "moonshotai/Kimi-K3",           "tencent/hy4-flash",    "inclusionai/ling-3.1-flash",
    "minimax/minimax-m3.1-flash",   "meituan/LongCat-2.0",  "ornith/ornith-1.5-122b",
};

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

int readByte(WiFiClientSecure& client, String& line) {
  while (client.available() > 0) {
    const int c = client.read();
    if (c < 0) break;
    if (c == '\n') return 1;
    if (c != '\r' && line.length() < 8192) line += static_cast<char>(c);
    return 0;
  }
  return -1;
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

bool jsonString(const String& blob, const char* key, String& out) {
  return scanJsonString(blob, key, out);
}

String defaultModel() { return String(AI_MODEL_DEFAULT); }

bool modelAllowed(const String& model) {
  if (model.isEmpty()) return false;
  for (const char* allowed : kModels) {
    if (model == allowed) return true;
  }
  return false;
}

bool stream(const String& prompt, const String& model, StreamSink& sink) {
  const String useModel = modelAllowed(model) ? model : String(AI_MODEL_DEFAULT);
  const String apiKey = AiKey::load();

  if (apiKey.length() < 16) {
    emitEvent(sink, "err", "还没有 API key：打开 /setup 粘贴一个，或写进 include/Secrets.h");
    emitEvent(sink, "end", "");
    return false;
  }
  if (WiFi.status() != WL_CONNECTED) {
    emitEvent(sink, "err", "板子没有连上上游 WiFi，先去 /setup 配网");
    emitEvent(sink, "end", "");
    return false;
  }

  String payload;
  payload.reserve(prompt.length() + 420);
  payload += F("{\"model\":\"");
  payload += useModel;
  payload += F("\",\"stream\":true,\"max_tokens\":");
  payload += String(AI_MAX_TOKENS);
  payload += F(",\"messages\":[{\"role\":\"system\",\"content\":\"");
  payload += PortalPages::jsonEscape(String(AI_SYSTEM_PROMPT));
  payload += F("\"},{\"role\":\"user\",\"content\":\"");
  payload += PortalPages::jsonEscape(prompt);
  payload += F("\"}]}");

  WiFiClientSecure client;
  client.setInsecure();  // no RTC on the board, so no certificate validation
  client.setTimeout(AI_READ_TIMEOUT_MS);
  client.setHandshakeTimeout(15);

  const uint32_t started = millis();
  if (!client.connect(AI_API_HOST, AI_API_PORT)) {
    Serial.printf("[ai] connect %s:%u failed\n", AI_API_HOST, AI_API_PORT);
    emitEvent(sink, "err", "连不上 api.commandcode.ai（检查上游网络）");
    emitEvent(sink, "end", "");
    return false;
  }

  String head;
  head.reserve(320);
  head += F("POST ");
  head += AI_API_PATH;
  head += F(" HTTP/1.1\r\nHost: ");
  head += AI_API_HOST;
  head += F("\r\nAuthorization: Bearer ");
  head += apiKey;
  head += F("\r\nContent-Type: application/json\r\nAccept: text/event-stream\r\n");
  head += F("Content-Length: ");
  head += String(payload.length());
  head += F("\r\nConnection: close\r\n\r\n");
  client.print(head);
  client.print(payload);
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
