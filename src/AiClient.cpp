#include "AiClient.h"

#include "ImageStore.h"
#include "PsramJson.h"

#include <WiFiClientSecure.h>

#include "Config.h"
#include "NetManager.h"
#include "AiKey.h"
#include "AiProvider.h"
#include "PortalPages.h"

#include "sched_core.h"
#include "provider_core.h"
#include "usage_core.h"
#include "EventBus.h"
#include "SystemMonitor.h"
#include "UserService.h"

namespace {

// `write()` on a TLS client hands the buffer to mbedTLS in one call and returns
// how many bytes it actually took; the rest is dropped on the floor. A 3.7 KB
// chat body written in one go therefore reached the server half-sent, the server
// sat waiting for the remainder and the socket died without a status line. Loop
// in 1 KB pieces (one TLS record, one lwIP send buffer) until every byte is
// accepted or the deadline passes, and say how far it got when it does not.
bool writeAllSliced(Client& client, const char* data, size_t total, uint32_t deadlineMs) {
  size_t sent = 0;
  const uint8_t* bytes = reinterpret_cast<const uint8_t*>(data);
  const uint32_t started = millis();
  constexpr size_t kChunk = 1024;
  while (sent < total) {
    const size_t offer = total - sent > kChunk ? kChunk : total - sent;
    const size_t n = client.write(bytes + sent, offer);
    if (n > 0) {
      sent += n;
      continue;
    }
    if (millis() - started > deadlineMs) {
      Serial.printf("[ai] short write %u/%u (connected=%d available=%d err=%d)\n",
                    static_cast<unsigned>(sent), static_cast<unsigned>(total),
                    client.connected() ? 1 : 0, client.available(),
                    static_cast<int>(client.getWriteError()));
      return false;
    }
    delay(5);
  }
  return true;
}

// The answer currently being streamed, for the transcript (Phase 3.2). Bounded
// at SESS_TURN_BYTES because that is the most appendTurn() will ever store: a
// buffer that keeps growing past the point where it would be truncated buys
// nothing and costs a reallocation every few tokens.
String gCaptured;
bool gCapturing = false;
constexpr size_t kCaptureCap = SESS_TURN_BYTES;

void captureText(const String& data) {
  if (!gCapturing) return;
  if (gCaptured.length() >= kCaptureCap) return;
  const size_t room = kCaptureCap - gCaptured.length();
  if (data.length() <= room) {
    gCaptured += data;
  } else {
    gCaptured += data.substring(0, room);
  }
}

void emitEvent(StreamSink& sink, const char* type, const String& data) {
  String line;
  line.reserve(data.length() + 40);
  line += F("data: {\"t\":\"");
  line += type;
  line += F("\",\"d\":\"");
  line += PortalPages::jsonEscape(data);
  line += F("\"}\n\n");
  sink.print(line);
  // After the write: a client that hung up must not cost the transcript its
  // last words, since the answer did arrive.
  if (strcmp(type, "text") == 0) captureText(data);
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
bool readLine(Client& client, String& line, uint32_t idleMs) {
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

// readLine(), but it keeps the answer stream warm while it waits: a model can be
// quiet for ten seconds between chunks, and every proxy on the way here treats
// that as a dead client (our own C5 relay reclaims an answered connection after
// 6 s of silence). An SSE comment frame - a line starting with ':' - is ignored
// by EventSource and by this repository's own parsers, so the page never sees it.
bool readLineLive(Client& client, String& line, uint32_t idleMs, StreamSink& sink,
                  uint32_t& lastBeat) {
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
    if (millis() - lastBeat >= 2000) {
      lastBeat = millis();
      // A zero-length write means the socket is gone; the caller's sink already
      // knows what to do with that, so leave the decision to it.
      sink.print(F(": wait\n\n"));
      if (!sink.alive()) return line.length() > 0;
    }
  }
}

}  // namespace

namespace AiClient {

namespace {
// The scheduler owns the policy; this file only knows how to talk to it.
//
// Tickets are per TASK, not per call, because the admission call and the release
// call happen in different functions on the same FreeRTOS task (takeTicket() in
// the request task, runEnd() at the end of the stream). Keying on the task handle
// keeps that pairing honest: a task that forgets to release blocks only itself,
// and a ticket can never be released by a task that never took it.
//
// The request task already owns its stack when the admission hook runs.
struct TaskTicket {
  void* task;
  uint16_t ticket;
};
constexpr size_t kTaskTickets = SCHED_MAX_TICKETS;
TaskTicket gTaskTickets[kTaskTickets] = {};

sched_t gSched;
bool gSchedReady = false;

// 漏斗（sched_core 的 admit 回调）：什么时候允许一个排队者真正开跑。
//
// 原来只看 `ESP.getMaxAllocHeap() >= AI_RUN_MIN_HEAP`(24576)，而排队者**自己**
// 就是那个把最大块变小的人：一个 /api/agent 请求带 10 KB 的栈，栈一大块地从内部
// 堆上切走，最大连续块立刻掉到 20 KB 上下，于是回调永远说"不行"，队列空转、
// 每个浏览器等满 60 秒拿到"排队太久"。2026-12-11 的现场：板子 free 57 KB、
// 最大块 34 KB，一个请求排了 60 秒一次都没被放行。
//
// 所以两个数一起看：总空闲要够（把排队者自己的栈也算进去），同时还得有一块
// 至少 12 KB 的连续内存给 TLS 记录层。12 KB 是 mbedTLS 一次收发的量级，比
// 24 KB 的准入线小一半 —— 准入线本来也不是"一次分配"，是一次握手的峰值。
bool heapAdmit(void*, size_t want) {
  const uint32_t largest = ESP.getMaxAllocHeap();
  const uint32_t freeHeap = ESP.getFreeHeap();
  const uint32_t need = want + AI_RUN_RESERVE;
  const bool ok = largest >= AI_RUN_RESERVE && freeHeap >= need;
  if (!ok) {
    static uint32_t lastPrint = 0;
    const uint32_t now = millis();
    if (now - lastPrint > 1000) {
      lastPrint = now;
      Serial.printf("[ai] admit refused: largest=%u free=%u need=%u\n", static_cast<unsigned>(largest),
                    static_cast<unsigned>(freeHeap), static_cast<unsigned>(need));
    }
  }
  return ok;
}

void ensureSched() {
  if (gSchedReady) return;
  sched_init(&gSched, heapAdmit, nullptr, AI_RUN_MIN_HEAP);
  gSchedReady = true;
}

void rememberTicket(uint16_t ticket) {
  void* self = reinterpret_cast<void*>(xTaskGetCurrentTaskHandle());
  for (size_t i = 0; i < kTaskTickets; ++i) {
    if (gTaskTickets[i].task == self) {
      gTaskTickets[i].ticket = ticket;
      return;
    }
  }
  for (size_t i = 0; i < kTaskTickets; ++i) {
    if (gTaskTickets[i].task == nullptr) {
      gTaskTickets[i].task = self;
      gTaskTickets[i].ticket = ticket;
      return;
    }
  }
  // More concurrent AI tasks than slots: the oldest entry is stale by definition,
  // because a task that is still streaming cannot have been recycled this long.
  for (size_t i = 0; i + 1 < kTaskTickets; ++i) gTaskTickets[i] = gTaskTickets[i + 1];
  gTaskTickets[kTaskTickets - 1].task = self;
  gTaskTickets[kTaskTickets - 1].ticket = ticket;
}

uint16_t takeTicketHandle() {
  void* self = reinterpret_cast<void*>(xTaskGetCurrentTaskHandle());
  for (size_t i = 0; i < kTaskTickets; ++i) {
    if (gTaskTickets[i].task == self && gTaskTickets[i].ticket != 0) {
      return gTaskTickets[i].ticket;
    }
  }
  return 0;
}

void forgetTicket() {
  void* self = reinterpret_cast<void*>(xTaskGetCurrentTaskHandle());
  for (size_t i = 0; i < kTaskTickets; ++i) {
    if (gTaskTickets[i].task == self) {
      gTaskTickets[i].task = nullptr;
      gTaskTickets[i].ticket = 0;
      return;
    }
  }
}

// Announces a queue transition. `why` is a short tag the page may ignore; the
// numbers are the payload that matters.
void publishSched(const char* why) {
  if (!gSchedReady) return;
  char payload[80];
  snprintf(payload, sizeof(payload), "{\"why\":\"%s\",\"running\":%d,\"waiting\":%d}", why,
           static_cast<int>(sched_running_count(&gSched)),
           static_cast<int>(sched_waiting(&gSched)));
  EventBus::publish(EVENT_TOPIC_AI, payload, strlen(payload));
}
}  // namespace

bool runBegin() {
  ensureSched();
  uint16_t ticket = 0;
  const sched_take_t got = sched_take(&gSched, "", millis(), &ticket);
  if (got == SCHED_TAKE_OK) {
    rememberTicket(ticket);
    publishSched("start");
    return true;
  }
  // Parked in line instead: the caller that cannot wait releases it immediately
  // rather than leaving a phantom place in the queue.
  if (got == SCHED_TAKE_WAITING && ticket != 0) {
    sched_release(&gSched, ticket, SCHED_REASON_CANCELLED, millis());
  }
  return false;
}

String admissionError(uint32_t floor) {
  const unsigned need = floor > AI_RUN_REQUIRED ? floor : AI_RUN_REQUIRED;
  const unsigned free = ESP.getFreeHeap(), largest = ESP.getMaxAllocHeap();
  if (free >= need && largest >= AI_RUN_RESERVE) return String();
  char reason[176];
  snprintf(reason, sizeof(reason), "内部堆可用 %u B，需 %u B；最大连续块 %u B，需 %u B",
           free, need, largest, static_cast<unsigned>(AI_RUN_RESERVE));
  return String(reason);
}

bool beginOrExplain(StreamSink& sink, void (*event)(StreamSink&, const char*, const String&)) {
  ensureSched();
  const uint32_t start = millis();
  sched_tick(&gSched, start);
  uint16_t ticket = 0;
  const auto got = sched_take(&gSched, "", start, &ticket);
  if (!ticket) {
    event(sink, "err", got == SCHED_TAKE_FULL ? "等待队列已满，请稍后重试" : "暂时无法排队，请稍后重试");
    event(sink, "end", "");
    return false;
  }
  if (got == SCHED_TAKE_WAITING) publishSched("queue");
  uint32_t last = start - 1500u;
  String error;
  while (sink.alive()) {
    const uint32_t now = millis(), elapsed = now - start;
    sched_tick(&gSched, now);
    if (sched_running(&gSched, ticket)) {
      rememberTicket(ticket);
      publishSched("start");
      return true;
    }
    if (sched_state(&gSched, ticket) != SCHED_WAITING) {
      error = "排队已结束，请重新发送";
      break;
    }
    if (elapsed >= AI_QUEUE_WAIT_MS) {
      error = String("排队超过 ") + String(AI_QUEUE_WAIT_MS / 1000) + " 秒，请稍后重试";
      break;
    }
    if (now - last >= 1500) {
      last = now;
      const int position = sched_position(&gSched, ticket);
      String msg = String("排队第 ") + String(position) + " 位，已等 " + String(elapsed / 1000) + " 秒。";
      const String low = admissionError(AI_RUN_REQUIRED);
      if (low.length()) msg += low;
      else msg += String("运行中 ") + String(sched_running_count(&gSched)) + " 个请求";
      event(sink, "queue", msg);
    }
    vTaskDelay(pdMS_TO_TICKS(250));
  }
  sched_release(&gSched, ticket, SCHED_REASON_CANCELLED, millis());
  publishSched("cancel");
  if (error.length() && sink.alive()) {
    event(sink, "err", error);
    event(sink, "end", "");
  }
  return false;
}

void runEnd() {
  // The account's run slot is NOT released here: the run task owns it through an
  // RAII guard (see AiServer/AgentServer's RunQuota), because this function is
  // only reached by a run that got far enough to take a scheduler ticket, while
  // the account slot was reserved by the HTTP layer before the task even existed.
  // Releasing here as well would let a leaked early-return path look fixed.
  if (!gSchedReady) return;
  const uint16_t ticket = takeTicketHandle();
  if (ticket == 0) return;
  sched_release(&gSched, ticket, SCHED_REASON_DONE, millis());
  forgetTicket();
  // A slot freeing up is the one thing a waiting page cannot see any other way:
  // its own request is parked in a task, so nothing it sends can report progress.
  publishSched("done");
}

bool runBusy() { return runCount() > 0; }

int runCount() {
  if (!gSchedReady) return 0;
  sched_tick(&gSched, millis());
  return sched_running_count(&gSched);
}

int runQueuePosition() {
  if (!gSchedReady) return 0;
  sched_tick(&gSched, millis());
  const uint16_t ticket = takeTicketHandle();
  if (ticket == 0) return 0;
  return sched_position(&gSched, ticket);
}

int runQueueDepth() {
  if (!gSchedReady) return 0;
  sched_tick(&gSched, millis());
  return sched_waiting(&gSched);
}

bool jsonString(const String& blob, const char* key, String& out) {
  return scanJsonString(blob, key, out);
}

void captureBegin() {
  gCaptured = "";
  gCapturing = true;
}

String captureTake() {
  gCapturing = false;
  // The Arduino String has no swap(): a copy of at most SESS_TURN_BYTES, once
  // per run, is cheaper than hand-rolling the move.
  String out = gCaptured;
  gCaptured = "";
  return out;
}

void captureAppend(const String& text) { captureText(text); }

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
  if (!gNet.uplinkUp()) {
    emitEvent(sink, "err", "板子现在没有上行：STA 没连、C5 也没有租约，先去 /setup 或 /config");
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
  // Ask the endpoint to close the stream with a usage object. Measured
  // 2026-12-09: the gateway accepts this field too (200) *and* already reports
  // usage without it, so the flag is only here for the official endpoint's
  // documented behaviour. A gateway that does not know the field may reject the
  // whole body, which is why it still rides on the provider flag.
  if (provider.official) {
    payload += F(",\"stream_options\":{\"include_usage\":true}");
  }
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
    // Same multimodal shape the agent loop uses: a text part plus one image_url
    // part per stored picture (the providers cap a turn at four images, which is
    // what IMAGE_MAX_COUNT is).
    PsramString parts;
    if (!ImageStore::appendParts(parts, prompt.c_str(), prompt.length())) {
      emitEvent(sink, "err", "图片太大，base64 塞不进内存");
      emitEvent(sink, "end", "");
      return false;
    }
    payload += parts.c_str();
  } else {
    payload += '"';
    PsramJson::escapeAppend(payload, prompt.c_str(), prompt.length());
    payload += '"';
  }
  payload += F("}]}");

