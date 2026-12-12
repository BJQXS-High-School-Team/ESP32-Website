#include "AiServer.h"

#include "UserService.h"
#include <WiFi.h>

#include "AgentLoop.h"
#include "PortalPages.h"
#include "AiKey.h"
#include "AiProvider.h"
#include "PsramJson.h"
#include "Config.h"
#include "NetManager.h"
#include "PortalRoutes.h"
#include "SessionStore.h"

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
  // Identity of the account that asked; carried onto the run task below.
  int user;
  String token;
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


// The board can only hold one TLS conversation worth of heap, so a second client
// waits its turn instead of getting a 503. While it waits it still sees the
// stream: this frame tells the page that it is in line, and the browser keeps
// the connection open because bytes are flowing.
void sendEvent(StreamSink& sink, const char* type, const String& data) {
  String frame;
  frame.reserve(data.length() + 40);
  frame += F("data: {\"t\":\"");
  frame += type;
  frame += F("\",\"d\":\"");
  frame += PortalPages::jsonEscape(data);
  frame += F("\"}\n\n");
  sink.print(frame);
}

// Takes a run ticket, telling the browser how long the line is while it waits.
// WAIT_AGAIN means the queue wait ran out, WAIT_GONE that the browser left while
// standing in line (nothing left to answer).
enum Ticket { TICKET_OK, TICKET_AGAIN, TICKET_GONE };

Ticket takeTicket(StreamSink& sink) {
  uint32_t waited = 0;
  while (!AiClient::runBeginWait(1500)) {
    if (!sink.alive()) return TICKET_GONE;
    waited += 1500;
    if (waited > AI_QUEUE_WAIT_MS) return TICKET_AGAIN;
    // Position comes from the scheduler, so it counts down monotonically: a
    // browser must never see its place in line get worse while it waits.
    const int place = AiClient::runQueuePosition();
    sendEvent(sink, "queue",
              place > 0 ? String("前面还有 ") + String(place - 1) + " 个对话在跑，排队中（已等 " +
                              String(waited / 1000) + " s）"
                        : String("排在队首，正在等一个空闲的模型连接（已等 ") +
                              String(waited / 1000) + " s）");
  }
  return TICKET_OK;
}

// Queue bookkeeping shared by both endpoints.
bool beginOrExplain(StreamSink& sink) {
  const Ticket ticket = takeTicket(sink);
  if (ticket == TICKET_OK) return true;
  if (ticket == TICKET_AGAIN) {
    sendEvent(sink, "err",
              "排队太久（前面还有 " + String(AiClient::runQueueDepth()) +
                  " 个对话在跑），等一会儿再发");
    sendEvent(sink, "end", "");
  }
  return false;
}

// Gives the account's run slot back at scope exit. The slot was reserved by the
// HTTP layer before this task existed (see HttpPortal's /api/ai gate), so the
// task's only job is to return it — on EVERY exit, including the four refusals
// below. A slot leaked on one of those paths would refuse that account every
// later request until the board restarted, and the symptom ("该账号已有任务在跑"
// with nothing running) points at the wrong place.
struct RunQuota {
  RunQuota() = default;
  ~RunQuota() { UserService::endRun(); }
  RunQuota(const RunQuota&) = delete;
  RunQuota& operator=(const RunQuota&) = delete;
};

