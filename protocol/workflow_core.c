#include "workflow_core.h"

#include <string.h>

// ---------------------------------------------------------------------------
// small helpers
// ---------------------------------------------------------------------------

static void copy_str(char* dst, size_t cap, const char* src, size_t len) {
  if (cap == 0) {
    return;
  }
  if (len > cap - 1) {
    len = cap - 1;
    // Never cut a UTF-8 character in half: half a 汉字 reads as corruption and
    // the page has no way to tell it from real garbage.
    while (len > 0 && ((unsigned char)src[len] & 0xC0) == 0x80) {
      --len;
    }
  }
  memcpy(dst, src, len);
  dst[len] = '\0';
}

static size_t str_len(const char* s, size_t max) {
  size_t n = 0;
  while (n < max && s[n] != '\0') {
    ++n;
  }
  return n;
}

static bool is_lower_alpha(char c) { return c >= 'a' && c <= 'z'; }
static bool is_digit(char c) { return c >= '0' && c <= '9'; }

void wf_init(wf_state_t* s) {
  if (s == NULL) {
    return;
  }
  memset(s, 0, sizeof(*s));
}

const char* wf_status_name(wf_status_t st) {
  switch (st) {
    case WF_OK: return "ok";
    case WF_ERR_FULL: return "full";
    case WF_ERR_EXISTS: return "exists";
    case WF_ERR_NOT_FOUND: return "not_found";
    case WF_ERR_INVALID: return "invalid";
    case WF_ERR_STATE: return "state";
  }
  return "?";
}

const char* wf_status_text(wf_status_t st) {
  switch (st) {
    case WF_OK: return "好";
    case WF_ERR_FULL: return "工作流最多 8 个，先删掉一个";
    case WF_ERR_EXISTS: return "这个名字已经有工作流了";
    case WF_ERR_NOT_FOUND: return "没有这个工作流";
    case WF_ERR_INVALID:
      return "参数不合法（名字 1-16 位小写字母/数字/-/_，间隔 5-1440 分钟，每日时间 0-1439）";
    case WF_ERR_STATE: return "工作流表读不回来（写了一半？）";
  }
  return "?";
}

const char* wf_trigger_name(wf_trigger_t t) {
  switch (t) {
    case WF_MANUAL: return "manual";
    case WF_EVERY: return "every";
    case WF_DAILY: return "daily";
    case WF_TRIGGER_COUNT: break;
  }
  return "?";
}

static bool text_eq(const char* a, size_t alen, const char* b) {
  const size_t blen = strlen(b);
  if (alen != blen) {
    return false;
  }
  for (size_t i = 0; i < alen; ++i) {
    char ca = a[i];
    if (ca >= 'A' && ca <= 'Z') {
      ca = (char)(ca - 'A' + 'a');
    }
    if (ca != b[i]) {
      return false;
    }
  }
  return true;
}

wf_trigger_t wf_trigger_from(const char* text, size_t len) {
  if (text == NULL) {
    return WF_TRIGGER_COUNT;
  }
  if (text_eq(text, len, "manual")) {
    return WF_MANUAL;
  }
  if (text_eq(text, len, "every")) {
    return WF_EVERY;
  }
  if (text_eq(text, len, "daily")) {
    return WF_DAILY;
  }
  return WF_TRIGGER_COUNT;
}

bool wf_name_ok(const char* name, size_t len) {
  if (name == NULL || len == 0 || len > WF_NAME_MAX) {
    return false;
  }
  if (!is_lower_alpha(name[0]) && !is_digit(name[0])) {
    return false;
  }
  for (size_t i = 1; i < len; ++i) {
    const char c = name[i];
    if (!is_lower_alpha(c) && !is_digit(c) && c != '_' && c != '-') {
      return false;
    }
  }
  return true;
}

wf_item_t* wf_find(wf_state_t* s, const char* name) {
  if (s == NULL || name == NULL) {
    return NULL;
  }
  const size_t len = str_len(name, WF_NAME_MAX + 1);
  for (int i = 0; i < WF_MAX; ++i) {
    wf_item_t* it = &s->items[i];
    if (it->used && str_len(it->name, WF_NAME_MAX + 1) == len &&
        memcmp(it->name, name, len) == 0) {
      return it;
    }
  }
  return NULL;
}

const wf_item_t* wf_find_const(const wf_state_t* s, const char* name) {
  return wf_find((wf_state_t*)s, name);
}

