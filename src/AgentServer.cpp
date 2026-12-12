#include "AgentServer.h"

#include "UserService.h"
#include <WiFi.h>

#include "AgentLoop.h"
#include "AgentSession.h"
#include "PortalPages.h"
#include "AiKey.h"
#include "AiProvider.h"
#include "Config.h"
#include "HarnessStore.h"
#include "NetManager.h"
#include "PortalRoutes.h"
#include "PsramJson.h"
#include "PsramString.h"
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
        if (value[i] == '+') {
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

// JSON booleans arrive as `true`, `1`, `"true"` … and json.dumps may put a space
// after the colon, so the literal string match used elsewhere is not enough.
bool jsonFlag(const String& blob, const char* quotedKey) {
  const int at = blob.indexOf(quotedKey);
  if (at < 0) return false;
  int i = at + strlen(quotedKey);
  while (i < static_cast<int>(blob.length()) &&
         (blob[i] == ' ' || blob[i] == '\t' || blob[i] == ':')) {
    ++i;
  }
  if (i >= static_cast<int>(blob.length())) return false;
  const char c = blob[i];
  if (c == 't' || c == 'T' || c == '1') return true;
  if (c == '"' && i + 1 < static_cast<int>(blob.length())) {
    const char d = blob[i + 1];
    return d == 't' || d == 'T' || d == '1' || d == 'o' || d == 'O';
  }
  return false;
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

// Chunked framing so tool events and answer text show up while the loop runs.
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

  bool alive() const override { return inner_.alive(); }

  void finish() { inner_.write(reinterpret_cast<const uint8_t*>("0\r\n\r\n"), 5); }

 private:
  StreamSink& inner_;
};

// The run happens in its own task, so the portal keeps accepting connections and
// /api/agent/stop can be served while the model is still talking.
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
// task's only job is to return it — on EVERY exit, including the refusals below.
// A slot leaked on one of those paths would refuse that account every later
// request until the board restarted, and the symptom ("该账号已有任务在跑" with
// nothing running) points at the wrong place.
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
  AgentServer::stream(sink, job->method, job->body, job->net);
  job->client->stop();
  delete job->client;
  delete job;
  vTaskDelete(nullptr);
}

}  // namespace

