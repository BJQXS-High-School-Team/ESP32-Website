#include "native_io.h"
#include "AiServer.h"
#include <utility>
#include <new>

#include "UserService.h"

#include "AgentLoop.h"
#include "PortalPages.h"
#include "AiKey.h"
#include "AiProvider.h"
#include "PsramJson.h"
#include "Config.h"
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

void sendPlain(StreamSink& sink,int code,const char* reason,const String& body){
  sink.start(code,reason,"application/json");sink.print(body);
}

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

}  // namespace

namespace AiServer {

void stream(StreamSink& sink, const String& method, const String& body, NetManager* net) {
  RunQuota quotaGuard;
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
  const bool openUi = !jsonFlag(body, "\"markdownOnly\"");
  const String skill(openUi ? AI_CHAT_PINNED_SKILL : "");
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

  const uint32_t freeHeap = heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT);
  const uint32_t minHeap = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT);
  deviceTrace("[ai] heap free=%u min=%u\n", freeHeap, minHeap);
  const String low = AiClient::admissionError(AI_MIN_FREE_HEAP);
  if (low.length()) {
    sendPlain(sink, 503, "Service Unavailable",
              String(F("{\"ok\":false,\"message\":\"")) + PortalPages::jsonEscape(low) + F("\"}"));
    return;
  }

  sink.start(200,"OK","text/event-stream; charset=utf-8");
  StreamSink& chunks=sink;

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
        deviceTrace("[sess] create failed: %s\n", why);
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
    deviceTrace("[sess] no account on this request - the page keeps its own transcript");
  }

  // Told before the first token: the page needs the id to store, and a thread
  // that only learns its own name at the end cannot be reopened after a reload.
  if (sessionId.length() > 0) sendEvent(chunks, "sess", sessionId);

  SessionStore::appendReference(history, workspaceContext);
  workspaceContext = String();
  if (UserService::role(user) != AUTH_ROLE_ADMIN) image = tools = false;
  if (!AI_CHAT_TOOLS) tools = false;  // 编译期关掉 /ai 的联网抓取（页面上那个勾还在，只是不生效）
  deviceTrace("[ai] provider=%s model=%s tools=%d\n", provider.id, model.c_str(), tools ? 1 : 0);
  if (!AiClient::beginOrExplain(chunks, sendEvent)) {

    return;
  }
  if (sessionId.length() > 0) SessionStore::appendTurn(user, sessionId, "user", prompt, 0);
  AiClient::captureBegin();
  if (tools) {
    AgentLoop::run(provider, prompt, model, chunks, true, history, image, session,
                   INT32_MIN, nullptr, skill, openUi);
  } else {
    AiClient::stream(provider, prompt, model, chunks, image, history, openUi);
  }

  // The answer is saved whatever the outcome: a stream that died halfway is
  // still what the user saw, and a transcript that silently omits it would make
  // the next turn answer a question that is not there.
  const String answer = AiClient::captureTake();
  AiClient::runEnd();
  if (sessionId.length() > 0 && answer.length() > 0) {
    SessionStore::appendTurn(user, sessionId, "assistant", answer, 0);
  }

}

}