// ---------------------------------------------------------------------------
// scheduling
// ---------------------------------------------------------------------------

uint32_t wf_next_after(const wf_item_t* it, uint32_t now, int32_t tz) {
  if (it == NULL) {
    return 0;
  }
  if (it->trigger == WF_EVERY) {
    uint32_t step = (uint32_t)it->every_min * 60u;
    if (step == 0) {
      step = 60u;
    }
    return now + step;
  }
  if (it->trigger == WF_DAILY) {
    if (it->at_min > WF_DAY_MIN_MAX) {
      return 0;
    }
    // Shift into local seconds, do the day maths there, shift back. Doing it in
    // UTC would make 08:00 mean 00:00 in CST and nobody would notice until the
    // summary arrived before breakfast.
    const uint32_t local = now + (uint32_t)tz;
    const uint32_t day = local % 86400u;
    const uint32_t target = (uint32_t)it->at_min * 60u;
    uint32_t next_local;
    if (target > day) {
      next_local = local - day + target;
    } else {
      next_local = local - day + 86400u + target;
    }
    return next_local - (uint32_t)tz;
  }
  return 0;  // manual
}

size_t wf_due(const wf_state_t* s, uint32_t now, uint8_t* out, size_t cap) {
  if (s == NULL || out == NULL || cap == 0) {
    return 0;
  }
  size_t n = 0;
  for (uint8_t i = 0; i < WF_MAX; ++i) {
    const wf_item_t* it = &s->items[i];
    if (!it->used || !it->enabled || it->next_run == 0 || it->next_run > now) {
      continue;
    }
    // Insertion sort on the way in: the caller must run the earliest first, and
    // a table of eight makes anything cleverer a waste of bytes. Equal times
    // keep table order, so the answer is stable.
    size_t at = 0;
    while (at < n && s->items[out[at]].next_run <= it->next_run) {
      ++at;
    }
    // 表已经满了，而这一条比里面收着的都晚：它排不进前 cap 名。
    // 少了这一句，下面的 out[at] = i 会写到 out[cap] 上（n == cap 时 at 也能等于 cap），
    // 那是调用者缓冲之外的一字节。传 WF_MAX 当前撞不出来，但传小一号的缓冲就会。
    if (at >= cap) {
      continue;
    }
    size_t last = (n < cap) ? n : cap - 1;
    for (size_t k = last; k > at; --k) {
      out[k] = out[k - 1];
    }
    out[at] = i;
    if (n < cap) {
      ++n;
    }
  }
  return n;
}

static wf_status_t check_trigger(wf_trigger_t t, uint16_t every_min, uint16_t at_min) {
  if (t == WF_EVERY) {
    if (every_min < WF_EVERY_MIN_MIN || every_min > WF_EVERY_MIN_MAX) {
      return WF_ERR_INVALID;
    }
    return WF_OK;
  }
  if (t == WF_DAILY) {
    if (at_min > WF_DAY_MIN_MAX) {
      return WF_ERR_INVALID;
    }
    return WF_OK;
  }
  if (t == WF_MANUAL) {
    return WF_OK;
  }
  return WF_ERR_INVALID;
}

wf_status_t wf_create(wf_state_t* s, const char* name, const char* title, wf_trigger_t t,
                      uint16_t every_min, uint16_t at_min, uint32_t now, int32_t tz) {
  if (s == NULL || name == NULL) {
    return WF_ERR_INVALID;
  }
  const size_t len = str_len(name, WF_NAME_MAX + 2);
  if (!wf_name_ok(name, len)) {
    return WF_ERR_INVALID;
  }
  if (check_trigger(t, every_min, at_min) != WF_OK) {
    return WF_ERR_INVALID;
  }
  if (wf_find(s, name) != NULL) {
    return WF_ERR_EXISTS;
  }
  wf_item_t* slot = NULL;
  for (int i = 0; i < WF_MAX; ++i) {
    if (!s->items[i].used) {
      slot = &s->items[i];
      break;
    }
  }
  if (slot == NULL) {
    return WF_ERR_FULL;
  }
  memset(slot, 0, sizeof(*slot));
  slot->used = true;
  copy_str(slot->name, sizeof(slot->name), name, len);
  if (title != NULL) {
    copy_str(slot->title, sizeof(slot->title), title, str_len(title, WF_TITLE_MAX + 1));
  }
  slot->trigger = (uint8_t)t;
  slot->enabled = true;
  slot->every_min = every_min;
  slot->at_min = at_min;
  slot->next_run = wf_next_after(slot, now, tz);
  return WF_OK;
}

