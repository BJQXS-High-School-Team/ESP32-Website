#include "sync_core.h"

#include <stdio.h>
#include <string.h>

// ---------------------------------------------------------------------------
// 名字与文案
// ---------------------------------------------------------------------------

static const char* kActionNames[SYNC_ACTION_COUNT] = {
    "skip", "push", "pull", "conflict", "delete-local", "delete-remote",
};

static const char* kOpNames[SYNC_OP_COUNT] = {
    "push", "pull", "delete-remote", "delete-local",
};

static const char* kStatusNames[] = {
    "ok", "full", "exists", "not-found", "invalid", "quota", "too-big", "state",
};

const char* sync_action_name(sync_action_t a) {
  if ((int)a < 0 || a >= SYNC_ACTION_COUNT) return "?";
  return kActionNames[a];
}

const char* sync_op_name(sync_op_t op) {
  if ((int)op < 0 || op >= SYNC_OP_COUNT) return "?";
  return kOpNames[op];
}

const char* sync_status_name(sync_status_t st) {
  if ((int)st < 0 || (size_t)st >= sizeof(kStatusNames) / sizeof(kStatusNames[0])) return "?";
  return kStatusNames[st];
}

const char* sync_status_text(sync_status_t st) {
  switch (st) {
    case SYNC_OK: return "可以同步了";
    case SYNC_ERR_FULL: return "同步表满了（最多 32 条记录）";
    case SYNC_ERR_EXISTS: return "这条已经在同步表里了";
    case SYNC_ERR_NOT_FOUND: return "同步表里没有这条";
    case SYNC_ERR_INVALID: return "记录名不合法（小写字母、数字和 _ . -）";
    case SYNC_ERR_QUOTA: return "云端配额用完了，先删掉一些数据";
    case SYNC_ERR_TOO_BIG: return "这一条太大了（单条最多 64 KB）";
    case SYNC_ERR_STATE: return "同步状态读不回来，先重新同步一次";
    default: return "未知的同步状态";
  }
}

// ---------------------------------------------------------------------------
// 基础
// ---------------------------------------------------------------------------

static void copy_str(char* dst, size_t cap, const char* src, size_t len) {
  if (cap == 0) return;
  size_t take = len;
  if (take >= cap) take = cap - 1;
  // 不要把 UTF-8 字符截成半个
  if (take < len) {
    while (take > 0 && ((unsigned char)src[take] & 0xC0) == 0x80) --take;
  }
  memcpy(dst, src, take);
  dst[take] = '\0';
}

void sync_init(sync_state_t* s) {
  if (s == NULL) return;
  memset(s, 0, sizeof(*s));
}

void sync_queue_init(sync_queue_t* q) {
  if (q == NULL) return;
  memset(q, 0, sizeof(*q));
}

bool sync_name_ok(const char* name, size_t len) {
  if (name == NULL || len == 0 || len > SYNC_NAME_MAX) return false;
  for (size_t i = 0; i < len; ++i) {
    const unsigned char c = (unsigned char)name[i];
    const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.' ||
                    c == '-';
    if (!ok) return false;
  }
  // 首字符：小写字母或数字。以 . 开头会被当成隐藏文件，以 - 开头在命令行里像选项。
  const unsigned char f = (unsigned char)name[0];
  return (f >= 'a' && f <= 'z') || (f >= '0' && f <= '9');
}

sync_record_t* sync_find(sync_state_t* s, const char* key, size_t len) {
  if (s == NULL || key == NULL || len == 0 || len > SYNC_NAME_MAX) return NULL;
  for (int i = 0; i < SYNC_MAX_RECORDS; ++i) {
    sync_record_t* r = &s->items[i];
    if (!r->used) continue;
    if (strlen(r->key) == len && memcmp(r->key, key, len) == 0) return r;
  }
  return NULL;
}

