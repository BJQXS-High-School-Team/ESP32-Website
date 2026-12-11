#include "harness_core.h"

#include <stdio.h>
#include <string.h>

// Built by xtensa C, riscv C and the host's g++, so: C89 declarations at the top
// of a block, NULL rather than nullptr, no compound literals.

static const char* const kToolNames[HARNESS_TOOL_COUNT] = {
    "device_status", "capture_recent", "agent_note", "page_write",
    "page_list", "page_read", "page_remove", "page_upload",
    "page_download", "page_cloud_list", "log_clear", "web_search",
    "fetch_url", "skill_load", "ui_render", "workspace_list",
    "workspace_create", "file_list", "file_read", "file_write",
    "file_patch", "app_publish", "workspace_remove", "kb_add",
    "kb_remove", "kb_search", "kb_list", "workflow_create", "workflow_list",
    "ota_status", "ota_pull",
    "file_search", "workspace_snapshot", "workspace_rollback",
    "app_preview", "app_unpublish",
};

// Destructive or evidence-destroying: a normal user must not reach these even
// by calling /api/agent directly. page_write stays available - publishing is
// the product; overwriting and deleting other people's pages is not.
static harness_mask_t admin_only_mask(void) {
  return (harness_mask_t)(((harness_mask_t)1u << HARNESS_TOOL_PAGE_REMOVE) |
                          ((harness_mask_t)1u << HARNESS_TOOL_PAGE_UPLOAD) |
                          ((harness_mask_t)1u << HARNESS_TOOL_LOG_CLEAR) |
                          ((harness_mask_t)1u << HARNESS_TOOL_WORKSPACE_CREATE) |
                          ((harness_mask_t)1u << HARNESS_TOOL_FILE_WRITE) |
                          ((harness_mask_t)1u << HARNESS_TOOL_FILE_PATCH) |
                          ((harness_mask_t)1u << HARNESS_TOOL_APP_PUBLISH) |
                          ((harness_mask_t)1u << HARNESS_TOOL_WORKSPACE_REMOVE) |
                          // 往知识库里写、或从里面删，都会改变"别人问问题时能引用什么"，
                          // 所以和删页面同级；检索和列出只是读。
                          ((harness_mask_t)1u << HARNESS_TOOL_KB_ADD) |
                          ((harness_mask_t)1u << HARNESS_TOOL_KB_REMOVE) |
                          // Creating a schedule lets the model act when nobody is
                          // looking; listing one only says when that will happen.
                          ((harness_mask_t)1u << HARNESS_TOOL_WORKFLOW_CREATE) |
                          // Flashing firmware from a chat message: reading the
                          // slot layout is harmless, writing it reboots the board
                          // and can leave it on a different version. Both are
                          // admin, so nobody has to reason about which half.
                          ((harness_mask_t)1u << HARNESS_TOOL_OTA_STATUS) |
                          ((harness_mask_t)1u << HARNESS_TOOL_OTA_PULL) |
                          // 快照会分配 flash、回滚会改写一个项目的全部文件、下线会
                          // 把一个已经发出去的地址变成 404——三个都和 file_write 同级。
                          ((harness_mask_t)1u << HARNESS_TOOL_WORKSPACE_SNAPSHOT) |
                          ((harness_mask_t)1u << HARNESS_TOOL_WORKSPACE_ROLLBACK) |
                          ((harness_mask_t)1u << HARNESS_TOOL_APP_UNPUBLISH));
}

harness_mask_t harness_confirm_mask(void) {
  // Written out as one expression rather than a `needs_confirm` list, so the
  // question "what does this firmware ask about?" has exactly one answer and the
  // host test can print it.
  return (harness_mask_t)(((harness_mask_t)1u << HARNESS_TOOL_PAGE_REMOVE) |
                          ((harness_mask_t)1u << HARNESS_TOOL_LOG_CLEAR) |
                          ((harness_mask_t)1u << HARNESS_TOOL_WORKSPACE_REMOVE) |
                          ((harness_mask_t)1u << HARNESS_TOOL_WORKSPACE_ROLLBACK) |
                          ((harness_mask_t)1u << HARNESS_TOOL_OTA_PULL) |
                          ((harness_mask_t)1u << HARNESS_TOOL_APP_UNPUBLISH));
}