wf_status_t wf_set_trigger(wf_item_t* it, wf_trigger_t t, uint16_t every_min, uint16_t at_min,
                           uint32_t now, int32_t tz) {
  if (it == NULL) {
    return WF_ERR_INVALID;
  }
  if (check_trigger(t, every_min, at_min) != WF_OK) {
    return WF_ERR_INVALID;
  }
  it->trigger = (uint8_t)t;
  it->every_min = every_min;
  it->at_min = at_min;
  it->fails = 0;
  it->next_run = it->enabled ? wf_next_after(it, now, tz) : 0;
  return WF_OK;
}

void wf_set_enabled(wf_item_t* it, bool on, uint32_t now, int32_t tz) {
  if (it == NULL) {
    return;
  }
  it->enabled = on;
  if (!on) {
    // A disabled workflow keeps no schedule: re-enabling starts from now, so
    // turning one off for a week does not fire a week of missed runs.
    it->next_run = 0;
    return;
  }
  it->fails = 0;
  it->next_run = wf_next_after(it, now, tz);
}

wf_status_t wf_remove(wf_state_t* s, const char* name) {
  if (s == NULL || name == NULL) {
    return WF_ERR_INVALID;
  }
  wf_item_t* it = wf_find(s, name);
  if (it == NULL) {
    return WF_ERR_NOT_FOUND;
  }
  memset(it, 0, sizeof(*it));
  return WF_OK;
}

void wf_mark_run(wf_item_t* it, uint32_t started, uint32_t ended, bool ok, uint16_t bytes,
                 const char* why, int32_t tz) {
  if (it == NULL) {
    return;
  }
  wf_run_t* run = &it->runs[it->run_head];
  memset(run, 0, sizeof(*run));
  run->at = ended;
  uint32_t elapsed = (ended > started) ? (ended - started) : 0;
  if (elapsed > 65535u) {
    elapsed = 65535u;  // a run longer than 18 hours is a stuck task, not a number
  }
  run->elapsed_s = (uint16_t)elapsed;
  run->bytes = bytes;
  run->ok = ok ? 1 : 0;
  if (why != NULL) {
    copy_str(run->why, sizeof(run->why), why, str_len(why, WF_RUN_WHY_MAX + 1));
  }
  it->run_head = (uint8_t)((it->run_head + 1) % WF_RUNS_MAX);
  if (it->run_count < WF_RUNS_MAX) {
    ++it->run_count;
  }
  it->last_run = ended;
  if (ok) {
    it->fails = 0;
  } else if (it->fails < 200) {
    ++it->fails;
  }
  // A failed run waits for its next scheduled slot, never for a backoff: a daily
  // job that retried a minute after one failure would bill a whole night of model
  // calls, and a manual job must never start by itself. The retry ladder lives in
  // the sync queue, where a retry genuinely is the feature.
  it->next_run = it->enabled ? wf_next_after(it, ended, tz) : 0;
}

// ---------------------------------------------------------------------------
// reading the agent's answer out of its SSE stream
// ---------------------------------------------------------------------------

static int hex_val(char c) {
  if (c >= '0' && c <= '9') {
    return c - '0';
  }
  if (c >= 'a' && c <= 'f') {
    return c - 'a' + 10;
  }
  if (c >= 'A' && c <= 'F') {
    return c - 'A' + 10;
  }
  return -1;
}

// Writes UTF-8 for \uXXXX, combining a surrogate pair when both halves are
// present. Returns bytes written, 0 when the pair is broken (caller writes '?').
static size_t put_codepoint(uint32_t cp, char* out) {
  if (cp < 0x80) {
    out[0] = (char)cp;
    return 1;
  }
  if (cp < 0x800) {
    out[0] = (char)(0xC0 | (cp >> 6));
    out[1] = (char)(0x80 | (cp & 0x3F));
    return 2;
  }
  if (cp < 0x10000) {
    out[0] = (char)(0xE0 | (cp >> 12));
    out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[2] = (char)(0x80 | (cp & 0x3F));
    return 3;
  }
  out[0] = (char)(0xF0 | (cp >> 18));
  out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
  out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
  out[3] = (char)(0x80 | (cp & 0x3F));
  return 4;
}