const sync_record_t* sync_find_const(const sync_state_t* s, const char* key, size_t len) {
  return sync_find((sync_state_t*)s, key, len);
}

bool sync_key_taken(const sync_state_t* s, const char* key, size_t len) {
  return sync_find_const(s, key, len) != NULL;
}

sync_status_t sync_upsert(sync_state_t* s, const char* key, size_t len, sync_record_t** out) {
  if (s == NULL || key == NULL || !sync_name_ok(key, len)) return SYNC_ERR_INVALID;
  sync_record_t* r = sync_find(s, key, len);
  if (r != NULL) {
    if (out != NULL) *out = r;
    return SYNC_OK;
  }
  for (int i = 0; i < SYNC_MAX_RECORDS; ++i) {
    sync_record_t* slot = &s->items[i];
    if (slot->used) continue;
    memset(slot, 0, sizeof(*slot));
    slot->used = true;
    copy_str(slot->key, sizeof(slot->key), key, len);
    ++s->count;
    if (out != NULL) *out = slot;
    return SYNC_OK;
  }
  return SYNC_ERR_FULL;
}

// ---------------------------------------------------------------------------
// 决定表
// ---------------------------------------------------------------------------

// 唯一一条"该做什么"的规则。所有分支都只读 r，不读时钟——时钟不准的板子上，
// 拿 now 当依据只会让两台设备互相覆盖。
sync_action_t sync_decide(const sync_record_t* r) {
  if (r == NULL || !r->used) return SYNC_SKIP;

  // 两边都删了：这条已经结束，只剩一个记号等着被清掉。
  if (r->local_deleted && r->remote_deleted) return SYNC_SKIP;

  // 本地删了，远端还在：把删除推上去；但远端如果在那之后又改过，说明别的设备
  // 还在这上面干活，先拉回来让人看见（删掉别人的新改动是最坏的结果）。
  if (r->local_deleted) {
    if (r->remote_hash == 0) return SYNC_SKIP;
    if (r->remote_mtime > r->local_mtime) return SYNC_PULL;
    return SYNC_DELETE_REMOTE;
  }

  // 远端删了，本地还在：对称处理。
  if (r->remote_deleted) {
    if (r->local_hash == 0) return SYNC_SKIP;
    if (r->local_mtime > r->remote_mtime) return SYNC_PUSH;
    return SYNC_DELETE_LOCAL;
  }

  const bool has_local = r->local_hash != 0;
  const bool has_remote = r->remote_hash != 0;
  if (!has_local && !has_remote) return SYNC_SKIP;
  if (!has_remote) return SYNC_PUSH;
  if (!has_local) return SYNC_PULL;
  if (r->local_hash == r->remote_hash) return SYNC_SKIP;

  // 内容不同。只有"上次同步之后两边都变了"才算冲突；base_hash 为 0 表示从没
  // 同步过，那么两边各自独立存在，同样是冲突。
  const bool local_changed = (r->base_hash == 0) || (r->local_hash != r->base_hash);
  const bool remote_changed = (r->base_hash == 0) || (r->remote_hash != r->base_hash);
  if (!remote_changed) return SYNC_PUSH;
  if (!local_changed) return SYNC_PULL;
  return SYNC_CONFLICT;
}

size_t sync_plan(const sync_state_t* s, sync_action_t* actions, const char** keys, size_t cap) {
  if (s == NULL || actions == NULL || keys == NULL || cap == 0) return 0;

  // 按 key 排序输出：同样的状态永远得到同样顺序的计划，日志才可比。
  int order[SYNC_MAX_RECORDS];
  int n = 0;
  for (int i = 0; i < SYNC_MAX_RECORDS; ++i) {
    if (s->items[i].used) order[n++] = i;
  }
  for (int i = 1; i < n; ++i) {
    const int cur = order[i];
    int j = i - 1;
    while (j >= 0 && strcmp(s->items[order[j]].key, s->items[cur].key) > 0) {
      order[j + 1] = order[j];
      --j;
    }
    order[j + 1] = cur;
  }

  size_t out = 0;
  for (int i = 0; i < n && out < cap; ++i) {
    const sync_record_t* r = &s->items[order[i]];
    const sync_action_t a = sync_decide(r);
    if (a == SYNC_SKIP) continue;
    actions[out] = a;
    keys[out] = r->key;
    ++out;
  }
  return out;
}