bool harness_needs_confirm(int tool) {
  if (tool < 0 || tool >= HARNESS_TOOL_COUNT) return false;
  return (harness_confirm_mask() & ((harness_mask_t)1u << tool)) != 0;
}

harness_mask_t harness_mask_all(void) {
  return (((harness_mask_t)1u << HARNESS_TOOL_COUNT) - 1u);
}

harness_mask_t harness_default_mask(int role) {
  const harness_mask_t all = harness_mask_all();
  if (role == HARNESS_ROLE_ADMIN) return all;
  // Anything that is not explicitly an admin - including 0, an unknown role or
  // a role added later - gets the restricted set. Failing closed matters more
  // here than being convenient.
  return (harness_mask_t)(all & ~admin_only_mask());
}

bool harness_role_allows(int role, harness_tool_t tool) {
  if (tool < 0 || tool >= HARNESS_TOOL_COUNT) return false;
  return (harness_default_mask(role) & ((harness_mask_t)1u << (unsigned)tool)) != 0u;
}

bool harness_allowed(harness_mask_t mask, harness_tool_t tool) {
  if (tool < 0 || tool >= HARNESS_TOOL_COUNT) return false;
  return (mask & ((harness_mask_t)1u << (unsigned)tool)) != 0u;
}

const char* harness_tool_name(harness_tool_t tool) {
  if (tool < 0 || tool >= HARNESS_TOOL_COUNT) return "?";
  return kToolNames[(unsigned)tool];
}

int harness_tool_from_name(const char* name, size_t len) {
  unsigned i;
  if (name == NULL || len == 0u) return -1;
  for (i = 0; i < HARNESS_TOOL_COUNT; ++i) {
    const char* candidate = kToolNames[i];
    const size_t candidate_len = strlen(candidate);
    if (candidate_len == len && memcmp(candidate, name, len) == 0) return (int)i;
  }
  return -1;
}

size_t harness_mask_names(harness_mask_t mask, char* out, size_t cap) {
  size_t used = 0;
  unsigned i;
  if (out == NULL || cap == 0u) return 0;
  out[0] = '\0';
  for (i = 0; i < HARNESS_TOOL_COUNT; ++i) {
    const char* name;
    size_t need;
    if ((mask & ((harness_mask_t)1u << i)) == 0u) continue;
    name = kToolNames[i];
    need = strlen(name) + (used > 0u ? 1u : 0u);
    if (used + need + 1u > cap) break;  // never a half name
    if (used > 0u) out[used++] = ',';
    memcpy(out + used, name, strlen(name));
    used += strlen(name);
    out[used] = '\0';
  }
  return used;
}

void harness_checkpoint_reset(harness_checkpoint_t* cp) {
  if (cp == NULL) return;
  memset(cp, 0, sizeof(*cp));
  cp->state = (uint8_t)HARNESS_IDLE;
}

bool harness_checkpoint_adopt(harness_checkpoint_t* cp) {
  if (cp == NULL || !cp->used) return false;
  if (cp->state != (uint8_t)HARNESS_RUNNING && cp->state != (uint8_t)HARNESS_PAUSED) return false;
  cp->state = (uint8_t)HARNESS_INTERRUPTED;
  return true;
}

const char* harness_state_name(harness_state_t state) {
  switch (state) {
    case HARNESS_IDLE: return "idle";
    case HARNESS_RUNNING: return "running";
    case HARNESS_PAUSED: return "paused";
    case HARNESS_DONE: return "done";
    case HARNESS_FAILED: return "failed";
    case HARNESS_INTERRUPTED: return "interrupted";
    default: return "?";
  }
}