namespace AgentServer {

void stream(StreamSink& sink, const String& method, String& body, NetManager* net) {
  RunQuota quotaGuard;
  if (!method.equalsIgnoreCase("POST")) {
    sendPlain(sink, 405, "Method Not Allowed", F("{\"ok\":false,\"message\":\"POST only\"}"));
    return;
  }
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
  String history;
  bool image = false;
  bool resumeRequested = false;
  HarnessStore::Resume resume;
  // Which conversation this client is looking at. The page invents an id and
  // keeps it in sessionStorage, so two tabs (or a phone and a laptop) get two
  // independent threads instead of overwriting each other.
  String session;
  AiClient::jsonString(body, "\"session\"", session);
  if (body.startsWith("{")) {
    if (!AiClient::jsonString(body, "\"prompt\"", prompt)) prompt = "";
    if (!AiClient::jsonString(body, "\"model\"", model)) model = "";
    if (!AiClient::jsonString(body, "\"provider\"", providerId)) providerId = "";
    image = jsonFlag(body, "\"image\"");
    resumeRequested = jsonFlag(body, "\"resume\"");
    // The transcript travels as a JSON array; keep it as raw text (it is already
    // in {role,content} shape) and let the loop splice the tail of it in.
    PsramJson::Span span{};
    if (PsramJson::containerSpan(body.c_str(), body.length(), "\"history\"", span)) {
      history = body.substring(span.start, span.start + span.length);
    }
  } else {
    prompt = formValue(body, "prompt");
    model = formValue(body, "model");
  }
  if (resumeRequested) {
    if (!HarnessStore::loadResume(UserService::currentUser(), session, resume)) {
      sendPlain(sink, 409, "Conflict",
                F("{\"ok\":false,\"message\":\"这次中断没有可续跑的检查点，请检查工具是否已经执行\"}"));
      return;
    }
    prompt = resume.prompt;
    model = resume.model;
    providerId = resume.provider;
    image = false;
  }
  if (prompt.length() == 0) {
    sendPlain(sink, 400, "Bad Request", F("{\"ok\":false,\"message\":\"prompt 不能为空\"}"));
    return;
  }
  // The request text is as big as the page's history (14 KB in the report that
  // triggered this), it lives in the internal heap, and everything needed from
  // it has just been copied out. Holding it through the run is what made the
  // gate below refuse with 43,884 B free while PSRAM had megabytes idle.
  if (body.length() >= 1024) {
    const unsigned freed = static_cast<unsigned>(body.length());
    body = String();
    Serial.printf("[agent] released %u B of request text, heap=%u\n", freed,
                  static_cast<unsigned>(ESP.getFreeHeap()));
  }
  if (net == nullptr || !net->uplinkUp()) {
    sendPlain(sink, 503, "Service Unavailable",
              F("{\"ok\":false,\"message\":\"上游还没连上（STA 或 C5 都要有租约），请先在 /setup 配网\"}"));
    return;
  }
  const AiProvider::Info& provider = AiProvider::find(providerId);
  if (!AiProvider::chatEnabled(provider)) {
    sendPlain(sink, 503, "Service Unavailable",
              F("{\"ok\":false,\"message\":\"这个对话通道暂时关着（AI_OFFICIAL_CHAT 0），它只留给联网搜索用\"}"));
    return;
  }
  if (!AiProvider::ready(provider)) {
    sendPlain(sink, 503, "Service Unavailable",
              F("{\"ok\":false,\"message\":\"还没有 API key：打开 /setup 粘贴一个\"}"));
    return;
  }
  if (ESP.getFreeHeap() < AI_AGENT_MIN_FREE_HEAP) {
    // Say the three numbers, not "内存不足": the conversation already lives in
    // PSRAM, so the only thing this floor protects is the TLS handshake, which
    // cannot be moved out of internal RAM.
    String why;
    why.reserve(200);
    why += F("内部堆只剩 ");
    why += String(static_cast<unsigned>(ESP.getFreeHeap() / 1024));
    why += F(" KB（这轮至少要 ");
    why += String(static_cast<unsigned>(AI_AGENT_MIN_FREE_HEAP / 1024));
    why += F(" KB 给任务栈和 lwIP，TLS 缓冲已经在 PSRAM 里），PSRAM 还有 ");
    why += String(static_cast<unsigned>(Psram::freeBytes() / 1024));
    why += F(" KB —— 对话正文本来就在 PSRAM 里，卡住的是内部堆：关掉一个标签页或等一下再试");
    sendPlain(sink, 503, "Service Unavailable",
              String(F("{\"ok\":false,\"message\":\"")) + PortalPages::jsonEscape(why) + F("\"}"));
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
  // The quota was checked and the slot reserved before this task was spawned, so
  // all that is left here is to give it back however this function ends.
  if (!beginOrExplain(chunks)) {
    chunks.finish();
    return;
  }
  // The board owns this conversation now. The page stopped echoing its transcript
  // (that echo reached 32 KB against an 8 KB body cap, and the 413/RST it caused
  // is what the browser reported as "network error" on the second turn), so the
  // stored thread is the only place the earlier turns can come from.
  const int user = UserService::currentUser();
  String sessionId = session;
  if (user >= 0 && SessionStore::ready()) {
    if (sessionId.length() == 0 || !SessionStore::exists(user, sessionId)) {
      String fresh;
      char why[96] = {0};
      if (SessionStore::create(user, String(), &fresh, why, sizeof(why))) {
        sessionId = fresh;
      } else {
        Serial.printf("[agent] session create failed: %s\n", why);
        sessionId = "";
      }
    }
    if (sessionId.length() > 0) {
      SessionStore::adoptTitle(user, sessionId, prompt);
      // A resumed run already has its user turn in the stored thread (it was
      // written before the interruption), and its history comes from the
      // checkpoint rather than a fresh splice: appending or loading either one
      // again would put the same question in the context twice.
      if (history.length() == 0 && !resumeRequested) {
        history = SessionStore::historyJson(user, sessionId, 8);
      }
      // Named before the run: the page stores this id, and every later reload,
      // list or switch lands on the same thread.
      sendEvent(chunks, "sess", sessionId);
      if (!resumeRequested) SessionStore::appendTurn(user, sessionId, "user", prompt, 0);
    }
  }
  if (!resumeRequested) SessionStore::appendReference(history, workspaceContext);
  workspaceContext = String();
  AgentLoop::run(provider, prompt, model, chunks, false, history, image,
                 sessionId.length() > 0 ? sessionId : session, INT32_MIN,
                 resumeRequested ? &resume : nullptr);
  AiClient::runEnd();
  chunks.finish();
  // After finish(): the stream is what the user waits on, the archive can follow.
  if (user >= 0 && SessionStore::ready() && sessionId.length() > 0) {
    const String answer = AgentSession::lastAnswer(sessionId);
    if (answer.length() > 0) SessionStore::appendTurn(user, sessionId, "assistant", answer, 0);
  }
}

bool streamAsync(WiFiClient* client, const String& method, const String& body, NetManager* net,
                 int user, const String& token) {
  if (client == nullptr) return false;
  // The ticket is taken inside the task, after the SSE headers went out, so a
  // waiting client watches the queue instead of staring at a spinner.

  Job* job = new Job{client, method, body, net, user, token};
  if (xTaskCreatePinnedToCore(taskBody, "aiagent", AI_TASK_STACK, job, 1, nullptr, 1) != pdPASS) {
    delete job;
    return false;
  }
  return true;
}

}  // namespace AgentServer