bool sync_conflict_name(const sync_record_t* r, char* out, size_t cap) {
  if (r == NULL || out == NULL || cap == 0) return false;
  // base36 让存档名短且能排序；冲突名必须一眼看出是"哪一条的存档"。
  char stamp[16];
  uint32_t v = r->remote_mtime ? r->remote_mtime : r->local_mtime;
  int i = 0;
  do {
    const uint32_t d = v % 36u;
    stamp[i++] = (char)(d < 10u ? ('0' + d) : ('a' + (d - 10u)));
    v /= 36u;
  } while (v != 0 && i < (int)sizeof(stamp) - 1);
  // 反转
  for (int a = 0, b = i - 1; a < b; ++a, --b) {
    const char t = stamp[a];
    stamp[a] = stamp[b];
    stamp[b] = t;
  }
  stamp[i] = '\0';
  const size_t key_len = strlen(r->key);
  if (key_len + 10 + (size_t)i + 1 > cap) return false;
  memcpy(out, r->key, key_len);
  memcpy(out + key_len, "@conflict-", 10);
  memcpy(out + key_len + 10, stamp, (size_t)i);
  out[key_len + 10 + (size_t)i] = '\0';
  return true;
}

sync_status_t sync_check_push(uint32_t bytes, uint32_t used) {
  if (bytes > SYNC_RECORD_BYTES) return SYNC_ERR_TOO_BIG;
  if (used > SYNC_TOTAL_BYTES) return SYNC_ERR_QUOTA;
  if (bytes > SYNC_TOTAL_BYTES - used) return SYNC_ERR_QUOTA;
  return SYNC_OK;
}

// ---------------------------------------------------------------------------
// 离线队列
// ---------------------------------------------------------------------------

sync_status_t sync_queue_add(sync_queue_t* q, sync_op_t op, const char* key, size_t len,
                             uint32_t hash) {
  if (q == NULL || key == NULL || !sync_name_ok(key, len)) return SYNC_ERR_INVALID;
  if ((int)op < 0 || op >= SYNC_OP_COUNT) return SYNC_ERR_INVALID;

  // 同一条记录已经在队里：改成新的动作，并且当作没试过（它要的是最新状态，
  // 不是"上次那个动作再试一次"）。
  for (int i = 0; i < SYNC_QUEUE_MAX; ++i) {
    sync_job_t* j = &q->jobs[i];
    if (!j->used) continue;
    if (strlen(j->key) == len && memcmp(j->key, key, len) == 0) {
      j->op = (uint8_t)op;
      j->hash = hash;
      j->attempts = 0;
      j->next_try = 0;
      return SYNC_OK;
    }
  }
  for (int i = 0; i < SYNC_QUEUE_MAX; ++i) {
    sync_job_t* j = &q->jobs[i];
    if (j->used) continue;
    memset(j, 0, sizeof(*j));
    j->used = true;
    j->op = (uint8_t)op;
    j->hash = hash;
    copy_str(j->key, sizeof(j->key), key, len);
    ++q->count;
    return SYNC_OK;
  }
  return SYNC_ERR_FULL;
}

size_t sync_queue_due(const sync_queue_t* q, uint32_t now, sync_job_t* out, size_t cap) {
  if (q == NULL || out == NULL || cap == 0) return 0;
  size_t n = 0;
  for (int i = 0; i < SYNC_QUEUE_MAX && n < cap; ++i) {
    const sync_job_t* j = &q->jobs[i];
    if (!j->used) continue;
    if (j->next_try != 0 && j->next_try > now) continue;
    out[n++] = *j;
  }
  return n;
}

