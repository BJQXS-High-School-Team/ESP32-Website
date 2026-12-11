#include "AppManager.h"

#include <Arduino.h>
#include <string.h>

#include "WorkspaceStore.h"
#include "workspace_core.h"

namespace {

// 四个槽位就是 APMGR_MAX_APPS。放在 .bss 里是 4 × (8 条 × 176 B) ≈ 5.6 KB，太大；
// 和 6.1/6.3 一样挪到 PSRAM，写法和 PageStore/ImageStore/WorkflowStore 一致。
apmgr_state_t* gState = nullptr;
bool gReady = false;
CaptureLog* gLog = nullptr;

apmgr_state_t* state() {
    if (gState != nullptr) return gState;
    gState = static_cast<apmgr_state_t*>(
        heap_caps_malloc(sizeof(apmgr_state_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (gState == nullptr) gState = static_cast<apmgr_state_t*>(malloc(sizeof(apmgr_state_t)));
    if (gState == nullptr) return nullptr;
    apmgr_init(gState);
    return gState;
}

void logLine(const char* fmt, ...) {
    char buf[192];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    Serial.printf("[apps] %s\n", buf);
    if (gLog != nullptr) {
        char line[200];
        snprintf(line, sizeof line, "%s", buf);
        gLog->add(CAP_HTTP, String("apps"), String("appmgr"), 0, String(line), 0);
    }
}

// 整个 JSON 都在这里拼：核心层不含序列化，因为 C 里拼 JSON 的错误只有一种发现方式
// ——拿到浏览器里看。这里只需要转义一次，不能转义两次。
void jsonEscape(const char* src, size_t len, String& out) {
    for (size_t i = 0; i < len; ++i) {
        const char c = src[i];
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char esc[8];
                    snprintf(esc, sizeof(esc), "\\u%04x", static_cast<unsigned>(c));
                    out += esc;
                } else {
                    out += c;
                }
        }
    }
}

void jsonText(const char* src, String& out) { jsonEscape(src, src ? strlen(src) : 0, out); }

uint32_t nowEpoch() {
    const time_t t = time(nullptr);
    // 板上没做 SNTP 之前 time() 就是开机秒数，用它当时间戳会让"最后一次出错"永远
    // 停在 1970 附近。锚到 2020-09 之后，页面至少能显示一个合理的相对时间。
    if (t >= 1600000000L) return static_cast<uint32_t>(t);
    return 1600000000u + static_cast<uint32_t>(millis() / 1000);
}

}  // namespace

namespace AppManager {

bool begin(CaptureLog* log) {
    gLog = log;
    gReady = state() != nullptr;
    if (!gReady) {
        Serial.println("[apps] no memory for the app table - management stays off");
        return false;
    }
    return true;
}

// 工作区里还有没有这个项目。refresh() 里两处都要问同一个问题，所以提出来一份。
bool projectAlive(const ws_state_t* ws, const char* name) {
    if (ws == nullptr || name == nullptr) return false;
    for (int j = 0; j < WS_MAX_PROJECTS; ++j) {
        if (!ws->items[j].used) continue;
        if (strcmp(ws->items[j].name, name) == 0) return true;
    }
    return false;
}

bool ready() { return gReady; }

size_t refresh() {
    apmgr_state_t* s = state();
    if (s == nullptr) return 0;
    WorkspaceStore::ensureLoaded();
    const ws_state_t* ws = WorkspaceStore::core();
    if (ws == nullptr) return 0;

    // 表只有 APMGR_MAX_APPS 格，而工作区最多 WS_MAX_PROJECTS 个项目 —— 两个数字一样大。
    // 一条"已经不在工作区、但曾经报过错"的旧条目（下面那段特意留下的东西）就能把一个
    // 活着的项目挤出这张表，页面于是少显示一个应用。2026-12-12 实测：一次被打断的
    // regress 留下 rgp379，紧接着跑的 regress 里 /api/apps 只列 rgp379，真项目不见了。
    size_t liveProjects = 0;
    for (int i = 0; i < WS_MAX_PROJECTS; ++i) {
        if (ws->items[i].used) ++liveProjects;
    }
    for (int guard = 0; guard < APMGR_MAX_APPS; ++guard) {
        size_t deadRows = 0;
        char victim[APMGR_NAME_MAX + 1] = {0};
        for (int i = 0; i < APMGR_MAX_APPS; ++i) {
            const apmgr_app_t& row = s->items[i];
            if (!row.used || projectAlive(ws, row.name)) continue;
            ++deadRows;
            if (victim[0] == '\0') snprintf(victim, sizeof victim, "%s", row.name);
        }
        if (deadRows == 0 || liveProjects + deadRows <= APMGR_MAX_APPS) break;
        apmgr_remove(s, victim);
        logLine("%s: stale row dropped, %u project(s) need the table", victim,
                static_cast<unsigned>(liveProjects));
    }

    size_t seen = 0;
    for (int i = 0; i < WS_MAX_PROJECTS; ++i) {
        const ws_project_t& proj = ws->items[i];
        if (!proj.used) continue;
        apmgr_status_t st = APMGR_OK;
        apmgr_app_t* app = apmgr_upsert(s, proj.name, &st);
        if (app == nullptr) continue;
        uint32_t bytes = 0;
        uint16_t files = 0;
        for (int f = 0; f < WS_MAX_FILES; ++f) {
            if (!proj.files[f].used) continue;
            ++files;
            bytes += proj.files[f].bytes;
        }
        uint16_t keys = 0;
        uint32_t dataBytes = 0;
        WorkspaceStore::appDataStats(i, &keys, &dataBytes);
        apmgr_set_stats(app, files, bytes, static_cast<uint8_t>(proj.version_count),
                        proj.published, keys, dataBytes, proj.updated);
        ++seen;
    }

    // 工作区里已经没有的项目（被删掉了）也要从表里消失，否则页面会一直显示一个
    // 打不开的应用。
    for (int i = 0; i < APMGR_MAX_APPS; ++i) {
        apmgr_app_t& app = s->items[i];
        if (!app.used) continue;
        // 只有“从没错过”的条目才跟着项目一起消失：一个被请求了却不存在
        // 的应用，正是这一页最该留下的东西。表要是装不下活项目了，上面那段会先
        // 拿这些条目开刀。
        if (!projectAlive(ws, app.name) && app.errors == 0) apmgr_remove(s, app.name);
    }
    return seen;
}

bool forget(const char* name) {
    apmgr_state_t* s = state();
    if (s == nullptr || name == nullptr || name[0] == '\0') return false;
    if (apmgr_find(s, name) == nullptr) return false;
    apmgr_remove(s, name);
    logLine("%s: record dropped", name);
    return true;
}

size_t forgetStale() {
    apmgr_state_t* s = state();
    if (s == nullptr) return 0;
    WorkspaceStore::ensureLoaded();
    const ws_state_t* ws = WorkspaceStore::core();
    if (ws == nullptr) return 0;

    size_t dropped = 0;
    // 一次只删一条、再从头上找：apmgr_remove() 会把后面的条目往前挪，边遍历边删会漏。
    for (int pass = 0; pass < APMGR_MAX_APPS; ++pass) {
        char victim[APMGR_NAME_MAX + 1] = {0};
        for (int i = 0; i < APMGR_MAX_APPS; ++i) {
            const apmgr_app_t& app = s->items[i];
            if (!app.used) continue;
            bool alive = false;
            for (int j = 0; j < WS_MAX_PROJECTS; ++j) {
                if (!ws->items[j].used) continue;
                if (strcmp(ws->items[j].name, app.name) == 0) {
                    alive = true;
                    break;
                }
            }
            if (alive) continue;
            snprintf(victim, sizeof(victim), "%s", app.name);
            break;
        }
        if (victim[0] == '\0') break;
        apmgr_remove(s, victim);
        logLine("%s: record dropped (project is gone)", victim);
        ++dropped;
    }
    return dropped;
}

void noteError(const char* app, apmgr_kind_t kind, const char* text, size_t len) {
    apmgr_state_t* s = state();
    if (s == nullptr || app == nullptr || app[0] == '\0') return;
    apmgr_status_t st = APMGR_OK;
    apmgr_app_t* item = apmgr_upsert(s, app, &st);
    if (item == nullptr) {
        // 表满了：至少留一行日志，不然这条错误就此消失。
        logLine("error dropped, table full: %s / %s", app, text ? text : "");
        return;
    }
    apmgr_note_error(item, kind, text, len, nowEpoch());
    logLine("%s: %s (%s)", app, text ? text : "", apmgr_kind_name(kind));
}

String appsJson() {
    String out;
    apmgr_state_t* s = state();
    if (!gReady || s == nullptr) return String("{\"ok\":false,\"ready\":false}");
    refresh();
    out.reserve(1200);
    out += F("{\"ok\":true,\"ready\":true,\"max\":");
    out += WS_MAX_PROJECTS;
    out += F(",\"maxFiles\":");
    out += APMGR_FILE_MAX;
    out += F(",\"maxBytes\":");
    out += APMGR_BYTES_MAX;
    out += F(",\"apps\":[");
    bool first = true;
    for (int i = 0; i < APMGR_MAX_APPS; ++i) {
        const apmgr_app_t& app = s->items[i];
        if (!app.used) continue;
        if (!first) out += ',';
        first = false;
        out += F("{\"name\":\"");
        jsonText(app.name, out);
        out += F("\",\"files\":");
        out += app.files;
        out += F(",\"bytes\":");
        out += app.bytes;
        out += F(",\"versions\":");
        out += app.versions;
        out += F(",\"published\":\"");
        jsonText(app.published, out);
        out += F("\",\"dataKeys\":");
        out += app.data_keys;
        out += F(",\"dataBytes\":");
        out += app.data_bytes;
        out += F(",\"errors\":");
        out += app.errors;
        out += F(",\"updated\":");
        out += app.updated;
        out += F(",\"overBudget\":");
        out += (app.files > APMGR_FILE_MAX || app.bytes > APMGR_BYTES_MAX) ? "true" : "false";
        out += F(",\"url\":\"");
        out += F("/a/");
        jsonText(app.name, out);
        out += F("/\",\"lastError\":");
        if (app.last_error == 0 || app.count == 0) {
            out += F("null");
        } else {
            apmgr_error_t recent[1];
            if (apmgr_recent(&app, recent, 1) == 1) {
                out += F("{\"at\":");
                out += recent[0].at;
                out += F(",\"kind\":\"");
                out += apmgr_kind_name(static_cast<apmgr_kind_t>(recent[0].kind));
                out += F("\",\"text\":\"");
                jsonText(recent[0].text, out);
                out += F("\"}");
            } else {
                out += F("null");
            }
        }
        out += '}';
    }
    out += F("]}");
    return out;
}

String errorsJson(const char* app) {
    String out;
    apmgr_state_t* s = state();
    if (!gReady || s == nullptr || app == nullptr) {
        return String("{\"ok\":false,\"message\":\"没有这个应用\"}");
    }
    refresh();
    const apmgr_app_t* item = apmgr_find_const(s, app);
    if (item == nullptr) return String("{\"ok\":false,\"message\":\"没有这个应用\"}");
    apmgr_error_t recent[APMGR_RING];
    const size_t n = apmgr_recent(item, recent, APMGR_RING);
    out.reserve(600);
    out += F("{\"ok\":true,\"app\":\"");
    jsonText(item->name, out);
    out += F("\",\"total\":");
    out += item->errors;
    out += F(",\"errors\":[");
    for (size_t i = 0; i < n; ++i) {
        if (i != 0) out += ',';
        out += F("{\"at\":");
        out += recent[i].at;
        out += F(",\"kind\":\"");
        out += apmgr_kind_name(static_cast<apmgr_kind_t>(recent[i].kind));
        out += F("\",\"say\":\"");
        out += apmgr_kind_text(static_cast<apmgr_kind_t>(recent[i].kind));
        out += F("\",\"text\":\"");
        jsonText(recent[i].text, out);
        out += F("\"}");
    }
    out += F("]}");
    return out;
}

}  // namespace AppManager
