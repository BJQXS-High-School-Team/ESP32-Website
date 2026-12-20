// Skills: matching and budgeting. See skills_core.h for the two-level design.
//
// Three toolchains compile this file (xtensa C, riscv C, host g++ in C mode), so
// nothing here uses C99-only niceties beyond declarations and <stdbool.h>.
#include "skills_core.h"

#include <stdio.h>
#include <string.h>

// Each keyword hit is worth this much, and priority breaks ties. The numbers are
// small on purpose: the only thing that matters is the ORDER, and keeping the
// score in an int makes an accidental overflow impossible.
#define SKILLS_HIT_POINTS 10

static char lower_ascii(char c) {
  return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

// Byte-wise substring search that folds ASCII case. UTF-8 continuation bytes can
// never be equal to an ASCII letter, so folding them is harmless and no CJK
// character can be half-matched by a shorter keyword.
static bool contains_ci(const char* hay, size_t hay_len, const char* needle, size_t needle_len) {
  if (needle == NULL || needle_len == 0 || hay_len < needle_len) return false;
  const size_t last = hay_len - needle_len;
  for (size_t i = 0; i <= last; ++i) {
    size_t j = 0;
    while (j < needle_len && lower_ascii(hay[i + j]) == lower_ascii(needle[j])) ++j;
    if (j == needle_len) return true;
  }
  return false;
}

static size_t text_len(const char* text) { return text == NULL ? 0 : strlen(text); }

static bool index_ok(size_t count, uint8_t index) { return index < count && index < SKILLS_MAX; }

void skills_state_init(skill_state_t* state) {
  if (state == NULL) return;
  // Everything on: a compiled-in skill was put there because it earns its place,
  // and an operator who never opens the page should still get the good prompts.
  state->enabled = 0;
  for (size_t i = 0; i < SKILLS_MAX; ++i) state->enabled |= (uint8_t)(1u << i);
}

bool skills_set_enabled(skill_state_t* state, uint8_t index, bool on) {
  if (state == NULL || index >= SKILLS_MAX) return false;
  const uint8_t bit = (uint8_t)(1u << index);
  if (on) {
    state->enabled |= bit;
  } else {
    state->enabled &= (uint8_t)~bit;
  }
  return true;
}

bool skills_is_enabled(const skill_state_t* state, uint8_t index) {
  if (state == NULL || index >= SKILLS_MAX) return false;
  return (state->enabled & (uint8_t)(1u << index)) != 0;
}

uint8_t skills_enabled_mask(const skill_state_t* state) {
  return state == NULL ? 0 : state->enabled;
}

void skills_state_from_mask(skill_state_t* state, uint8_t mask) {
  if (state == NULL) return;
  state->enabled = mask;
}

int skills_find(const skill_def_t* defs, size_t count, const char* id, size_t len) {
  if (defs == NULL || id == NULL || len == 0) return -1;
  for (size_t i = 0; i < count && i < SKILLS_MAX; ++i) {
    const size_t have = text_len(defs[i].id);
    if (have != len) continue;
    if (memcmp(defs[i].id, id, len) == 0) return (int)i;
  }
  return -1;
}

static bool skill_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

int skills_load_index(const skill_def_t* defs, size_t count, const char* input, size_t len) {
  if (!defs || !input || !len || len > 128) return -1;
  while (len && (skill_space(*input) || *input == '*' || *input == '-' || *input == '$')) {
    ++input;
    --len;
  }
  while (len && skill_space(input[len - 1])) --len;
  if (!len) return -1;
  // A model may copy an entire "id display-name" pair. Only accept a suffix
  // that exactly matches that entry, never a prefix or arbitrary trailing text.
  size_t token = 0;
  while (token < len && !skill_space(input[token])) ++token;
  size_t suffix = token;
  while (suffix < len && skill_space(input[suffix])) ++suffix;
  char normalized[129] = {0};
  for (size_t i = 0; i < token; ++i)
    normalized[i] = input[i] == '_' ? '-' : lower_ascii(input[i]);
  int found = skills_find(defs, count, normalized, token);
  if (found < 0 && ((token == 2 && !memcmp(normalized, "ui", 2)) ||
                    (token == 3 && !memcmp(normalized, "iui", 3)))) {
    found = skills_find(defs, count, "intelligent-ui", sizeof("intelligent-ui") - 1);
  }
  if (found >= 0) {
    if (suffix == len) return found;
    const char* name = defs[found].name;
    return name && text_len(name) == len - suffix && !memcmp(name, input + suffix, len - suffix)
        ? found : -1;
  }
  for (size_t i = 0; i < count && i < SKILLS_MAX; ++i) {
    if (text_len(defs[i].name) != len || memcmp(defs[i].name, input, len)) continue;
    if (found >= 0) return -1;
    found = (int)i;
  }
  return found;
}

int skills_score(const skill_def_t* defs, size_t count, uint8_t index,
                 const char* question, size_t qlen) {
  if (defs == NULL || question == NULL || qlen == 0) return 0;
  if (!index_ok(count, index)) return 0;
  const skill_def_t* def = &defs[index];
  if (def->keywords == NULL) return 0;
  int score = 0;
  for (size_t k = 0; def->keywords[k] != NULL; ++k) {
    const char* word = def->keywords[k];
    const size_t len = text_len(word);
    if (len == 0) continue;
    if (contains_ci(question, qlen, word, len)) score += SKILLS_HIT_POINTS;
  }
  // Priority only helps a skill that already matched: a high priority must not
  // pull in a skill whose subject the question never mentioned.
  if (score > 0) score += (int)def->priority;
  return score;
}

const char* skills_name(const skill_def_t* defs, size_t count, uint8_t index) {
  if (defs == NULL || !index_ok(count, index)) return "?";
  const char* name = defs[index].name;
  return name == NULL ? "?" : name;
}

const char* skills_id(const skill_def_t* defs, size_t count, uint8_t index) {
  if (defs == NULL || !index_ok(count, index)) return "?";
  const char* id = defs[index].id;
  return id == NULL ? "?" : id;
}

// One line of the index block: "  - id 名称：一句话\n". The length is computed
// here and used both for budgeting and for the write, so the two cannot disagree
// and a line can never be half-emitted.
static size_t line_len(const skill_def_t* def) {
  // "- " + id + " " + name + "：" + summary + "\n", and "：" is three bytes.
  return 2 + text_len(def->id) + 1 + text_len(def->name) + 3 + text_len(def->summary) + 1;
}

static size_t write_line(const skill_def_t* def, char* out, size_t cap) {
  const size_t need = line_len(def);
  if (out == NULL || cap < need) return 0;
  size_t at = 0;
  out[at++] = '-';
  out[at++] = ' ';
  const char* id = def->id == NULL ? "" : def->id;
  const size_t id_len = text_len(id);
  memcpy(out + at, id, id_len);
  at += id_len;
  out[at++] = ' ';
  const char* name = def->name == NULL ? "" : def->name;
  const size_t name_len = text_len(name);
  memcpy(out + at, name, name_len);
  at += name_len;
  out[at++] = (char)0xEF;  // "：" U+FF1A
  out[at++] = (char)0xBC;
  out[at++] = (char)0x9A;
  const char* summary = def->summary == NULL ? "" : def->summary;
  const size_t summary_len = text_len(summary);
  memcpy(out + at, summary, summary_len);
  at += summary_len;
  out[at++] = '\n';
  return at;
}

// The block's heading is constant so the caller can size it without asking: it
// tells the model where the bodies live, which is the one thing a bare list of
// names would leave ambiguous.
static const char kHeading[] =
    "\xE5\x8F\xAF\xE7\x94\xA8\xE6\x8A\x80\xE8\x83\xBD"          // 可用技能
    "\xEF\xBC\x88"                                                // （
    "\xE9\x9C\x80\xE8\xA6\x81\xE6\x97\xB6\xE7\x94\xA8 skill_load"  // 需要时用 skill_load
    "\xEF\xBC\x89\xEF\xBC\x9A\n";                                 // ）：

static size_t heading_len(void) { return sizeof(kHeading) - 1; }

// Ranking by insertion, best first. `scores` is parallel to `order`. Ties keep
// catalog order, which makes a repeated question produce a repeated plan —
// stable output is worth more than a cleverer tie-break, because the page and
// the transcript are read side by side.
static void insert_ranked(uint8_t* order, int* scores, size_t* used, uint8_t index, int score) {
  size_t pos = *used;
  while (pos > 0 && score > scores[pos - 1]) {
    if (pos < SKILLS_PICK_MAX) {
      scores[pos] = scores[pos - 1];
      order[pos] = order[pos - 1];
    }
    --pos;
  }
  if (pos < SKILLS_PICK_MAX) {
    scores[pos] = score;
    order[pos] = index;
  }
  if (*used < SKILLS_PICK_MAX) ++*used;
}

void skills_plan(const skill_def_t* defs, size_t count, const skill_state_t* state,
                 const char* question, size_t qlen, skill_plan_t* out) {
  if (out == NULL) return;
  memset(out, 0, sizeof(*out));
  if (defs == NULL || count == 0) return;

  const size_t total = count < SKILLS_MAX ? count : SKILLS_MAX;
  uint8_t order[SKILLS_PICK_MAX] = {0};
  int scores[SKILLS_PICK_MAX] = {0};
  size_t used = 0;
  size_t matched = 0;

  for (size_t i = 0; i < total; ++i) {
    if (!skills_is_enabled(state, (uint8_t)i)) {
      // Counted only when it WOULD have matched: "you turned this off and it was
      // the right one" is a different sentence from "nothing matched".
      if (skills_score(defs, total, (uint8_t)i, question, qlen) > 0) ++out->skipped_disabled;
      continue;
    }
    const int score = skills_score(defs, total, (uint8_t)i, question, qlen);
    if (score <= 0) continue;
    // Counted before the cap: matching four skills and showing three is worth
    // reporting, and insert_ranked cannot tell the caller that it dropped one.
    ++matched;
    insert_ranked(order, scores, &used, (uint8_t)i, score);
  }
  out->overflow = (uint8_t)(matched > used ? matched - used : 0);

  // Trim from the bottom until the block (heading + lines) fits. Nothing is
  // written until this loop ends, so `bytes` is exact rather than optimistic.
  size_t spent = heading_len();
  for (size_t i = 0; i < used; ++i) {
    const size_t add = line_len(&defs[order[i]]);
    if (spent + add > SKILLS_BLOCK_MAX || out->count >= SKILLS_PICK_MAX) {
      ++out->overflow;
      continue;
    }
    out->picked[out->count++] = order[i];
    out->tools |= defs[order[i]].tools;
    spent += add;
  }
  out->bytes = out->count == 0 ? 0 : (uint16_t)spent;
}

size_t skills_index(const skill_def_t* defs, size_t count, const skill_state_t* state,
                    const skill_plan_t* plan, char* out, size_t cap) {
  static const char heading[] = "\n可用技能（* 推荐）。按需调用 skill_load({\"id\":\"技能ID\"})，只填第一列 ID，勿带星号或名称。\n";
  if (!out || !cap) return 0;
  out[0] = 0;
  if (!defs || !state || !plan || cap < sizeof(heading)) return 0;
  size_t used = 0;
  for (size_t i = 0; i < count && i < SKILLS_MAX; ++i) {
    if (!skills_is_enabled(state, (uint8_t)i)) continue;
    if (!used) {
      used = sizeof(heading) - 1;
      memcpy(out, heading, used);
    }
    size_t n = write_line(&defs[i], out + used, cap - used - 1);
    if (!n) { out[0] = 0; return 0; }
    for (size_t j = 0; j < plan->count && j < SKILLS_PICK_MAX; ++j) {
      if (plan->picked[j] == i) out[used] = '*';
    }
    used += n;
  }
  out[used] = 0;
  return used;
}

size_t skills_block(const skill_def_t* defs, size_t count, const skill_plan_t* plan,
                    char* out, size_t cap) {
  if (out == NULL || cap == 0) return 0;
  out[0] = '\0';
  if (defs == NULL || plan == NULL || plan->count == 0) return 0;
  if (plan->bytes == 0 || cap < (size_t)plan->bytes + 1) return 0;

  size_t at = 0;
  const size_t head = heading_len();
  memcpy(out + at, kHeading, head);
  at += head;
  for (uint8_t i = 0; i < plan->count; ++i) {
    const uint8_t index = plan->picked[i];
    if (!index_ok(count, index)) continue;
    const size_t wrote = write_line(&defs[index], out + at, cap - at);
    if (wrote == 0) break;
    at += wrote;
  }
  out[at] = '\0';
  return at;
}