bool sync_queue_done(sync_queue_t* q, const char* key, size_t len) {
  if (q == NULL || key == NULL) return false;
  for (int i = 0; i < SYNC_QUEUE_MAX; ++i) {
    sync_job_t* j = &q->jobs[i];
    if (!j->used) continue;
    if (strlen(j->key) != len || memcmp(j->key, key, len) != 0) continue;
    memset(j, 0, sizeof(*j));
    if (q->count > 0) --q->count;
    return true;
  }
  return false;
}

sync_status_t sync_queue_retry(sync_queue_t* q, const char* key, size_t len, uint32_t now) {
  if (q == NULL || key == NULL) return SYNC_ERR_INVALID;
  for (int i = 0; i < SYNC_QUEUE_MAX; ++i) {
    sync_job_t* j = &q->jobs[i];
    if (!j->used) continue;
    if (strlen(j->key) != len || memcmp(j->key, key, len) != 0) continue;
    if (j->attempts >= SYNC_RETRY_MAX) {
      // 放弃要说得出来：留在队里反复失败，比丢掉更糟（每次开机都卡在同一条）。
      memset(j, 0, sizeof(*j));
      if (q->count > 0) --q->count;
      return SYNC_ERR_STATE;
    }
    ++j->attempts;
    // 5s, 10s, 20s, 40s, 80s：断网恢复后不该等一分钟才重试第一次。
    uint32_t wait = 5u;
    for (uint8_t k = 1; k < j->attempts; ++k) wait *= 2u;
    if (wait > 300u) wait = 300u;
    j->next_try = now + wait;
    return SYNC_OK;
  }
  return SYNC_ERR_NOT_FOUND;
}

size_t sync_queue_pending(const sync_queue_t* q) {
  if (q == NULL) return 0;
  size_t n = 0;
  for (int i = 0; i < SYNC_QUEUE_MAX; ++i) {
    if (q->jobs[i].used) ++n;
  }
  return n;
}

// ---------------------------------------------------------------------------
// 导出与落盘
// ---------------------------------------------------------------------------

// 一次写成一个整体，或者一行都不写。
//
// 早先这里是"装不下的那一段跳过，其余照写"，结果是小缓冲区里留下半行
// （cap=8 时正好写出 "queued " 而没有数字）。用户会把这样的文件当成
// 一份完整备份，所以现在装不下就整份作废。
typedef struct {
  char* out;
  size_t cap;
  size_t used;
  bool overflow;
} sync_out_t;

static void ob_put(sync_out_t* o, const char* text) {
  if (o->overflow || o->out == NULL || o->cap == 0) return;
  const size_t len = strlen(text);
  if (o->used + len + 1 > o->cap) {
    o->overflow = true;
    return;
  }
  memcpy(o->out + o->used, text, len);
  o->used += len;
  o->out[o->used] = '\0';
}

static void ob_num(sync_out_t* o, unsigned long v) {
  char buf[24];
  snprintf(buf, sizeof(buf), "%lu", v);
  ob_put(o, buf);
}

static size_t ob_finish(sync_out_t* o) {
  if (o->overflow) {
    if (o->out != NULL && o->cap > 0) o->out[0] = '\0';
    return 0;
  }
  return o->used;
}