bool harness_state_is_live(harness_state_t state) {
  return state == HARNESS_RUNNING || state == HARNESS_PAUSED;
}

// A prompt can contain '|' and any byte except NUL, and it is the last field, so
// it never needs escaping. Newlines are folded to spaces on the way in because a
// checkpoint is one line.
static void copy_field(char* dst, size_t cap, const char* src) {
  size_t i = 0;
  if (dst == NULL || cap == 0u) return;
  if (src != NULL) {
    for (; src[i] != '\0' && i + 1u < cap; ++i) {
      const char c = src[i];
      dst[i] = (c == '\n' || c == '\r') ? ' ' : c;
    }
  }
  dst[i] = '\0';
}

size_t harness_checkpoint_serialize(const harness_checkpoint_t* cp, char* out, size_t cap) {
  char prompt[HARNESS_PROMPT_MAX];
  char body[512];
  int body_len;
  int written;
  if (cp == NULL || out == NULL || cap == 0u) return 0;
  copy_field(prompt, sizeof(prompt), cp->prompt);
  body_len = snprintf(body, sizeof(body), "v1|%u|%u|%u|%u|%lu|%lu|%s|%s|%s",
                      (unsigned)cp->account, (unsigned)cp->state, (unsigned)cp->step,
                      (unsigned)cp->turns, (unsigned long)cp->started_s,
                      (unsigned long)cp->saved_s, cp->session, cp->last_tool, prompt);
  if (body_len <= 0 || (size_t)body_len >= sizeof(body)) {
    // Truncation would drop the tail of the prompt, which reads as a different
    // question. Report failure and let the caller keep the old checkpoint.
    out[0] = '\0';
    return 0;
  }
  // The declared length is what makes a half-written value detectable: without
  // it a line cut in the middle of the prompt parses happily and reports a
  // shorter question than the user asked. The length covers the whole line, so
  // it depends on its own digit count - find the fixed point.
  int digits = 1;
  int total = 0;
  for (; digits <= 7; ++digits) {
    const int candidate = body_len + 1 + digits;
    int seen = 1;
    int rest = candidate;
    while (rest >= 10) {
      rest /= 10;
      ++seen;
    }
    if (seen == digits) {
      total = candidate;
      break;
    }
  }
  if (total <= 0) {
    out[0] = '\0';
    return 0;
  }
  written = snprintf(out, cap, "v1|%d|%s", total, body + 3);
  if (written <= 0 || (size_t)written >= cap || written != total) {
    out[0] = '\0';
    return 0;
  }
  return (size_t)written;
}

static bool read_uint(const char** cursor, unsigned max, unsigned* out) {
  const char* text = *cursor;
  unsigned value = 0;
  unsigned digits = 0;
  while (*text >= '0' && *text <= '9') {
    value = value * 10u + (unsigned)(*text - '0');
    if (value > max) return false;
    ++text;
    ++digits;
  }
  if (digits == 0u) return false;
  *cursor = text;
  *out = value;
  return true;
}

static bool read_ulong(const char** cursor, unsigned long* out) {
  const char* text = *cursor;
  unsigned long value = 0;
  unsigned digits = 0;
  while (*text >= '0' && *text <= '9') {
    const unsigned long digit = (unsigned long)(*text - '0');
    if (value > (0xFFFFFFFFul - digit) / 10ul) return false;
    value = value * 10ul + digit;
    ++text;
    ++digits;
  }
  if (digits == 0u) return false;
  *cursor = text;
  *out = value;
  return true;
}

// Reads one '|'-terminated field. `saw_sep` reports whether the terminator was
// actually there, which is how a line that stops early is caught: a field that
// ends at the end of the string means a field is missing.
static bool take_field(const char** cursor, char* dst, size_t cap, bool* saw_sep) {
  const char* text = *cursor;
  size_t used = 0;
  while (*text != '\0' && *text != '|') {
    if (used + 1u >= cap) return false;  // would have to truncate
    dst[used++] = *text++;
  }
  dst[used] = '\0';
  *saw_sep = (*text == '|');
  if (*saw_sep) ++text;
  *cursor = text;
  return true;
}

