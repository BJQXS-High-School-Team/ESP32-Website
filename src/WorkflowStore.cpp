#include "WorkflowStore.h"

#include <stdio.h>
#include <string.h>

#include "AgentLoop.h"
#include "AgentServer.h"
#include "NetManager.h"
#include "AgentTools.h"
#include "AiProvider.h"
#include "CaptureLog.h"
#include "Config.h"
#include "PageStore.h"
#include "PsramString.h"
#include "StorageService.h"
#include "UserService.h"
#include "workflow_core.h"

namespace {

SemaphoreHandle_t gMutex = nullptr;
CaptureLog* gLog = nullptr;
// PSRAM, not .bss: wf_state_t is 8 workflows x ~680 bytes = 5.4 KB, and static
// internal RAM is what the TLS handshake spends. Nothing here is hot path.
wf_state_t* gState = nullptr;
bool gReady = false;
bool gLoaded = false;
volatile bool gBusy = false;

constexpr const char* kStateName = "wfstate";   // 不在可同步白名单里：调度表是本机的
constexpr size_t kStateMax = 8 * 1024;          // WF_INDEX_MAX 是 4 KB，留一倍余量
constexpr const char* kPromptPrefix = "wfp";
constexpr uint32_t kLockWaitMs = 4000;
constexpr size_t kCaptureMax = 24 * 1024;       // SSE 原始字节
constexpr size_t kAnswerMax = 12 * 1024;        // 解出来的正文
constexpr size_t kPageMax = 20 * 1024;          // 加壳之后的页面
constexpr uint16_t kBytesClamp = 60 * 1024;

// time() 在这块板子上已经是本地时间：main.cpp 有 setenv("TZ","CST-8") + tzset()，
// NetManager 用 configTime(TIMEZONE_OFFSET_SEC=8h) 校时。所以交给 core 的时区偏移
// 是 0；哪天改成 UTC，只改这一行，检查代码看不出来的是差八小时那种 bug。
constexpr int32_t kTz = 0;

struct Lock {
  explicit Lock(uint32_t ticks = portMAX_DELAY) {
    held = gMutex != nullptr && xSemaphoreTakeRecursive(gMutex, ticks) == pdTRUE;
  }
  ~Lock() {
    if (held) xSemaphoreGiveRecursive(gMutex);
  }
  Lock(const Lock&) = delete;
  Lock& operator=(const Lock&) = delete;
  bool held = false;
};

void logLine(const char* fmt, ...) {
  if (gLog == nullptr) return;
  char buf[192];
  va_list args;
  va_start(args, fmt);
  vsnprintf(buf, sizeof(buf), fmt, args);
  va_end(args);
  gLog->add(CAP_HTTP, String("wf"), String("workflow"), 0, String(buf), 0);
}

// Copy free text into a fixed field without cutting a UTF-8 sequence in half.
// A lone continuation byte makes the JSON this feeds unparseable for every client
// (2026-12-11: one workflow's error text ended mid-"息" and /api/workflows stopped
// parsing, which looked like "the workflow was not created").
static void utf8Copy(char* dst, size_t cap, const char* text) {
  if (dst == nullptr || cap == 0) return;
  const size_t len = text == nullptr ? 0 : strlen(text);
  size_t take = len < cap - 1 ? len : cap - 1;
  while (take > 0 && (static_cast<unsigned char>(text[take]) & 0xC0) == 0x80) --take;
  if (take > 0) memcpy(dst, text, take);
  dst[take] = '\0';
}

void setWhy(char* why, size_t cap, const char* text) { utf8Copy(why, cap, text); }

// 板子没有 RTC：SNTP 之前 time() 是开机秒数。和 WorkspaceStore/SyncStore 一样锚在
// 固定纪元上，好让"刚存的那条"永远比"上电那条"新。
uint32_t nowEpoch() {
  const time_t wall = time(nullptr);
  if (static_cast<long>(wall) >= 1600000000L) return static_cast<uint32_t>(wall);
  return 1600000000u + static_cast<uint32_t>(millis() / 1000u);
}

void promptName(const char* name, char* out, size_t cap) {
  snprintf(out, cap, "%s%s", kPromptPrefix, name);
}

bool loadLocked() {
  if (gLoaded) return true;
  if (gState == nullptr) {
    gState = static_cast<wf_state_t*>(
        heap_caps_malloc(sizeof(wf_state_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (gState == nullptr) {
      gState = static_cast<wf_state_t*>(malloc(sizeof(wf_state_t)));
    }
    if (gState == nullptr) {
      logLine("no memory for the workflow table");
      return false;
    }
  }
  wf_init(gState);
  auto* buf = static_cast<char*>(heap_caps_malloc(kStateMax + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (buf == nullptr) buf = static_cast<char*>(malloc(kStateMax + 1));
  if (buf == nullptr) {
    logLine("no heap for the index - starting empty");
    gLoaded = true;
    return true;
  }
  size_t len = 0;
  const storage_status_t st = StorageService::instance().get(kStateName, buf, kStateMax, &len);
  if (st == STORAGE_OK && len > 0) {
    char why[WF_WHY_MAX] = {0};
    const wf_status_t parsed = wf_parse(gState, buf, len, why, sizeof(why));
    if (parsed != WF_OK) {
      logLine("index unreadable (%s): %s - starting empty", wf_status_name(parsed), why);
      wf_init(gState);
    }
  }
  free(buf);
  gLoaded = true;
  return true;
}

bool saveLocked() {
  auto* buf = static_cast<char*>(malloc(WF_INDEX_MAX));
  if (buf == nullptr) {
    logLine("no heap for the index - not saved");
    return false;
  }
  const size_t len = wf_serialize(gState, buf, WF_INDEX_MAX);
  bool ok = false;
  if (len == 0) {
    logLine("index does not fit in %u bytes", static_cast<unsigned>(WF_INDEX_MAX));
  } else {
    ok = StorageService::instance().put(kStateName, buf, len) == STORAGE_OK;
    if (!ok) logLine("index save failed");
  }
  free(buf);
  return ok;
}

// Length of the UTF-8 sequence starting with `lead`, or 0 if that byte cannot
// start one. Used by jsonEscape to keep malformed input out of the JSON.
size_t utf8SeqLen(unsigned char lead) {
  if (lead < 0x80) return 1;
  if ((lead & 0xE0) == 0xC0) return 2;
  if ((lead & 0xF0) == 0xE0) return 3;
  if ((lead & 0xF8) == 0xF0) return 4;
  return 0;
}

void jsonEscape(String& out, const char* text, size_t len) {
  for (size_t i = 0; i < len; ++i) {
    const char c = text[i];
    switch (c) {
      case '"': out += F("\\\""); break;
      case '\\': out += F("\\\\"); break;
      case '\n': out += F("\\n"); break;
      case '\r': out += F("\\r"); break;
      case '\t': out += F("\\t"); break;
      default:
        if (static_cast<unsigned char>(c) < 0x20) {
          char hex[8];
          snprintf(hex, sizeof(hex), "\\u%04x", static_cast<unsigned char>(c));
          out += hex;
        } else if (static_cast<unsigned char>(c) < 0x80) {
          out += c;
        } else {
          // Multi-byte: pass a complete, well-formed sequence through and replace
          // anything else with U+FFFD. A record stored by an older build can still
          // end mid-character; one such byte used to make the whole document
          // unparseable for `/api/workflows` (2026-12-11).
          const size_t need = utf8SeqLen(static_cast<unsigned char>(c));
          bool good = need > 0 && i + need <= len;
          for (size_t k = 1; good && k < need; ++k) {
            if ((static_cast<unsigned char>(text[i + k]) & 0xC0) != 0x80) good = false;
          }
          if (good) {
            out.concat(text + i, need);
            i += need - 1;
          } else {
            out += F("\uFFFD");
          }
        }
    }
  }
}

void jsonQuote(String& out, const char* text, size_t len) {
  out += '"';
  jsonEscape(out, text, len);
  out += '"';
}

void htmlEscape(String& out, const char* text, size_t len) {
  for (size_t i = 0; i < len; ++i) {
    const char c = text[i];
    switch (c) {
      case '&': out += F("&amp;"); break;
      case '<': out += F("&lt;"); break;
      case '>': out += F("&gt;"); break;
      case '"': out += F("&quot;"); break;
      default: out += c;
    }
  }
}

String stampText(uint32_t epoch) {
  if (epoch == 0) return String("从没跑过");
  const time_t t = static_cast<time_t>(epoch);
  struct tm tmv;
  // gmtime_r, not localtime_r: time() on this board already returns local time
  // (main.cpp setenv TZ + configTime(8h)), so localtime_r adds the offset twice
  // and every timestamp came out eight hours late.
  if (gmtime_r(&t, &tmv) == nullptr) return String("时间不明");
  // 64, not 32: gcc cannot prove tm_year stays under four digits, and the napt build
  // runs with -Werror=format-truncation.
  char buf[64];
  snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d", tmv.tm_year + 1900, tmv.tm_mon + 1,
           tmv.tm_mday, tmv.tm_hour, tmv.tm_min);
  return String(buf);
}

// The SSE capture. The answer arrives as frames; workflow_core turns them into
// text. The cap matters: an unattended run that produces a novel must not take
// the heap down with it.
class CaptureSink : public StreamSink {
 public:
  size_t write(const uint8_t* data, size_t len) override {
    if (data == nullptr || len == 0) return 0;
    if (buf_.length() + len > kCaptureMax) {
      overflow_ = true;
      return len;  // swallow it: pretending to accept keeps the run alive
    }
    buf_.append(reinterpret_cast<const char*>(data), len);
    return len;
  }
  const PsramString& buffer() const { return buf_; }
  bool overflow() const { return overflow_; }

 private:
  PsramString buf_;
  bool overflow_ = false;
};

struct RunJob {
  char name[WF_NAME_MAX + 1];
};

void finishRun(const char* name, uint32_t started, bool ok, size_t bytes, const char* why) {
  Lock lock;
  if (!lock.held) return;
  if (!loadLocked()) return;
  wf_item_t* it = wf_find(gState, name);
  if (it == nullptr) return;
  const uint32_t ended = nowEpoch();
  const uint16_t clamped = bytes > kBytesClamp ? kBytesClamp : static_cast<uint16_t>(bytes);
  wf_mark_run(it, started, ended, ok, clamped, why != nullptr ? why : "", kTz);
  saveLocked();
  logLine("%s %s: %s", it->name, ok ? "ok" : "failed", ok ? "" : (why != nullptr ? why : ""));
}

bool readPrompt(const char* name, PsramString* out, char* why, size_t whyCap) {
  char key[STORAGE_NAME_MAX];
  promptName(name, key, sizeof(key));
  if (!out->reserve(WF_PROMPT_MAX + 1)) {
    setWhy(why, whyCap, "内存不足，读不出提示词");
    return false;
  }
  size_t len = 0;
  const storage_status_t st =
      StorageService::instance().get(key, const_cast<char*>(out->c_str()), WF_PROMPT_MAX, &len);
  if (st != STORAGE_OK || len == 0) {
    setWhy(why, whyCap, "提示词不见了（存档坏了？）");
    return false;
  }
  out->setLength(len);
  return true;
}

bool publishAnswer(const char* name, const wf_item_t* it, const char* answer, size_t len) {
  String page;
  page.reserve(len + 1024);
  page += F("<!doctype html><html lang=\"zh-CN\"><head><meta charset=\"utf-8\">");
  page += F("<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">");
  page += F("<title>");
  htmlEscape(page, it->title, strlen(it->title));
  page += F("</title><style>");
  page += F("body{margin:0;padding:24px 20px 40px;background:#0d1117;color:#e6edf3;");
  page += F("font:16px/1.75 -apple-system,BlinkMacSystemFont,'Segoe UI','Noto Sans SC',sans-serif}");
  page += F("h1{font-size:19px;margin:0 0 6px}p.m{color:#8b949e;font-size:13px;margin:0 0 22px}");
  page += F("pre{white-space:pre-wrap;word-break:break-word;margin:0;font:inherit}");
  page += F("</style></head><body><h1>");
  htmlEscape(page, it->title, strlen(it->title));
  page += F("</h1><p class=\"m\">");
  page += stampText(it->last_run) == String("从没跑过") ? String("定时生成") : stampText(it->last_run);
  page += F(" · 工作流 ");
  htmlEscape(page, it->name, strlen(it->name));
  page += F("</p><pre>");
  htmlEscape(page, answer, len);
  page += F("</pre></body></html>");
  if (page.length() > kPageMax) return false;
  String err;
  if (!PageStore::put(String("wf-") + it->name, page, err)) {
    logLine("page put failed: %s", err.c_str());
    return false;
  }
  return true;
}

// A task function that RETURNS instead of deleting itself ends up in
// prvTaskExitError, which is exactly the panic this file used to produce
// (IllegalInstruction at the epilogue of taskRun). Every exit goes through here.
[[noreturn]] void endTask() {
  gBusy = false;
  vTaskDelete(nullptr);
  for (;;) {
    vTaskDelay(portMAX_DELAY);
  }
}

void taskRun(void* arg) {
  auto* job = static_cast<RunJob*>(arg);
  const String name(job->name);
  delete job;
  // The run happens on THIS task, and UserService reads the account from per-task
  // state: AgentServer carries it over for the same reason. -1 is "no account",
  // which is what a schedule is - never the account that happened to make the last
  // HTTP request.
  UserService::setCurrentUser(-1);
  UserService::setCurrentToken(String());
  const uint32_t started = nowEpoch();
  char why[WF_RUN_WHY_MAX] = {0};

  wf_item_t snapshot;
  memset(&snapshot, 0, sizeof(snapshot));
  {
    Lock lock;
    if (lock.held && loadLocked()) {
      const wf_item_t* it = wf_find_const(gState, name.c_str());
      if (it != nullptr) snapshot = *it;
    }
  }
  if (snapshot.name[0] == '\0') {
    endTask();
  }

  PsramString prompt;
  if (!readPrompt(snapshot.name, &prompt, why, sizeof(why))) {
    finishRun(snapshot.name, started, false, 0, why);
    endTask();
  }

  logLine("%s starting (heap %u)", snapshot.name, static_cast<unsigned>(ESP.getFreeHeap()));

  // The same entry the /api/agent page uses. Calling AgentLoop::run straight from
  // this task reached "tls up, sending" and then tripped the task watchdog; the
  // proven path is cheaper to reuse than to re-derive, and it brings the run ticket,
  // the chunked framing and the run accounting with it. Its refusals arrive as the
  // err frames wf_collect_answer already reads, so nothing downstream changes.
  String body;
  body.reserve(prompt.length() + 128);
  body += F("{\"prompt\":\"");
  jsonEscape(body, prompt.c_str(), prompt.length());
  body += F("\",\"session\":\"wf-");
  jsonEscape(body, snapshot.name, strlen(snapshot.name));
  body += F("\"}");
  CaptureSink sink;
  AgentServer::stream(sink, String("POST"), body, &gNet);
  logLine("%s turn finished, stack left %u bytes", snapshot.name,
          static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)) * 4u);

  // In PSRAM, not on the task stack: 2 KB of stack in a task that is already
  // running TLS is how the first version died (panic at the return of this
  // function, decoded from the backtrace).
  PsramString answer;
  char err[WF_RUN_WHY_MAX] = {0};
  size_t got = 0;
  if (answer.reserve(WF_PROMPT_MAX + 1)) {
    got = wf_collect_answer(sink.buffer().c_str(), sink.buffer().length(),
                            const_cast<char*>(answer.c_str()), WF_PROMPT_MAX, err, sizeof(err));
    answer.setLength(got);
  } else {
    setWhy(err, sizeof(err), "内存不足，留不下这一轮的正文");
  }
  bool ok = got > 0;
  if (!ok) {
    if (err[0] == '\0') setWhy(err, sizeof(err), "模型没有给出正文");
  } else {
    Lock lock;
    if (lock.held && loadLocked()) {
      const wf_item_t* it = wf_find_const(gState, snapshot.name);
      if (it != nullptr) snapshot = *it;
    }
    if (!publishAnswer(snapshot.name, &snapshot, answer.c_str(), got)) {
      ok = false;
      setWhy(err, sizeof(err), "正文有了，但页面没写进去");
    }
  }
  finishRun(snapshot.name, started, ok, ok ? got : 0, err);
  endTask();
}

bool spawn(const char* name) {
  auto* job = new RunJob();
  if (job == nullptr) return false;
  memset(job, 0, sizeof(*job));
  // snprintf rather than strncpy: gcc's format-truncation check on the napt build
  // treats a 16-byte strncpy into a 17-byte field as a possible truncation error.
  snprintf(job->name, sizeof(job->name), "%s", name);
  // 12288, the same stack aichat uses. The earlier 16 KB was chasing a panic that
  // turned out to be a task function returning instead of deleting itself; the extra
  // four kilobytes only took internal RAM away from the TLS handshake, which is the
  // scarce resource here.
  if (xTaskCreatePinnedToCore(taskRun, "wfrun", 12288, job, 1, nullptr, 1) != pdPASS) {
    delete job;
    return false;
  }
  return true;
}

}  // namespace

namespace WorkflowStore {

bool begin(CaptureLog* log) {
  gLog = log;
  if (gMutex == nullptr) gMutex = xSemaphoreCreateRecursiveMutex();
  gReady = StorageService::instance().mounted();
  Lock lock;
  if (lock.held) loadLocked();
  // 8 条 × 2 KB 的提示词如果常驻就是 16 KB 静态 RAM；索引里只放长度。
  Serial.printf("[wf] ready=%d persistent=%d\n", gReady ? 1 : 0, persistent() ? 1 : 0);
  return gReady;
}

bool ready() { return gReady; }

bool reload() {
  Lock lock;
  if (!lock.held) return false;
  gLoaded = false;
  return loadLocked();
}

bool persistent() { return StorageService::instance().mounted(); }

size_t count() {
  Lock lock;
  if (!lock.held || !loadLocked()) return 0;
  if (gState == nullptr) return 0;
  size_t n = 0;
  for (size_t i = 0; i < WF_MAX; ++i) {
    if (gState->items[i].used) ++n;
  }
  return n;
}

String listJson() {
  String out;
  out.reserve(2048);
  Lock lock(kLockWaitMs);
  if (!lock.held) {
    out = F("{\"ok\":false,\"message\":\"忙不过来，稍后再试\"}");
    return out;
  }
  loadLocked();
  if (gState == nullptr) {
    out = F("{\"ok\":false,\"persistent\":false,\"count\":0,\"items\":[],"
            "\"message\":\"内存不足，工作流表没建起来\"}");
    return out;
  }
  out += F("{\"ok\":true,\"persistent\":");
  out += persistent() ? "true" : "false";
  out += F(",\"count\":");
  out += String(static_cast<unsigned>(count()));
  out += F(",\"now\":");
  out += String(nowEpoch());
  out += F(",\"max\":");
  out += String(static_cast<unsigned>(WF_MAX));
  out += F(",\"items\":[");
  bool first = true;
  for (size_t i = 0; i < WF_MAX; ++i) {
    const wf_item_t& it = gState->items[i];
    if (!it.used) continue;
    if (!first) out += ',';
    first = false;
    out += F("{\"name\":");
    jsonQuote(out, it.name, strlen(it.name));
    out += F(",\"title\":");
    jsonQuote(out, it.title, strlen(it.title));
    out += F(",\"trigger\":\"");
    out += wf_trigger_name(static_cast<wf_trigger_t>(it.trigger));
    out += F("\",\"enabled\":");
    out += it.enabled ? "true" : "false";
    out += F(",\"every\":");
    out += String(static_cast<unsigned>(it.every_min));
    out += F(",\"at\":");
    out += String(static_cast<unsigned>(it.at_min));
    out += F(",\"promptBytes\":");
    out += String(static_cast<unsigned>(it.prompt_bytes));
    out += F(",\"next\":");
    out += String(static_cast<unsigned long>(it.next_run));
    out += F(",\"nextText\":");
    jsonQuote(out, it.next_run == 0 ? "不会自动跑" : stampText(it.next_run).c_str(),
              it.next_run == 0 ? strlen("不会自动跑") : stampText(it.next_run).length());
    out += F(",\"last\":");
    out += String(static_cast<unsigned long>(it.last_run));
    out += F(",\"fails\":");
    out += String(static_cast<unsigned>(it.fails));
    out += F(",\"runs\":[");
    for (size_t k = 0; k < it.run_count && k < WF_RUNS_MAX; ++k) {
      const wf_run_t& r = it.runs[k];
      if (k > 0) out += ',';
      out += F("{\"at\":");
      out += String(static_cast<unsigned long>(r.at));
      out += F(",\"ok\":");
      out += r.ok ? "true" : "false";
      out += F(",\"bytes\":");
      out += String(static_cast<unsigned>(r.bytes));
      out += F(",\"why\":");
      jsonQuote(out, r.why, strlen(r.why));
      out += '}';
    }
    out += F("],\"page\":");
    jsonQuote(out, (String("wf-") + it.name).c_str(), 3 + strlen(it.name));
    out += '}';
  }
  out += F("]}");
  return out;
}

bool create(const String& name, const String& title, uint8_t trigger, uint16_t everyMin,
            uint16_t atMin, const String& prompt, char* why, size_t whyCap) {
  if (!wf_name_ok(name.c_str(), name.length())) {
    setWhy(why, whyCap, "名字只能是小写字母、数字和 - _，1..16 个字符");
    return false;
  }
  if (prompt.length() == 0) {
    setWhy(why, whyCap, "提示词不能为空：一个没有指令的定时任务只会浪费 token");
    return false;
  }
  if (prompt.length() > WF_PROMPT_MAX) {
    setWhy(why, whyCap, "提示词太长了（最多 2 KB）");
    return false;
  }
  Lock lock(kLockWaitMs);
  if (!lock.held) {
    setWhy(why, whyCap, "忙不过来，稍后再试");
    return false;
  }
  if (!loadLocked()) {
    setWhy(why, whyCap, "索引读不出来");
    return false;
  }
  if (wf_find(gState, name.c_str()) != nullptr) {
    setWhy(why, whyCap, "已经有同名的工作流了；要改就先删掉再建");
    return false;
  }
  char key[STORAGE_NAME_MAX];
  promptName(name.c_str(), key, sizeof(key));
  if (StorageService::instance().put(key, prompt.c_str(), prompt.length()) != STORAGE_OK) {
    setWhy(why, whyCap, "提示词写不进 flash");
    return false;
  }
  const wf_status_t st = wf_create(gState, name.c_str(), title.c_str(),
                                   static_cast<wf_trigger_t>(trigger), everyMin, atMin, nowEpoch(),
                                   kTz);
  if (st != WF_OK) {
    StorageService::instance().erase(key);
    setWhy(why, whyCap, wf_status_text(st));
    return false;
  }
  // The index carries the prompt's size, not the prompt: it is what tells the
  // list page how big a workflow actually is without reading the body.
  if (wf_item_t* created = wf_find(gState, name.c_str())) {
    created->prompt_bytes =
        prompt.length() > WF_PROMPT_MAX ? WF_PROMPT_MAX : static_cast<uint16_t>(prompt.length());
  }
  if (!saveLocked()) {
    wf_remove(gState, name.c_str());
    StorageService::instance().erase(key);
    setWhy(why, whyCap, "索引存不下来（flash 满了？）");
    return false;
  }
  logLine("created %s (%s)", name.c_str(), wf_trigger_name(static_cast<wf_trigger_t>(trigger)));
  return true;
}

bool setEnabled(const String& name, bool on, char* why, size_t whyCap) {
  Lock lock(kLockWaitMs);
  if (!lock.held || !loadLocked()) {
    setWhy(why, whyCap, "忙不过来，稍后再试");
    return false;
  }
  wf_item_t* it = wf_find(gState, name.c_str());
  if (it == nullptr) {
    setWhy(why, whyCap, "没有这个工作流");
    return false;
  }
  wf_set_enabled(it, on, nowEpoch(), kTz);
  if (!saveLocked()) {
    setWhy(why, whyCap, "索引存不下来（flash 满了？）");
    return false;
  }
  logLine("%s %s", name.c_str(), on ? "enabled" : "disabled");
  return true;
}

bool remove(const String& name, char* why, size_t whyCap) {
  Lock lock(kLockWaitMs);
  if (!lock.held || !loadLocked()) {
    setWhy(why, whyCap, "忙不过来，稍后再试");
    return false;
  }
  const wf_status_t st = wf_remove(gState, name.c_str());
  if (st != WF_OK) {
    setWhy(why, whyCap, wf_status_text(st));
    return false;
  }
  char key[STORAGE_NAME_MAX];
  promptName(name.c_str(), key, sizeof(key));
  StorageService::instance().erase(key);
  saveLocked();
  logLine("removed %s", name.c_str());
  return true;
}

bool runNow(const String& name, char* why, size_t whyCap) {
  Lock lock(kLockWaitMs);
  if (!lock.held || !loadLocked()) {
    setWhy(why, whyCap, "忙不过来，稍后再试");
    return false;
  }
  wf_item_t* it = wf_find(gState, name.c_str());
  if (it == nullptr) {
    setWhy(why, whyCap, "没有这个工作流");
    return false;
  }
  if (gBusy) {
    setWhy(why, whyCap, "已经有一轮在跑了");
    return false;
  }
  // 只把 next_run 挪到现在，真正的执行仍然走 tick()：一个执行路径意味着"手动跑一次"
  // 和"到点了自动跑"不可能长得不一样。
  it->next_run = nowEpoch();
  saveLocked();
  return true;
}

bool running() { return gBusy; }

String pageName(const String& name) { return String("wf-") + name; }

void tick() {
  // loop() calls this every 10 ms; scanning the table that often would take a
  // mutex and a clock read 100 times a second to learn nothing. Once a second is
  // the finest schedule anyone asked for, and "run now" waits at most that long.
  static uint32_t lastCheck = 0;
  const uint32_t nowMs = millis();
  if (lastCheck != 0 && nowMs - lastCheck < 1000) return;
  lastCheck = nowMs;

  if (!gReady || gBusy) return;
  if (AgentLoop::running()) return;

  char name[WF_NAME_MAX + 1];
  memset(name, 0, sizeof(name));
  {
    Lock lock(kLockWaitMs);
    if (!lock.held || !loadLocked()) return;
    uint8_t due[WF_MAX];
    const size_t n = wf_due(gState, nowEpoch(), due, WF_MAX);
    if (n == 0) return;
    const wf_item_t& it = gState->items[due[0]];
    strncpy(name, it.name, sizeof(name) - 1);
  }
  if (name[0] == '\0') return;

  gBusy = true;
  if (!spawn(name)) {
    gBusy = false;
    finishRun(name, nowEpoch(), false, 0, "任务创建失败（内存不足？）");
  }
}

}  // namespace WorkflowStore