// Decodes a JSON string body starting at s[*i] (just past the opening quote)
// into out[*used..cap). Returns false once out is full; *i is left on the
// closing quote (or on the byte that made it unreadable).
static bool unescape_into(const char* s, size_t len, size_t* i, char* out, size_t cap,
                          size_t* used) {
  while (*i < len) {
    const char c = s[*i];
    if (c == '"') {
      return true;
    }
    char buf[4];
    size_t n = 1;
    buf[0] = c;
    if (c == '\\') {
      if (*i + 1 >= len) {
        return false;
      }
      const char esc = s[*i + 1];
      *i += 2;
      switch (esc) {
        case 'n': buf[0] = '\n'; break;
        case 't': buf[0] = '\t'; break;
        case 'r': buf[0] = '\r'; break;
        case 'b': buf[0] = '\b'; break;
        case 'f': buf[0] = '\f'; break;
        case '"': buf[0] = '"'; break;
        case '\\': buf[0] = '\\'; break;
        case '/': buf[0] = '/'; break;
        case 'u': {
          if (*i + 4 > len) {
            return false;
          }
          int d0 = hex_val(s[*i]);
          int d1 = hex_val(s[*i + 1]);
          int d2 = hex_val(s[*i + 2]);
          int d3 = hex_val(s[*i + 3]);
          if (d0 < 0 || d1 < 0 || d2 < 0 || d3 < 0) {
            buf[0] = '?';
            break;
          }
          uint32_t cp = (uint32_t)((d0 << 12) | (d1 << 8) | (d2 << 4) | d3);
          *i += 4;
          if (cp >= 0xD800 && cp <= 0xDBFF) {
            // High half of a pair: only worth combining when the low half really
            // follows, otherwise a lone surrogate becomes one '?'.
            if (*i + 6 <= len && s[*i] == '\\' && s[*i + 1] == 'u') {
              int e0 = hex_val(s[*i + 2]);
              int e1 = hex_val(s[*i + 3]);
              int e2 = hex_val(s[*i + 4]);
              int e3 = hex_val(s[*i + 5]);
              if (e0 >= 0 && e1 >= 0 && e2 >= 0 && e3 >= 0) {
                const uint32_t low = (uint32_t)((e0 << 12) | (e1 << 8) | (e2 << 4) | e3);
                if (low >= 0xDC00 && low <= 0xDFFF) {
                  cp = 0x10000u + ((cp - 0xD800u) << 10) + (low - 0xDC00u);
                  *i += 6;
                } else {
                  cp = '?';
                }
              } else {
                cp = '?';
              }
            } else {
              cp = '?';
            }
          } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
            cp = '?';
          }
          n = put_codepoint(cp, buf);
          break;
        }
        default:
          // Unknown escape: keep the character, drop the backslash. A model
          // that writes "\. " means ".", not "\.".
          buf[0] = esc;
          break;
      }
    } else {
      ++*i;
    }
    if (*used + n > cap) {
      return false;
    }
    memcpy(out + *used, buf, n);
    *used += n;
  }
  return false;
}