  // One socket reused across attempts: a failed try is closed before the next
  // connect, because a half-read response cannot be resumed.
  const AiProvider::Endpoint endpoint = AiProvider::endpoint(provider);

  // The transport follows the URL: a base URL may be plain http (a gateway on
  // the LAN), and dialling TLS at a plain port fails with an mbedTLS error that
  // says nothing about the actual mistake. Both types derive from Client, so the
  // request below is identical either way.
  WiFiClientSecure secure;
  WiFiClient plain;
  Client* client = &plain;
  if (endpoint.tls) {
    secure.setInsecure();  // no RTC on the board, so no certificate validation
    secure.setHandshakeTimeout(15);
    client = &secure;
  }
  client->setTimeout((AI_READ_TIMEOUT_MS + 999) / 1000);  // seconds, not ms

  const uint32_t started = millis();
  String line;
  String detail;
  int status = 0;
  provider_error_t failure = PROV_ERR_NETWORK;
  bool retried = false;

  for (int attempt = 1;; ++attempt) {
    detail = "";
    status = 0;
    uint32_t retryAfterMs = 0;
    bool hasRetryAfter = false;

    if (!client->connect(endpoint.host.c_str(), endpoint.port)) {
      // Status 0 is the classification's word for "nothing came back".
      failure = provider_error_classify(0, nullptr, 0);
      Serial.printf("[ai] connect %s:%u failed (attempt %d, %s)\n", endpoint.host.c_str(),
                    endpoint.port, attempt, provider_error_name(failure));
    } else {
      String head;
      head.reserve(320);
      head += F("POST ");
      head += endpoint.path;
      head += F(" HTTP/1.1\r\nHost: ");
      head += endpoint.host;
      // A gateway on a non-standard port is the common case for a custom base
      // URL, and HTTP/1.1 says the Host header carries the port.
      if ((endpoint.tls && endpoint.port != 443) || (!endpoint.tls && endpoint.port != 80)) {
        head += ':';
        head += String(endpoint.port);
      }
      head += F("\r\nAuthorization: Bearer ");
      head += apiKey;
      head += F("\r\nContent-Type: application/json\r\nAccept: text/event-stream\r\n");
      head += F("Content-Length: ");
      head += String(payload.length());
      head += F("\r\nConnection: close\r\n\r\n");
      const bool wrote =
          writeAllSliced(*client, head.c_str(), head.length(), AI_AGENT_WRITE_TIMEOUT_MS) &&
          writeAllSliced(*client, payload.c_str(), payload.length(), AI_AGENT_WRITE_TIMEOUT_MS);
      client->flush();

      if (!wrote) {
        // Nothing was read, so the request may or may not have been processed:
        // the classification is the same "nothing came back" the connect
        // failure uses, and the retry path below decides whether to try again.
        failure = provider_error_classify(0, nullptr, 0);
        Serial.printf("[ai] could not send the request body (%u B) on attempt %d\n",
                      static_cast<unsigned>(payload.length()), attempt);
      } else if (!readLine(*client, line, AI_READ_TIMEOUT_MS)) {
        failure = provider_error_classify(0, nullptr, 0);
        Serial.printf("[ai] no status line from %s (attempt %d)\n", endpoint.host.c_str(), attempt);
      } else {
        const int firstSpace = line.indexOf(' ');
        if (firstSpace > 0) status = line.substring(firstSpace + 1, firstSpace + 4).toInt();

        // Headers. Retry-After is the only one worth keeping: a provider that
        // says how long to wait knows better than our doubling does.
        while (readLine(*client, line, AI_READ_TIMEOUT_MS)) {
          if (line.length() == 0) break;
          if (line.startsWith(F("Retry-After:"))) {
            String value = line.substring(12);
            value.trim();
            hasRetryAfter = provider_retry_after_ms(value.c_str(), &retryAfterMs);
          }
        }

        // Classify on the status first: a 401 or a 500 needs no body to be
        // understood, and only the ambiguous ones (429, 403, 400) are decided by
        // the text.
        failure = provider_error_classify(status, nullptr, 0);
        if (failure != PROV_OK) {
          while (readLine(*client, line, 2500) && detail.length() < 500) {
            detail += line;
            detail += ' ';
          }
          detail.trim();
          failure = provider_error_classify(status, detail.c_str(), detail.length());
          Serial.printf("[ai] provider %d (%s) attempt %d: %s\n", status,
                        provider_error_name(failure), attempt, detail.c_str());
        }
        if (failure == PROV_OK) break;
      }
    }

    client->stop();

    // A retry only makes sense while nothing has reached the browser and while
    // the run still has budget: the same total timeout covers every attempt, or
    // four retries could hold a slot four times as long as one run should.
    const bool outOfTime =
        static_cast<int32_t>(millis() - (started + AI_TOTAL_TIMEOUT_MS)) > 0;
    if (!provider_error_retryable(failure) || attempt >= PROV_RETRY_ATTEMPTS || outOfTime) {
      String message = provider_error_text(failure);
      if (detail.length() > 0) {
        message += F(" · 服务端原文：");
        message += detail.substring(0, 120);
      }
      emitEvent(sink, "err", message);
      emitEvent(sink, "end", "");
      return false;
    }

    const uint32_t waitMs =
        hasRetryAfter ? retryAfterMs : provider_backoff_ms(failure, attempt);
    Serial.printf("[ai] %s: retrying in %u ms (attempt %d/%d)\n",
                  provider_error_name(failure), static_cast<unsigned>(waitMs), attempt,
                  PROV_RETRY_ATTEMPTS);
    retried = true;
    if (waitMs > 0) delay(waitMs);
  }

