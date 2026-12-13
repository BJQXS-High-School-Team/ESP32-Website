#include "session_core.h"

#include <string.h>

// Filled in so a caller that never sets a title still gets something to render.
static const char kUntitled[] = "未命名会话";

static void copy_bounded(char* dst, size_t cap, const char* src) {
  if (dst == NULL) return;
  if (cap == 0) return;
  if (src == NULL) {
    dst[0] = '\0';
    return;
  }
  size_t i = 0;
  while (src[i] != '\0' && i + 1 < cap) {
    dst[i] = src[i];
    ++i;
  }
  dst[i] = '\0';
}

// An id has to survive the round trip through a URL, a storage filename and a
// JSON string without escaping, so it is restricted to [a-z0-9] and an exact
// length. Trailing junk is refused rather than dropped: "abc123xyz999" and
// "abc123xyz99" must not both become the same session.
static bool id_ok(const char* id) {
  if (id == NULL) return false;
  size_t i = 0;
  for (; id[i] != '\0'; ++i) {
    const char c = id[i];
    const bool lower = c >= 'a' && c <= 'z';
    const bool digit = c >= '0' && c <= '9';
    if (!lower && !digit) return false;
  }
  return i == (size_t)SESS_ID_LEN;
}

// Titles are free text and go into HTML, so the only characters rejected are
// control ones — a newline in a title would break the line-oriented index file
// and a NUL cannot exist. Everything else is the renderer's job to escape.
static bool title_ok(const char* title) {
  if (title == NULL) return false;
  size_t len = strlen(title);
  if (len == 0 || len > (size_t)SESS_TITLE_MAX) return false;
  for (size_t i = 0; i < len; ++i) {
    const unsigned char c = (unsigned char)title[i];
    if (c < 0x20 || c == 0x7F) return false;
  }
  return true;
}

void session_init(session_t* s) {
  if (s == NULL) return;
  memset(s, 0, sizeof(*s));
}

int session_find(const session_t* s, const char* id) {
  if (s == NULL || !id_ok(id)) return -1;
  for (int i = 0; i < SESS_MAX; ++i) {
    if (!s->items[i].used) continue;
    if (strncmp(s->items[i].id, id, SESS_ID_LEN) == 0) return i;
  }
  return -1;
}

int session_create(session_t* s, const char* id, const char* title, const char* parent,
                   uint16_t branch_at, uint32_t now_s, session_status_t* why) {
  if (why != NULL) *why = SESS_OK;
  if (s == NULL || !id_ok(id)) {
    if (why != NULL) *why = SESS_ERR_INVALID;
    return -1;
  }
  const int existing = session_find(s, id);
  if (existing >= 0) return existing;

  // A parent must exist and the fork point must be inside it: branching at turn
  // 9 of a 4-turn conversation would produce a child that claims history its
  // parent never had.
  int parentIndex = -1;
  if (parent != NULL && parent[0] != '\0') {
    parentIndex = session_find(s, parent);
    if (parentIndex < 0) {
      if (why != NULL) *why = SESS_ERR_PARENT;
      return -1;
    }
    if (branch_at > s->items[parentIndex].turns) {
      if (why != NULL) *why = SESS_ERR_PARENT;
      return -1;
    }
  }

  int slot = -1;
  for (int i = 0; i < SESS_MAX; ++i) {
    if (!s->items[i].used) {
      slot = i;
      break;
    }
  }
  if (slot < 0) {
    if (why != NULL) *why = SESS_ERR_FULL;
    return -1;
  }

  session_meta_t* m = &s->items[slot];
  memset(m, 0, sizeof(*m));
  m->used = 1;
  copy_bounded(m->id, sizeof(m->id), id);
  copy_bounded(m->title, sizeof(m->title), title_ok(title) ? title : kUntitled);
  m->created_s = now_s;
  m->updated_s = now_s;
  m->branch_at = SESS_BRANCH_NONE;
  if (parentIndex >= 0) {
    copy_bounded(m->parent, sizeof(m->parent), parent);
    m->branch_at = branch_at;
    m->flags = (uint8_t)(m->flags | SESS_FLAG_BRANCH);
    // The fork inherits the parent's turns up to the fork point; the adapter
    // copies the transcript prefix, and this keeps the two counts consistent
    // from the moment the branch exists.
    m->turns = branch_at;
  }
  ++s->created_total;
  return slot;
}