size_t sync_export(const sync_state_t* s, const sync_queue_t* q, char* out, size_t cap) {
  if (out == NULL || cap == 0) return 0;
  out[0] = '\0';
  if (s == NULL) return 0;
  sync_out_t o = {out, cap, 0, false};

  ob_put(&o, "# 数据导出：每行一条记录，本地/远端/上次同步的 hash 都在\n");
  ob_put(&o, "records ");
  ob_num(&o, s->count);
  ob_put(&o, " bytes ");
  ob_num(&o, s->total_bytes);
  ob_put(&o, " last-sync ");
  ob_num(&o, s->last_sync);
  ob_put(&o, "\n");

  int order[SYNC_MAX_RECORDS];
  int n = 0;
  for (int i = 0; i < SYNC_MAX_RECORDS; ++i) {
    if (s->items[i].used) order[n++] = i;
  }
  for (int i = 1; i < n; ++i) {
    const int cur = order[i];
    int j = i - 1;
    while (j >= 0 && strcmp(s->items[order[j]].key, s->items[cur].key) > 0) {
      order[j + 1] = order[j];
      --j;
    }
    order[j + 1] = cur;
  }
  for (int i = 0; i < n; ++i) {
    const sync_record_t* r = &s->items[order[i]];
    ob_put(&o, "R ");
    ob_put(&o, r->key);
    ob_put(&o, " action=");
    ob_put(&o, sync_action_name(sync_decide(r)));
    ob_put(&o, " local=");
    ob_num(&o, r->local_hash);
    ob_put(&o, " remote=");
    ob_num(&o, r->remote_hash);
    ob_put(&o, " base=");
    ob_num(&o, r->base_hash);
    ob_put(&o, " bytes=");
    ob_num(&o, r->bytes);
    if (r->local_deleted) ob_put(&o, " local-deleted");
    if (r->remote_deleted) ob_put(&o, " remote-deleted");
    ob_put(&o, "\n");
  }

  if (q != NULL) {
    ob_put(&o, "queued ");
    ob_num(&o, sync_queue_pending(q));
    ob_put(&o, "\n");
    for (int i = 0; i < SYNC_QUEUE_MAX; ++i) {
      const sync_job_t* j = &q->jobs[i];
      if (!j->used) continue;
      ob_put(&o, "Q ");
      ob_put(&o, sync_op_name((sync_op_t)j->op));
      ob_put(&o, " ");
      ob_put(&o, j->key);
      ob_put(&o, "\n");
    }
  }
  return ob_finish(&o);
}

size_t sync_serialize(const sync_state_t* s, const sync_queue_t* q, char* out, size_t cap) {
  if (s == NULL || out == NULL || cap == 0) return 0;
  sync_out_t o = {out, cap, 0, false};
  out[0] = '\0';

  const size_t jobs = (q != NULL) ? sync_queue_pending(q) : 0;
  ob_put(&o, "S1|");
  ob_num(&o, s->count);
  ob_put(&o, "|");
  ob_num(&o, jobs);
  ob_put(&o, "|");
  ob_num(&o, s->last_sync);
  ob_put(&o, "|");
  ob_num(&o, s->total_bytes);
  ob_put(&o, "\n");

  char line[192];
  for (int i = 0; i < SYNC_MAX_RECORDS; ++i) {
    const sync_record_t* r = &s->items[i];
    if (!r->used) continue;
    snprintf(line, sizeof(line), "R|%s|%lu|%lu|%lu|%lu|%lu|%lu|%d%d|%ld\n", r->key,
             (unsigned long)r->local_hash, (unsigned long)r->remote_hash,
             (unsigned long)r->base_hash, (unsigned long)r->local_mtime,
             (unsigned long)r->remote_mtime, (unsigned long)r->bytes, r->local_deleted ? 1 : 0,
             r->remote_deleted ? 1 : 0, (long)r->remote_version);
    ob_put(&o, line);
  }
  if (q != NULL) {
    for (int i = 0; i < SYNC_QUEUE_MAX; ++i) {
      const sync_job_t* j = &q->jobs[i];
      if (!j->used) continue;
      snprintf(line, sizeof(line), "Q|%s|%s|%lu|%u|%lu\n", sync_op_name((sync_op_t)j->op), j->key,
               (unsigned long)j->hash, (unsigned)j->attempts, (unsigned long)j->next_try);
      ob_put(&o, line);
    }
  }
  return ob_finish(&o);
}

