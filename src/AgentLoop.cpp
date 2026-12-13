#include "AgentLoop.h"


#include <WiFi.h>
#include <WiFiClientSecure.h>

#include "AgentSession.h"
#include "AgentTools.h"
#include "HarnessStore.h"
#include "ImageStore.h"
#include "UserService.h"
#include "AiClient.h"
#include "AiKey.h"
#include "AiProvider.h"
#include "Config.h"
#include "NetManager.h"
#include "esp_heap_caps.h"

extern "C" {
#include "lwip/netif.h"
#include "lwip/ip4_addr.h"
}
#include "PortalPages.h"
#include "PsramJson.h"
#include "PsramString.h"
#include "harness_core.h"
#include "context_core.h"
#include "provider_core.h"
#include "SkillService.h"

namespace AgentLoop {
namespace {

// Thousandths of a yuan as the page writes it (0.004), because the number in the
// ledger is not the number an operator recognises.
String yuanText(uint32_t milli) {
  String out(static_cast<unsigned>(milli / 1000u));
  const uint32_t frac = milli % 1000u;
  out += '.';
  if (frac < 100u) out += '0';
  if (frac < 10u) out += '0';
  out += String(static_cast<unsigned>(frac));
  return out;
}

// Per-run control block. Each AI run owns one of these on its own task stack and
// registers it here, so /api/agent/stop can reach exactly the run the browser is
// looking at even when two clients are streaming at the same time.
struct RunCtx {
  String id;           // who ?s=<id> addresses; empty = anonymous run
  bool share = false;  // record the transcript for /agent (never for /ai)
  volatile bool stop = false;
  volatile bool pause = false;
  volatile bool clientGone = false;
  // 3.4 待确认操作. A confirm-gated tool parks the run here: 0 = still waiting,
  // 1 = allowed, 2 = refused. `askWaiting` is what the page and /api/agent/state
  // read - the loop clears it as soon as it has the answer, so a card can never
  // outlive the question.
  volatile int askVerdict = 0;
  volatile bool askWaiting = false;
  String askPreview;
};

RunCtx* gActive[AI_MAX_RUNS] = {nullptr};

void registerRun(RunCtx* ctx) {
  for (int i = 0; i < AI_MAX_RUNS; ++i) {
    if (gActive[i] == nullptr) {
      gActive[i] = ctx;
      return;
    }
  }
}

void unregisterRun(RunCtx* ctx) {
  for (int i = 0; i < AI_MAX_RUNS; ++i) {
    if (gActive[i] == ctx) gActive[i] = nullptr;
  }
}

RunCtx* findRun(const String& id) {
  for (int i = 0; i < AI_MAX_RUNS; ++i) {
    RunCtx* ctx = gActive[i];
    if (ctx == nullptr) continue;
    if (id.length() == 0 || ctx->id == id) return ctx;
  }
  return nullptr;
}

void emit(RunCtx& ctx, StreamSink& sink, const char* type, const String& data) {
  String frame;
  frame.reserve(data.length() + 40);
  frame += F("data: {\"t\":\"");
  frame += type;
  frame += F("\",\"d\":\"");
  frame += PortalPages::jsonEscape(data);
  frame += F("\"}\n\n");
  if (sink.print(frame) < frame.length()) ctx.clientGone = true;
  // The transcript the other tabs poll needs the answer as it grows.
  if (ctx.share && strcmp(type, "text") == 0) {
    AgentSession::appendAnswer(ctx.id, data.c_str(), data.length());
  }
  // The same text also feeds the chat transcript the device now owns (3.2). It
  // is a separate sink because the agent's own share buffer belongs to a run
  // that may outlive the connection, while a session turn belongs to a thread.
  if (strcmp(type, "text") == 0) AiClient::captureAppend(data);
}

// Reads one CRLF/LF terminated line. Returns false on timeout or disconnect.
// Lines are short (a chunk size, a header), so a normal String is fine here.
bool readLine(Client& client, String& line, uint32_t idleMs) {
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

// Bytes of the last request body the socket actually accepted, and how many it
// was asked for. A body that never started (sent == 0) is the only one worth a
// second attempt: once half of it is on the wire the server is either waiting
// for the rest or has already hung up, and re-sending only queues more bytes.
size_t gBodySent = 0;
size_t gBodyTotal = 0;

// `print()` on a TLS client hands the whole string to mbedTLS in one call
// and silently drops whatever the socket refused. Loop until every byte is
// accepted, otherwise the server waits for the rest of the body and the
// connection dies without an answer.
bool writeAll(Client& client, const char* data, size_t total, uint32_t deadlineMs,
              size_t* sentOut = nullptr) {
  size_t sent = 0;
  const uint8_t* bytes = reinterpret_cast<const uint8_t*>(data);
  const uint32_t started = millis();
  const uint32_t heapBefore = ESP.getFreeHeap();
  // Writing a long body is what starves lwIP: every kilobyte needs an internal
  // pbuf, and after the TLS handshake there are only about ten kilobytes left.
  // On 2026-12-10 a 14,453 B body died at 5,120 B with the heap at 10,540 B and
  // took the whole portal down with it. Refuse instead, while there is still
  // enough memory to say why.
  if (heapBefore < AI_AGENT_WRITE_MIN_HEAP) {
    Serial.printf("[agent] body write refused: internal heap %u B < %u B\n",
                  static_cast<unsigned>(heapBefore),
                  static_cast<unsigned>(AI_AGENT_WRITE_MIN_HEAP));
    return false;
  }
  int tries = 0;
  // Paced, not batched. `WiFiClientSecure::write()` calls `stop()` on ANY
  // negative return from mbedTLS - including MBEDTLS_ERR_SSL_WANT_WRITE, which
  // only means "the TCP send window is full right now". So a body written as
  // fast as the loop allows kills its own connection the moment the window
  // fills: the 2026-12-10 trace stops at exactly 5,120 B, which is the ESP-IDF
  // TCP_SND_BUF (5,744 B) minus a little. 512 B per call with a short pause
  // between them keeps the window from ever filling, and that is cheap next to
  // a failed run.
  constexpr size_t kChunk = 256;
  constexpr uint32_t kPaceMs = 8;
  while (sent < total) {
    const size_t offer = total - sent > kChunk ? kChunk : total - sent;
    const size_t n = client.write(bytes + sent, offer);
    if (n == 0 && !client.connected()) {
      // The session is gone: waiting out the deadline just keeps eight kilobytes
      // of half-sent body queued in lwIP while the next attempt queues another
      // copy. On 2026-12-09 that was enough to leave the whole stack without
      // buffers - HTTP and ICMP both silent for minutes - so stop at once and
      // let the caller decide.
      Serial.printf("[agent] socket died at %u/%u (heap=%u->%u)\n",
                    static_cast<unsigned>(sent), static_cast<unsigned>(total),
                    static_cast<unsigned>(heapBefore),
                    static_cast<unsigned>(ESP.getFreeHeap()));
      if (sentOut != nullptr) *sentOut = sent;
      return false;
    }
    if (n == 0 && tries < 4) {
      // A zero write with the socket still up means the peer is not taking bytes
      // right now: the window is full or the uplink is behind. Printing the state
      // on the first few attempts says which.
      Serial.printf("[agent] write %u/%u n=0 connected=%d err=%d\n",
                    static_cast<unsigned>(sent), static_cast<unsigned>(total),
                    client.connected() ? 1 : 0, static_cast<int>(client.getWriteError()));
      ++tries;
    }
    if (n > 0) {
      sent += n;
      if (sent % 4096 < kChunk) {
        Serial.printf("[agent] write %u/%u heap=%u\n", static_cast<unsigned>(sent),
                      static_cast<unsigned>(total), static_cast<unsigned>(ESP.getFreeHeap()));
      }
      delay(kPaceMs);
      continue;
    }
    if (millis() - started > deadlineMs) {
      Serial.printf("[agent] short write %u/%u (connected=%d available=%d err=%d heap=%u)\n",
                    static_cast<unsigned>(sent), static_cast<unsigned>(total),
                    client.connected() ? 1 : 0, client.available(),
                    static_cast<int>(client.getWriteError()),
                    static_cast<unsigned>(ESP.getFreeHeap()));
      if (sentOut != nullptr) *sentOut = sent;
      return false;
    }
    delay(5);
  }
  if (sentOut != nullptr) *sentOut = sent;
  return true;
}

// Event-stream bodies arrive either chunk-framed or plain, and now they are
// read line by line as the model talks instead of being buffered whole. This
// unwraps chunked framing into bytes; PsramString keeps the line off the
// internal heap, where a long reasoning paragraph used to hurt.
class BodyReader {
 public:
  BodyReader(Client& client, bool chunked, uint32_t idleMs, RunCtx* ctx = nullptr)
      : client_(client), chunked_(chunked), idleMs_(idleMs), ctx_(ctx) {}

  bool readLine(PsramString& line) {
    line.clear();
    while (true) {
      const int c = nextByte();
      if (c < 0) return line.length() > 0;
      if (c == '\n') {
        if (line.length() > 0 && line[line.length() - 1] == '\r') line.truncate(line.length() - 1);
        return true;
      }
      if (line.length() >= kMaxLine) continue;  // never let one line eat the heap
      line += static_cast<char>(c);
    }
  }

 private:
  static const size_t kMaxLine = 65536;

  int rawByte() {
    const uint32_t last = millis();
    while (millis() - last < idleMs_) {
      // A stopped run must not sit in this wait until the provider finally says
      // something: /api/agent/stop is exactly for the "it went quiet" case.
      if (ctx_ != nullptr && (ctx_->stop || ctx_->clientGone)) return -1;
      if (client_.available()) return client_.read();
      if (!client_.connected()) return -1;
      delay(2);
    }
    return -1;
  }

  int nextByte() {
    if (!chunked_) return rawByte();
    while (true) {
      if (state_ == 0) {  // chunk size line
        const int c = rawByte();
        if (c < 0) return -1;
        if (c == '\n') {
          sizeBuf_[sizeLen_] = 0;
          const char* p = sizeBuf_;
          while (*p == ' ') ++p;
          const size_t size = strtoul(p, nullptr, 16);
          sizeLen_ = 0;
          if (size == 0) return -1;  // last chunk
          left_ = size;
          state_ = 1;
          continue;
        }
        if (c != '\r' && sizeLen_ + 1 < sizeof(sizeBuf_)) {
          sizeBuf_[sizeLen_++] = static_cast<char>(c);
        }
        continue;
      }
      if (state_ == 1) {  // chunk payload
        if (left_ == 0) {
          state_ = 2;
          continue;
        }
        const int c = rawByte();
        if (c < 0) return -1;
        --left_;
        return c;
      }
      const int c = rawByte();  // state 2: CRLF that closes the chunk
      if (c < 0) return -1;
      if (c == '\n') state_ = 0;
    }
  }

  Client& client_;
  bool chunked_;
  uint32_t idleMs_;
  RunCtx* ctx_;
  uint8_t state_ = 0;
  size_t left_ = 0;
  char sizeBuf_[12] = {0};
  size_t sizeLen_ = 0;
};

// One tool call, assembled from the `index`-tagged deltas the provider streams.
struct ToolCall {
  PsramString id;
  PsramString name;
  PsramString args;
};

// One streamed completion. Thinking and answer fragments go to `sink` the
// moment they land; tool calls are accumulated so the loop can replay them.
// Returns false when nothing usable arrived (caller retries or gives up).
bool streamOnce(RunCtx& ctx, const AiProvider::Info& provider, const PsramString& payload,
                StreamSink& sink, PsramString& content, ToolCall* calls, size_t maxCalls,
                size_t& callCount, size_t& thinkBytes, bool& cutByLength, int& status) {
  status = 0;
  content.clear();
  callCount = 0;
  thinkBytes = 0;
  cutByLength = false;
  for (size_t i = 0; i < maxCalls; ++i) {
    calls[i].id.clear();
    calls[i].name.clear();
    calls[i].args.clear();
  }

  const String apiKey = AiProvider::key(provider);
  if (apiKey.length() < 16) return false;

  const AiProvider::Endpoint endpoint = AiProvider::endpoint(provider);

  // Same rule as the chat client: the URL decides the transport, so a gateway on
  // the LAN can be plain http.
  WiFiClientSecure secure;
  WiFiClient plain;
  Client* client = &plain;
  if (endpoint.tls) {
    secure.setInsecure();
    secure.setHandshakeTimeout(15);
    client = &secure;
  }
  client->setTimeout((AI_AGENT_READ_TIMEOUT_MS + 999) / 1000);  // seconds, not ms
  Serial.printf("[agent] dial %s:%u heap=%u int=%u dma=%u dmax=%u psram=%u\n",
                endpoint.host.c_str(), endpoint.port, ESP.getFreeHeap(),
                heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                heap_caps_get_free_size(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                heap_caps_get_largest_free_block(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
  const uint32_t dialStart = millis();
  // 把"名字解析"和"TCP 握手"分开打，否则 connect 失败只说明两件事之一。
  IPAddress resolved;
  const uint32_t dnsStart = millis();
  const bool dnsOk = WiFi.hostByName(endpoint.host.c_str(), resolved);
  Serial.printf("[agent] dns %s -> %s in %ums\n", endpoint.host.c_str(),
                dnsOk ? resolved.toString().c_str() : "FAILED",
                static_cast<unsigned>(millis() - dnsStart));
  if (!client->connect(endpoint.host.c_str(), endpoint.port)) {
    // 出网的 SYN 石沉大海时，唯一能分辨"网络不通"和"我们从错的门出去"的证据，
    // 是默认 netif 是谁、它的地址是什么。on-link 的请求（PC 访问板子、DNS 到
    // 192.168.1.1）在默认路由被 AP 或 C5 抢走时依然全部正常，所以那些现象
    // 不能证明路由对。
    const struct netif* def = netif_default;
    char defName[3] = {'?', '?', 0};
    char defIp[20] = "?";
    if (def != nullptr) {
      defName[0] = static_cast<char>(def->name[0]);
      defName[1] = static_cast<char>(def->name[1]);
      snprintf(defIp, sizeof(defIp), "%s", ip4addr_ntoa(ip_2_ip4(&def->ip_addr)));
    }
    IPAddress sta = WiFi.localIP();
    char tlsErr[80] = "n/a";
    if (endpoint.tls) secure.lastError(tlsErr, sizeof(tlsErr));
    Serial.printf("[agent] connect failed in %ums errno=%d tls='%s'\n",
                  static_cast<unsigned>(millis() - dialStart), errno, tlsErr);
    Serial.printf("[agent] netif default=%s ip=%s sta=%u.%u.%u.%u gw=%u.%u.%u.%u\n", defName, defIp,
                  sta[0], sta[1], sta[2], sta[3], WiFi.gatewayIP()[0], WiFi.gatewayIP()[1],
                  WiFi.gatewayIP()[2], WiFi.gatewayIP()[3]);
    return false;
  }
  Serial.printf("[agent] tls up in %ums, sending %u B\n",
                static_cast<unsigned>(millis() - dialStart),
                static_cast<unsigned>(payload.length()));

  String head;
  head.reserve(320);
  head += F("POST ");
  head += endpoint.path;
  head += F(" HTTP/1.1\r\nHost: ");
  head += endpoint.host;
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
  gBodySent = 0;
  gBodyTotal = payload.length();
  if (!writeAll(*client, head.c_str(), head.length(), AI_AGENT_WRITE_TIMEOUT_MS) ||
      !writeAll(*client, payload.c_str(), payload.length(), AI_AGENT_WRITE_TIMEOUT_MS,
                &gBodySent)) {
    client->stop();
    return false;
  }
  client->flush();

  String line;
  if (!readLine(*client, line, AI_AGENT_READ_TIMEOUT_MS)) {
    client->stop();
    return false;
  }
  const int firstSpace = line.indexOf(' ');
  if (firstSpace > 0) status = line.substring(firstSpace + 1, firstSpace + 4).toInt();

  bool chunked = false;
  while (readLine(*client, line, AI_AGENT_READ_TIMEOUT_MS)) {
    if (line.length() == 0) break;
    String lower = line;
    lower.toLowerCase();
    if (lower.startsWith("transfer-encoding:") && lower.indexOf("chunked") >= 0) chunked = true;
  }

  if (status != 200) {
    PsramString detail;
    PsramString bodyLine;
    BodyReader reader(*client, chunked, 2500);
    while (reader.readLine(bodyLine) && detail.length() < 600) {
      detail += bodyLine;
      detail += ' ';
    }
    client->stop();
    if (detail.length() > 240) detail.truncate(240);
    String text = detail.toString();
    text.replace("\n", " ");
    text.trim();
    Serial.printf("[agent] provider %d: %s\n", status, text.c_str());
    emit(ctx, sink, "err", "上游返回 HTTP " + String(status) + "：" + text);
    return false;
  }

  BodyReader reader(*client, chunked, AI_AGENT_READ_TIMEOUT_MS, &ctx);
  PsramString sse;
  bool sawDone = false;
  while (reader.readLine(sse)) {
    // Stop as soon as asked: a stopped run must not keep paying for tokens.
    if (ctx.stop || ctx.clientGone) break;
    if (sse.length() == 0) continue;
    if (!sse.startsWith("data:")) continue;
    const char* p = sse.c_str() + 5;
    size_t len = sse.length() - 5;
    while (len > 0 && *p == ' ') {
      ++p;
      --len;
    }
    if (len == 0) continue;
    if (len >= 6 && memcmp(p, "[DONE]", 6) == 0) {
      sawDone = true;
      break;
    }
    if (PsramJson::hasKey(p, len, "\"error\"")) {
      PsramString message;
      if (!PsramJson::stringValue(p, len, "\"message\"", message) || message.empty()) {
        message.assign(p, len > 200 ? 200 : len);
      }
      emit(ctx, sink, "err", message.toString());
      continue;
    }

    PsramString piece;
    if (PsramJson::stringValue(p, len, "\"reasoning_content\"", piece) && piece.length() > 0) {
      thinkBytes += piece.length();
      emit(ctx, sink, "think", piece.toString());
    }
    if (PsramJson::stringValue(p, len, "\"content\"", piece) && piece.length() > 0) {
      content += piece;
      emit(ctx, sink, "text", piece.toString());
    }

    PsramJson::Span span;
    if (PsramJson::containerSpan(p, len, "\"tool_calls\"", span)) {
      const char* arr = p + span.start;
      PsramJson::Span objs[4];
      const size_t count = PsramJson::objectSpans(arr, span.length, objs, 4);
      for (size_t i = 0; i < count; ++i) {
        const char* obj = arr + objs[i].start;
        const size_t objLen = objs[i].length;
        long index = -1;
        PsramJson::numberValue(obj, objLen, "\"index\"", index);
        const size_t slot =
            (index >= 0 && index < static_cast<long>(maxCalls)) ? static_cast<size_t>(index) : callCount;
        if (slot >= maxCalls) continue;
        ToolCall& call = calls[slot];
        PsramString value;
        if (PsramJson::stringValue(obj, objLen, "\"id\"", value) && value.length() > 0) {
          call.id.assign(value.c_str(), value.length());
        }
        if (PsramJson::stringValue(obj, objLen, "\"name\"", value) && value.length() > 0) {
          call.name.assign(value.c_str(), value.length());
        }
        if (PsramJson::stringValue(obj, objLen, "\"arguments\"", value) && value.length() > 0) {
          call.args += value;
        }
        if (slot + 1 > callCount) callCount = slot + 1;
      }
    }

    PsramString reason;
    if (PsramJson::stringValue(p, len, "\"finish_reason\"", reason) && reason.length() > 0) {
      if (reason.startsWith("length")) cutByLength = true;
    }
  }
  client->stop();
  Serial.printf("[agent] stream %s text=%u think=%u calls=%u\n", sawDone ? "done" : "ended",
                static_cast<unsigned>(content.length()), static_cast<unsigned>(thinkBytes),
                static_cast<unsigned>(callCount));
  return sawDone || content.length() > 0 || callCount > 0;
}

// Two attempts: a TLS handshake blip on this chip is common enough that a
// silent retry is cheaper than making the user press the button again. Only
// blips are retried - a long read means the upstream is thinking, not broken,
// and the deltas already shown would be duplicated.
bool streamChat(RunCtx& ctx, const AiProvider::Info& provider, const PsramString& payload,
                StreamSink& sink, PsramString& content, ToolCall* calls, size_t maxCalls,
                size_t& callCount, size_t& thinkBytes, bool& cutByLength, int& status) {
  const uint32_t t0 = millis();
  if (streamOnce(ctx, provider, payload, sink, content, calls, maxCalls, callCount, thinkBytes,
                 cutByLength, status)) {
    return true;
  }
  Serial.printf("[agent] attempt 1 failed in %ums (status=%d text=%u heap=%u body=%u/%u)\n",
                static_cast<unsigned>(millis() - t0), status,
                static_cast<unsigned>(content.length()), ESP.getFreeHeap(),
                static_cast<unsigned>(gBodySent), static_cast<unsigned>(gBodyTotal));
  if (content.length() > 0 || thinkBytes > 0) {
    Serial.println("[agent] deltas already shown, not retrying");
    return false;
  }
  if (gBodySent > 0 && gBodySent < gBodyTotal) {
    Serial.printf("[agent] body cut at %u/%u, not retrying\n", static_cast<unsigned>(gBodySent),
                  static_cast<unsigned>(gBodyTotal));
    return false;
  }
  if (millis() - t0 > 8000) {
    Serial.println("[agent] slow read, not retrying");
    return false;
  }
  delay(400);
  const uint32_t t1 = millis();
  const bool ok = streamOnce(ctx, provider, payload, sink, content, calls, maxCalls, callCount,
                             thinkBytes, cutByLength, status);
  Serial.printf("[agent] attempt 2 %s in %ums (status=%d text=%u heap=%u)\n", ok ? "ok" : "failed",
                static_cast<unsigned>(millis() - t1), status,
                static_cast<unsigned>(content.length()), ESP.getFreeHeap());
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
         StreamSink& sink, bool fetchOnly, const String& historyJson, bool useImage,
         const String& sessionId, int asUser, HarnessStore::Resume* resume,
         const String& skillId) {
  // One control block per run, on this run's own stack: stopping or pausing a
  // session must not touch the other client's stream.
  RunCtx ctx;
  ctx.id = sessionId.length() > 0 ? sessionId : String();
#if !AI_AGENT_ENABLED
  // 编译期把 agent 关掉：/api/agent 与到点的工单都停在同一处，免得"页面用不了、
  // 后台还在烧 token"。回包走正常的 err/end，页面和日志都看得见原因。
  emit(ctx, sink, "err", "这个固件把 agent 关掉了（AI_AGENT_ENABLED 为 0）");
  emit(ctx, sink, "end", "");
  return false;
#endif
  if (prompt.length() == 0) {
    emit(ctx, sink, "err", "prompt 不能为空");
    emit(ctx, sink, "end", "");
    return false;
  }
  if (!AiProvider::ready(provider)) {
    emit(ctx, sink, "err", String("还没有 ") + provider.label +
                          " 的 API key：打开 /setup 粘贴一个，或写进 include/Secrets.h");
    emit(ctx, sink, "end", "");
    return false;
  }
  if (!gNet.uplinkUp()) {
    emit(ctx, sink, "err", "板子现在没有上行：STA 没连、C5 也没有租约，先去 /setup 或 /config");
    emit(ctx, sink, "end", "");
    return false;
  }
  if (ESP.getFreeHeap() < AI_AGENT_MIN_FREE_HEAP) {
    // Internal heap only, and on purpose: `messages`, `payload` and the tool
    // results are all PsramString, so PSRAM cannot rescue a handshake.
    emit(ctx, sink, "err",
         "内部堆不足（" + String(static_cast<unsigned>(ESP.getFreeHeap() / 1024)) + " KB / 需要 " +
             String(static_cast<unsigned>(AI_AGENT_MIN_FREE_HEAP / 1024)) + " KB），PSRAM 还有 " +
             String(static_cast<unsigned>(Psram::freeBytes() / 1024)) + " KB");
    emit(ctx, sink, "end", "");
    return false;
  }

  const String useModel = AiProvider::modelAllowed(provider, model)
                              ? model
                              : AiProvider::defaultModel(provider);
  // A chat turn only needs a couple of web fetches; the agent page runs until
  // the model stops asking (0 = no cap in either dimension).
  const int maxSteps = fetchOnly ? AI_CHAT_TOOL_STEPS : AI_AGENT_MAX_STEPS;
  const uint32_t totalBudget = fetchOnly ? AI_CHAT_TOOL_TOTAL_MS : AI_AGENT_TOTAL_TIMEOUT_MS;
  const char* systemPrompt = fetchOnly ? AI_CHAT_SYSTEM_PROMPT : AI_AGENT_SYSTEM_PROMPT;
  const uint32_t started = millis();

  // Everyone on the hotspot sees the same run, and a reload of /agent comes back
  // to the same transcript, because the board keeps it (see AgentSession).
  ctx.share = !fetchOnly && ctx.id.length() > 0;
  // Phase 3.4: who is running decides what it may touch. The account is read
  // once here, from the task body that already authenticated the cookie, and
  // installed on the dispatcher for the whole run - so a tool call cannot pick a
  // different identity than the request that started it.
  const int runUser = (asUser == INT32_MIN) ? UserService::currentUser() : asUser;
  const bool checkpointRun = ctx.share && runUser >= 0;
  HarnessStore::Resume checkpoint;
  const bool journalRun = checkpointRun && !useImage && sessionId.length() < HARNESS_ID_LEN &&
                          HarnessStore::persistent() &&
                          UserService::copyAccountSalt(runUser, checkpoint.ownerSalt);
  if (resume != nullptr && (!journalRun ||
      memcmp(checkpoint.ownerSalt, resume->ownerSalt, sizeof(checkpoint.ownerSalt)) != 0)) {
    emit(ctx, sink, "err", "账号已变更，请重新登录后继续");
    emit(ctx, sink, "end", "");
    return false;
  }
  if (checkpointRun && resume == nullptr && !HarnessStore::clearResume(runUser)) {
    emit(ctx, sink, "err", "无法清除上次运行的续跑记录，本次运行尚未开始");
    emit(ctx, sink, "end", "");
    return false;
  }
  registerRun(&ctx);
  if (runUser >= 0) {
    const auth_role_t role = UserService::role(runUser);
    AgentTools::setAllowMask(harness_default_mask(static_cast<int>(role)));
  } else {
    AgentTools::setAllowMask(harness_default_mask(HARNESS_ROLE_USER));
  }
  if (checkpointRun) HarnessStore::noteStart(runUser, ctx.id, prompt);
  if (ctx.share) AgentSession::startRun(ctx.id, prompt);

  // system + user, then every assistant/tool turn is appended verbatim. This
  // buffer is the one that grows without a natural bound, so it lives in PSRAM.
  PsramString freshMessages;
  PsramString& messages = resume == nullptr ? freshMessages : resume->messages;
  // Scratch for clipping an oversized tool result. Reserved on first use: most
  // runs never come close to the budget and must not pay for the buffer.
  PsramString clipBuf;
  if (!messages.reserve(8192)) {
    emit(ctx, sink, "err", "PSRAM 分配失败，没法开始这一轮");
    emit(ctx, sink, "end", "");
    if (checkpointRun) HarnessStore::noteEnd(runUser, false);
    unregisterRun(&ctx);
    return false;
  }
  if (resume == nullptr) {
    messages += F("{\"role\":\"system\",\"content\":\"");
    PsramJson::escapeAppend(messages, systemPrompt, strlen(systemPrompt));
    // Advertise all enabled skills. Only the recommendations depend on this turn.
    const String skillBlock = fetchOnly ? String() : SkillService::promptBlock(prompt);
    if (skillBlock.length() > 0) {
      messages += F("\\n\\n");
      PsramJson::escapeAppend(messages, skillBlock.c_str(), skillBlock.length());
    }
    // A page can pin one skill to this turn (/ai's picker). Its body is what teaches
    // the model the upstream UI syntax; the whole catalog stays out of a chat
    // turn, which has no room for it.
    if (skillId.length() > 0) {
      const String pinned = SkillService::bodyJson(skillId, 2048);
      if (pinned.length() > 0) {
        messages += F("\\n\\n");
        PsramJson::escapeAppend(messages, pinned.c_str(), pinned.length());
      }
    }
    messages += F("\"}");
    // Earlier turns the page handed back, verbatim and already in role/content
    // shape: the model answers "那它呢" with the previous page in view instead of
    // starting from zero. Bounded by AI_AGENT_HISTORY_BYTES so a long chat cannot
    // push the payload past what the provider will accept.
    size_t historyTurns = 0;
    if (historyJson.length() > 2) {
      PsramJson::Span items[AI_AGENT_HISTORY_TURNS];
      const size_t found = PsramJson::objectSpans(historyJson.c_str(), historyJson.length(), items,
                                                  AI_AGENT_HISTORY_TURNS);
      const size_t first = found > AI_AGENT_HISTORY_TURNS ? found - AI_AGENT_HISTORY_TURNS : 0;
      size_t spent = 0;
      for (size_t i = first; i < found; ++i) {
        if (spent + items[i].length > AI_AGENT_HISTORY_BYTES) break;
        messages += ',';
        messages.append(historyJson.c_str() + items[i].start, items[i].length);
        spent += items[i].length;
        ++historyTurns;
      }
    }
    // With pictures the user turn becomes the OpenAI multimodal shape: a text
    // part plus one image_url part per stored picture. Everything below treats
    // messages as opaque JSON, so nothing else has to change.
    if (useImage && ImageStore::present()) {
      PsramString turn;
      if (!ImageStore::appendParts(turn, prompt.c_str(), prompt.length())) {
        emit(ctx, sink, "err", "图片太大，base64 塞不进内存");
        emit(ctx, sink, "end", "");
        if (checkpointRun) HarnessStore::noteEnd(runUser, false);
        unregisterRun(&ctx);
        return false;
      }
      messages += F(",{\"role\":\"user\",\"content\":");
      messages += turn.c_str();
      messages += '}';
      Serial.printf("[agent] %u image(s) %u B attached (%u B base64)\n",
                    static_cast<unsigned>(ImageStore::count()),
                    static_cast<unsigned>(ImageStore::bytes()),
                    static_cast<unsigned>(messages.length()));
    } else {
      messages += F(",{\"role\":\"user\",\"content\":\"");
      PsramJson::escapeAppend(messages, prompt.c_str(), prompt.length());
      messages += F("\"}");
    }
    if (historyTurns > 0) {
      Serial.printf("[agent] context: %u earlier turns (%u B)\n", static_cast<unsigned>(historyTurns),
                    static_cast<unsigned>(messages.length()));
    }

  } else {
    emit(ctx, sink, "step", "从已完成的第 " + String(resume->completedStep) + " 步之后继续");
  }

  uint32_t lastSig = resume == nullptr ? 0 : resume->lastToolSignature;
  bool haveSig = resume != nullptr && resume->hasToolSignature;
  if (journalRun) {
    checkpoint.prompt = prompt;
    checkpoint.model = useModel;
    checkpoint.provider = provider.id;
    if (resume == nullptr && !HarnessStore::saveResume(runUser, checkpoint, messages)) {
      Serial.println("[agent] initial resume snapshot unavailable");
    }
  }
  // One extra slot keeps a provider that omits `index` from writing past the end.
  ToolCall calls[4];
  // What this run produced, in the unit the quota is counted in: characters.
  // The quota is booked at the end (see below) rather than per step, because a
  // run that is cut off still produced the text already shown to the user.
  uint32_t chargedChars = 0;
  // 预算低的时候只说一次，别每一步都念一遍。
  bool budgetWarned = false;

  const int firstStep = resume == nullptr ? 1 : static_cast<int>(resume->completedStep) + 1;
  for (int step = firstStep; maxSteps <= 0 || step <= maxSteps; ++step) {
    if (ctx.share) AgentSession::noteStep(ctx.id, step);
    // Written before the step runs, not after: a checkpoint that only records
    // steps that finished cannot answer "where did it die".
    if (checkpointRun) HarnessStore::noteStep(runUser, step, nullptr);
    if (ctx.stop || ctx.clientGone || !sink.alive()) {
      Serial.println("[agent] stopped by the browser");
      break;
    }
    // Pause is a between-steps brake: holding it inside one upstream stream
    // would make the provider time out and lose the tokens already produced.
    if (ctx.pause) {
      Serial.println("[agent] paused, holding the next step");
      emit(ctx, sink, "think", "\n（已暂停，按继续再往下跑）\n");
      while (ctx.pause && !ctx.stop && !ctx.clientGone) vTaskDelay(pdMS_TO_TICKS(100));
      if (ctx.stop || ctx.clientGone) break;
    }
    const uint32_t spent = millis() - started;
    if (totalBudget > 0 && spent + AI_AGENT_STEP_FLOOR_MS > totalBudget) {
      emit(ctx, sink, "err", "整轮只剩 " + String((totalBudget - spent) / 1000) +
                            " s，先停在这里（可以问得更具体一点）");
      break;
    }
    if (ESP.getFreeHeap() < AI_AGENT_MIN_FREE_HEAP) {
      emit(ctx, sink, "err", "内存不足，提前结束");
      break;
    }
    // 3.6 预算不是悬崖。整轮的花费在收尾时才记帐（见 chargedChars），所以这里
    // 要先问一句"今天还剩多少钱"：一步的价钱按 2000 进 800 出估（约 ¥0.011），
    // 付不起就别开这一步 —— 开着走到一半被记账，用户看到的是"下一轮突然 429"，
    // 而这一次该跑完的东西已经不可能补上了。
    {
      const uint32_t leftMilli = UserService::remainingCostMilli();
      if (leftMilli != 0xFFFFFFFFu) {
        const uint32_t stepMilli = provider_cost_milli(2000, 800);
        // 这一轮自己也已经花掉了一些，而账本要等收尾才记 —— 所以两边一起算，
        // 否则"今天还剩 ¥0.02"会让一轮一路跑下去，收尾时一次性把余额记穿。
        uint32_t runTokens = chargedChars / 3u;
        if (chargedChars > 0 && runTokens == 0) runTokens = 1;
        const uint32_t runMilli = runTokens > 0 ? provider_cost_milli(runTokens, runTokens) : 0;
        if (leftMilli < runMilli + stepMilli) {
          const String spent = runMilli > 0 ? ("这一轮已经花了 ¥" + yuanText(runMilli) + "，") : String();
          emit(ctx, sink, "err", "今天的预算只剩 ¥" + yuanText(leftMilli) + "，" + spent +
                                "不够再跑一步（一步约 ¥" + yuanText(stepMilli) + "），先停在这里");
          break;
        }
        if (!budgetWarned && leftMilli < stepMilli * 20u) {
          budgetWarned = true;
          emit(ctx, sink, "think", "\n（今天的预算只剩 ¥" + yuanText(leftMilli) + "，这一轮能跑几步算几步）\n");
        }
      }
    }
    if (AI_AGENT_CONTEXT_BYTES > 0 && messages.length() > AI_AGENT_CONTEXT_BYTES) {
      emit(ctx, sink, "err", "这一轮的上下文已经到 " +
                            String(static_cast<unsigned>(messages.length() / 1024)) +
                            " KB，先停在这里（问得更具体一点，或换个任务）");
      break;
    }

    emit(ctx, sink, "step", String(step));

    // 拨号前把工具表缓存还掉：它活在整个进程里，是内部堆上唯一一块"能还"的
    // 常驻内存，而 mbedTLS 握手要的就是内部堆里两个 16 KB 的连续块。
    AgentTools::releaseCatalog();

    PsramString payload;
    payload.reserve(messages.length() + 2600);
    payload += F("{\"model\":\"");
    payload += useModel;
    payload += F("\",\"stream\":true");
    if (AI_MAX_TOKENS > 0) {
      payload += F(",\"max_tokens\":");
      payload += String(AI_MAX_TOKENS);
    }
    payload += F(",\"tools\":");
    payload += fetchOnly ? AgentTools::catalogFetchOnly() : AgentTools::catalog();
    payload += F(",\"messages\":[");
    payload += messages;
    payload += F("]}");

    Serial.printf("[agent] step %d payload=%u heap=%u psram=%u sys=%u tools=%u msgs=%u\n", step,
                  static_cast<unsigned>(payload.length()), ESP.getFreeHeap(),
                  static_cast<unsigned>(Psram::freeBytes()),
                  static_cast<unsigned>(strlen(systemPrompt)),
                  static_cast<unsigned>(strlen(fetchOnly ? AgentTools::catalogFetchOnly()
                                                         : AgentTools::catalog())),
                  static_cast<unsigned>(messages.length()));
    PsramString content;
    size_t callCount = 0;
    size_t thinkBytes = 0;
    bool cutByLength = false;
    int status = 0;
    const bool answered = streamChat(ctx, provider, payload, sink, content, calls, 4, callCount,
                                     thinkBytes, cutByLength, status);
    chargedChars += static_cast<uint32_t>(content.length());
    if (ctx.stop || ctx.clientGone) {
      // Whatever came back belongs to a run the user already cancelled: no tool
      // calls, no extra turns, no tokens spent on tidying up.
      Serial.println("[agent] cancelled after this step");
      emit(ctx, sink, "step", "已停止");
      break;
    }
    if (!answered) {
      Serial.printf("[agent] step %d gave up: status=%d text=%u think=%u heap=%u\n", step, status,
                    static_cast<unsigned>(content.length()), static_cast<unsigned>(thinkBytes),
                    ESP.getFreeHeap());
      if (status == 0 && content.length() == 0 && thinkBytes == 0) {
        emit(ctx, sink, "err", "上游 " + String(AI_AGENT_READ_TIMEOUT_MS / 1000) +
                              " 秒没说话（请求已经发出去了，不是这边卡住）：换个问法，或者稍后再试");
      }
      break;
    }

    // Rebuild the assistant turn from the deltas we streamed, so the next
    // request carries exactly what the model said (reasoning_content is
    // deliberately dropped: deepseek-reasoner rejects it on input).
    messages += F(",{\"role\":\"assistant\"");
    if (content.length() > 0) {
      messages += F(",\"content\":\"");
      PsramJson::escapeAppend(messages, content.c_str(), content.length());
      messages += F("\"");
    } else if (callCount == 0) {
      messages += F(",\"content\":\"\"");
    }
    if (callCount > 0) {
      for (size_t i = 0; i < callCount; ++i) {
        if (calls[i].id.empty()) {
          calls[i].id += F("call_");
          calls[i].id += String(step);
          calls[i].id += F("_");
          calls[i].id += String(static_cast<unsigned>(i));
        }
      }
      messages += F(",\"tool_calls\":[");
      bool first = true;
      for (size_t i = 0; i < callCount; ++i) {
        if (calls[i].name.empty()) continue;
        if (!first) messages += F(",");
        first = false;
        messages += F("{\"id\":\"");
        PsramJson::escapeAppend(messages, calls[i].id.c_str(), calls[i].id.length());
        messages += F("\",\"type\":\"function\",\"function\":{\"name\":\"");
        PsramJson::escapeAppend(messages, calls[i].name.c_str(), calls[i].name.length());
        messages += F("\",\"arguments\":\"");
        PsramJson::escapeAppend(messages, calls[i].args.c_str(), calls[i].args.length());
        messages += F("\"}}");
      }
      messages += F("]");
    }
    messages += F("}");

    if (callCount == 0) {
      // No tool call means the model thinks it is done. If it produced no text
      // either, the whole reply went into reasoning and the bubble stays empty -
      // say that out loud instead of closing with nothing.
      if (content.length() == 0 && thinkBytes > 0) {
        Serial.printf("[agent] step %d returned reasoning only (%u B)\n", step,
                      static_cast<unsigned>(thinkBytes));
        emit(ctx, sink, "err",
             "上游只返回了思考过程，正文是空的：让它先给结论，或者把要求拆小一点再问");
      } else if (content.length() == 0 && cutByLength) {
        emit(ctx, sink, "err", "这一轮被上游的长度上限截断了，换个更短的说法再试");
      }
      break;  // plain answer, we are done
    }

    // An interruption before the next committed snapshot leaves no runnable
    // checkpoint for this batch. An in-flight write is never replayed blindly.
    if (journalRun && !HarnessStore::markToolBatchStarted(runUser)) {
      emit(ctx, sink, "err", "无法更新续跑记录，本批工具尚未执行");
      break;
    }
    for (size_t i = 0; i < callCount; ++i) {
      // A stopped run also stops calling tools: each fetch_url can take 12 s and
      // there is no point in spending them after the user pressed 停止.
      if (ctx.stop || ctx.clientGone) {
        Serial.println("[agent] stop noticed between tool calls");
        break;
      }
      if (calls[i].name.empty()) continue;
      const uint32_t sig =
          callSignature(calls[i].name.c_str(), calls[i].name.length(),
                        calls[i].args.c_str(), calls[i].args.length());
      PsramString result;
      // 3.4 待确认操作: refuse to run first, ask second. The model gets a real tool
      // result either way, so an answer it cannot have does not leave it thinking
      // the tool silently did nothing.
      int askVerdict = 0;  // 0 = no question asked, 1 = allowed, 2 = refused
      const int toolIndex = harness_tool_from_name(calls[i].name.c_str(), calls[i].name.length());
      if (harness_needs_confirm(toolIndex)) {
        String preview = calls[i].name.toString();
        preview += '(';
        preview.concat(calls[i].args.c_str(),
                       static_cast<unsigned>(calls[i].args.length() < 200 ? calls[i].args.length()
                                                                         : 200));
        preview += ')';
        ctx.askPreview = preview;
        ctx.askVerdict = 0;
        ctx.askWaiting = true;
        emit(ctx, sink, "ask", preview);
        Serial.printf("[agent] %s waits for a person\n", preview.c_str());
        // A person thinking about a delete is, from inside the proxy, a connection
        // that has already started answering and then goes quiet - and the C5
        // relay reaps those after kIdleMs (6 s), because that is what a dead tab
        // looks like too. A comment frame ("": something"") is ignored by
        // EventSource and by our own parser, so the pipe stays warm without
        // inventing events the page would have to filter.
        const uint32_t askUntil = millis() + AI_AGENT_CONFIRM_WAIT_MS;
        uint32_t beat = millis();
        while (ctx.askVerdict == 0 && millis() < askUntil && !ctx.stop && !ctx.clientGone) {
          vTaskDelay(pdMS_TO_TICKS(100));
          if (millis() - beat >= 2000) {
            beat = millis();
            if (sink.print(F(": wait\n\n")) == 0) ctx.clientGone = true;
          }
        }
        askVerdict = ctx.askVerdict;
        ctx.askWaiting = false;
        ctx.askPreview = "";
        ctx.askVerdict = 0;
        if (askVerdict != 1) {
          Serial.printf("[agent] %s %s\n", preview.c_str(),
                        askVerdict == 2 ? "refused by the user" : "nobody answered");
          result += F("{\"ok\":false,\"error\":\"needs_confirm\",\"message\":\"");
          result += askVerdict == 2
                        ? F("用户拒绝了这个操作，它没有执行。换一种做法，或者先问清楚再动手；"
                            "不要换个参数重试同一个工具。")
                        : F("等了一分钟没有人在页面上确认，这个操作没有执行。告诉用户它还在等确认，"
                            "然后把你能做的其他事做完。");
          result += F("\"}");
        }
        emit(ctx, sink, "askdone",
             askVerdict == 1 ? "allowed" : (askVerdict == 2 ? "refused" : "timeout"));
      }
      if (askVerdict == 1) {
        // A confirmed call is still a call: the next identical one is a repeat,
        // exactly like an unguarded tool.
        lastSig = sig;
        haveSig = true;
        const uint32_t toolStarted = millis();
        if (checkpointRun) HarnessStore::noteStep(runUser, step, calls[i].name.c_str());
        AgentTools::run(calls[i].name.c_str(), calls[i].name.length(), calls[i].args.c_str(),
                        calls[i].args.length(), result);
        Serial.printf("[agent] tool %s(%.80s) -> %u B in %ums (confirmed)\n",
                      calls[i].name.c_str(), calls[i].args.c_str(),
                      static_cast<unsigned>(result.length()),
                      static_cast<unsigned>(millis() - toolStarted));
      } else if (harness_needs_confirm(toolIndex)) {
        // asked, not allowed: `result` already holds the refusal
      } else if (haveSig && sig == lastSig) {
        result += F("{\"ok\":false,\"error\":\"\u91cd\u590d\u8c03\u7528\u5df2\u8df3\u8fc7"
                    "\uff1a\u4e0a\u4e00\u6b65\u5df2\u7ecf\u7528\u76f8\u540c\u53c2\u6570"
                    "\u8c03\u7528\u8fc7\u8fd9\u4e2a\u5de5\u5177\uff0c\u8bf7\u6362\u53c2"
                    "\u6570\u6216\u76f4\u63a5\u7ed9\u7ed3\u8bba\u3002\"}");
        Serial.printf("[agent] tool %s repeated, skipped\n", calls[i].name.c_str());
      } else {
        lastSig = sig;
        haveSig = true;
        const uint32_t toolStarted = millis();
        // The checkpoint names the tool BEFORE it runs, so a reboot during a
        // fetch_url says which fetch, not just which step.
        if (checkpointRun) HarnessStore::noteStep(runUser, step, calls[i].name.c_str());
        AgentTools::run(calls[i].name.c_str(), calls[i].name.length(), calls[i].args.c_str(),
                        calls[i].args.length(), result);
        Serial.printf("[agent] tool %s(%.80s) -> %u B in %ums\n", calls[i].name.c_str(),
                      calls[i].args.c_str(), static_cast<unsigned>(result.length()),
                      static_cast<unsigned>(millis() - toolStarted));
      }

      // The UI only shows a preview: keep the copy small even when the tool
      // handed back 16 KB or the model sent a whole page.
      String preview;
      preview.reserve(1000);
      preview += calls[i].name.toString();
      preview += '(';
      preview.concat(calls[i].args.c_str(),
                     static_cast<unsigned>(calls[i].args.length() < 200 ? calls[i].args.length()
                                                                       : 200));
      preview += ") -> ";
      preview.concat(result.c_str(),
                     static_cast<unsigned>(result.length() < 700 ? result.length() : 700));
      emit(ctx, sink, "tool", preview);

      // Context Engine (3.5): a tool result is the first thing this request can
      // afford to lose - it is the largest part and the least valuable per byte
      // - so it is clipped BEFORE it is appended, against the room the request
      // actually has left. The marker carries the dropped byte count, because a
      // silently shortened result reads to the model as a complete one and it
      // will happily answer from half a page.
      if (AI_AGENT_CONTEXT_BUDGET > 0) {
        constexpr size_t kToolFrame = 64;  // ,{"role":"tool","tool_call_id":"…","content":""}
        constexpr size_t kEnvelope = 512;   // model/stream/tools/[] around messages
        const size_t used = messages.length() + kEnvelope;
        size_t room = 0;
        if (used + kToolFrame < AI_AGENT_CONTEXT_BUDGET) {
          room = AI_AGENT_CONTEXT_BUDGET - used - kToolFrame;
        }
        if (result.length() > room) {
          char marker[64];
          context_marker(result.length(), marker, sizeof(marker));
          if (room <= CONTEXT_MARKER_ROOM || room + 1 > result.capacity() || !clipBuf.reserve(room + 1)) {
            // No room left at all: hand the model the marker instead of the
            // body. Never an empty string - "the tool returned nothing" and
            // "the result did not fit" must not look the same.
            result.assign(marker);
          } else {
            const size_t keep = room - CONTEXT_MARKER_ROOM;
            const size_t kept = context_clip(result.c_str(), result.length(), keep, clipBuf.mutableData(),
                                             room + 1);
            result.assign(clipBuf.c_str(), kept);
          }
          Serial.printf("[agent] tool result clipped to %u B (context %u / %u)\n",
                        static_cast<unsigned>(result.length()),
                        static_cast<unsigned>(messages.length()),
                        static_cast<unsigned>(AI_AGENT_CONTEXT_BUDGET));
        }
      }

      messages += F(",{\"role\":\"tool\",\"tool_call_id\":\"");
      PsramJson::escapeAppend(messages, calls[i].id.c_str(), calls[i].id.length());
      messages += F("\",\"content\":\"");
      PsramJson::escapeAppend(messages, result.c_str(), result.length());
      messages += F("\"}");
    }

    if (ctx.stop || ctx.clientGone) break;

    if (journalRun && (maxSteps <= 0 || step < maxSteps)) {
      checkpoint.completedStep = static_cast<uint32_t>(step);
      checkpoint.lastToolSignature = lastSig;
      checkpoint.hasToolSignature = haveSig;
      if (!HarnessStore::saveResume(runUser, checkpoint, messages)) {
        Serial.println("[agent] resume snapshot unavailable after tool batch");
      }
    }

    if (maxSteps > 0 && step == maxSteps) {
      messages += F(",{\"role\":\"user\",\"content\":\"\u6b65\u9aa4\u5df2\u7528\u5b8c"
                    "\uff0c\u8bf7\u76f4\u63a5\u6839\u636e\u4e0a\u9762\u7684\u5de5\u5177"
                    "\u7ed3\u679c\u7ed9\u51fa\u6700\u7ec8\u7ed3\u8bba\uff0c\u4e0d\u8981"
                    "\u518d\u8c03\u7528\u5de5\u5177\u3002\"}");
      PsramString wrap;
      wrap.reserve(messages.length() + 400);
      wrap += F("{\"model\":\"");
      wrap += useModel;
      wrap += F("\",\"stream\":true");
      if (AI_MAX_TOKENS > 0) {
        wrap += F(",\"max_tokens\":");
        wrap += String(AI_MAX_TOKENS);
      }
      wrap += F(",\"messages\":[");
      wrap += messages;
      wrap += F("]}");
      PsramString tail;
      size_t tailCalls = 0;
      size_t tailThink = 0;
      bool tailCut = false;
      int tailStatus = 0;
      if (!streamChat(ctx, provider, wrap, sink, tail, calls, 0, tailCalls, tailThink, tailCut,
                      tailStatus)) {
        emit(ctx, sink, "err", "到达步数上限，先给你已拿到的结果");
      }
      chargedChars += static_cast<uint32_t>(tail.length());
    }
  }

  Serial.printf("[agent] done heap=%u psram=%u steps<=%d\n", ESP.getFreeHeap(),
                static_cast<unsigned>(Psram::freeBytes()), maxSteps);
  // Book the run against the daily budget. This loop reads its own SSE stream
  // instead of going through AiClient, so AiClient's charge never fired here:
  // beginRun() took a slot and nothing was ever spent, which made every agent
  // run free. Same unit as /ai (output characters), floored at one token.
  if (chargedChars > 0) UserService::chargeRun(chargedChars);
  if (ctx.share) AgentSession::endRun(ctx.id, true);
  if (checkpointRun) {
    HarnessStore::noteEnd(runUser, true);
    if (journalRun) HarnessStore::clearResume(runUser);
  }
  unregisterRun(&ctx);
  emit(ctx, sink, "end", "");
  return true;
}

void requestStop(const String& sessionId) {
  for (int i = 0; i < AI_MAX_RUNS; ++i) {
    RunCtx* ctx = gActive[i];
    if (ctx == nullptr) continue;
    if (sessionId.length() > 0 && ctx->id != sessionId) continue;
    ctx->stop = true;
  }
}
void requestPause(const String& sessionId, bool paused) {
  for (int i = 0; i < AI_MAX_RUNS; ++i) {
    RunCtx* ctx = gActive[i];
    if (ctx == nullptr) continue;
    if (sessionId.length() > 0 && ctx->id != sessionId) continue;
    ctx->pause = paused;
  }
}

bool decideConfirmation(const String& sessionId, bool allow) {
  RunCtx* ctx = findRun(sessionId);
  if (ctx == nullptr || !ctx->askWaiting) return false;
  ctx->askVerdict = allow ? 1 : 2;
  Serial.printf("[agent] confirmation %s for %s\n", allow ? "allowed" : "refused",
                ctx->askPreview.c_str());
  return true;
}

String confirmationWait(const String& sessionId) {
  RunCtx* ctx = findRun(sessionId);
  if (ctx == nullptr || !ctx->askWaiting) return String();
  return ctx->askPreview;
}

void requestPause(bool paused) { requestPause(String(), paused); }
bool paused(const String& sessionId) {
  RunCtx* ctx = findRun(sessionId);
  return ctx != nullptr && ctx->pause;
}
bool running() { return findRun(String()) != nullptr; }

bool running(const String& sessionId) { return findRun(sessionId) != nullptr; }

int runCount() {
  int total = 0;
  for (int i = 0; i < AI_MAX_RUNS; ++i) total += gActive[i] != nullptr ? 1 : 0;
  return total;
}
bool clientGone() {
  for (int i = 0; i < AI_MAX_RUNS; ++i) {
    if (gActive[i] != nullptr && gActive[i]->clientGone) return true;
  }
  return false;
}

}  // namespace AgentLoop