void taskBody(void* arg) {
  Job* job = static_cast<Job*>(arg);
  // The run happens on this task, so the account that asked has to be carried
  // onto it: beginRun/endRun/chargeRun all read the identity from the task.
  UserService::setCurrentUser(job->user);
  UserService::setCurrentToken(job->token);
  ClientSink sink(*job->client);
  AiServer::stream(sink, job->method, job->body, job->net);
  job->client->stop();
  delete job->client;
  delete job;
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
  String workspaceContext;
  if (body.startsWith("{")) {
    String owner;
    const int who = UserService::currentUser();
    if (who >= 0 && AiClient::jsonString(body, "\"workspaceOwner\"", owner) &&
        owner == UserService::nameOf(who)) {
      AiClient::jsonString(body, "\"workspaceContext\"", workspaceContext);
    }
  }
  String prompt;
  String model;
  String providerId;
  bool tools = false;
  bool image = false;
  // A chat turn also names itself, so pressing stop on one /ai tab does not
  // kill somebody else's run. It never shares a transcript (see
  // AgentLoop::run); the id is only used to address the stop request.
  String session;
  AiClient::jsonString(body, "\"session\"", session);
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
  if (net == nullptr || !net->uplinkUp()) {
    sendPlain(sink, 503, "Service Unavailable",
              F("{\"ok\":false,\"message\":\"上游还没连上（STA 或 C5 都要有租约），请先在 /setup 配网\"}"));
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

  // The quota was checked and the slot reserved before this task was spawned, so
  // all that is left here is to give it back however this function ends.
  ChunkSink chunks(sink);
  RunQuota quotaGuard;

  // ---- the device owns the thread now (Phase 3.2) ----
  // Before this, the page sent its whole transcript back on every turn: the
  // conversation lived in one tab and died with it. A request may now name a
  // session it saw in the list; when it does not (a fresh tab, or an id from a
  // previous boot's tab), one is created here and its id is sent to the page so
  // the next turn continues the same thread.
  const int user = UserService::currentUser();
  String sessionId;
  if (user >= 0 && SessionStore::ready()) {
    if (SessionStore::exists(user, session)) {
      sessionId = session;
    } else {
      String fresh;
      char why[64] = {0};
      if (SessionStore::create(user, String(), &fresh, why, sizeof(why))) {
        sessionId = fresh;
      } else {
        Serial.printf("[sess] create failed: %s\n", why);
      }
    }
  }
  if (sessionId.length() > 0) {
    SessionStore::adoptTitle(user, sessionId, prompt);
    // A page that still sends its own history wins for this request — it may be
    // showing a thread this build has never written. Otherwise the stored
    // transcript is the history, which is what removes the re-upload.
    if (history.length() == 0) history = SessionStore::historyJson(user, sessionId, SESS_HISTORY_TURNS);
  } else if (user < 0) {
    Serial.println("[sess] no account on this request - the page keeps its own transcript");
  }

  // Told before the first token: the page needs the id to store, and a thread
  // that only learns its own name at the end cannot be reopened after a reload.
  if (sessionId.length() > 0) sendEvent(chunks, "sess", sessionId);

  SessionStore::appendReference(history, workspaceContext);
  workspaceContext = String();
  if (!AI_CHAT_TOOLS) tools = false;  // 编译期关掉 /ai 的联网抓取（页面上那个勾还在，只是不生效）
  if (tools) {
    // 联网抓取：模型可以先抓一页再回答。循环发的还是同一套 SSE，
    // 所以页面不需要第二条代码路径。
    Serial.printf("[ai] provider=%s model=%s tools=1\n", provider.id, model.c_str());
    if (!beginOrExplain(chunks)) {
    chunks.finish();
    return;
  }
  if (sessionId.length() > 0) SessionStore::appendTurn(user, sessionId, "user", prompt, 0);
  AiClient::captureBegin();
  AgentLoop::run(provider, prompt, model, chunks, true, history, image, session);
  AiClient::runEnd();
  } else {
    Serial.printf("[ai] provider=%s model=%s tools=0\n", provider.id, model.c_str());
    if (!beginOrExplain(chunks)) {
      chunks.finish();
      return;
    }
    if (sessionId.length() > 0) SessionStore::appendTurn(user, sessionId, "user", prompt, 0);
    AiClient::captureBegin();
    AiClient::stream(provider, prompt, model, chunks, image, history);
    AiClient::runEnd();
  }
  // The answer is saved whatever the outcome: a stream that died halfway is
  // still what the user saw, and a transcript that silently omits it would make
  // the next turn answer a question that is not there.
  const String answer = AiClient::captureTake();
  if (sessionId.length() > 0 && answer.length() > 0) {
    SessionStore::appendTurn(user, sessionId, "assistant", answer, 0);
  }
  chunks.finish();
}

bool streamAsync(WiFiClient* client, const String& method, const String& body, NetManager* net,
                 int user, const String& token) {
  if (client == nullptr) return false;
  // Same as the agent: the ticket is taken after the headers, inside the task,
  // so the waiting browser gets queue frames instead of a bare 503.

  Job* job = new Job{client, method, body, net, user, token};
  if (xTaskCreatePinnedToCore(taskBody, "aichat", AI_TASK_STACK, job, 1, nullptr, 1) != pdPASS) {
    delete job->client;
    delete job;
    return false;
  }
  return true;
}

}  // namespace AiServer