typedef struct {
  size_t at;
  size_t len;
} sync_span_t;

static size_t split_line(const char* line, size_t len, sync_span_t* out, size_t max) {
  size_t n = 0;
  size_t start = 0;
  for (size_t i = 0; i <= len; ++i) {
    if (i == len || line[i] == '|') {
      if (n < max) {
        out[n].at = start;
        out[n].len = i - start;
      }
      ++n;
      start = i + 1;
    }
  }
  return n;
}

static bool span_num(const char* line, sync_span_t sp, unsigned long* out) {
  if (sp.len == 0 || sp.len > 19) return false;
  unsigned long v = 0;
  for (size_t i = 0; i < sp.len; ++i) {
    const char c = line[sp.at + i];
    if (c < '0' || c > '9') return false;
    v = v * 10u + (unsigned long)(c - '0');
  }
  *out = v;
  return true;
}

static void set_why(char* why, size_t cap, const char* text) {
  if (why == NULL || cap == 0) return;
  copy_str(why, cap, text, strlen(text));
}

sync_status_t sync_parse(const char* text, size_t len, sync_state_t* s, sync_queue_t* q,
                         char* why, size_t why_cap) {
  if (s == NULL) return SYNC_ERR_INVALID;
  sync_init(s);
  if (q != NULL) sync_queue_init(q);
  if (text == NULL || len == 0) {
    set_why(why, why_cap, "同步状态是空的");
    return SYNC_ERR_STATE;
  }
  // 行式格式：写完的状态文件必然以 \n 结尾。注意 `SyncStore` 导入包时会只喂头部
  // （到 "#BODIES\n" 之前），那一段的最后一个字节同样是 \n，所以这条不误伤。
  if (text[len - 1] != '\n') {
    set_why(why, why_cap, "状态文件最后一行没写完（写到一半断电？）");
    return SYNC_ERR_STATE;
  }

  size_t pos = 0;
  bool header = false;
  unsigned long want_records = 0;
  unsigned long want_jobs = 0;
  unsigned long seen_records = 0;
  unsigned long seen_jobs = 0;

  while (pos < len) {
    size_t end = pos;
    while (end < len && text[end] != '\n') ++end;
    const size_t line_len = end - pos;
    const char* line = text + pos;

    if (line_len > 0) {
      sync_span_t f[12];
      const size_t n = split_line(line, line_len, f, 12);
      if (n == 0 || f[0].len == 0) {
        // 空行忽略
      } else if (line[f[0].at] == 'S') {
        if (n != 5) {
          set_why(why, why_cap, "同步状态头字段数不对");
          goto bad;
        }
        unsigned long last_sync = 0;
        unsigned long total_bytes = 0;
        if (!span_num(line, f[1], &want_records) || !span_num(line, f[2], &want_jobs) ||
            !span_num(line, f[3], &last_sync) || !span_num(line, f[4], &total_bytes)) {
          set_why(why, why_cap, "同步状态头里有不是数字的东西");
          goto bad;
        }
        s->last_sync = (uint32_t)last_sync;
        s->total_bytes = (uint32_t)total_bytes;
        header = true;
      } else if (line[f[0].at] == 'R') {
        // 9 个字段是加 remote_version 之前写的旧文件，读成 0 就是了；11 个以上
        // 说明这份文件来自更未来的版本，拒绝比猜安全。
        if (!header || (n != 9 && n != 10)) {
          set_why(why, why_cap, "记录行字段数不对");
          goto bad;
        }
        char key[SYNC_NAME_MAX + 1];
        copy_str(key, sizeof(key), line + f[1].at, f[1].len);
        unsigned long lh = 0, rh = 0, bh = 0, lm = 0, rm = 0, by = 0;
        if (!span_num(line, f[2], &lh) || !span_num(line, f[3], &rh) || !span_num(line, f[4], &bh) ||
            !span_num(line, f[5], &lm) || !span_num(line, f[6], &rm) || !span_num(line, f[7], &by) ||
            f[8].len != 2) {
          set_why(why, why_cap, "记录行里的数字读不出来");
          goto bad;
        }
        sync_record_t* r = NULL;
        const sync_status_t st = sync_upsert(s, key, strlen(key), &r);
        if (st != SYNC_OK) {
          set_why(why, why_cap, sync_status_text(st));
          goto bad;
        }
        r->local_hash = (uint32_t)lh;
        r->remote_hash = (uint32_t)rh;
        r->base_hash = (uint32_t)bh;
        r->local_mtime = (uint32_t)lm;
        r->remote_mtime = (uint32_t)rm;
        r->bytes = (uint32_t)by;
        r->local_deleted = line[f[8].at] == '1';
        r->remote_deleted = line[f[8].at + 1] == '1';
        if (n == 10) {
          unsigned long rv = 0;
          if (!span_num(line, f[9], &rv)) {
            set_why(why, why_cap, "记录行里的版本号读不出来");
            goto bad;
          }
          r->remote_version = (int32_t)rv;
        }
        ++seen_records;
      } else if (line[f[0].at] == 'Q' && q != NULL) {
        if (!header || n != 6) {
          set_why(why, why_cap, "队列行字段数不对");
          goto bad;
        }
        char op_name[16];
        char key[SYNC_NAME_MAX + 1];
        copy_str(op_name, sizeof(op_name), line + f[1].at, f[1].len);
        copy_str(key, sizeof(key), line + f[2].at, f[2].len);
        unsigned long hash = 0, next = 0;
        if (!span_num(line, f[3], &hash) || !span_num(line, f[5], &next) || f[4].len == 0 ||
            f[4].len > 3) {
          set_why(why, why_cap, "队列行里的数字读不出来");
          goto bad;
        }
        sync_op_t op = SYNC_OP_COUNT;
        for (int i = 0; i < SYNC_OP_COUNT; ++i) {
          if (strcmp(kOpNames[i], op_name) == 0) op = (sync_op_t)i;
        }
        if (op == SYNC_OP_COUNT) {
          set_why(why, why_cap, "队列里有个不认识的动作");
          goto bad;
        }
        const sync_status_t st = sync_queue_add(q, op, key, strlen(key), (uint32_t)hash);
        if (st != SYNC_OK) {
          set_why(why, why_cap, sync_status_text(st));
          goto bad;
        }
        sync_job_t* j = NULL;
        for (int i = 0; i < SYNC_QUEUE_MAX; ++i) {
          if (q->jobs[i].used && strlen(q->jobs[i].key) == strlen(key) &&
              memcmp(q->jobs[i].key, key, strlen(key)) == 0) {
            j = &q->jobs[i];
          }
        }
        if (j != NULL) {
          unsigned long attempts = 0;
          if (span_num(line, f[4], &attempts)) j->attempts = (uint8_t)attempts;
          j->next_try = (uint32_t)next;
        }
        ++seen_jobs;
      } else {
        set_why(why, why_cap, "同步状态里有不认识的行");
        goto bad;
      }
    }
    pos = end + 1;
  }

  if (!header) {
    set_why(why, why_cap, "没有状态头");
    goto bad;
  }
  if (seen_records != want_records) {
    set_why(why, why_cap, "记录条数对不上（写了一半？）");
    goto bad;
  }
  if (q != NULL && seen_jobs != want_jobs) {
    set_why(why, why_cap, "队列条数对不上（写了一半？）");
    goto bad;
  }
  return SYNC_OK;

bad:
  // 半截的东西比没有更危险：读不懂就把状态清空，让上层重新谈一次。
  sync_init(s);
  if (q != NULL) sync_queue_init(q);
  return SYNC_ERR_STATE;
}