bool session_rename(session_t* s, const char* id, const char* title, uint32_t now_s) {
  const int index = session_find(s, id);
  if (index < 0) return false;
  if (!title_ok(title)) return false;
  copy_bounded(s->items[index].title, sizeof(s->items[index].title), title);
  s->items[index].updated_s = now_s;
  return true;
}

bool session_set_archive(session_t* s, const char* id, bool on, uint32_t now_s) {
  const int index = session_find(s, id);
  if (index < 0) return false;
  session_meta_t* m = &s->items[index];
  if (on) {
    m->flags = (uint8_t)(m->flags | SESS_FLAG_ARCHIVE);
  } else {
    m->flags = (uint8_t)(m->flags & ~SESS_FLAG_ARCHIVE);
  }
  m->updated_s = now_s;
  return true;
}

bool session_remove(session_t* s, const char* id) {
  const int index = session_find(s, id);
  if (index < 0) return false;
  // The slot is zeroed, not just marked unused: leaving the old id behind means
  // a later find() on a stale pointer could match a session that no longer
  // exists, and the title of a deleted conversation would stay in RAM.
  memset(&s->items[index], 0, sizeof(s->items[index]));
  ++s->removed_total;
  return true;
}

size_t session_descendants(const session_t* s, const char* id, int* out, size_t cap) {
  if (s == NULL || !id_ok(id)) return 0;
  // Breadth-first over parent pointers, bounded by SESS_MAX so a cycle (which
  // cannot be created through session_create, but could arrive from a corrupt
  // index file) still terminates.
  int queue[SESS_MAX];
  size_t head = 0;
  size_t tail = 0;
  size_t found = 0;
  // Seed with the direct children of `id`.
  for (int i = 0; i < SESS_MAX; ++i) {
    if (!s->items[i].used) continue;
    if (strncmp(s->items[i].parent, id, SESS_ID_LEN) != 0) continue;
    if (s->items[i].parent[0] == '\0') continue;
    if (tail < SESS_MAX) queue[tail++] = i;
  }
  while (head < tail) {
    const int index = queue[head++];
    if (out != NULL && found < cap) out[found] = index;
    ++found;
    const char* childId = s->items[index].id;
    for (int i = 0; i < SESS_MAX; ++i) {
      if (!s->items[i].used) continue;
      if (s->items[i].parent[0] == '\0') continue;
      if (strncmp(s->items[i].parent, childId, SESS_ID_LEN) != 0) continue;
      if (tail < SESS_MAX) queue[tail++] = i;
    }
  }
  return found;
}

bool session_touch(session_t* s, const char* id, uint16_t add_turns, uint32_t add_bytes,
                   uint32_t now_s) {
  const int index = session_find(s, id);
  if (index < 0) return false;
  session_meta_t* m = &s->items[index];
  const uint32_t turns = (uint32_t)m->turns + add_turns;
  m->turns = (uint16_t)(turns > 0xFFFFu ? 0xFFFFu : turns);
  m->bytes += add_bytes;
  m->updated_s = now_s;
  return true;
}

// Insertion sort over at most SESS_MAX entries, newest-updated first. Written
// out rather than delegated to qsort because qsort needs a comparator with a
// context (qsort_r is not portable across the three toolchains) and eight items
// are cheaper to sort than to set up.
static size_t collect_sorted(const session_t* s, int* out, size_t cap, bool include_archived,
                             const char* needle) {
  if (s == NULL || out == NULL || cap == 0) return 0;
  // Collect every match first, then sort, then honour the cap. Stopping at the
  // cap during collection would return "the first four by slot index", which is
  // neither the newest four nor anything a caller could predict.
  int all[SESS_MAX];
  size_t count = 0;
  for (int i = 0; i < SESS_MAX; ++i) {
    const session_meta_t* m = &s->items[i];
    if (!m->used) continue;
    const bool archived = (m->flags & SESS_FLAG_ARCHIVE) != 0;
    if (archived && !include_archived) continue;
    if (needle != NULL && needle[0] != '\0') {
      // Case-insensitive only over ASCII; a CJK title is matched byte for byte.
      // Folding UTF-8 properly needs a table, and a Chinese title that matches
      // its own bytes is the case that actually happens.
      const char* hay = m->title;
      const char* pin = needle;
      bool hit = false;
      for (size_t h = 0; hay[h] != '\0'; ++h) {
        size_t k = 0;
        while (hay[h + k] != '\0' && pin[k] != '\0') {
          char a = hay[h + k];
          char b = pin[k];
          if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
          if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
          if (a != b) break;
          ++k;
        }
        if (pin[k] == '\0') {
          hit = true;
          break;
        }
      }
      if (!hit) continue;
    }
    all[count++] = i;
  }
  // Archived entries sort after live ones; inside each group, newest first.
  for (size_t i = 1; i < count; ++i) {
    const int item = all[i];
    size_t j = i;
    while (j > 0) {
      const int prev = all[j - 1];
      const bool prevArch = (s->items[prev].flags & SESS_FLAG_ARCHIVE) != 0;
      const bool itemArch = (s->items[item].flags & SESS_FLAG_ARCHIVE) != 0;
      bool swap = false;
      if (prevArch != itemArch) {
        // The item is being moved toward the front, so it may only overtake a
        // neighbour when the item is live and the neighbour is archived.
        swap = !itemArch && prevArch;
      } else {
        swap = s->items[item].updated_s > s->items[prev].updated_s;
      }
      if (!swap) break;
      all[j] = prev;
      --j;
    }
    all[j] = item;
  }
  const size_t keep = count < cap ? count : cap;
  for (size_t i = 0; i < keep; ++i) out[i] = all[i];
  return keep;
}