// The prompt is the last field and may itself contain '|', so it takes whatever
// is left instead of stopping at a separator.
static bool take_rest(const char** cursor, char* dst, size_t cap) {
  const char* text = *cursor;
  size_t used = 0;
  while (*text != '\0') {
    if (used + 1u >= cap) return false;
    dst[used++] = *text++;
  }
  dst[used] = '\0';
  *cursor = text;
  return true;
}

bool harness_checkpoint_parse(const char* text, size_t len, harness_checkpoint_t* out, char* why,
                              size_t why_cap) {
  char buffer[512];
  const char* cursor;
  unsigned declared = 0, account = 0, state = 0, step = 0, turns = 0;
  unsigned long started = 0, saved = 0;
  bool saw_sep = false;

  if (why != NULL && why_cap > 0u) why[0] = '\0';
  if (out == NULL) return false;
  harness_checkpoint_reset(out);
  if (text == NULL || len == 0u) {
    if (why != NULL && why_cap > 0u) snprintf(why, why_cap, "empty");
    return false;
  }
  if (len >= sizeof(buffer)) {
    if (why != NULL && why_cap > 0u) snprintf(why, why_cap, "too long");
    return false;
  }
  memcpy(buffer, text, len);
  buffer[len] = '\0';
  // A stored value may end with a newline depending on how it was written.
  while (len > 0u && (buffer[len - 1u] == '\n' || buffer[len - 1u] == '\r')) {
    buffer[--len] = '\0';
  }

  if (len < 5u || buffer[0] != 'v' || buffer[1] != '1' || buffer[2] != '|') {
    if (why != NULL && why_cap > 0u) snprintf(why, why_cap, "not a v1 checkpoint");
    return false;
  }

  cursor = buffer + 3;
  if (!read_uint(&cursor, 65535u, &declared) || *cursor != '|') goto malformed;
  ++cursor;
  if ((size_t)declared != len) {
    if (why != NULL && why_cap > 0u) snprintf(why, why_cap, "length %u != %u", declared,
                                              (unsigned)len);
    return false;
  }
  if (!read_uint(&cursor, 255u, &account) || *cursor != '|') goto malformed;
  ++cursor;
  if (!read_uint(&cursor, 255u, &state) || *cursor != '|') goto malformed;
  ++cursor;
  if (!read_uint(&cursor, 255u, &step) || *cursor != '|') goto malformed;
  ++cursor;
  if (!read_uint(&cursor, 65535u, &turns) || *cursor != '|') goto malformed;
  ++cursor;
  if (!read_ulong(&cursor, &started) || *cursor != '|') goto malformed;
  ++cursor;
  if (!read_ulong(&cursor, &saved) || *cursor != '|') goto malformed;
  ++cursor;

  if (state > (unsigned)HARNESS_INTERRUPTED) {
    if (why != NULL && why_cap > 0u) snprintf(why, why_cap, "unknown state %u", state);
    return false;
  }
  if (!take_field(&cursor, out->session, sizeof(out->session), &saw_sep)) goto malformed;
  if (!saw_sep) goto malformed;  // no tool field after the session
  if (!take_field(&cursor, out->last_tool, sizeof(out->last_tool), &saw_sep)) goto malformed;
  if (!saw_sep) goto malformed;  // no prompt after the tool
  if (!take_rest(&cursor, out->prompt, sizeof(out->prompt))) goto malformed;

  out->used = true;
  out->account = (uint8_t)account;
  out->state = (uint8_t)state;
  out->step = (uint8_t)step;
  out->turns = (uint16_t)turns;
  out->started_s = (uint32_t)started;
  out->saved_s = (uint32_t)saved;
  return true;

malformed:
  if (why != NULL && why_cap > 0u) snprintf(why, why_cap, "malformed");
  harness_checkpoint_reset(out);
  return false;
}
