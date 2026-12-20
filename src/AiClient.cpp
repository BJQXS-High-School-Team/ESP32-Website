#include "native_io.h"
#include "AiClient.h"

#include "ImageStore.h"
#include "PsramJson.h"


#include "Config.h"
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
bool writeAllSliced(TlsStream& client, const char* data, size_t total, uint32_t deadlineMs) {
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
      deviceTrace("[ai] short write %u/%u (connected=%d available=%d err=%d)\n",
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
bool readLine(TlsStream& client, String& line, uint32_t idleMs) {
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
      if (line.length() >= 8192) return false;
      line += static_cast<char>(c);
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
bool readLineLive(TlsStream& client, String& line, uint32_t idleMs, StreamSink& sink,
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
      if (line.length() >= 8192) return false;
      line += static_cast<char>(c);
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
std::mutex schedulerMutex;
thread_local uint16_t taskTicket=0;
sched_t gSched;
bool gSchedReady = false;

// The stack is already allocated when the scheduler tests the ticket.
struct RunBudget {
  uint32_t freeBytes;
  uint32_t block;
};
RunBudget runBudget(uint32_t floor) {
  const bool external = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) >= AI_PSRAM_HEADROOM;
  const uint32_t reserve = external ? AI_PSRAM_RUN_RESERVE : AI_RUN_RESERVE;
  const uint32_t needed = AI_RUN_MIN_HEAP + reserve;
  return {floor > needed ? floor : needed, external ? AI_PSRAM_MIN_BLOCK : AI_RUN_RESERVE};
}
bool heapAdmit(void*, size_t want) {
  const uint32_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT);
  const uint32_t freeHeap = heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT);
  const auto budget = runBudget(want);
  const uint32_t need = budget.freeBytes;
  const bool ok = largest >= budget.block && freeHeap >= need;
  if (!ok) {
    static uint32_t lastPrint = 0;
    const uint32_t now = millis();
    if (now - lastPrint > 1000) {
      lastPrint = now;
      deviceTrace("[ai] admit refused: largest=%u free=%u need=%u\n", static_cast<unsigned>(largest),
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

void rememberTicket(uint16_t ticket){taskTicket=ticket;}
uint16_t takeTicketHandle(){return taskTicket;}
void forgetTicket(){taskTicket=0;}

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
  std::lock_guard guard(schedulerMutex);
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

uint32_t queuedHeapFloor() {
  if (heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) < AI_PSRAM_HEADROOM) return AI_STREAM_MIN_FREE_HEAP;
  // A waiting task still needs its stack plus room for the active request.
  return AI_TASK_STACK + AI_RUN_MIN_HEAP + AI_PSRAM_RUN_RESERVE + AI_AGENT_MIN_FREE_HEAP;
}

String admissionError(uint32_t floor) {
  const auto budget = runBudget(floor);
  const unsigned free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT), largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT);
  if (free >= budget.freeBytes && largest >= budget.block) return String();
  char reason[192];
  snprintf(reason, sizeof(reason), "内部堆可用 %u B，需 %u B；最大连续块 %u B，需 %u B；PSRAM 可用 %u KB",
           free, unsigned(budget.freeBytes), largest, unsigned(budget.block), heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024);
  return String(reason);
}

bool beginOrExplain(StreamSink& sink, void (*event)(StreamSink&, const char*, const String&)) {
  std::unique_lock guard(schedulerMutex);
  ensureSched();
  const uint32_t start = millis();
  sched_tick(&gSched, start);
  uint16_t ticket = 0;
  const auto got = sched_take(&gSched, "", start, &ticket);
  if (!ticket) {
    guard.unlock();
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
      const String low = admissionError(AI_RUN_MIN_HEAP);
      if (low.length()) msg += low;
      else msg += String("运行中 ") + String(sched_running_count(&gSched)) + " 个请求";
      guard.unlock();event(sink,"queue",msg);guard.lock();
    }
    guard.unlock();vTaskDelay(pdMS_TO_TICKS(250));guard.lock();
  }
  sched_release(&gSched, ticket, SCHED_REASON_CANCELLED, millis());
  publishSched("cancel");
  guard.unlock();
  if (error.length() && sink.alive()) {
    event(sink, "err", error);
    event(sink, "end", "");
  }
  return false;
}

void runEnd() {
  std::lock_guard guard(schedulerMutex);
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
  std::lock_guard guard(schedulerMutex);
  if (!gSchedReady) return 0;
  sched_tick(&gSched, millis());
  return sched_running_count(&gSched);
}

int runQueuePosition() {
  std::lock_guard guard(schedulerMutex);
  if (!gSchedReady) return 0;
  sched_tick(&gSched, millis());
  const uint16_t ticket = takeTicketHandle();
  if (ticket == 0) return 0;
  return sched_position(&gSched, ticket);
}

int runQueueDepth() {
  std::lock_guard guard(schedulerMutex);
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
            StreamSink& sink, bool useImage, const String& historyJson, bool openUi) {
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
  if (!deviceNet.uplinkUp()) {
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
  const char* system = openUi ? AI_SYSTEM_PROMPT : AI_MARKDOWN_HINTS "用简体中文回答，先给结论和必要依据。";
  PsramJson::escapeAppend(payload, system, strlen(system));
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
  // says nothing about the actual mistake. Both types derive from TlsStream, so the
  // request below is identical either way.
  TlsStream streamTransport;
  TlsStream* client=&streamTransport;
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

    if (!client->connect(endpoint.host.c_str(), endpoint.port, 15000, endpoint.tls)) {
      // Status 0 is the classification's word for "nothing came back".
      failure = provider_error_classify(0, nullptr, 0);
      deviceTrace("[ai] connect %s:%u failed (attempt %d, %s)\n", endpoint.host.c_str(),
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


      if (!wrote) {
        // Nothing was read, so the request may or may not have been processed:
        // the classification is the same "nothing came back" the connect
        // failure uses, and the retry path below decides whether to try again.
        failure = provider_error_classify(0, nullptr, 0);
        deviceTrace("[ai] could not send the request body (%u B) on attempt %d\n",
                      static_cast<unsigned>(payload.length()), attempt);
      } else if (!readLine(*client, line, AI_READ_TIMEOUT_MS)) {
        failure = provider_error_classify(0, nullptr, 0);
        deviceTrace("[ai] no status line from %s (attempt %d)\n", endpoint.host.c_str(), attempt);
      } else {
        const int firstSpace = line.indexOf(' ');
        if (firstSpace > 0) status = line.substring(firstSpace + 1, firstSpace + 4).toInt();

        bool chunked = false, headersDone = false;
        size_t headerBytes = 0;
        while (readLine(*client, line, AI_READ_TIMEOUT_MS)) {
          headerBytes += line.length() + 2;
          if (headerBytes > 8192) break;
          if (line.isEmpty()) { headersDone = true; break; }
          String lower = line; lower.toLowerCase();
          if (lower.startsWith("retry-after:")) {
            String value = line.substring(12); value.trim();
            hasRetryAfter = provider_retry_after_ms(value.c_str(), &retryAfterMs);
          } else if (lower.startsWith("transfer-encoding:")) {
            String value = lower.substring(18); value.trim();
            if (value != "chunked") break;
            chunked = true;
          }
        }
        // A TLS record and an HTTP chunk may split at any byte of an SSE line.
        // Decode before the line reader, including body bytes buffered with headers.
        if (!headersDone || !client->beginBody(chunked)) status = 0;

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
          deviceTrace("[ai] provider %d (%s) attempt %d: %s\n", status,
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
    deviceTrace("[ai] %s: retrying in %u ms (attempt %d/%d)\n",
                  provider_error_name(failure), static_cast<unsigned>(waitMs), attempt,
                  PROV_RETRY_ATTEMPTS);
    retried = true;
    if (waitMs > 0) delay(waitMs);
  }

  if (retried) {
    deviceTrace("[ai] recovered after retry (%s)\n", provider_error_name(failure));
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
      deviceTrace("[ai] browser hung up, stopping");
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
  deviceTrace("[ai] %s %s %u bytes in %lums\n", sawDone ? "done" : "ended", useModel.c_str(),
                static_cast<unsigned>(emitted),
                static_cast<unsigned long>(millis() - started));
  return sawDone;
}

}  // namespace AiClient
