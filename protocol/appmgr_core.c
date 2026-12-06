#include "appmgr_core.h"

#include <string.h>

static const char* const kKindNames[APMGR_KIND_COUNT] = {
    "runtime", "network", "quota", "notfound", "publish", "auth", "storage",
};

static const char* const kKindText[APMGR_KIND_COUNT] = {
    "页面报错", "网络请求失败", "超出配额", "找不到资源",
    "发布失败", "身份不对", "存储出错",
};

static const char* const kStatusNames[] = {
    "ok", "full", "exists", "not_found", "invalid", "files", "bytes",
};

static const char* const kStatusText[] = {
    "没问题",
    "应用数量到上限了",
    "这个应用已经存在",
    "没有这个应用",
    "参数不合法",
    "文件数量到上限了（先删掉几个）",
    "总字节到上限了（先删掉一些内容）",
};

static bool name_eq(const char* a, size_t a_len, const char* b) {
    const size_t b_len = strlen(b);
    if (a_len != b_len) return false;
    for (size_t i = 0; i < a_len; ++i) {
        char ca = a[i];
        char cb = b[i];
        if (ca >= 'A' && ca <= 'Z') ca = (char)(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = (char)(cb - 'A' + 'a');
        if (ca != cb) return false;
    }
    return true;
}

// Copy at most cap bytes, never splitting a UTF-8 character: half a hanzi in an error
// message reads as corruption on the page that shows it.
static size_t copy_utf8(char* dst, size_t cap, const char* src, size_t len) {
    if (cap == 0) return 0;
    size_t n = len < cap ? len : cap;
    while (n > 0 && ((unsigned char)src[n] & 0xC0) == 0x80) --n;
    if (n == 0 && len > 0) n = cap < len ? cap : len;
    memcpy(dst, src, n);
    dst[n] = '\0';
    return n;
}

void apmgr_init(apmgr_state_t* s) {
    if (s == NULL) return;
    memset(s, 0, sizeof(*s));
}

apmgr_limits_t apmgr_limits_default(void) {
    apmgr_limits_t lim;
    lim.max_files = APMGR_FILE_MAX;
    lim.max_bytes = APMGR_BYTES_MAX;
    return lim;
}

const char* apmgr_kind_name(apmgr_kind_t kind) {
    const unsigned i = (unsigned)kind;
    return i < (unsigned)APMGR_KIND_COUNT ? kKindNames[i] : "runtime";
}

const char* apmgr_kind_text(apmgr_kind_t kind) {
    const unsigned i = (unsigned)kind;
    return i < (unsigned)APMGR_KIND_COUNT ? kKindText[i] : "页面报错";
}

apmgr_kind_t apmgr_kind_from(const char* name, size_t len) {
    if (name == NULL) return APMGR_RUNTIME;
    for (unsigned i = 0; i < (unsigned)APMGR_KIND_COUNT; ++i) {
        if (name_eq(name, len, kKindNames[i])) return (apmgr_kind_t)i;
    }
    return APMGR_RUNTIME;
}

const char* apmgr_status_name(apmgr_status_t st) {
    const unsigned i = (unsigned)st;
    return i < sizeof(kStatusNames) / sizeof(kStatusNames[0]) ? kStatusNames[i] : "invalid";
}

const char* apmgr_status_text(apmgr_status_t st) {
    const unsigned i = (unsigned)st;
    return i < sizeof(kStatusText) / sizeof(kStatusText[0]) ? kStatusText[i] : "参数不合法";
}

// Same rule as the workspace: lowercase, digits, dash and underscore, starting with a
// letter or digit. A project name is also a URL segment, so it may not carry anything
// that needs escaping.
bool apmgr_name_ok(const char* name, size_t len) {
    if (name == NULL || len == 0 || len > APMGR_NAME_MAX) return false;
    for (size_t i = 0; i < len; ++i) {
        const char c = name[i];
        const bool lower = c >= 'a' && c <= 'z';
        const bool digit = c >= '0' && c <= '9';
        if (i == 0 && !(lower || digit)) return false;
        if (!(lower || digit || c == '-' || c == '_')) return false;
    }
    return true;
}

apmgr_app_t* apmgr_find(apmgr_state_t* s, const char* name) {
    if (s == NULL || name == NULL) return NULL;
    for (int i = 0; i < APMGR_MAX_APPS; ++i) {
        if (!s->items[i].used) continue;
        if (name_eq(s->items[i].name, strlen(s->items[i].name), name)) return &s->items[i];
    }
    return NULL;
}

const apmgr_app_t* apmgr_find_const(const apmgr_state_t* s, const char* name) {
    return apmgr_find((apmgr_state_t*)s, name);
}

apmgr_app_t* apmgr_upsert(apmgr_state_t* s, const char* name, apmgr_status_t* st) {
    if (st != NULL) *st = APMGR_OK;
    if (s == NULL || name == NULL) {
        if (st != NULL) *st = APMGR_ERR_INVALID;
        return NULL;
    }
    const size_t len = strlen(name);
    if (!apmgr_name_ok(name, len)) {
        if (st != NULL) *st = APMGR_ERR_INVALID;
        return NULL;
    }
    apmgr_app_t* hit = apmgr_find(s, name);
    if (hit != NULL) return hit;
    for (int i = 0; i < APMGR_MAX_APPS; ++i) {
        if (s->items[i].used) continue;
        memset(&s->items[i], 0, sizeof(s->items[i]));
        s->items[i].used = true;
        memcpy(s->items[i].name, name, len);
        s->items[i].name[len] = '\0';
        return &s->items[i];
    }
    if (st != NULL) *st = APMGR_ERR_FULL;
    return NULL;
}

bool apmgr_remove(apmgr_state_t* s, const char* name) {
    if (s == NULL || name == NULL) return false;
    for (int i = 0; i < APMGR_MAX_APPS; ++i) {
        if (!s->items[i].used) continue;
        if (!name_eq(s->items[i].name, strlen(s->items[i].name), name)) continue;
        memset(&s->items[i], 0, sizeof(s->items[i]));
        return true;
    }
    return false;
}

void apmgr_set_stats(apmgr_app_t* app, uint16_t files, uint32_t bytes, uint8_t versions,
                     const char* published, uint16_t data_keys, uint32_t data_bytes,
                     uint32_t updated) {
    if (app == NULL) return;
    app->files = files;
    app->bytes = bytes;
    app->versions = versions;
    app->data_keys = data_keys;
    app->data_bytes = data_bytes;
    app->updated = updated;
    if (published == NULL || published[0] == '\0') {
        app->published[0] = '\0';
    } else {
        copy_utf8(app->published, APMGR_VERSION_MAX, published, strlen(published));
    }
    // The byte budget is a limit, not a counter: an app over it (because a file was
    // written before a cap existed) still reports its real size, so the page can say
    // "over budget" instead of lying about a number.
}

apmgr_status_t apmgr_check(apmgr_limits_t lim, uint16_t files, uint32_t bytes,
                           uint16_t add_files, uint32_t add_bytes) {
    const uint32_t next_files = (uint32_t)files + (uint32_t)add_files;
    if (lim.max_files != 0 && next_files > (uint32_t)lim.max_files) return APMGR_ERR_FILES;
    if (lim.max_bytes != 0) {
        const uint32_t next_bytes = bytes + add_bytes;
        if (next_bytes < bytes) return APMGR_ERR_BYTES;  // overflow means "certainly over"
        if (next_bytes > lim.max_bytes) return APMGR_ERR_BYTES;
    }
    return APMGR_OK;
}

void apmgr_note_error(apmgr_app_t* app, apmgr_kind_t kind, const char* text, size_t len,
                      uint32_t now) {
    if (app == NULL) return;
    apmgr_error_t* slot = &app->ring[app->head];
    memset(slot, 0, sizeof(*slot));
    slot->at = now;
    slot->kind = (uint8_t)((unsigned)kind < (unsigned)APMGR_KIND_COUNT ? (unsigned)kind
                                                                       : (unsigned)APMGR_RUNTIME);
    if (text != NULL && len > 0) {
        slot->len = (uint16_t)copy_utf8(slot->text, APMGR_TEXT_MAX, text, len);
    } else {
        slot->text[0] = '\0';
    }
    app->head = (uint8_t)((app->head + 1) % APMGR_RING);
    if (app->count < APMGR_RING) ++app->count;
    ++app->errors;
    app->last_error = now;
}

size_t apmgr_recent(const apmgr_app_t* app, apmgr_error_t* out, size_t cap) {
    if (app == NULL || out == NULL || cap == 0) return 0;
    size_t written = 0;
    for (size_t i = 0; i < app->count && written < cap; ++i) {
        const size_t idx = (size_t)(app->head + APMGR_RING - 1 - i) % APMGR_RING;
        out[written++] = app->ring[idx];
    }
    return written;
}
