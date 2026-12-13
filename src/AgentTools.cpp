#include "AgentTools.h"

#include "PsramString.h"

#include <WiFi.h>
#include <WiFiClientSecure.h>

#include "AiClient.h"
#include "AiProvider.h"
#include "CaptureLog.h"
#include "Cloud.h"
#include "Config.h"
#include "NetManager.h"
#include "PageStore.h"
#include "PortalPages.h"
#include "PsramJson.h"
#include "harness_core.h"
#include "provider_core.h"
#include "context_core.h"
#include "ui_core.h"
#include "SkillService.h"
#include "WorkspaceStore.h"
#include "UserService.h"
#include "KnowledgeStore.h"
#include "WorkflowStore.h"

namespace AgentTools {
namespace {

CaptureLog* gLog = nullptr;
NetManager* gNet = nullptr;
// The all-ones mask means "no policy installed", which is what the tools' own unit tests
// and any caller that has not thought about accounts should get: refusing every
// tool whenever nobody set a mask would break them silently.
harness_mask_t gAllowMask = ~static_cast<harness_mask_t>(0u);

// One entry per callable tool. The schema text is spliced into the catalog
// verbatim, so the model sees exactly what the dispatcher enforces.
struct ToolSpec {
  const char* name;
  const char* summary;
  const char* schema;
};

// The catalog is spliced into every request body, and a body the board cannot
// finish writing takes the whole portal down with it (the socket dies at 5 KB
// when the internal heap runs out mid-write). Compact mode keeps the shape the
// model needs - tool name, one line of why, parameter names and types - and
// drops the per-parameter prose plus most of the summary.
size_t appendWithoutDescriptions(String& out, const char* json, size_t len) {
  // Drops every `"description":"..."` pair and the comma *before* it. The comma
  // after it is kept, so both `{...,"description":"x","b":2}` and the last-member
  // case `{...,"description":"x"}` come out as valid JSON. The first version kept
  // the leading comma and dropped the trailing one, which turned the last member
  // into `{...,}` - the provider answered 400 "Request body is not valid JSON"
  // on the very first paced run.
  size_t i = 0;
  while (i < len) {
    const char* hit = strstr(json + i, "\"description\":");
    if (hit == nullptr) {
      out.concat(json + i, len - i);
      break;
    }
    size_t end = static_cast<size_t>(hit - json);
    size_t cut = end;
    while (cut > i && json[cut - 1] == ' ') --cut;
    if (cut > i && json[cut - 1] == ',') --cut;  // the separator in front
    out.concat(json + i, cut - i);
    const char* p = hit + 14;  // past the quoted key and its colon
    while (*p == ' ') ++p;
    if (*p != '"') {  // not a string value: keep walking from here
      i = static_cast<size_t>(p - json);
      continue;
    }
    ++p;
    while (*p != '\0' && *p != '"') {
      if (*p == '\\' && *(p + 1) != '\0') ++p;
      ++p;
    }
    if (*p == '"') ++p;
    i = static_cast<size_t>(p - json);
  }
  return out.length();
}

template <typename Sink>
void appendSummaryT(Sink& out, const char* summary) {
  const size_t full = strlen(summary);
  size_t len = full;
  const size_t cap = AI_AGENT_CATALOG_COMPACT >= 3 ? 32 : 60;
  if (len > cap) {
    len = cap;
    while (len > 0 && summary[len - 1] == ' ') --len;
    // Never cut inside an escape: a summary that ends on a backslash would make
    // the rest of the string literal swallow the following JSON.
    while (len > 0 && summary[len - 1] == '\\') --len;
  }
  out.append(summary, len);
}

const ToolSpec kTools[] = {
    {"device_status", "Read heap, uptime, uplink and capture counters from the board",
     R"({"type":"object","properties":{},"additionalProperties":false})"},
    {"capture_recent", "List the newest captured DNS/TLS/HTTP events with their host and port",
     R"({"type":"object","properties":{"limit":{"type":"integer","description":"1-8, default 5"}},"additionalProperties":false})"},
    {"agent_note", "Leave a one-line note in the board's own event log (it shows up in /monitor and the capture feed)",
     R"({"type":"object","properties":{"text":{"type":"string","description":"ASCII, max 120 chars"}},"required":["text"],"additionalProperties":false})"},
    // The page store is PSRAM now, so a page may be a real document: 48 KB of
    // markup, kept until the board reboots.
    {"page_write", "Create or edit a page: it is served at /p/<name> and mirrored to the relay host so it survives a reboot. Writing an existing name replaces it, so call page_read first when editing. Self-contained only (no external assets); every link must use http://www.iflytek.com/<path>, never http://192.168.4.1",
     R"({"type":"object","properties":{"name":{"type":"string","description":"[a-z0-9._-], max 23 chars"},"html":{"type":"string","description":"full document, max 48 KB; links must be absolute http://www.iflytek.com/<path>"}},"required":["name","html"],"additionalProperties":false})"},
    {"page_list", "List the pages currently published by the agent",
     R"({"type":"object","properties":{},"additionalProperties":false})"},
    {"page_read", "Read the current HTML of a page (PSRAM first, then the relay host) so it can be edited instead of rewritten blind",
     R"({"type":"object","properties":{"name":{"type":"string"}},"required":["name"],"additionalProperties":false})"},
    {"page_remove", "Delete a published page",
     R"({"type":"object","properties":{"name":{"type":"string"}},"required":["name"],"additionalProperties":false})"},
    // The relay host keeps pages across reboots; these two tools move them.
    {"page_upload", "Push a page that lives on the board (PSRAM, /p/<name>) to the relay host so it survives a power cut",
     R"({"type":"object","properties":{"name":{"type":"string","description":"an existing /p/<name>"}},"required":["name"],"additionalProperties":false})"},
    {"page_download", "Pull a page from the relay host into PSRAM and serve it at /p/<name>",
     R"({"type":"object","properties":{"name":{"type":"string","description":"a page name from page_cloud_list"}},"required":["name"],"additionalProperties":false})"},
    {"page_cloud_list", "List the pages stored on the relay host (name, bytes)",
     R"({"type":"object","properties":{},"additionalProperties":false})"},    {"log_clear", "Clear the capture log on the board (requires confirm=true)",
     R"({"type":"object","properties":{"confirm":{"type":"boolean"}},"required":["confirm"],"additionalProperties":false})"},
    {"web_search",
     "Search the live web through DeepSeek's search API and get titles, URLs and summaries. "
     "Use it when you need to find pages (then fetch_url one of them for the full text); "
     "fetch_url alone only works when you already know the URL.",
     R"({"type":"object","properties":{"query":{"type":"string","description":"search words, max 128 chars; site:/quotes work too"},"count":{"type":"integer","description":"1-8, default 5"}},"required":["query"],"additionalProperties":false})"},
    {"fetch_url",
     "Fetch one absolute http(s) URL over the board's uplink and return the page text "
     "(tags stripped). Use it to read a site the user points at.",
     R"({"type":"object","properties":{"url":{"type":"string","description":"absolute http:// or https:// URL"},"max_chars":{"type":"integer","description":"100-24000, default 6000"}},"required":["url"],"additionalProperties":false})"},
    {"skill_load",
     "Load one skill by its id.",
     R"({"type":"object","properties":{"id":{"type":"string"}},"required":["id"]})"},
    // The document travels as a nested object, not as an escaped string: the
    // validator walks the same bytes the client will receive, so there is no
    // unescape step that could change what was validated.
    {"ui_render",
     "List OpenUI Lang positional signatures. Call with {}. Write the program in the final answer.",
     R"({"type":"object","properties":{},"additionalProperties":false})"},
    // Phase 5.3: the workspace. A page published with page_write is one flat
    // document; an app is a folder of files that can be edited one at a time and
    // served from /a/<project>/<path>. The agent needs both: a scratch page for a
    // quick answer, a project when the user will come back to it.
    {"workspace_list", "List the app projects in the workspace with their files, versions and publish state",
     R"({"type":"object","properties":{},"additionalProperties":false})"},
    {"workspace_create", "Create an empty app project (a folder of files served at /a/<name>/)",
     R"({"type":"object","properties":{"name":{"type":"string","description":"[a-z0-9-], max 20 chars, also the URL segment"},"title":{"type":"string","description":"display name shown on the page"}},"required":["name"],"additionalProperties":false})"},
    {"file_list", "List the files of one project with their size and content type",
     R"({"type":"object","properties":{"project":{"type":"string"}},"required":["project"],"additionalProperties":false})"},
    {"file_read", "Read one file of a project so it can be edited instead of rewritten blind",
     R"({"type":"object","properties":{"project":{"type":"string"},"path":{"type":"string","description":"e.g. index.html or css/app.css"}},"required":["project","path"],"additionalProperties":false})"},
    {"file_write", "Create or overwrite one file of a project (max 32 KB of text)",
     R"({"type":"object","properties":{"project":{"type":"string"},"path":{"type":"string"},"text":{"type":"string","description":"the whole file contents"}},"required":["project","path","text"],"additionalProperties":false})"},
    {"file_patch", "Replace one exact piece of text inside a project file. The match must appear exactly once, or nothing changes",
     R"({"type":"object","properties":{"project":{"type":"string"},"path":{"type":"string"},"find":{"type":"string","description":"exact text to replace, including indentation"},"replace":{"type":"string","description":"new text"}},"required":["project","path","find","replace"],"additionalProperties":false})"},
    {"workspace_remove", "Delete a whole app project and every file in it. Ask the user first: it cannot be undone",
     R"({"type":"object","properties":{"project":{"type":"string"}},"required":["project"],"additionalProperties":false})"},
    {"app_publish", "Snapshot a project and put that version live at /a/<project>/ so the user can open it",
     R"({"type":"object","properties":{"project":{"type":"string"},"label":{"type":"string","description":"what changed in this version, max 32 chars"},"version":{"type":"string","description":"publish an existing version instead of snapshotting again - this is rollback"}},"required":["project"],"additionalProperties":false})"},
  {"kb_add",
   "Add a document to the knowledge base so later questions can cite it. Pass the whole text in `text`; the board splits and indexes it. Returns the document id.",
   R"({"type":"object","properties":{"title":{"type":"string"},"text":{"type":"string"},"id":{"type":"string"},"type":{"type":"string","description":"text|md|json|pdf|docx|html"}},"required":["title","text"],"additionalProperties":false})"},
  {"kb_search",
   "Search the knowledge base (BM25 over Chinese bigrams and English words). Each hit carries the document id, title, chunk number and a snippet from the original text, so you can quote the source instead of paraphrasing. Answer with the doc id you used.",
   R"({"type":"object","properties":{"query":{"type":"string"}},"required":["query"],"additionalProperties":false})"},
  {"kb_list",
   "List the documents in the knowledge base with their sizes and chunk counts.",
   R"({"type":"object","properties":{},"additionalProperties":false})"},
  {"kb_remove",
   "Delete a document and every chunk of it from the knowledge base. Ask the user first.",
   R"({"type":"object","properties":{"id":{"type":"string"}},"required":["id"],"additionalProperties":false})"},
     {"workflow_list",
      "List the workflows the board will run on its own, with their next run time and their last results.",
      R"({"type":"object","properties":{},"additionalProperties":false})"},
     {"workflow_create",
      "Schedule a prompt to run unattended and publish its answer as a page. trigger is manual, every (with every = minutes) or daily (with at = minutes after local midnight). Tell the user the page it writes.",
      R"({"type":"object","properties":{"name":{"type":"string"},"title":{"type":"string"},"prompt":{"type":"string"},"trigger":{"type":"string"},"every":{"type":"integer"},"at":{"type":"integer"}},"required":["name","prompt"],"additionalProperties":false})"},
    // GOAL.md 的「应用工具」那一节列过这五个名字，但表里从来没有它们：模型看不
    // 到就等于不存在。前两个只读，普通账号也有；后三个动存储或让站点下线，只有
    // 管理员能调（见 protocol/harness_core.c 的 admin_only_mask）。
    {"file_search",
     "Search the text of a project's files for a word and answer with file, line number and the line itself. Use it before editing a file you have not read: it is much cheaper than file_read on every file.",
     R"({"type":"object","properties":{"project":{"type":"string"},"query":{"type":"string","description":"case-insensitive substring, max 64 bytes"},"limit":{"type":"integer","description":"1-16 matches, default 8"}},"required":["project","query"],"additionalProperties":false})"},
    {"app_preview",
     "Show where a project is reachable right now: the published URL (or the draft URL when nothing is published yet), which side is actually being served, and the versions you can roll back to.",
     R"({"type":"object","properties":{"project":{"type":"string"}},"required":["project"],"additionalProperties":false})"},
    {"workspace_snapshot",
     "Freeze the project's current files as a version without putting it online. Returns the version id, which app_publish and workspace_rollback both take.",
     R"({"type":"object","properties":{"project":{"type":"string"},"label":{"type":"string","description":"what this version is, max 32 chars"}},"required":["project"],"additionalProperties":false})"},
    {"workspace_rollback",
     "Put an old version's files back into the project (the workspace only; the published page stays as it is until you call app_publish). Files that version did not have are removed. Ask the user first: unsaved edits are lost",
     R"({"type":"object","properties":{"project":{"type":"string"},"version":{"type":"string","description":"version id from app_preview"}},"required":["project","version"],"additionalProperties":false})"},
    {"app_unpublish",
     "Take the project offline: /a/<project>/ starts answering 404 until it is published again. The files and versions stay. Ask the user first if anyone may be looking at it",
     R"({"type":"object","properties":{"project":{"type":"string"}},"required":["project"],"additionalProperties":false})"},
};

bool nameIs(const char* name, size_t len, const char* expected) {
  return strlen(expected) == len && memcmp(name, expected, len) == 0;
}

// Pulls one string argument out of the raw JSON the model produced.
void argText(const char* args, size_t len, const char* quotedKey, PsramString& out) {
  if (!PsramJson::stringValue(args, len, quotedKey, out)) out.clear();
}

// The workspace tools declare `project`, but a model that has just created one
// with `{"name": "x"}` says `name` again when it deletes it. Measured on
// 2026-12-12: `workspace_remove({"name": "askchk"})` came back "没有这个项目", and
// the model spent an extra step guessing the key while the project sat there.
// Accepting the alias costs nothing and stops one object having two names inside
// the same conversation.
void argProject(const char* args, size_t len, PsramString& out) {
  argText(args, len, "\"project\"", out);
  if (out.empty()) argText(args, len, "\"name\"", out);
}

// Keep one canonical schema, but accept the keys used by older model turns.
void argSkillId(const char* args, size_t len, PsramString& out) {
  for (const char* field : {"\"id\"", "\"skill\"", "\"skill_id\"", "\"name\""}) {
    argText(args, len, field, out);
    if (!out.empty()) return;
  }
}

int argInt(const char* args, size_t len, const char* quotedKey, int fallback) {
  long number = 0;
  if (PsramJson::numberValue(args, len, quotedKey, number)) return static_cast<int>(number);
  PsramString text;
  argText(args, len, quotedKey, text);
  if (text.empty()) return fallback;
  return text.toInt();
}

bool argBool(const char* args, size_t len, const char* quotedKey) {
  // A JSON boolean is the shape the schema asks for, so it is tried first; the
  // string form stays because some models quote it anyway. Without the first
  // branch `{"confirm": true}` read as false and log_clear reported "pass
  // confirm=true to wipe the log" for a request that had done exactly that.
  bool flag = false;
  if (PsramJson::boolValue(args, len, quotedKey, flag)) return flag;
  PsramString text;
  argText(args, len, quotedKey, text);
  return text.startsWith("true") || text.startsWith("1");
}

void appendJsonNumber(PsramString& out, int value) {
  char buf[16];
  snprintf(buf, sizeof(buf), "%d", value);
  out.append(buf);
}

void appendJsonNumber(PsramString& out, size_t value) {
  char buf[24];
  snprintf(buf, sizeof(buf), "%u", static_cast<unsigned>(value));
  out.append(buf);
}

void toolStatus(PsramString& out) {
  out += F("{\"free_heap\":");
  appendJsonNumber(out, ESP.getFreeHeap());
  out += F(",\"min_heap\":");
  appendJsonNumber(out, ESP.getMinFreeHeap());
  out += F(",\"free_psram\":");
  appendJsonNumber(out, static_cast<size_t>(Psram::freeBytes()));
  out += F(",\"uptime_s\":");
  appendJsonNumber(out, static_cast<size_t>(millis() / 1000));
  out += F(",\"sta\":\"");
  out += gNet != nullptr ? gNet->staStateText() : String("n/a");
  out += F("\",\"rssi\":");
  appendJsonNumber(out, gNet != nullptr ? gNet->staRssi() : 0);
  out += F(",\"ap_clients\":");
  appendJsonNumber(out, WiFi.softAPgetStationNum());
  if (gLog != nullptr) {
    const CaptureStats stats = gLog->stats();
    out += F(",\"captures\":{\"dns\":");
    appendJsonNumber(out, stats.dns);
    out += F(",\"tls\":");
    appendJsonNumber(out, stats.tls);
    out += F(",\"http\":");
    appendJsonNumber(out, stats.http);
    out += F(",\"relay\":");
    appendJsonNumber(out, stats.relay);
    out += '}';
  }
  out += F(",\"pages\":");
  appendJsonNumber(out, PageStore::usedBytes());
  out += '}';
}

void toolCapture(const char* args, size_t argsLen, PsramString& out) {
  int limit = argInt(args, argsLen, "\"limit\"", 5);
  if (limit < 1) limit = 1;
  if (limit > 8) limit = 8;
  if (gLog == nullptr) {
    out += F("{\"error\":\"capture log unavailable\"}");
    return;
  }

  CaptureEvent events[8];
  const size_t count = gLog->snapshot(events, static_cast<size_t>(limit));
  static const char* kKind[] = {"DNS", "TLS", "HTTP", "DoT"};

  out += F("{\"count\":");
  appendJsonNumber(out, count);
  out += F(",\"events\":[");
  for (size_t i = 0; i < count; ++i) {
    if (i > 0) out += ',';
    const CaptureEvent& e = events[i];
    out += F("{\"kind\":\"");
    out += e.relayed ? "PASS" : kKind[e.kind & 3];
    out += F("\",\"host\":\"");
    PsramJson::escapeAppend(out, e.host, strlen(e.host));
    out += F("\",\"port\":");
    appendJsonNumber(out, e.port);
    out += F(",\"hits\":");
    appendJsonNumber(out, e.hits);
    out += F(",\"info\":\"");
    PsramJson::escapeAppend(out, e.info, strlen(e.info));
    out += F("\"}");
  }
  out += F("]}");
}

void toolAgentNote(const char* args, size_t argsLen, PsramString& out) {
  PsramString text;
  argText(args, argsLen, "\"text\"", text);
  if (text.empty()) {
    out += F("{\"error\":\"text is required\"}");
    return;
  }
  text.truncate(120);
  if (gLog == nullptr) {
    out += F("{\"error\":\"log not ready\"}");
    return;
  }
  // The board is headless: a note goes into the same ring the capture feed reads,
  // so it shows up on /monitor instead of on a panel that no longer exists.
  gLog->add(CAP_HTTP, String("agent"), String("local"), 0, String(text.c_str()), 0);
  out += F("{\"ok\":true,\"logged\":\"");
  PsramJson::escapeAppend(out, text.c_str(), text.length());
  out += F("\"}");
}

// Pages authored by the model tend to hardcode http://<hotspot ip>; rewrite
// those origins to the demo domain so every link on the board stays on
// SITE_HOST no matter who wrote the page. In place: the page can be 48 KB and
// we do not want a second copy of it.
void replaceInPlace(PsramString& text, const char* needle, const char* replacement) {
  const size_t needleLen = strlen(needle);
  const size_t replacementLen = strlen(replacement);
  size_t from = 0;
  while (from + needleLen <= text.length()) {
    const size_t at = text.indexOf(needle, from);
    if (at >= text.length()) return;
    const size_t tail = text.length() - at - needleLen;
    if (replacementLen <= needleLen) {
      memcpy(text.mutableData() + at, replacement, replacementLen);
      memmove(text.mutableData() + at + replacementLen, text.mutableData() + at + needleLen, tail);
      text.setLength(at + replacementLen + tail);
    } else {
      const size_t grow = replacementLen - needleLen;
      if (!text.reserve(text.length() + grow)) return;
      char* base = text.mutableData();
      memmove(base + at + replacementLen, base + at + needleLen, tail);
      memcpy(base + at, replacement, replacementLen);
      text.setLength(at + replacementLen + tail);
    }
    from = at + replacementLen;
  }
}

void foldSiteLinks(PsramString& html) {
  const String ip = WiFi.softAPIP().toString();
  if (ip.length() == 0) return;
  const String tlsFrom = "https://" + ip;
  const String bareFrom = "//" + ip;
  replaceInPlace(html, tlsFrom.c_str(), "https://" SITE_HOST);
  replaceInPlace(html, bareFrom.c_str(), "//" SITE_HOST);
}

void toolPageWrite(const char* args, size_t argsLen, PsramString& out) {
  PsramString name;
  argText(args, argsLen, "\"name\"", name);
  PsramString html;
  argText(args, argsLen, "\"html\"", html);
  if (html.empty()) {
    out += F("{\"error\":\"html is required\"}");
    return;
  }
  foldSiteLinks(html);

  String err;
  if (!PageStore::put(name.toString(), html.c_str(), html.length(), err)) {
    out += F("{\"error\":\"");
    PsramJson::escapeAppend(out, err.c_str(), err.length());
    out += F("\"}");
    return;
  }
  out += F("{\"ok\":true,\"url\":\"/p/");
  PsramJson::escapeAppend(out, name.c_str(), name.length());
  out += F("\",\"bytes\":");
  appendJsonNumber(out, html.length());

  // Mirror to the relay host so a page made here survives the next power cut.
  // Same name = same page, which is also how the agent edits an existing one.
  String cloudErr;
  if (Cloud::push(name.toString(), html.c_str(), html.length(), cloudErr)) {
    out += F(",\"cloud\":\"saved\",\"host\":\"" CLOUD_HOST "\"");
  } else {
    out += F(",\"cloud_error\":\"");
    PsramJson::escapeAppend(out, cloudErr.c_str(), cloudErr.length());
    out += F("\"");
  }
  out += '}';
}

void toolPageList(PsramString& out) {
  out += F("{\"pages\":");
  const String json = PageStore::listJson();
  out += json;
  out += F(",\"used_bytes\":");
  appendJsonNumber(out, PageStore::usedBytes());

  // Pages from earlier sessions live on the relay host only, so the agent has to
  // see them here or it will never offer to edit them.
  out += F(",\"cloud\":[");
  Cloud::Item items[CLOUD_LIST_MAX];
  size_t count = 0;
  String cloudErr;
  if (Cloud::list(items, CLOUD_LIST_MAX, count, cloudErr)) {
    bool first = true;
    size_t cloudOnly = 0;
    for (size_t i = 0; i < count; ++i) {
      String scratch;
      const bool here = PageStore::get(items[i].name, scratch);
      if (!here) ++cloudOnly;
      if (!first) out += ',';
      first = false;
      out += F("{\"name\":\"");
      PsramJson::escapeAppend(out, items[i].name.c_str(), items[i].name.length());
      out += F("\",\"bytes\":");
      appendJsonNumber(out, items[i].bytes);
      out += F(",\"in_psram\":");
      out += here ? F("true") : F("false");
      out += '}';
    }
    out += F("],\"cloud_only\":");
    appendJsonNumber(out, cloudOnly);
  } else {
    out += F("],\"cloud_error\":\"");
    PsramJson::escapeAppend(out, cloudErr.c_str(), cloudErr.length());
    out += '"';
  }

  out += F(",\"text\":\"");
  out += F("To change a page that already exists, page_read it first (it comes from psram or the relay host), then page_write the whole document back under the same name. ");
  const String text = PageStore::listText();
  PsramJson::escapeAppend(out, text.c_str(), text.length());
  out += F("\"}");
}

void toolPageRemove(const char* args, size_t argsLen, PsramString& out) {
  PsramString name;
  argText(args, argsLen, "\"name\"", name);
  if (name.empty()) {
    out += F("{\"error\":\"no such page\"}");
    return;
  }
  // A page made in an earlier session may only exist on the relay host, so a
  // miss in PSRAM is not the end of the story: ask the server to drop it too.
  const bool local = PageStore::remove(name.toString());
  String cloudErr;
  const bool remote = Cloud::drop(name.toString(), cloudErr);
  if (!local && !remote) {
    out += F("{\"error\":\"no such page (psram and the relay host both said no)\"}");
    return;
  }
  out += F("{\"ok\":true,\"removed\":\"");
  PsramJson::escapeAppend(out, name.c_str(), name.length());
  out += F("\",\"psram\":");
  out += local ? F("true") : F("false");
  out += F(",\"cloud\":");
  out += remote ? F("true") : F("false");
  if (!remote && !cloudErr.isEmpty()) {
    out += F(",\"cloud_error\":\"");
    PsramJson::escapeAppend(out, cloudErr.c_str(), cloudErr.length());
    out += '"';
  }
  out += '}';
}

// Text of the first `<openTag ...>text</...>` in the markup, bounded by `cap`.
// Used when a page turns out to be a JS shell: the <title> is at least real.
bool grabTagText(const PsramString& html, const char* openTag, PsramString& dst, size_t cap) {
  const char* base = html.c_str();
  const size_t n = html.length();
  const size_t openLen = strlen(openTag);
  for (size_t i = 0; i + openLen <= n; ++i) {
    if (memcmp(base + i, openTag, openLen) != 0) continue;
    size_t j = i + openLen;
    while (j < n && base[j] != '>') ++j;
    if (j >= n) return false;
    ++j;
    const size_t start = j;
    while (j < n && base[j] != '<') ++j;
    if (j <= start) return false;
    for (size_t q = start; q < j && dst.length() < cap; ++q) dst += base[q];
    return dst.length() > 0;
  }
  return false;
}

// Crude but cheap: drop <script>/<style> blocks, then all tags, then squeeze
// whitespace. Enough for reading headlines, not for parsing tables. `cap` is
// the caller's byte budget for the text, so a 1 MB page stops being walked as
// soon as the answer is long enough.
void stripHtml(const char* html, size_t len, PsramString& out, size_t cap) {
  const size_t n = len;
  size_t i = 0;
  bool pendingSpace = false;
  out.clear();

  auto flushSpace = [&out]() {
    const size_t last = out.length();
    if (last == 0) return;
    const char previous = out[last - 1];
    if (previous == ' ' || previous == '\n') return;
    out += ' ';
  };

  while (i < n && out.length() < cap) {
    if (html[i] == '<') {
      const char* close = static_cast<const char*>(memchr(html + i, '>', n - i));
      if (close == nullptr) break;
      const size_t end = static_cast<size_t>(close - html);
      // Tag name, lowercased into a small local buffer (they are short).
      char tag[12] = {0};
      size_t t = 0;
      size_t k = i + 1;
      while (k < end && t + 1 < sizeof(tag)) {
        const char c = html[k];
        // Any of these ends the name: attributes, self-closing slash, or a
        // newline inside the tag (`<style\n>` showed up on a real page and made
        // the whole CSS block leak into the text).
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '>' || c == '/') break;
        tag[t++] = static_cast<char>(tolower(static_cast<unsigned char>(c)));
        ++k;
      }
      const bool isStyle = strncmp(tag, "style", 5) == 0;
      const bool isScript = strncmp(tag, "script", 6) == 0;
      if (isStyle || isScript) {
        char needle[16];
        snprintf(needle, sizeof(needle), "</%s", isStyle ? "style" : "script");
        const size_t needleLen = strlen(needle);
        size_t stop = n;
        for (size_t s = end; s + needleLen <= n; ++s) {
          if (memcmp(html + s, needle, needleLen) == 0) {
            stop = s;
            break;
          }
        }
        size_t after = stop >= n ? n : stop + needleLen;
        const char* gt = after < n ? static_cast<const char*>(memchr(html + after, '>', n - after)) : nullptr;
        i = gt == nullptr ? n : static_cast<size_t>(gt - html) + 1;
        flushSpace();
        continue;
      }
      if (strncmp(tag, "br", 2) == 0 || strncmp(tag, "p", 1) == 0) {
        out += '\n';
      }
      i = end + 1;
      continue;
    }
    const char c = html[i++];
    if (c == ' ' || c == '\t' || c == '\r') {
      pendingSpace = true;
      continue;
    }
    if (c == '\n') {
      out += '\n';
      pendingSpace = false;
      continue;
    }
    if (pendingSpace) {
      flushSpace();
      pendingSpace = false;
    }
    out += c;
  }
  out.truncate(cap);
}

// One CRLF/LF terminated line from the upstream socket. False on timeout.
bool readHeadLine(WiFiClient& client, String& line, uint32_t deadline) {
  line = "";
  while (static_cast<int32_t>(millis() - deadline) < 0) {
    if (!client.available()) {
      if (!client.connected()) return line.length() > 0;
      delay(2);
      continue;
    }
    const int c = client.read();
    if (c < 0) break;
    if (c == '\n') {
      if (line.endsWith("\r")) line.remove(line.length() - 1);
      return true;
    }
    if (line.length() < 400) line += static_cast<char>(c);
  }
  return line.length() > 0;
}

// Copies `count` payload bytes, then the caller eats the trailing CRLF.
bool readHeadBytes(WiFiClient& client, size_t count, PsramString& body, size_t cap,
                   uint32_t deadline) {
  size_t got = 0;
  while (got < count && body.length() < cap) {
    if (!client.available()) {
      if (!client.connected()) return false;
      if (static_cast<int32_t>(millis() - deadline) >= 0) return false;
      delay(2);
      continue;
    }
    char buf[512];
    const size_t want = min(min(sizeof(buf), count - got), cap - body.length());
    const int n = client.read(reinterpret_cast<uint8_t*>(buf), want);
    if (n <= 0) continue;
    if (!body.append(buf, static_cast<size_t>(n))) return false;
    got += static_cast<size_t>(n);
  }
  return true;
}

// Reads the status line + headers, then the body, into `body`. `cap` bounds the
// body so a huge page cannot swallow the PSRAM budget in one call. Chunked
// framing is decoded here: leaving the hex size lines in the text made every
// modern page (example.com included) start with garbage like "241".
void readHttpResponse(WiFiClient& client, int& status, PsramString& body, uint32_t budgetMs,
                      size_t cap) {
  const uint32_t deadline = millis() + budgetMs;
  bool chunked = false;
  String line;
  while (readHeadLine(client, line, deadline)) {
    if (line.length() == 0) break;  // end of headers
    String lower = line;
    lower.toLowerCase();
    if (status == 0 && lower.startsWith("http/")) {
      const int sp = line.indexOf(' ');
      if (sp > 0) status = line.substring(sp + 1, sp + 4).toInt();
    } else if (lower.startsWith("transfer-encoding:") && lower.indexOf("chunked") >= 0) {
      chunked = true;
    }
  }

  if (!chunked) {
    while (body.length() < cap && static_cast<int32_t>(millis() - deadline) < 0) {
      if (!client.available()) {
        if (!client.connected()) break;
        delay(2);
        continue;
      }
      char buf[512];
      const size_t want = min(sizeof(buf), cap - body.length());
      const int n = client.read(reinterpret_cast<uint8_t*>(buf), want);
      if (n <= 0) continue;
      if (!body.append(buf, static_cast<size_t>(n))) break;
    }
    return;
  }

  while (body.length() < cap && static_cast<int32_t>(millis() - deadline) < 0) {
    if (!readHeadLine(client, line, deadline)) break;
    line.trim();
    const int semi = line.indexOf(';');
    if (semi >= 0) line = line.substring(0, semi);
    if (line.length() == 0) continue;
    const long size = strtol(line.c_str(), nullptr, 16);
    if (size <= 0) break;  // last chunk
    if (!readHeadBytes(client, static_cast<size_t>(size), body, cap, deadline)) break;
    String crlf;
    readHeadLine(client, crlf, deadline);
  }
}

// DeepSeek's own search endpoint. We hand it the query and read back a JSON
// array of results, so there is no SERP to scrape and no HTML to strip - the
// board just repacks the interesting fields for the model.
void toolSearch(const char* args, size_t argsLen, PsramString& out) {
  PsramString query;
  argText(args, argsLen, "\"query\"", query);
  if (query.length() == 0) {
    out += F("{\"error\":\"query is required\"}");
    return;
  }
  if (query.length() > 128) query.truncate(128);
  int count = argInt(args, argsLen, "\"count\"", SEARCH_COUNT_DEFAULT);
  if (count < 1) count = 1;
  if (count > SEARCH_COUNT_MAX) count = SEARCH_COUNT_MAX;

  const AiProvider::Info& official = AiProvider::find("deepseek");
  const String key = AiProvider::key(official);
  if (key.length() < 16) {
    out += F("{\"error\":\"no DeepSeek key on the board, cannot search\"}");
    return;
  }
  if (WiFi.status() != WL_CONNECTED) {
    out += F("{\"error\":\"the board has no uplink right now\"}");
    return;
  }

  PsramString payload;
  payload.reserve(query.length() * 6 + 80);
  payload += F("{\"query\":\"");
  PsramJson::escapeAppend(payload, query.c_str(), query.length());
  payload += F("\",\"count\":");
  appendJsonNumber(payload, static_cast<size_t>(count));
  payload += F(",\"need_content\":false}");

  const uint32_t started = millis();
  WiFiClientSecure client;
  client.setInsecure();
  client.setTimeout((SEARCH_TIMEOUT_MS + 999) / 1000);  // seconds, not ms
  client.setHandshakeTimeout(15);
  if (!client.connect(SEARCH_HOST, SEARCH_PORT)) {
    out += F("{\"error\":\"connect to api.deepseek.com failed\"}");
    return;
  }
  client.printf("POST %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: ESP32-TRACE/1.0\r\n"
                "Authorization: Bearer %s\r\nContent-Type: application/json\r\n"
                "Accept: application/json\r\nContent-Length: %u\r\n"
                "Connection: close\r\n\r\n",
                SEARCH_PATH, SEARCH_HOST, key.c_str(),
                static_cast<unsigned>(payload.length()));
  client.write(reinterpret_cast<const uint8_t*>(payload.c_str()), payload.length());
  client.flush();

  int status = 0;
  PsramString body;
  body.reserve(SEARCH_BODY_MAX / 4);
  readHttpResponse(client, status, body, SEARCH_TIMEOUT_MS, SEARCH_BODY_MAX);
  client.stop();

  if (status != 200) {
    out += F("{\"error\":\"search returned HTTP ");
    appendJsonNumber(out, static_cast<size_t>(status));
    out += F("\",\"body\":\"");
    PsramJson::escapeAppend(out, body.c_str(), body.length() < 300 ? body.length() : 300);
    out += F("\"}");
    return;
  }

  PsramJson::Span span{};
  if (!PsramJson::containerSpan(body.c_str(), body.length(), "\"results\"", span)) {
    out += F("{\"error\":\"no results array in the response\"}");
    return;
  }
  PsramJson::Span items[SEARCH_COUNT_MAX];
  const size_t found = PsramJson::objectSpans(body.c_str() + span.start, span.length, items,
                                              SEARCH_COUNT_MAX);

  out += F("{\"query\":\"");
  PsramJson::escapeAppend(out, query.c_str(), query.length());
  out += F("\",\"count\":");
  appendJsonNumber(out, found);
  out += F(",\"elapsed_ms\":");
  appendJsonNumber(out, static_cast<size_t>(millis() - started));
  out += F(",\"results\":[");
  for (size_t i = 0; i < found; ++i) {
    const char* item = body.c_str() + span.start + items[i].start;
    const size_t itemLen = items[i].length;
    if (i > 0) out += ',';
    out += F("{\"title\":\"");
    PsramString field;
    PsramJson::stringValue(item, itemLen, "\"title\"", field);
    PsramJson::escapeAppend(out, field.c_str(), field.length());
    out += F("\",\"url\":\"");
    field.clear();
    PsramJson::stringValue(item, itemLen, "\"url\"", field);
    PsramJson::escapeAppend(out, field.c_str(), field.length());
    // The long summary is the useful field for a model; the snippet is only a
    // teaser. Fall back to the snippet when the summary is missing.
    field.clear();
    PsramJson::stringValue(item, itemLen, "\"summary\"", field);
    if (field.length() == 0) PsramJson::stringValue(item, itemLen, "\"snippet\"", field);
    if (field.length() > 700) field.truncate(700);
    out += F("\",\"summary\":\"");
    PsramJson::escapeAppend(out, field.c_str(), field.length());
    out += F("\",\"site\":\"");
    field.clear();
    PsramJson::stringValue(item, itemLen, "\"site_name\"", field);
    PsramJson::escapeAppend(out, field.c_str(), field.length());
    out += F("\",\"date\":\"");
    field.clear();
    PsramJson::stringValue(item, itemLen, "\"date\"", field);
    PsramJson::escapeAppend(out, field.c_str(), field.length());
    out += F("\"}");
  }
  out += F("]}");
  Serial.printf("[agent] web_search \"%s\" -> %u results in %u ms\n", query.c_str(),
                static_cast<unsigned>(found), static_cast<unsigned>(millis() - started));
}

// POST /v1/tools/fetch {"url":…} -> {"title","content"}, where content is the
// page already rendered to Markdown by DeepSeek's own reader. Two things make
// this worth the round trip: the response is正文 rather than the tags our
// stripHtml() has to guess at, and a JS-rendered page still comes back readable
// (www.iflytek.com strips down to 126 B locally). Returns false with `why` on
// any refusal so the caller can fetch the page itself instead - a missing key or
// a 404 from the service must not become "the agent cannot read the web".
bool fetchViaApi(const String& url, size_t maxChars, PsramString& text, String& why) {
  const AiProvider::Info& official = AiProvider::find("deepseek");
  const String key = AiProvider::key(official);
  if (key.length() < 16) {
    why = F("no key");
    return false;
  }
  if (WiFi.status() != WL_CONNECTED) {
    why = F("no uplink");
    return false;
  }

  PsramString payload;
  if (!payload.reserve(url.length() * 2 + 32)) {
    why = F("no memory");
    return false;
  }
  payload += F("{\"url\":\"");
  PsramJson::escapeAppend(payload, url.c_str(), url.length());
  payload += F("\"}");

  WiFiClientSecure client;
  client.setInsecure();
  client.setTimeout((FETCH_API_TIMEOUT_MS + 999) / 1000);  // seconds, not ms
  client.setHandshakeTimeout(15);
  const uint32_t dialStart = millis();
  if (!client.connect(SEARCH_HOST, SEARCH_PORT)) {
    why = F("connect failed");
    Serial.printf("[agent] fetch api dial %s failed after %u ms\n", SEARCH_HOST,
                  static_cast<unsigned>(millis() - dialStart));
    return false;
  }
  client.printf("POST %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: ESP32-TRACE/1.0\r\n"
                "Authorization: Bearer %s\r\nContent-Type: application/json\r\n"
                "Accept: application/json\r\nContent-Length: %u\r\n"
                "Connection: close\r\n\r\n",
                FETCH_API_PATH, SEARCH_HOST, key.c_str(),
                static_cast<unsigned>(payload.length()));
  client.write(reinterpret_cast<const uint8_t*>(payload.c_str()), payload.length());
  client.flush();

  int status = 0;
  PsramString body;
  body.reserve(FETCH_API_BODY_MAX / 4);
  readHttpResponse(client, status, body, FETCH_API_TIMEOUT_MS, FETCH_API_BODY_MAX);
  client.stop();
  Serial.printf("[agent] fetch api answered %d in %u B at %u ms\n", status,
                static_cast<unsigned>(body.length()),
                static_cast<unsigned>(millis() - dialStart));

  if (status != 200) {
    // 402 is a balance problem and 404 means the service found no正文; both are
    // worth telling the operator apart from "the network is down" in the log.
    why = String(F("http ")) + status;
    Serial.printf("[agent] fetch api %s -> %d (%u B body)\n", url.c_str(), status,
                  static_cast<unsigned>(body.length()));
    return false;
  }

  PsramString content;
  bool parsed = PsramJson::stringValue(body.c_str(), body.length(), "\"content\"", content);
  if (!parsed && body.length() >= 8) {
    // The page was larger than the response cap, so the JSON ends inside the
    // content string and no field can be closed. Closing it ourselves turns
    // "a 1.4 MB RFC gives you nothing" into "you get the first 192 KB", which is
    // all fetch_url was ever going to hand the model (max_chars caps it anyway).
    // A trailing lone backslash would escape the quote we add, so drop it first.
    size_t trail = 0;
    while (trail < body.length() && body[body.length() - 1 - trail] == '\\') ++trail;
    if ((trail % 2) == 1) body.truncate(body.length() - 1);
    if (body.append("\"}", 2)) {
      parsed = PsramJson::stringValue(body.c_str(), body.length(), "\"content\"", content);
      if (parsed) {
        Serial.printf("[agent] fetch api response was cut at the %u B cap, kept the prefix\n",
                      static_cast<unsigned>(FETCH_API_BODY_MAX));
      }
    }
  }
  if (!parsed || content.length() < 16) {
    why = F("no content");
    Serial.printf("[agent] fetch api %s -> unreadable body (%u B)\n", url.c_str(),
                  static_cast<unsigned>(body.length()));
    return false;
  }

  PsramString title;
  PsramJson::stringValue(body.c_str(), body.length(), "\"title\"", title);
  text.clear();
  if (title.length() > 0) {
    text += title;
    text += F("\n\n");
  }
  if (content.length() > maxChars) {
    // Markdown has no tags to strip, so the honest cut is a prefix plus a marker
    // saying how much was left out - the model can then fetch again for the
    // part it actually needs.
    const size_t kept = context_utf8_prefix(content.c_str(), maxChars);
    text.append(content.c_str(), kept);
    char mark[CONTEXT_MARKER_ROOM];
    const size_t markLen = context_marker(content.length() - kept, mark, sizeof(mark));
    text.append(mark, markLen);
  } else {
    text.append(content.c_str(), content.length());
  }
  Serial.printf("[agent] fetch api %s -> %u B markdown (body %u B)\n", url.c_str(),
                static_cast<unsigned>(text.length()), static_cast<unsigned>(body.length()));
  return true;
}

// One GET, one host, one page. Anything that smells like the board itself is
// refused so a page cannot make the agent talk to its own portal in a loop.
void toolFetch(const char* args, size_t argsLen, PsramString& out) {
  PsramString url;
  argText(args, argsLen, "\"url\"", url);
  // Trim surrounding whitespace the model likes to add.
  size_t begin = 0;
  while (begin < url.length() && isspace(static_cast<unsigned char>(url[begin]))) ++begin;
  if (begin > 0) {
    const size_t keep = url.length() - begin;
    memmove(url.mutableData(), url.mutableData() + begin, keep);
    url.truncate(keep);
  }
  while (url.length() > 0 && isspace(static_cast<unsigned char>(url[url.length() - 1]))) {
    url.truncate(url.length() - 1);
  }

  int maxChars = argInt(args, argsLen, "\"max_chars\"", 6000);
  if (maxChars < 100) maxChars = 100;
  if (maxChars > AI_AGENT_FETCH_MAX) maxChars = AI_AGENT_FETCH_MAX;

  const bool secure = url.startsWith("https://");
  const bool plain = url.startsWith("http://");
  if (!secure && !plain) {
    out += F("{\"error\":\"only absolute http:// or https:// URLs\"}");
    return;
  }

  const String full = url.toString();
  const String rest = full.substring(secure ? 8 : 7);
  const int cut = rest.indexOf('/');
  const String hostPort = cut < 0 ? rest : rest.substring(0, cut);
  String path = cut < 0 ? String("/") : rest.substring(cut);
  String host = hostPort;
  uint16_t port = secure ? 443 : 80;
  const int colon = hostPort.indexOf(':');
  if (colon > 0) {
    host = hostPort.substring(0, colon);
    port = static_cast<uint16_t>(hostPort.substring(colon + 1).toInt());
  }
  if (host.length() == 0) {
    out += F("{\"error\":\"no host in url\"}");
    return;
  }
  String lower = host;
  lower.toLowerCase();
  const String apIp = WiFi.softAPIP().toString();
  const String staIp = WiFi.localIP().toString();
  if (lower == "localhost" || lower == "127.0.0.1" || host == apIp ||
      (staIp != "0.0.0.0" && host == staIp)) {
    out += F("{\"error\":\"refusing to fetch the board itself\"}");
    return;
  }
  if (path.length() == 0) path = "/";

  const uint32_t started = millis();
  PsramString text;
  text.reserve(static_cast<size_t>(maxChars) + 32);

  // Ask DeepSeek's Fetch endpoint first (Phase 3.5, user's call): it returns the
  // page already turned into Markdown, so what enters the transcript is正文
  // rather than tags we stripped ourselves - and it works on the JS-rendered
  // pages the board's own GET reduces to "(HTML 里没有可读正文)". The board keeps
  // its own fetch as the fallback: no key, no uplink, or a 404 from the service
  // must never turn into "the agent cannot read the web".
  String apiWhy;
  bool fromApi = fetchViaApi(full, static_cast<size_t>(maxChars), text, apiWhy);
  // The Fetch API answered, so as far as the caller is concerned the page was
  // read successfully; reporting 0 there read like a network failure in the
  // transcript even though the text arrived.
  int status = fromApi ? 200 : 0;

  if (!fromApi) {
    Serial.printf("[agent] fetch %s falling back to the board (%s)\n", full.c_str(),
                  apiWhy.c_str());
    // 24 KB of text is worth ~120 KB of markup; stop reading there.
    const size_t bodyCap = static_cast<size_t>(AI_AGENT_FETCH_MAX) * 5;
    PsramString body;
    body.reserve(bodyCap / 4);
    if (secure) {
      WiFiClientSecure client;
      client.setInsecure();
      client.setTimeout((AI_AGENT_FETCH_MS + 999) / 1000);  // seconds, not ms
      client.setHandshakeTimeout(15);
      if (!client.connect(host.c_str(), port)) {
        out += F("{\"error\":\"connect failed\"}");
        return;
      }
      client.printf("GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: ESP32-TRACE/1.0\r\n"
                    "Accept: text/html,application/json,text/plain\r\n"
                    "Accept-Encoding: identity\r\nConnection: close\r\n\r\n",
                    path.c_str(), host.c_str());
      client.flush();
      readHttpResponse(client, status, body, AI_AGENT_FETCH_MS, bodyCap);
      client.stop();
    } else {
      WiFiClient client;
      client.setTimeout((AI_AGENT_FETCH_MS + 999) / 1000);  // seconds, not ms
      if (!client.connect(host.c_str(), port)) {
        out += F("{\"error\":\"connect failed\"}");
        return;
      }
      client.printf("GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: ESP32-TRACE/1.0\r\n"
                    "Accept: text/html,application/json,text/plain\r\n"
                    "Accept-Encoding: identity\r\nConnection: close\r\n\r\n",
                    path.c_str(), host.c_str());
      client.flush();
      readHttpResponse(client, status, body, AI_AGENT_FETCH_MS, bodyCap);
      client.stop();
    }

    stripHtml(body.c_str(), body.length(), text, static_cast<size_t>(maxChars));
    // A JS-rendered shell strips down to nothing. Say so, and keep the <title> so
    // the model still learns what the page was.
    if (text.length() < 40) {
      PsramString title;
      grabTagText(body, "<title", title, 200);
      text.clear();
      text += F("(HTML 里没有可读正文，页面由 JS 渲染)");
      if (title.length() > 0) {
        text += F(" 标题：");
        text += title;
      }
    }
  }

  const size_t originalChars = text.length();

  out += F("{\"status\":");
  appendJsonNumber(out, status);
  out += F(",\"host\":\"");
  PsramJson::escapeAppend(out, host.c_str(), host.length());
  out += F("\",\"chars\":");
  appendJsonNumber(out, originalChars);
  out += F(",\"via\":\"");
  out += fromApi ? F("deepseek") : F("board");
  out += F("\"");
  if (!fromApi && apiWhy.length() > 0) {
    // Say why the reader was not used, so "the page came back empty" and "the
    // key is wrong" do not look the same in a transcript.
    out += F(",\"api\":\"");
    PsramJson::escapeAppend(out, apiWhy.c_str(), apiWhy.length());
    out += F("\"");
  }
  out += F(",\"elapsed_ms\":");
  appendJsonNumber(out, static_cast<size_t>(millis() - started));
  out += F(",\"text\":\"");
  PsramJson::escapeAppend(out, text.c_str(), text.length());
  out += F("\"}");
}

void toolLogClear(const char* args, size_t argsLen, PsramString& out) {
  if (!argBool(args, argsLen, "\"confirm\"")) {
    out += F("{\"error\":\"pass confirm=true to wipe the log\"}");
    return;
  }
  if (gLog == nullptr) {
    out += F("{\"error\":\"capture log unavailable\"}");
    return;
  }
  gLog->clear();
  out += F("{\"ok\":true}");
}

// The document under a wrapper the model named itself: {"doc":{...}} has one
// key and one object value, and the value is the document. Only that exact
// shape qualifies - two keys or a non-object value go to the validator as they
// are, so a real syntax error still gets a real diagnostic.
bool onlyObjectValueSpan(const char* json, size_t len, size_t* off, size_t* span) {
  size_t i = 0;
  while (i < len && (json[i] == ' ' || json[i] == '\t' || json[i] == '\n' || json[i] == '\r')) ++i;
  if (i >= len || json[i] != '{') return false;
  ++i;
  while (i < len && (json[i] == ' ' || json[i] == '\t' || json[i] == '\n' || json[i] == '\r')) ++i;
  if (i >= len || json[i] != '"') return false;
  ++i;
  while (i < len && json[i] != '"') {
    if (json[i] == '\\') ++i;
    ++i;
  }
  if (i >= len) return false;
  ++i;
  while (i < len && (json[i] == ' ' || json[i] == '\t')) ++i;
  if (i >= len || json[i] != ':') return false;
  ++i;
  while (i < len && (json[i] == ' ' || json[i] == '\t' || json[i] == '\n' || json[i] == '\r')) ++i;
  if (i >= len || json[i] != '{') return false;
  const size_t start = i;
  int depth = 0;
  bool inString = false;
  for (; i < len; ++i) {
    const char c = json[i];
    if (inString) {
      if (c == '\\') {
        ++i;
        continue;
      }
      if (c == '"') inString = false;
      continue;
    }
    if (c == '"') {
      inString = true;
    } else if (c == '{' || c == '[') {
      ++depth;
    } else if (c == '}' || c == ']') {
      --depth;
      if (depth <= 0) {
        ++i;
        break;
      }
    }
  }
  const size_t valueEnd = i;
  // 值后面只允许空白和一个收尾花括号，多一个键就不是"包了一层"。
  while (i < len && (json[i] == ' ' || json[i] == '\t' || json[i] == '\n' || json[i] == '\r')) ++i;
  if (i >= len || json[i] != '}') return false;
  ++i;
  while (i < len && (json[i] == ' ' || json[i] == '\t' || json[i] == '\n' || json[i] == '\r')) ++i;
  if (i != len) return false;
  *off = start;
  *span = valueEnd - start;
  return true;
}

// Finds the span of the value stored under `quotedKey` in a JSON object. Used
// for ui_render's document: it can be 32 KB, and both the validator and the
// Markdown fallback walk bytes in place, so nothing is copied or unescaped on
// the way in. Only the framing is scanned here; ui_validate does the real
// syntax check.
bool valueSpan(const char* json, size_t len, const char* quotedKey, size_t* off, size_t* span) {
  const size_t keyLen = strlen(quotedKey);
  if (keyLen + 2 > len) return false;
  for (size_t i = 0; i + keyLen < len; ++i) {
    if (memcmp(json + i, quotedKey, keyLen) != 0) continue;
    size_t j = i + keyLen;
    while (j < len && (json[j] == ' ' || json[j] == '\t')) ++j;
    if (j >= len || json[j] != ':') continue;
    ++j;
    while (j < len && (json[j] == ' ' || json[j] == '\t' || json[j] == '\n' || json[j] == '\r')) ++j;
    if (j >= len || (json[j] != '{' && json[j] != '[')) return false;
    const size_t start = j;
    int depth = 0;
    bool inString = false;
    for (; j < len; ++j) {
      const char c = json[j];
      if (inString) {
        if (c == '\\') {
          ++j;
          continue;
        }
        if (c == '"') inString = false;
        continue;
      }
      if (c == '"') {
        inString = true;
      } else if (c == '{' || c == '[') {
        ++depth;
      } else if (c == '}' || c == ']') {
        --depth;
        if (depth <= 0) {
          ++j;
          break;
        }
      }
    }
    *off = start;
    *span = j - start;
    return true;
  }
  return false;
}

void toolUiRender(const char* args, size_t argsLen, PsramString& out) {
  // Compact reference from Thesys src/generated/system-prompt.txt (MIT).
  // Existing v1 clients can still submit documents for validation below.
  size_t i = 0;
  while (i < argsLen && isspace(static_cast<unsigned char>(args[i]))) ++i;
  if (i < argsLen && args[i++] == '{') {
    while (i < argsLen && isspace(static_cast<unsigned char>(args[i]))) ++i;
    if (i < argsLen && args[i] == '}') {
      out += F("{\"openui\":\""
               "Col(children,gap?,align?) Row(children,gap?,align?,justify?,wrap?) Box(children?,direction?,gap?,padding?,background?,radius?,border?,width?,height?,flex?,align?,justify?,wrap?)"
               " Grid(children,columns?,minChildWidth?,gap?) Card(children,variant?,gap?,padding?) Carousel(children,itemWidth?,gap?)"
               " Popover(trigger,content) Divider() Spacer()"
               " Title(text,size?,color?) Text(text,size?,color?,weight?,italic?,lineThrough?,tabularNums?,maxLines?) Caption(text,color?)"
               " Label(text) Badge(text,color?,icon?) Link(text,url)"
               " List(items,marker?,timeline?) ListItem(title,description?,marker?,children?) Markdown(text)"
               " Quote(text,cite?) Code(code,language?) Math(tex,inline?)"
               " Button(label,action?,variant?,color?,size?,icon?,disabled?,block?) IconButton(icon,action?,label?,variant?) Pressable(children,action?,selected?,padding?,background?,radius?)"
               " Input(value,label?,type?,placeholder?,rules?) TextArea(value,label?,placeholder?,rows?,rules?) Select(value,options,label?,placeholder?,rules?)"
               " SegmentedControl(value,options,block?) Slider(value,min,max,step?,label?,unit?,marks?) Checkbox(checked,label,lineThrough?,rules?)"
               " RadioGroup(value,options,label?,variant?,rules?) DatePicker(value,label?,min?,max?,rules?) Timer(seconds,label?)"
               " Form(children) Image(src,alt,aspectRatio?,radius?,fit?) Icon(name,size?,color?)"
               " Table(columns,rows) Chart(type,data,x?,series?,format?,stacked?,height?) YouTube(video,title?)"
               " Flashcard(front,back,hint?) Celebration(when) Svg(children,viewBox,label?,width?,height?)"
               " G(children,transform?,opacity?) Circle(cx,cy,r,fill?,stroke?,strokeWidth?,opacity?) Ellipse(cx,cy,rx,ry,fill?,stroke?,strokeWidth?,opacity?)"
               " Rect(x,y,width,height,fill?,stroke?,strokeWidth?,opacity?,rx?) Line(x1,y1,x2,y2,stroke?,strokeWidth?,opacity?) Path(d,fill?,stroke?,strokeWidth?,opacity?)"
               " Polyline(points,fill?,stroke?,strokeWidth?,opacity?) Polygon(points,fill?,stroke?,strokeWidth?,opacity?) SvgText(text,x,y,size?,fill?,anchor?,weight?)"
               " HtmlView(html,height?,title?) SearchImage(query,aspectRatio?,radius?,fit?) @Count(array)"
               " @First(array) @Last(array) @Sum(numbers)"
               " @Avg(numbers) @Min(numbers) @Max(numbers)"
               " @Sort(array,field,direction?) @Filter(array,field,operator,value) @Round(number,decimals?)"
               " @Abs(number) @Floor(number) @Ceil(number)"
               " @Each(array,varName,template) @Append(list,item) @Prepend(list,item)"
               " @Concat(list,more) @Remove(list,field,value) @RemoveAt(list,index)"
               " @Update(list,field,value,setField,setValue) @Toggle(list,item) @Includes(list,item)"
               " @Find(list,field,value) @IndexOf(list,item) @Take(list,n)"
               " @Slice(list,start,end?) @Unique(list) @Reverse(list)"
               " @Range(start,end,step?) @Pick(list) @Shuffle(list)"
               " @Flatten(list) @Chunk(list,size) @Pow(base,exponent)"
               " @Sqrt(number) @Random(min,max,integer?) @Clamp(number,min,max)"
               " @Percent(part,total) @Lerp(a,b,t) @Allocate(total,weights,decimals?)"
               " @Payment(principal,rate,periods) @Convert(value,from,to) @Format(value,kind?,decimals?,currency?)"
               " @Join(list,sep?,field?) @Plural(n,word,plural?) @Pad(value,length,char?)"
               " @Upper(text) @Lower(text) @Trim(text)"
               " @Capitalize(text) @Split(text,sep?) @Replace(text,find,replacement)"
               " @Duration(seconds,style?) @Default(value?,fallback) @MixColor(from,to,t)"
               " @Now() @Today() @FormatDate(date,style?)"
               " @AddDays(date,days) @AddMonths(date,months) @DaysBetween(from,to)"
               " @MonthsBetween(from,to) @StartOf(date,unit) @GroupBy(rows,key,field?,agg?)"
               " @Pivot(rows,rowKey,colKey,field?,agg?) @Top(rows,field,n,direction?) @Between(rows,field,min?,max?)"
               " @Bucket(rows,dateField,unit,field?,agg?) @Cumulative(rows,field) @MovingAvg(rows,field,window)"
               " @Change(current,previous) @Histogram(values,bins,min?,max?) @Stats(values)"
               "\",\"actions\":\"@Set($var,value) @Reset($var) @ToAssistant(message,context?) @CopyToClipboard(text)\"}");
      return;
    }
  }
  size_t off = 0;
  size_t span = 0;
  if (!valueSpan(args, argsLen, "\"document\"", &off, &span)) {
    // 模型经常把文档本身当参数发过来（{"v":1,"root":{...}}），schema 要的是
    // {"document":{...}}。两种都是同一份文档、同一个校验器，收下就是了 ——
    // 拒掉只会换来同形状的重试，一个来回就是十几秒。
    const char* open = args;
    const char* end = args + argsLen;
    while (open < end && (*open == ' ' || *open == '\t' || *open == '\r' || *open == '\n')) ++open;
    if (open < end && *open == '{' && argsLen > 0 && args[argsLen - 1] == '}' && span == 0 &&
        !onlyObjectValueSpan(args, argsLen, &off, &span)) {
      off = static_cast<size_t>(open - args);
      span = argsLen - off;
    } else if (span == 0) {
      out += F("{\"error\":\"参数要包一层 document：{\\\"document\\\":{\\\"v\\\":1,"
               "\\\"root\\\":{...}}}（document 是对象，不是字符串）\"}");
      return;
    }
  }
  ui_report_t rep;
  rep.nodes = 0;
  rep.max_depth = 0;
  rep.bytes = 0;
  rep.strings = 0;
  rep.unknown_props = 0;
  rep.unknown_off = 0;
  rep.unknown_len = 0;
  rep.unknown_root = 0;
  rep.unknown_root_off = 0;
  rep.unknown_root_len = 0;
  char why[UI_WHY_MAX];
  why[0] = '\0';
  const ui_error_t err = ui_validate(args + off, span, nullptr, &rep, why, sizeof(why));

  char head[192];
  if (err == UI_OK) {
    // The model already holds the document in its own message; echoing 30 KB
    // back would spend a step's tokens on text both sides already have. The
    // verdict is the whole value of the call.
    snprintf(head, sizeof(head),
             "{\"ok\":true,\"schema\":1,\"nodes\":%u,\"depth\":%u,\"bytes\":%u,"
             "\"unknown_props\":%u",
             static_cast<unsigned>(rep.nodes), static_cast<unsigned>(rep.max_depth),
             static_cast<unsigned>(span), static_cast<unsigned>(rep.unknown_props));
    out += head;
    if (rep.unknown_props > 0 && rep.unknown_len > 0) {
      // 渲染器对不认识的键是静默忽略：文档照样画得出来，只是那一格空着。把话说到
      // 回包里，模型才有机会改；不拒是因为一份少了一个 props 的文档比一次失败重试强。
      char more[224];
      snprintf(more, sizeof(more),
               ",\"unknown_prop\":\"%.*s\",\"unknown_hint\":\"这个组件不读这个键，"
               "渲染时会忽略；可用的键见 docs/UI-SCHEMA.md 的组件表\"",
               static_cast<int>(rep.unknown_len < 32 ? rep.unknown_len : 32),
               args + off + rep.unknown_off);
      out += more;
    }
    if (rep.unknown_root > 0 && rep.unknown_root_len > 0) {
      // 顶层多出来的键同样只报告：文档照样能渲染，但把它念出来，模型下一轮才会删。
      char more[224];
      snprintf(more, sizeof(more),
               ",\"unknown_root\":\"%.*s\",\"unknown_root_hint\":\"顶层多余的键被忽略了："
               "顶层只该有 v / title / root，删掉它再放进 ui 代码块\"",
               static_cast<int>(rep.unknown_root_len), args + off + rep.unknown_root_off);
      out += more;
    }
    out += F(",\"hint\":\"把这段 JSON 原样放进回答的 ui 代码块，客户端会渲染它\"}");
    return;
  }

  // Refused: say which rule broke and hand back a Markdown answer, because the
  // user is waiting and a retry of the same document cannot succeed.
  out += F("{\"ok\":false,\"error\":\"");
  PsramJson::escapeAppend(out, ui_error_name(err), strlen(ui_error_name(err)));
  out += F("\",\"message\":\"");
  PsramJson::escapeAppend(out, why, strlen(why));
  out += F("\",\"markdown\":\"");
  PsramString markdown;
  if (markdown.reserve(AI_AGENT_UI_MARKDOWN_MAX + 1)) {
    const size_t n = ui_to_markdown(args + off, span, markdown.mutableData(),
                                    AI_AGENT_UI_MARKDOWN_MAX + 1);
    if (n > 0) PsramJson::escapeAppend(out, markdown.c_str(), n);
  }
  out += F("\",\"hint\":\"按 message 改一次再调；或者直接把 markdown 字段当作回答，别再重试同一个文档\"}");
  Serial.printf("[agent] ui_render refused: %s (%s)\n", ui_error_name(err), why);
}

void clampToolResult(PsramString& out) {
  if (out.length() <= AI_AGENT_TOOL_MAX) return;
  out.truncate(AI_AGENT_TOOL_MAX - 20);
  out += F("...truncated\"}");
  Serial.printf("[agent] tool result clamped to %u B\n", static_cast<unsigned>(out.length()));
}

}  // namespace

void begin(CaptureLog* log, NetManager* net) {
  gLog = log;
  gNet = net;
  Serial.printf("[agent] %u tools: %s\n", static_cast<unsigned>(sizeof(kTools) / sizeof(kTools[0])),
                names().c_str());
}

PsramString& catalogCache() {
  static PsramString built;
  return built;
}

PsramString& fetchCache() {
  static PsramString built;
  return built;
}

const char* catalog() {
  // Assembled on first use and cached in PSRAM/flash-backed String; the model
  // sees a normal OpenAI "tools" array.
  // 工具表是 5 KB 级的常量文本，缓存要放在 PSRAM：它活在整个进程里，而
  // 内部堆是 mbedTLS 握手唯一的落脚处（`SSL - Memory allocation failed`）。
  PsramString& built = catalogCache();
  if (built.length() > 0) return built.c_str();
  built.reserve(2400);
  built += '[';
  for (size_t i = 0; i < sizeof(kTools) / sizeof(kTools[0]); ++i) {
    if (i > 0) built += ',';
    built += F("{\"type\":\"function\",\"function\":{\"name\":\"");
    built += kTools[i].name;
    built += F("\",\"description\":\"");
    if (AI_AGENT_CATALOG_COMPACT) {
      appendSummaryT(built, kTools[i].summary);
    } else {
      built += kTools[i].summary;
    }
    built += F("\",\"parameters\":");
    // Even at level 3 the model needs the literal "id" field to load a skill.
    if (AI_AGENT_CATALOG_COMPACT && strcmp(kTools[i].name, "skill_load") != 0 &&
        strcmp(kTools[i].name, "ui_render") != 0) {
      // Level 2 also blanks the parameter list of the tools whose schema is
      // long. Every byte here is paid for twice: once in the request body the
      // board can barely push, and once in the pbufs that body eats (the heap
      // dipped to 1,552 B mid-write with a 10 KB body, which is what starved
      // lwIP and took the portal down). The model still sees the tool name and
      // its one-line purpose; the handlers answer a missing argument with a
      // sentence that says what to pass, so a call without a schema is
      // recoverable rather than fatal.
      String compact = kTools[i].schema;
      appendWithoutDescriptions(compact, kTools[i].schema, strlen(kTools[i].schema));
      if (AI_AGENT_CATALOG_COMPACT >= 3 ||
          (AI_AGENT_CATALOG_COMPACT >= 2 && compact.length() > 90)) {
        built += F("{\"type\":\"object\",\"properties\":{}}");
      } else {
        built += compact;
      }
    } else {
      built += kTools[i].schema;
    }
    built += F("}}");
  }
  built += ']';
  return built.c_str();
}

void releaseCatalog() {
  // 两个缓存都是按需重建的：拨 TLS 之前把它们还掉，握完手下一轮再拼。
  // 5 KB 听起来不多，但 mbedTLS 要的是最大连续块里的一块，正好差这一点。
  // PsramString 没有 reset()/swap()：clear() 只把 length 归零、缓冲还留着。
  // 这里不需要真的把 6 KB 还给 PSRAM（它在 PSRAM 里不占内部堆），只要让
  // catalog() 下次重建即可 —— 真正的收益来自缓存本身不再落在内部堆上。
  catalogCache().clear();
  fetchCache().clear();
}

const char* catalogFetchOnly() {
  // Read-only tools only: the chat page must not publish pages, wipe the log or
  // poke the screen by asking nicely. Searching and fetching are the exceptions
  // because "让我查一下" is the whole point of /ai's 联网抓取 switch.
  // 工具表是 5 KB 级的常量文本，缓存要放在 PSRAM：它活在整个进程里，而
  // 内部堆是 mbedTLS 握手唯一的落脚处（`SSL - Memory allocation failed`）。
  PsramString& built = fetchCache();
  if (built.length() > 0) return built.c_str();
  built.reserve(1500);
  built += '[';
  bool first = true;
  for (size_t i = 0; i < sizeof(kTools) / sizeof(kTools[0]); ++i) {
    const bool wanted = nameIs(kTools[i].name, strlen(kTools[i].name), "web_search") ||
                        nameIs(kTools[i].name, strlen(kTools[i].name), "fetch_url");
    if (!wanted) continue;
    if (!first) built += ',';
    first = false;
    built += F("{\"type\":\"function\",\"function\":{\"name\":\"");
    built += kTools[i].name;
    built += F("\",\"description\":\"");
    built += kTools[i].summary;
    built += F("\",\"parameters\":");
    built += kTools[i].schema;
    built += F("}}");
  }
  built += ']';
  return built.c_str();
}

// ---------------------------------------------------------- workspace tools
// Every one of these answers with the store's own Chinese refusal instead of a
// bare error flag: "这段原文在文件里出现了 2 处" tells the model what to change,
// "error" alone makes it retry the same call.
void appendRefusal(PsramString& out, const char* what) {
  out += F("{\"error\":\"");
  PsramJson::escapeAppend(out, what, strlen(what));
  out += F("\"}");
}

// A schedule the model sets for itself. Every run publishes its answer as a page,
// so this creates work whose result the user can read afterwards.
void toolWorkflowCreate(const char* args, size_t argsLen, PsramString& out) {
  PsramString name;
  PsramString title;
  PsramString text;
  PsramString trigger;
  argText(args, argsLen, "\"name\"", name);
  argText(args, argsLen, "\"title\"", title);
  argText(args, argsLen, "\"prompt\"", text);
  argText(args, argsLen, "\"trigger\"", trigger);
  const int every = argInt(args, argsLen, "\"every\"", 0);
  const int at = argInt(args, argsLen, "\"at\"", 0);
  uint8_t trig = WF_MANUAL;
  if (trigger.length() == 0 || nameIs(trigger.c_str(), trigger.length(), "manual")) {
    trig = WF_MANUAL;
  } else if (nameIs(trigger.c_str(), trigger.length(), "every")) {
    trig = WF_EVERY;
  } else if (nameIs(trigger.c_str(), trigger.length(), "daily")) {
    trig = WF_DAILY;
  } else {
    out += F("{\"error\":\"trigger 只能是 manual、every 或 daily\"}");
    return;
  }
  if (text.length() == 0) {
    out += F("{\"error\":\"要带 prompt：这是每次要问模型的话\"}");
    return;
  }
  char why[WF_WHY_MAX] = {0};
  if (!WorkflowStore::create(String(name.c_str()), String(title.c_str()), trig,
                             static_cast<uint16_t>(every), static_cast<uint16_t>(at),
                             String(text.c_str()), why, sizeof(why))) {
    appendRefusal(out, why);
    return;
  }
  const String page = WorkflowStore::pageName(String(name.c_str()));
  // The name and the page both passed the core's name rule ([a-z0-9-]), so they go
  // into the JSON as-is: there is no quote in them to escape.
  out += F("{\"ok\":true,\"name\":\"");
  out += name;
  out += F("\",\"page\":\"");
  out += page;
  out += F("\",\"hint\":\"到点会自己跑，结果写在 /p/");
  out += page;
  out += F("\"}");
}

void toolWorkflowList(PsramString& out) { out += WorkflowStore::listJson(); }

void toolWorkspaceList(PsramString& out) {
  out += F("{\"persistent\":");
  out += WorkspaceStore::persistent() ? F("true") : F("false");
  out += F(",\"projects\":");
  out += WorkspaceStore::projectsJson();
  out += F(",\"hint\":\"项目页面在 /a/<项目名>/ ，例如 /a/demo/\"}");
}

void toolWorkspaceCreate(const char* args, size_t argsLen, PsramString& out) {
  PsramString name;
  PsramString title;
  argText(args, argsLen, "\"name\"", name);
  argText(args, argsLen, "\"title\"", title);
  char why[WS_WHY_MAX] = {0};
  // index.html is the start page every published link lands on, so it is the one
  // default that needs no explaining in the prompt.
  const int index = WorkspaceStore::create(String(name.c_str()), String(title.c_str()),
                                           String(F("index.html")), why, sizeof(why));
  if (index < 0) {
    appendRefusal(out, why);
    return;
  }
  out += F("{\"ok\":true,\"project\":");
  out += WorkspaceStore::projectJson(index);
  out += F(",\"url\":\"" SITE_ORIGIN "/a/");
  out += name;
  out += F("/\",\"next\":\"用 file_write 写 index.html，再 app_publish\"}");
}

void toolKbAdd(const char* args, size_t argsLen, PsramString& out) {
  const int user = UserService::currentUser();
  PsramString title;
  PsramString text;
  PsramString id;
  PsramString type;
  argText(args, argsLen, "\"title\"", title);
  argText(args, argsLen, "\"text\"", text);
  argText(args, argsLen, "\"id\"", id);
  argText(args, argsLen, "\"type\"", type);
  if (text.length() == 0) {
    appendRefusal(out, "要带 text 字段（正文全文）");
    return;
  }
  // 没给 id 就自己生成一个：模型不该被要求想一个随机串。
  String docId(id.c_str());
  if (docId.length() == 0) {
    char made[16];
    snprintf(made, sizeof(made), "kb%08lx", (unsigned long)(esp_random() & 0xFFFFFFFFul));
    docId = made;
  }
  const kb_type_t dup = kb_type_from_name(type.c_str(), type.length());
  char why[KB_WHY_MAX] = {0};
  if (!KnowledgeStore::addText(user, docId, String(title.c_str()),
                               type.length() > 0 ? dup : KB_TYPE_TEXT, text.c_str(),
                               text.length(), why, sizeof(why))) {
    appendRefusal(out, why[0] != '\0' ? why : "存不进去");
    return;
  }
  out += F("{\"ok\":true,\"id\":\"");
  out += docId;
  out += F("\",\"bytes\":");
  out += String((unsigned long)text.length());
  out += F(",\"docs\":");
  out += String((unsigned long)KnowledgeStore::docCount(user));
  out += F(",\"hint\":\"已经进库了，之后用 kb_search 检索\"}");
}

void toolKbRemove(const char* args, size_t argsLen, PsramString& out) {
  const int user = UserService::currentUser();
  PsramString id;
  argText(args, argsLen, "\"id\"", id);
  char why[KB_WHY_MAX] = {0};
  if (!KnowledgeStore::removeDoc(user, String(id.c_str()), why, sizeof(why))) {
    appendRefusal(out, why[0] != '\0' ? why : "删不掉");
    return;
  }
  out += F("{\"ok\":true,\"removed\":\"");
  out += id.c_str();
  out += F("\"}");
}

void toolKbSearch(const char* args, size_t argsLen, PsramString& out) {
  PsramString query;
  argText(args, argsLen, "\"query\"", query);
  if (query.length() == 0) {
    appendRefusal(out, "要带 query 字段");
    return;
  }
  const int user = UserService::currentUser();
  const String json = KnowledgeStore::searchJson(user, String(query.c_str()), 6000);
  out += json;
}

void toolKbList(const char* args, size_t argsLen, PsramString& out) {
  (void)args;
  (void)argsLen;
  const int user = UserService::currentUser();
  out += KnowledgeStore::listJson(user);
}

void toolFileList(const char* args, size_t argsLen, PsramString& out) {
  PsramString project;
  argProject(args, argsLen, project);
  const int index = WorkspaceStore::findProject(String(project.c_str()));
  char why[WS_WHY_MAX] = {0};
  String json;
  if (index < 0 || !WorkspaceStore::listFiles(index, &json, why, sizeof(why))) {
    appendRefusal(out, why[0] != '\0' ? why : "没有这个项目");
    return;
  }
  out += json;
}

void toolFileRead(const char* args, size_t argsLen, PsramString& out) {
  PsramString project;
  PsramString path;
  argProject(args, argsLen, project);
  argText(args, argsLen, "\"path\"", path);
  const int index = WorkspaceStore::findProject(String(project.c_str()));
  if (index < 0) {
    appendRefusal(out, "没有这个项目");
    return;
  }
  PsramString text;
  char why[WS_WHY_MAX] = {0};
  if (!WorkspaceStore::readFile(index, String(path.c_str()), &text, why, sizeof(why))) {
    appendRefusal(out, why);
    return;
  }
  out += F("{\"path\":\"");
  PsramJson::escapeAppend(out, path.c_str(), path.length());
  out += F("\",\"type\":\"");
  const char* type = ws_content_type(path.c_str(), path.length());
  PsramJson::escapeAppend(out, type, strlen(type));
  out += F("\",\"bytes\":");
  appendJsonNumber(out, text.length());
  out += F(",\"text\":\"");
  PsramJson::escapeAppend(out, text.c_str(), text.length());
  out += F("\"}");
}

void toolFileWrite(const char* args, size_t argsLen, PsramString& out) {
  PsramString project;
  PsramString path;
  PsramString text;
  argProject(args, argsLen, project);
  argText(args, argsLen, "\"path\"", path);
  // `text` is what the schema advertises, but "content" is what nearly every
  // other API calls it, and a model that guessed "content" used to get a
  // cheerful {"ok":true,"changed":true,"bytes":0} together with an EMPTY file:
  // the write looked like it worked and the body was dropped on the floor.
  // Alias it, and refuse a call that carries neither key - that is a request
  // with no body at all, not an intentional empty write.
  if (!PsramJson::stringValue(args, argsLen, "\"text\"", text) &&
      !PsramJson::stringValue(args, argsLen, "\"content\"", text)) {
    appendRefusal(out, "缺少 text：要写的内容放在 text 里（这个工具不认 content，写进去会是空文件）");
    return;
  }
  const int index = WorkspaceStore::findProject(String(project.c_str()));
  if (index < 0) {
    appendRefusal(out, "没有这个项目");
    return;
  }
  char why[WS_WHY_MAX] = {0};
  bool changed = false;
  if (!WorkspaceStore::writeFile(index, String(path.c_str()), text.c_str(), text.length(),
                                 &changed, why, sizeof(why))) {
    appendRefusal(out, why);
    return;
  }
  out += F("{\"ok\":true,\"changed\":");
  out += changed ? F("true") : F("false");
  out += F(",\"bytes\":");
  appendJsonNumber(out, text.length());
  if (!changed) {
    out += F(",\"note\":\"内容和原来一模一样，没有改动时间戳\"");
  }
  out += '}';
}

void toolFilePatch(const char* args, size_t argsLen, PsramString& out) {
  PsramString project;
  PsramString path;
  PsramString find;
  PsramString replace;
  argProject(args, argsLen, project);
  argText(args, argsLen, "\"path\"", path);
  argText(args, argsLen, "\"find\"", find);
  argText(args, argsLen, "\"replace\"", replace);
  const int index = WorkspaceStore::findProject(String(project.c_str()));
  if (index < 0) {
    appendRefusal(out, "没有这个项目");
    return;
  }
  char why[WS_WHY_MAX] = {0};
  bool changed = false;
  unsigned hits = 0;
  if (!WorkspaceStore::patchFile(index, String(path.c_str()), String(find.c_str()),
                                 String(replace.c_str()), &hits, &changed, why, sizeof(why))) {
    appendRefusal(out, why);
    return;
  }
  out += F("{\"ok\":true,\"changed\":");
  out += changed ? F("true") : F("false");
  out += F(",\"hits\":");
  appendJsonNumber(out, hits);
  out += '}';
}

void toolWorkspaceRemove(const char* args, size_t argsLen, PsramString& out) {
  PsramString project;
  argProject(args, argsLen, project);
  const int index = WorkspaceStore::findProject(String(project.c_str()));
  if (index < 0) {
    appendRefusal(out, "没有这个项目");
    return;
  }
  char why[WS_WHY_MAX] = {0};
  if (!WorkspaceStore::remove(index, why, sizeof(why))) {
    appendRefusal(out, why);
    return;
  }
  out += F("{\"ok\":true,\"removed\":\"");
  PsramJson::escapeAppend(out, project.c_str(), project.length());
  out += F("\"}");
}

void toolAppPublish(const char* args, size_t argsLen, PsramString& out) {
  PsramString project;
  PsramString label;
  argProject(args, argsLen, project);
  argText(args, argsLen, "\"label\"", label);
  const int index = WorkspaceStore::findProject(String(project.c_str()));
  if (index < 0) {
    appendRefusal(out, "没有这个项目");
    return;
  }
  char why[WS_WHY_MAX] = {0};
  // 带上 version 就是回滚：把那个版本重新挂到线上，正文来自它的清单，和现在的
  // 文件无关。不带 version 才是"拍一张照然后发布"。
  PsramString wanted;
  argText(args, argsLen, "\"version\"", wanted);
  String id(wanted.c_str());
  const bool rollback = id.length() > 0;
  if (!rollback) {
    if (!WorkspaceStore::snapshot(index, String(label.c_str()), &id, why, sizeof(why))) {
      appendRefusal(out, why);
      return;
    }
  }
  if (!WorkspaceStore::publish(index, id, why, sizeof(why))) {
    appendRefusal(out, why);
    return;
  }
  out += F("{\"ok\":true,\"version\":\"");
  PsramJson::escapeAppend(out, id.c_str(), id.length());
  out += F("\",\"url\":\"" SITE_ORIGIN "/a/");
  out += project;
  out += F("/\",\"hint\":\"");
  out += rollback ? F("这个版本重新上线了；链接里看到的还是当时的正文")
                  : F("把这个链接给用户；改了文件之后要再 app_publish 一次");
  out += F("\"}");
}

// 大小写不敏感的子串匹配。只折 ASCII：中文按 UTF-8 原样比，折了反而错。
bool ciMatch(const char* hay, size_t hayLen, const char* lowNeedle, size_t needleLen) {
  if (needleLen == 0 || hayLen < needleLen) return false;
  for (size_t i = 0; i + needleLen <= hayLen; ++i) {
    size_t j = 0;
    while (j < needleLen) {
      char a = hay[i + j];
      if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
      if (a != lowNeedle[j]) break;
      ++j;
    }
    if (j == needleLen) return true;
  }
  return false;
}

void toolFileSearch(const char* args, size_t argsLen, PsramString& out) {
  PsramString project;
  PsramString needle;
  argProject(args, argsLen, project);
  argText(args, argsLen, "\"query\"", needle);
  int limit = argInt(args, argsLen, "\"limit\"", 8);
  if (limit <= 0) limit = 8;
  if (limit > 16) limit = 16;
  if (needle.length() == 0) {
    appendRefusal(out, "要给一个要搜的词");
    return;
  }
  if (needle.length() > 64) {
    appendRefusal(out, "搜索词最多 64 字节");
    return;
  }
  const int index = WorkspaceStore::findProject(String(project.c_str()));
  if (index < 0) {
    appendRefusal(out, "没有这个项目");
    return;
  }
  const ws_state_t* st = WorkspaceStore::core();
  if (st == nullptr) {
    appendRefusal(out, "工作区还没读出来");
    return;
  }
  char low[65];
  for (size_t i = 0; i < needle.length(); ++i) {
    char c = needle.c_str()[i];
    low[i] = (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
  }
  out += F("{\"ok\":true,\"query\":");
  PsramJson::escapeAppend(out, needle.c_str(), needle.length());
  out += F(",\"matches\":[");
  int shown = 0;
  int scanned = 0;
  bool more = false;
  for (int f = 0; f < WS_MAX_FILES && !more; ++f) {
    const ws_file_t& file = st->items[index].files[f];
    if (!file.used || file.bytes == 0 || file.bytes > 24 * 1024) continue;
    PsramString text;
    char why[WS_WHY_MAX] = {0};
    if (!WorkspaceStore::readFile(index, String(file.path), &text, why, sizeof(why))) continue;
    ++scanned;
    const char* data = text.c_str();
    const size_t len = text.length();
    size_t pos = 0;
    unsigned long lineNo = 1;
    while (pos < len && !more) {
      size_t lineEnd = pos;
      while (lineEnd < len && data[lineEnd] != '\n') ++lineEnd;
      if (ciMatch(data + pos, lineEnd - pos, low, needle.length())) {
        if (shown >= limit) {
          more = true;
          break;
        }
        if (shown > 0) out += ',';
        out += F("{\"path\":");
        PsramJson::escapeAppend(out, file.path, strlen(file.path));
        out += F(",\"line\":");
        out += String(lineNo);
        // 行内找命中那一段，前后各留一点上下文（中文按字节切不会被切开：命中本身
        // 是完整字节序列，只裁两端）。
        size_t at = pos;
        while (at + needle.length() <= lineEnd && !ciMatch(data + at, needle.length(), low, needle.length())) {
          ++at;
        }
        size_t from = (at > pos + 40) ? at - 40 : pos;
        size_t to = lineEnd;
        if (to > at + needle.length() + 60) to = at + needle.length() + 60;
        out += F(",\"text\":");
        PsramJson::escapeAppend(out, data + from, to - from);
        out += '}';
        ++shown;
      }
      ++lineNo;
      pos = lineEnd + 1;
    }
  }
  out += F("],\"count\":");
  out += String(shown);
  out += F(",\"files\":");
  out += String(scanned);
  // 没有命中也是答案：count 为 0 就够了，模型会自己换词或去 file_list 看有什么。
  out += more ? F(",\"more\":true}") : F(",\"more\":false}");
}

void toolAppPreview(const char* args, size_t argsLen, PsramString& out) {
  PsramString project;
  argProject(args, argsLen, project);
  const int index = WorkspaceStore::findProject(String(project.c_str()));
  if (index < 0) {
    appendRefusal(out, "没有这个项目");
    return;
  }
  const ws_state_t* st = WorkspaceStore::core();
  if (st == nullptr) {
    appendRefusal(out, "工作区还没读出来");
    return;
  }
  const ws_project_t* proj = &st->items[index];
  int files = 0;
  unsigned long bytes = 0;
  for (int f = 0; f < WS_MAX_FILES; ++f) {
    if (!proj->files[f].used) continue;
    ++files;
    bytes += proj->files[f].bytes;
  }
  const bool offline = ws_published_offline(proj);
  const bool live = proj->published[0] != '\0' && !offline;
  out += F("{\"ok\":true,\"project\":");
  PsramJson::escapeAppend(out, proj->name, strlen(proj->name));
  out += F(",\"root\":");
  PsramJson::escapeAppend(out, proj->root, strlen(proj->root));
  out += F(",\"published\":");
  if (live) {
    PsramJson::escapeAppend(out, proj->published, strlen(proj->published));
  } else {
    out += F("null");
  }
  out += F(",\"served\":\"");
  out += live ? F("published") : (offline ? F("offline") : F("draft"));
  out += F("\",\"url\":\"" SITE_ORIGIN "/a/");
  out += proj->name;
  out += F("/\",\"draftUrl\":\"" SITE_ORIGIN "/a/");
  out += proj->name;
  out += F("/?draft=1\",\"files\":");
  out += String(files);
  out += F(",\"bytes\":");
  out += String(bytes);
  out += F(",\"versions\":[");
  bool first = true;
  for (int v = 0; v < WS_MAX_VERSIONS; ++v) {
    if (!proj->versions[v].used) continue;
    if (!first) out += ',';
    first = false;
    out += F("{\"id\":");
    PsramJson::escapeAppend(out, proj->versions[v].id, strlen(proj->versions[v].id));
    out += F(",\"label\":");
    PsramJson::escapeAppend(out, proj->versions[v].label, strlen(proj->versions[v].label));
    out += F(",\"files\":");
    out += String(static_cast<unsigned>(proj->versions[v].files));
    out += F(",\"bytes\":");
    out += String(static_cast<unsigned long>(proj->versions[v].bytes));
    out += F(",\"live\":");
    out += (live && strcmp(proj->versions[v].id, proj->published) == 0) ? F("true}") : F("false}");
  }
  out += F("],\"hint\":\"");
  out += live ? F("线上页就是这个版本；改文件不会动它，要上线得再 app_publish")
               : (offline ? F("已经下线：/a/ 现在回 404，草稿还在（?draft=1 可看），"
                              "要恢复线上得再 app_publish 一版")
                          : F("还没发布过，谁打开 /a/ 看到的就是草稿"));
  out += F("\"}");
}

void toolWorkspaceSnapshot(const char* args, size_t argsLen, PsramString& out) {
  PsramString project;
  PsramString label;
  argProject(args, argsLen, project);
  argText(args, argsLen, "\"label\"", label);
  const int index = WorkspaceStore::findProject(String(project.c_str()));
  if (index < 0) {
    appendRefusal(out, "没有这个项目");
    return;
  }
  char why[WS_WHY_MAX] = {0};
  String id;
  if (!WorkspaceStore::snapshot(index, String(label.c_str()), &id, why, sizeof(why))) {
    appendRefusal(out, why[0] != '\0' ? why : "拍不下来");
    return;
  }
  out += F("{\"ok\":true,\"version\":\"");
  PsramJson::escapeAppend(out, id.c_str(), id.length());
  out += F("\",\"hint\":\"要用它上线：app_publish 带 version；要回到它：workspace_rollback\"}");
}

void toolWorkspaceRollback(const char* args, size_t argsLen, PsramString& out) {
  PsramString project;
  PsramString version;
  argProject(args, argsLen, project);
  argText(args, argsLen, "\"version\"", version);
  if (version.length() == 0) {
    appendRefusal(out, "要给一个版本号（app_preview 里有）");
    return;
  }
  const int index = WorkspaceStore::findProject(String(project.c_str()));
  if (index < 0) {
    appendRefusal(out, "没有这个项目");
    return;
  }
  char why[WS_WHY_MAX] = {0};
  if (!WorkspaceStore::restoreVersion(index, String(version.c_str()), why, sizeof(why))) {
    appendRefusal(out, why[0] != '\0' ? why : "回滚不了");
    return;
  }
  int files = 0;
  const ws_state_t* st = WorkspaceStore::core();
  if (st != nullptr) {
    for (int f = 0; f < WS_MAX_FILES; ++f) {
      if (st->items[index].files[f].used) ++files;
    }
  }
  out += F("{\"ok\":true,\"project\":");
  PsramJson::escapeAppend(out, project.c_str(), project.length());
  out += F(",\"version\":");
  PsramJson::escapeAppend(out, version.c_str(), version.length());
  out += F(",\"files\":");
  out += String(files);
  out += F(",\"hint\":\"工作区已经回到这个版本；线上页没动，要它跟着变再 app_publish 一次\"}");
}

void toolAppUnpublish(const char* args, size_t argsLen, PsramString& out) {
  PsramString project;
  argProject(args, argsLen, project);
  const int index = WorkspaceStore::findProject(String(project.c_str()));
  if (index < 0) {
    appendRefusal(out, "没有这个项目");
    return;
  }
  char why[WS_WHY_MAX] = {0};
  if (!WorkspaceStore::publish(index, String(), why, sizeof(why))) {
    appendRefusal(out, why[0] != '\0' ? why : "下线失败");
    return;
  }
  out += F("{\"ok\":true,\"project\":");
  PsramJson::escapeAppend(out, project.c_str(), project.length());
  out += F(",\"hint\":\"这个地址现在回 404，文件与版本都还在；app_publish 可以让它重新上线\"}");
}

void run(const char* name, size_t nameLen, const char* args, size_t argsLen, PsramString& out) {
  // Room for the biggest plausible answer before the first append, so the
  // buffer is not reallocated a dozen times while it fills up.
  out.clear();
  out.reserve(4096);

  // The permission check is the FIRST thing in this dispatcher, before the name
  // is even compared: a tool the run may not use must be refused by the same
  // code path that would have run it, or a future tool added to the table would
  // arrive with no check at all.
  if (gAllowMask != ~static_cast<harness_mask_t>(0u)) {
    const int index = harness_tool_from_name(name, nameLen);
    if (index >= 0 && !harness_allowed(gAllowMask, static_cast<harness_tool_t>(index))) {
      out += F("{\"error\":\"tool not permitted for this account");
      out += F("\",\"tool\":\"");
      out.append(name, nameLen);
      out += F("\"}");
      clampToolResult(out);
      return;
    }
  }

  if (nameIs(name, nameLen, "device_status")) {
    toolStatus(out);
  } else if (nameIs(name, nameLen, "capture_recent")) {
    toolCapture(args, argsLen, out);
  } else if (nameIs(name, nameLen, "agent_note")) {
    toolAgentNote(args, argsLen, out);
  } else if (nameIs(name, nameLen, "page_write")) {
    toolPageWrite(args, argsLen, out);
  } else if (nameIs(name, nameLen, "page_list")) {
    toolPageList(out);
  } else if (nameIs(name, nameLen, "page_read")) {
    PsramString pageName;
    argText(args, argsLen, "\"name\"", pageName);
    String local;
    PsramString html;
    String err;
    bool fromCloud = false;
    if (pageName.empty()) {
      out += F("{\"error\":\"需要 name\"}");
    } else if (!PageStore::get(String(pageName.c_str()), local) &&
               !(fromCloud = Cloud::pull(String(pageName.c_str()), html, err))) {
      out += F("{\"error\":\"");
      PsramJson::escapeAppend(out, err.c_str(), err.length());
      out += F("\"}");
    } else {
      const char* src = fromCloud ? html.c_str() : local.c_str();
      const size_t len = fromCloud ? html.length() : local.length();
      const size_t cap = AI_AGENT_TOOL_MAX > 256 ? AI_AGENT_TOOL_MAX - 64 : len;
      out += F("{\"name\":\"");
      out += pageName;
      out += F("\",\"from\":\"");
      out += fromCloud ? F("cloud") : F("psram");
      out += F("\",\"bytes\":");
      appendJsonNumber(out, len);
      out += F(",\"html\":\"");
      const size_t take = len < cap ? len : cap;
      PsramJson::escapeAppend(out, src, take);
      if (take < len) out += F("...truncated");
      out += F("\"}");
    }
  } else if (nameIs(name, nameLen, "page_upload")) {
    PsramString pageName;
    argText(args, argsLen, "\"name\"", pageName);
    String local;
    String err;
    if (pageName.empty() || !PageStore::get(String(pageName.c_str()), local)) {
      out += F("{\"error\":\"板上没有这个页面\"}");
    } else if (!Cloud::push(String(pageName.c_str()), local.c_str(), local.length(), err)) {
      out += F("{\"error\":\"");
      PsramJson::escapeAppend(out, err.c_str(), err.length());
      out += F("\"}");
    } else {
      out += F("{\"ok\":true,\"name\":\"");
      out += pageName;
      out += F("\",\"bytes\":");
      appendJsonNumber(out, local.length());
      out += F(",\"host\":\"" CLOUD_HOST "\"}");
    }
  } else if (nameIs(name, nameLen, "page_download")) {
    PsramString pageName;
    argText(args, argsLen, "\"name\"", pageName);
    PsramString html;
    String err;
    String putErr;
    if (pageName.empty()) {
      out += F("{\"error\":\"需要 name\"}");
    } else if (!Cloud::pull(String(pageName.c_str()), html, err)) {
      out += F("{\"error\":\"");
      PsramJson::escapeAppend(out, err.c_str(), err.length());
      out += F("\"}");
    } else if (!PageStore::put(String(pageName.c_str()), html.c_str(), html.length(), putErr)) {
      out += F("{\"error\":\"");
      PsramJson::escapeAppend(out, putErr.c_str(), putErr.length());
      out += F("\"}");
    } else {
      out += F("{\"ok\":true,\"url\":\"/p/");
      out += pageName;
      out += F("\",\"bytes\":");
      appendJsonNumber(out, html.length());
      out += F("}");
    }
  } else if (nameIs(name, nameLen, "page_cloud_list")) {
    Cloud::Item items[CLOUD_LIST_MAX];
    size_t count = 0;
    String err;
    if (!Cloud::list(items, CLOUD_LIST_MAX, count, err)) {
      out += F("{\"error\":\"");
      PsramJson::escapeAppend(out, err.c_str(), err.length());
      out += F("\"}");
    } else {
      out += F("{\"host\":\"" CLOUD_HOST "\",\"pages\":[");
      for (size_t i = 0; i < count; ++i) {
        if (i > 0) out += ',';
        out += F("{\"name\":\"");
        PsramJson::escapeAppend(out, items[i].name.c_str(), items[i].name.length());
        out += F("\",\"bytes\":");
        appendJsonNumber(out, items[i].bytes);
        out += F("}");
      }
      out += F("]}");
    }
  } else if (nameIs(name, nameLen, "page_remove")) {
    toolPageRemove(args, argsLen, out);
  } else if (nameIs(name, nameLen, "web_search")) {
    toolSearch(args, argsLen, out);
  } else if (nameIs(name, nameLen, "fetch_url")) {
    toolFetch(args, argsLen, out);
  } else if (nameIs(name, nameLen, "skill_load")) {
    PsramString id;
    argSkillId(args, argsLen, id);
    out += SkillService::bodyJson(id.toString(), 2400);
  } else if (nameIs(name, nameLen, "ui_render")) {
    toolUiRender(args, argsLen, out);
  } else if (nameIs(name, nameLen, "kb_search")) {
    toolKbSearch(args, argsLen, out);
  } else if (nameIs(name, nameLen, "kb_add")) {
    toolKbAdd(args, argsLen, out);
  } else if (nameIs(name, nameLen, "kb_list")) {
    toolKbList(args, argsLen, out);
  } else if (nameIs(name, nameLen, "kb_remove")) {
    toolKbRemove(args, argsLen, out);
  } else if (nameIs(name, nameLen, "workflow_list")) {
    toolWorkflowList(out);
  } else if (nameIs(name, nameLen, "workflow_create")) {
    toolWorkflowCreate(args, argsLen, out);
  } else if (nameIs(name, nameLen, "workspace_list")) {
    toolWorkspaceList(out);
  } else if (nameIs(name, nameLen, "workspace_create")) {
    toolWorkspaceCreate(args, argsLen, out);
  } else if (nameIs(name, nameLen, "file_list")) {
    toolFileList(args, argsLen, out);
  } else if (nameIs(name, nameLen, "file_read")) {
    toolFileRead(args, argsLen, out);
  } else if (nameIs(name, nameLen, "file_write")) {
    toolFileWrite(args, argsLen, out);
  } else if (nameIs(name, nameLen, "file_patch")) {
    toolFilePatch(args, argsLen, out);
  } else if (nameIs(name, nameLen, "workspace_remove")) {
    toolWorkspaceRemove(args, argsLen, out);
  } else if (nameIs(name, nameLen, "app_publish")) {
    toolAppPublish(args, argsLen, out);
  } else if (nameIs(name, nameLen, "file_search")) {
    toolFileSearch(args, argsLen, out);
  } else if (nameIs(name, nameLen, "app_preview")) {
    toolAppPreview(args, argsLen, out);
  } else if (nameIs(name, nameLen, "workspace_snapshot")) {
    toolWorkspaceSnapshot(args, argsLen, out);
  } else if (nameIs(name, nameLen, "workspace_rollback")) {
    toolWorkspaceRollback(args, argsLen, out);
  } else if (nameIs(name, nameLen, "app_unpublish")) {
    toolAppUnpublish(args, argsLen, out);
  } else if (nameIs(name, nameLen, "log_clear")) {
    toolLogClear(args, argsLen, out);
  } else {
    out += F("{\"error\":\"unknown tool\"}");
  }
  clampToolResult(out);
}

String run(const String& name, const String& args) {
  PsramString out;
  run(name.c_str(), name.length(), args.c_str(), args.length(), out);
  return out.toString();
}

void setAllowMask(harness_mask_t mask) { gAllowMask = mask; }

harness_mask_t allowMask() { return gAllowMask; }

String names() {
  String out;
  for (size_t i = 0; i < sizeof(kTools) / sizeof(kTools[0]); ++i) {
    if (i > 0) out += ", ";
    out += kTools[i].name;
  }
  return out;
}

}  // namespace AgentTools