size_t session_list(const session_t* s, int* out, size_t cap, bool include_archived) {
  return collect_sorted(s, out, cap, include_archived, NULL);
}

size_t session_search(const session_t* s, const char* needle, int* out, size_t cap,
                      bool include_archived) {
  return collect_sorted(s, out, cap, include_archived, needle);
}

size_t session_count(const session_t* s) {
  if (s == NULL) return 0;
  size_t n = 0;
  for (int i = 0; i < SESS_MAX; ++i) {
    if (s->items[i].used) ++n;
  }
  return n;
}

size_t session_archived(const session_t* s) {
  if (s == NULL) return 0;
  size_t n = 0;
  for (int i = 0; i < SESS_MAX; ++i) {
    if (s->items[i].used && (s->items[i].flags & SESS_FLAG_ARCHIVE) != 0) ++n;
  }
  return n;
}

size_t session_keep_len(const char* text, size_t len, size_t budget) {
  if (text == NULL || len == 0) return 0;
  if (len <= budget) return len;
  size_t keep = budget;
  // Same rule as the title clip: never hand back a half code point.
  while (keep > 0 && ((uint8_t)text[keep] & 0xC0) == 0x80) --keep;
  size_t fence = 0;
  bool found = false;
  for (size_t i = 0; i + 5 <= keep; ++i) {
    if (memcmp(text + i, "```ui", 5) == 0 ||
        (i + 9 <= keep && memcmp(text + i, "```openui", 9) == 0) ||
        (i + 21 <= keep && memcmp(text + i, "```open-generative-ui", 21) == 0) ||
        (i + 13 <= keep && memcmp(text + i, "```copilotkit", 13) == 0) ||
        (i + 6 <= keep && memcmp(text + i, "```svg", 6) == 0)) {
      fence = i;
      found = true;
    }
  }
  if (!found) return keep;
  for (size_t i = fence + 5; i + 3 <= keep; ++i) {
    if (memcmp(text + i, "```", 3) == 0) return keep;
  }
  return fence;
}

const char* session_status_name(session_status_t st) {
  switch (st) {
    case SESS_OK:
      return "ok";
    case SESS_ERR_FULL:
      return "full";
    case SESS_ERR_EXISTS:
      return "exists";
    case SESS_ERR_NOT_FOUND:
      return "not_found";
    case SESS_ERR_INVALID:
      return "invalid";
    case SESS_ERR_PARENT:
      return "bad_parent";
  }
  return "?";
}
size_t session_trim_transcript(char* entry, size_t len, size_t limit) {
  const size_t header = SESS_ENTRY_HEADER_BYTES;
  if (entry == NULL || len < header || limit < header) return 0;
  size_t keep = header;
  for (size_t at = header; at < len;) {
    if (len - at < SESS_RECORD_HEADER_BYTES) return 0;
    const size_t bytes = (uint8_t)entry[at + 1] | ((size_t)(uint8_t)entry[at + 2] << 8);
    if (bytes > len - at - SESS_RECORD_HEADER_BYTES) return 0;
    at += SESS_RECORD_HEADER_BYTES + bytes;
    if (len - (keep - header) > limit) keep = at;
  }
  if (keep == header) return len;
  memmove(entry + header, entry + keep, len - keep);
  entry[1] = (char)((uint8_t)entry[1] | SESS_TRANSCRIPT_TRUNCATED);
  return header + len - keep;
}