size_t wf_collect_answer(const char* sse, size_t len, char* out, size_t cap, char* err,
                         size_t err_cap) {
  if (out != NULL && cap > 0) {
    out[0] = '\0';
  }
  if (err != NULL && err_cap > 0) {
    err[0] = '\0';
  }
  if (sse == NULL || len == 0 || out == NULL || cap == 0) {
    return 0;
  }
  size_t used = 0;
  bool have_err = false;
  static const char kTextTag[] = "\"t\":\"text\"";
  static const char kErrTag[] = "\"t\":\"err\"";
  static const char kDataTag[] = "\"d\":\"";
  const size_t text_tag_len = sizeof(kTextTag) - 1;
  const size_t err_tag_len = sizeof(kErrTag) - 1;
  const size_t data_tag_len = sizeof(kDataTag) - 1;

  size_t i = 0;
  while (i + data_tag_len < len) {
    if (i + text_tag_len <= len && memcmp(sse + i, kTextTag, text_tag_len) == 0) {
      i += text_tag_len;
    } else if (!have_err && i + err_tag_len <= len && memcmp(sse + i, kErrTag, err_tag_len) == 0) {
      i += err_tag_len;
      // An error frame ends the run for our purposes: find its payload, record
      // it once, and stop reading. Later text would only be the retry's.
      while (i + data_tag_len <= len && memcmp(sse + i, kDataTag, data_tag_len) != 0) {
        ++i;
      }
      if (i + data_tag_len > len) {
        break;
      }
      i += data_tag_len;
      size_t eused = 0;
      if (err != NULL && err_cap > 0) {
        (void)unescape_into(sse, len, &i, err, err_cap - 1, &eused);
        err[eused] = '\0';
      }
      have_err = true;
      return used;
    } else {
      ++i;
      continue;
    }
    while (i + data_tag_len <= len && memcmp(sse + i, kDataTag, data_tag_len) != 0) {
      // Stop at the end of this JSON frame: a "d" belonging to a later frame is
      // not this frame's payload.
      if (sse[i] == '\n') {
        break;
      }
      ++i;
    }
    if (i + data_tag_len > len || memcmp(sse + i, kDataTag, data_tag_len) != 0) {
      continue;
    }
    i += data_tag_len;
    const size_t room = cap - 1 - used;
    // `used` here is the segment's own cursor: the pointer is already shifted, so
    // summing them would write past the end (this was a real crash).
    size_t wrote = 0;
    const bool complete = unescape_into(sse, len, &i, out + used, room, &wrote);
    used += wrote;
    if (!complete && used >= cap - 1) {
      // Full: stop. The caller can compare used vs cap-1 to see the cut, and a
      // half answer is still better than none.
      break;
    }
  }
  out[used] = '\0';
  return used;
}

// ---------------------------------------------------------------------------
// persistence
// ---------------------------------------------------------------------------

typedef struct {
  char* out;
  size_t cap;
  size_t used;
  bool overflow;
} wf_out_t;

static void out_put(wf_out_t* o, const char* s, size_t len) {
  if (o->overflow) {
    return;
  }
  if (o->used + len > o->cap) {
    o->overflow = true;
    return;
  }
  if (len > 0) {
    memcpy(o->out + o->used, s, len);
    o->used += len;
  }
}

static void out_str(wf_out_t* o, const char* s) { out_put(o, s, strlen(s)); }

static void out_num(wf_out_t* o, unsigned long v) {
  char buf[24];
  size_t n = 0;
  if (v == 0) {
    buf[n++] = '0';
  } else {
    char rev[24];
    size_t r = 0;
    while (v > 0 && r < sizeof(rev)) {
      rev[r++] = (char)('0' + (v % 10));
      v /= 10;
    }
    while (r > 0) {
      buf[n++] = rev[--r];
    }
  }
  out_put(o, buf, n);
}

static unsigned long wf_run_total(const wf_state_t* s) {
  unsigned long total = 0;
  for (int i = 0; i < WF_MAX; ++i) {
    if (s->items[i].used) {
      total += s->items[i].run_count;
    }
  }
  return total;
}

size_t wf_serialize(const wf_state_t* s, char* out, size_t cap) {
  if (out == NULL || cap == 0) {
    return 0;
  }
  out[0] = '\0';
  if (s == NULL) {
    return 0;
  }
  unsigned long wf_total = 0;
  for (int i = 0; i < WF_MAX; ++i) {
    if (s->items[i].used) {
      ++wf_total;
    }
  }
  wf_out_t o = {out, cap - 1, 0, false};
  out_str(&o, "W1|");
  out_num(&o, wf_total);
  out_put(&o, "|", 1);
  out_num(&o, wf_run_total(s));
  out_put(&o, "\n", 1);
  for (int i = 0; i < WF_MAX && !o.overflow; ++i) {
    const wf_item_t* it = &s->items[i];
    if (!it->used) {
      continue;
    }
    out_str(&o, "W|");
    out_str(&o, it->name);
    out_put(&o, "|", 1);
    out_str(&o, wf_trigger_name((wf_trigger_t)it->trigger));
    out_put(&o, "|", 1);
    out_num(&o, it->enabled ? 1u : 0u);
    out_put(&o, "|", 1);
    out_num(&o, it->every_min);
    out_put(&o, "|", 1);
    out_num(&o, it->at_min);
    out_put(&o, "|", 1);
    out_num(&o, it->prompt_bytes);
    out_put(&o, "|", 1);
    out_num(&o, it->next_run);
    out_put(&o, "|", 1);
    out_num(&o, it->last_run);
    out_put(&o, "|", 1);
    out_num(&o, it->fails);
    out_put(&o, "|", 1);
    out_str(&o, it->title);  // last field: a | in the title is harmless
    out_put(&o, "\n", 1);

    // Runs oldest first, so replaying the file rebuilds the ring in order.
    for (uint8_t k = 0; k < it->run_count && !o.overflow; ++k) {
      const uint8_t idx = (uint8_t)((it->run_head + WF_RUNS_MAX - it->run_count + k) % WF_RUNS_MAX);
      const wf_run_t* r = &it->runs[idx];
      out_str(&o, "R|");
      out_str(&o, it->name);
      out_put(&o, "|", 1);
      out_num(&o, r->at);
      out_put(&o, "|", 1);
      out_num(&o, r->elapsed_s);
      out_put(&o, "|", 1);
      out_num(&o, r->bytes);
      out_put(&o, "|", 1);
      out_num(&o, r->ok ? 1u : 0u);
      out_put(&o, "|", 1);
      out_str(&o, r->why);
      out_put(&o, "\n", 1);
    }
  }
  if (o.overflow) {
    out[0] = '\0';  // all or nothing: a half index replays as a lie
    return 0;
  }
  out[o.used] = '\0';
  return o.used;
}