  if (retried) {
    Serial.printf("[ai] recovered after retry (%s)\n", provider_error_name(failure));
  }

  size_t emitted = 0;
  bool sawDone = false;
  // Time to first token: the gap a user actually feels. Recorded once, on the
  // first text delta, because reasoning chunks arrive before the answer and are
  // not what the reader is waiting for.
  uint32_t firstTextMs = 0;
  // Last time a frame went out; readLineLive() beats every 2 s while the model
  // is quiet so the relay between the board and the page does not reap us.
  uint32_t lastBeat = millis();
  // Token counts as the provider reported them. Stays zeroed when it reports
  // nothing, which is the signal to fall back to the character estimate.
  usage_tokens_t usage = {};
  while (true) {
    if (static_cast<int32_t>(millis() - (started + AI_TOTAL_TIMEOUT_MS)) > 0) {
      emitEvent(sink, "err", "上游超时，已断开");
      break;
    }
    if (!readLineLive(*client, line, AI_READ_TIMEOUT_MS, sink, lastBeat)) break;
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

    usage_tokens_t got;
    if (usage_scan(chunk.c_str(), chunk.length(), &got)) {
      // The final chunk carries the whole object, so the newest one wins. A
      // provider that only reports completion_tokens still counts: usage.seen is
      // what decides whether the estimate is used at all.
      usage = got;
    }

    String think;
    if (scanJsonString(chunk, "\"reasoning_content\"", think) && think.length() > 0) {
      emitEvent(sink, "think", think);
    }
    String text;
    if (scanJsonString(chunk, "\"content\"", text) && text.length() > 0) {
      emitEvent(sink, "text", text);
      if (firstTextMs == 0) {
        firstTextMs = millis() - started;
      }
      emitted += text.length();
    }
  }

  emitEvent(sink, "end", "");
  client->stop();
  // One record per completed run feeds the monitor page: latency, time to first
  // token, and the output tokens — the provider's own count when the stream
  // carried a usage object, the character estimate only when it did not.
  SystemMonitor::noteAiRun(millis() - started, firstTextMs,
                           static_cast<uint32_t>(emitted), !sawDone,
                           usage.seen);
  if (usage.seen) {
    SystemMonitor::noteAiUsage(usage.prompt, usage.completion, usage.cached);
  }
  // Book the output against the account's daily budget. Still characters, not
  // tokens: the quota was set in characters and a run must be charged even when
  // the provider reports nothing (a retry, a gateway, a broken stream).
  UserService::chargeRun(static_cast<uint32_t>(emitted));
  Serial.printf("[ai] %s %s %u bytes in %lums\n", sawDone ? "done" : "ended", useModel.c_str(),
                static_cast<unsigned>(emitted),
                static_cast<unsigned long>(millis() - started));
  return sawDone;
}

}  // namespace AiClient