typedef struct {
  size_t at;
  size_t len;
} wf_span_t;

static size_t wf_split(const char* line, size_t len, wf_span_t* out, size_t max) {
  size_t n = 0;
  size_t start = 0;
  for (size_t i = 0; i <= len; ++i) {
    if (i == len || line[i] == '|') {
      if (n + 1 == max) {
        // The last field eats the rest of the line: a | inside a title or a run
        // reason must not shift the fields before it.
        out[n].at = start;
        out[n].len = len - start;
        return n + 1;
      }
      if (n < max) {
        out[n].at = start;
        out[n].len = i - start;
        ++n;
      }
      start = i + 1;
    }
  }
  return n;
}

static bool span_num(const char* line, const wf_span_t* sp, unsigned long* out) {
  if (sp->len == 0) {
    return false;
  }
  unsigned long v = 0;
  for (size_t i = 0; i < sp->len; ++i) {
    const char c = line[sp->at + i];
    if (!is_digit(c)) {
      return false;
    }
    v = v * 10u + (unsigned long)(c - '0');
    if (v > 4000000000ul) {
      return false;
    }
  }
  *out = v;
  return true;
}

wf_status_t wf_parse(wf_state_t* s, const char* text, size_t len, char* why, size_t why_cap) {
  if (why != NULL && why_cap > 0) {
    why[0] = '\0';
  }
  if (s == NULL || text == NULL) {
    return WF_ERR_INVALID;
  }
  wf_init(s);
  // 写到一半断电会留下不以 \n 结尾的文件：那时最后一条工单只写了一半，按行读
  // 会把半行当完整记录收下。
  if (len == 0 || text[len - 1] != '\n') {
    copy_str(why, why_cap, "索引最后一行没写完", strlen("索引最后一行没写完"));
    return WF_ERR_STATE;
  }
  size_t pos = 0;
  while (pos < len && text[pos] != '\n') {
    ++pos;
  }
  // A header that never ends is a cut file, not an empty one: say so instead of
  // pretending the table was simply empty.
  if (pos >= len) {
    copy_str(why, why_cap, "不是 W1 索引", strlen("不是 W1 索引"));
    return WF_ERR_STATE;
  }
  const char* head = text;
  const size_t head_len = pos;
  ++pos;  // skip '\n'
  wf_span_t hf[4];
  unsigned long wf_count = 0;
  unsigned long run_count = 0;
  unsigned long lines = 0;
  unsigned long seen_wf = 0;
  unsigned long seen_runs = 0;
  if (wf_split(head, head_len, hf, 4) != 3 || hf[0].len != 2 || memcmp(head + hf[0].at, "W1", 2) != 0) {
    goto bad;
  }
  if (!span_num(head, &hf[1], &wf_count) || !span_num(head, &hf[2], &run_count)) {
    goto bad;
  }
  if (wf_count > WF_MAX) {
    goto bad;
  }
  while (pos < len) {
    size_t end = pos;
    while (end < len && text[end] != '\n') {
      ++end;
    }
    const char* line = text + pos;
    const size_t line_len = end - pos;
    pos = (end < len) ? end + 1 : len;
    if (line_len == 0) {
      continue;
    }
    ++lines;
    // The field cap depends on the line type: W has 11 fields, R has 7. Splitting
    // both with 11 made every R line look like it had a trailing empty field,
    // which is exactly how this parser refused its own output.
    const bool is_w = line_len >= 2 && line[0] == 'W' && line[1] == '|';
    const bool is_r = line_len >= 2 && line[0] == 'R' && line[1] == '|';
    if (!is_w && !is_r) {
      goto bad;
    }
    const size_t want = is_w ? 11 : 7;
    wf_span_t f[11];
    const size_t fields = wf_split(line, line_len, f, want);
    if (fields != want) {
      goto bad;
    }
    if (is_w) {
      wf_item_t* it = NULL;
      for (int i = 0; i < WF_MAX; ++i) {
        if (!s->items[i].used) {
          it = &s->items[i];
          break;
        }
      }
      if (it == NULL) {
        goto bad;
      }
      memset(it, 0, sizeof(*it));
      it->used = true;
      copy_str(it->name, sizeof(it->name), line + f[1].at, f[1].len);
      const wf_trigger_t t = wf_trigger_from(line + f[2].at, f[2].len);
      if (t == WF_TRIGGER_COUNT || !wf_name_ok(it->name, str_len(it->name, WF_NAME_MAX + 1))) {
        goto bad;
      }
      it->trigger = (uint8_t)t;
      unsigned long v = 0;
      if (!span_num(line, &f[3], &v)) {
        goto bad;
      }
      it->enabled = v != 0;
      if (!span_num(line, &f[4], &v) || v > 65535ul) {
        goto bad;
      }
      it->every_min = (uint16_t)v;
      if (!span_num(line, &f[5], &v) || v > 65535ul) {
        goto bad;
      }
      it->at_min = (uint16_t)v;
      if (!span_num(line, &f[6], &v) || v > 65535ul) {
        goto bad;
      }
      it->prompt_bytes = (uint16_t)v;
      if (!span_num(line, &f[7], &v)) {
        goto bad;
      }
      it->next_run = (uint32_t)v;
      if (!span_num(line, &f[8], &v)) {
        goto bad;
      }
      it->last_run = (uint32_t)v;
      if (!span_num(line, &f[9], &v) || v > 200ul) {
        goto bad;
      }
      it->fails = (uint8_t)v;
      copy_str(it->title, sizeof(it->title), line + f[10].at, f[10].len);
      ++seen_wf;
      continue;
    }
    if (is_r) {
      wf_item_t* it = NULL;
      for (int i = 0; i < WF_MAX; ++i) {
        const size_t nlen = str_len(s->items[i].name, WF_NAME_MAX + 1);
        if (s->items[i].used && nlen == f[1].len &&
            memcmp(s->items[i].name, line + f[1].at, nlen) == 0) {
          it = &s->items[i];
          break;
        }
      }
      if (it == NULL || it->run_count >= WF_RUNS_MAX) {
        goto bad;
      }
      wf_run_t* r = &it->runs[it->run_head];
      memset(r, 0, sizeof(*r));
      unsigned long v = 0;
      if (!span_num(line, &f[2], &v)) {
        goto bad;
      }
      r->at = (uint32_t)v;
      if (!span_num(line, &f[3], &v) || v > 65535ul) {
        goto bad;
      }
      r->elapsed_s = (uint16_t)v;
      if (!span_num(line, &f[4], &v) || v > 65535ul) {
        goto bad;
      }
      r->bytes = (uint16_t)v;
      if (!span_num(line, &f[5], &v)) {
        goto bad;
      }
      r->ok = v != 0;
      copy_str(r->why, sizeof(r->why), line + f[6].at, f[6].len);
      it->run_head = (uint8_t)((it->run_head + 1) % WF_RUNS_MAX);
      ++it->run_count;
      ++seen_runs;
      continue;
    }
    goto bad;
  }
  if (seen_wf != wf_count || seen_runs != run_count || lines != wf_count + run_count) {
    copy_str(why, why_cap, "行数对不上（写了一半？）", strlen("行数对不上（写了一半？）"));
    goto bad;
  }
  return WF_OK;

bad:
  wf_init(s);
  if (why != NULL && why_cap > 0 && why[0] == '\0') {
    copy_str(why, why_cap, "工作流索引读不回来", strlen("工作流索引读不回来"));
  }
  return WF_ERR_STATE;
}
