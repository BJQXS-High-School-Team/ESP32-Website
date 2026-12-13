#include "ui_core.h"

#include <string.h>

// ---------------------------------------------------------------------------
// Component table
// ---------------------------------------------------------------------------
// Names are matched with '-' and '_' ignored and ASCII case folded, so a model
// that writes "RadioGroup", "radio-group" or "radiogroup" all land on the same
// entry. Rejecting a document over a hyphen would teach the model nothing and
// cost the user a retry.

typedef struct {
  const char* name;
  ui_kind_t kind;
} comp_row_t;

static const comp_row_t kComps[UI_COMPONENT_COUNT] = {
    {"card", UI_KIND_CONTAINER},     {"row", UI_KIND_CONTAINER},
    {"column", UI_KIND_CONTAINER},   {"grid", UI_KIND_CONTAINER},
    {"tabs", UI_KIND_CONTAINER},     {"text", UI_KIND_TEXT},
    {"title", UI_KIND_TEXT},         {"markdown", UI_KIND_TEXT},
    {"table", UI_KIND_DATA},         {"metric", UI_KIND_DATA},
    {"progress", UI_KIND_DATA},      {"badge", UI_KIND_DATA},
    {"accordion", UI_KIND_CONTAINER}, {"timeline", UI_KIND_CONTAINER},
    {"codeblock", UI_KIND_TEXT},     {"button", UI_KIND_INPUT},
    {"slider", UI_KIND_INPUT},       {"input", UI_KIND_INPUT},
    {"textarea", UI_KIND_INPUT},     {"select", UI_KIND_INPUT},
    {"checkbox", UI_KIND_INPUT},     {"radiogroup", UI_KIND_INPUT},
    {"segmented", UI_KIND_INPUT},    {"form", UI_KIND_CONTAINER},
    {"datepicker", UI_KIND_INPUT},  {"chart", UI_KIND_DATA},
    {"math", UI_KIND_TEXT},
    {"switch", UI_KIND_INPUT}, {"stepper", UI_KIND_INPUT}, {"gauge", UI_KIND_DATA},
    {"callout", UI_KIND_TEXT}, {"divider", UI_KIND_TEXT},
};

static char lower_skip(char c) {
  if (c >= 'A' && c <= 'Z') return (char)(c - 'A' + 'a');
  return c;
}

// Compares a JSON string slice with a table name under the folding rules above.
static bool name_eq(const char* raw, size_t len, const char* want) {
  size_t i = 0;
  size_t j = 0;
  for (;;) {
    while (i < len && (raw[i] == '-' || raw[i] == '_')) ++i;
    while (want[j] == '-' || want[j] == '_') ++j;
    const bool a_done = i >= len;
    const bool b_done = want[j] == '\0';
    if (a_done || b_done) return a_done && b_done;
    if (lower_skip(raw[i]) != lower_skip(want[j])) return false;
    ++i;
    ++j;
  }
}

const char* ui_component_name(ui_component_t comp) {
  const int i = (int)comp;
  if (i < 0 || i >= UI_COMPONENT_COUNT) return "?";
  return kComps[i].name;
}

ui_kind_t ui_component_kind(ui_component_t comp) {
  const int i = (int)comp;
  if (i < 0 || i >= UI_COMPONENT_COUNT) return UI_KIND_CONTAINER;
  return kComps[i].kind;
}

bool ui_component_is_container(ui_component_t comp) { return ui_component_kind(comp) == UI_KIND_CONTAINER; }

int ui_component_lookup(const char* name, size_t len) {
  if (name == NULL || len == 0) return -1;
  for (int i = 0; i < UI_COMPONENT_COUNT; ++i) {
    if (name_eq(name, len, kComps[i].name)) return i;
  }
  // Models shorten "column" to "col" (or "cols", "stack"). Folding it here
  // keeps the validator and the renderer agreeing about the same document:
  // the runtime maps the same three spellings before it looks up its kinds.
  if (name_eq(name, len, "col") || name_eq(name, len, "cols") || name_eq(name, len, "stack"))
    return ui_component_lookup("column", 6);
  return -1;
}

// ---------------------------------------------------------------------------
// Error names and sentences
// ---------------------------------------------------------------------------

const char* ui_error_name(ui_error_t err) {
  switch (err) {
    case UI_OK: return "ok";
    case UI_ERR_SYNTAX: return "syntax";
    case UI_ERR_SIZE: return "size";
    case UI_ERR_ROOT: return "root";
    case UI_ERR_VERSION: return "version";
    case UI_ERR_COMPONENT: return "component";
    case UI_ERR_NODE_KEY: return "node-key";
    case UI_ERR_PROP: return "prop";
    case UI_ERR_DEPTH: return "depth";
    case UI_ERR_NODES: return "nodes";
    case UI_ERR_STRING: return "string";
    case UI_ERR_CHILDREN: return "children";
    case UI_ERR_ID: return "id";
    case UI_ERR_EXPR: return "expr";
  }
  return "?";
}

const char* ui_error_text(ui_error_t err) {
  switch (err) {
    case UI_OK: return "界面文档有效";
    case UI_ERR_SYNTAX: return "不是合法的 JSON：检查引号、逗号和括号";
    case UI_ERR_SIZE: return "界面文档太大：删掉一些组件或缩短文字";
    case UI_ERR_ROOT: return "缺少 v 或 root，或 root 不是组件对象";
    case UI_ERR_VERSION: return "只认 schema v1：把 \"v\" 写成 1";
    case UI_ERR_COMPONENT: return "有不认识的组件名：只能用 ui_core.h 里列出的那些";
    case UI_ERR_NODE_KEY: return "组件里出现了不认识的字段：只能用 t/id/props/children/when";
    case UI_ERR_PROP: return "props 的值只能是字符串、数字、true/false、null，或字符串数组";
    case UI_ERR_DEPTH: return "嵌套太深：把它拆成几个卡片";
    case UI_ERR_NODES: return "组件太多：一屏放不下，先说重点";
    case UI_ERR_STRING: return "有字符串太长：单条不超过 512 字节";
    case UI_ERR_CHILDREN: return "单个容器的子组件太多：分成多组";
    case UI_ERR_ID: return "id 不合法（小写字母开头，只用小写字母、数字、下划线、短横线）或者重名了";
    case UI_ERR_EXPR: return "when 表达式不支持：只能是 state.x、state.x.field 加比较和 && / ||";
  }
  return "界面文档没通过校验";
}

ui_limits_t ui_limits_default(void) {
  ui_limits_t l;
  l.max_nodes = UI_MAX_NODES;
  l.max_depth = UI_MAX_DEPTH;
  l.max_string = UI_STRING_MAX;
  l.max_bytes = UI_DOC_MAX_BYTES;
  l.max_props = UI_PROPS_MAX;
  l.max_children = UI_CHILDREN_MAX;
  return l;
}

// ---------------------------------------------------------------------------
// A cursor over the bytes
// ---------------------------------------------------------------------------
// Nothing is copied and nothing is allocated: every function takes the cursor,
// moves it, and answers false when the bytes are not what JSON allows.

typedef struct {
  const char* s;
  size_t len;
  size_t i;
  uint16_t strings;
} cur_t;

static void cur_init(cur_t* c, const char* s, size_t len) {
  c->s = s;
  c->len = len;
  c->i = 0;
  c->strings = 0;
}

static void skip_ws(cur_t* c) {
  while (c->i < c->len) {
    const char ch = c->s[c->i];
    if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r') {
      ++c->i;
    } else {
      break;
    }
  }
}

static bool at(const cur_t* c, char ch) { return c->i < c->len && c->s[c->i] == ch; }

static bool eat(cur_t* c, char ch) {
  if (!at(c, ch)) return false;
  ++c->i;
  return true;
}

static bool hex4(const cur_t* c, size_t i) {
  if (i + 4 > c->len) return false;
  for (size_t k = 0; k < 4; ++k) {
    const char ch = c->s[i + k];
    const bool ok = (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F');
    if (!ok) return false;
  }
  return true;
}

// Reads a JSON string and reports the raw span between the quotes. Escapes are
// validated here but not decoded; the renderer decodes when it writes.
static bool read_string(cur_t* c, size_t* off, size_t* out_len) {
  if (!eat(c, '"')) return false;
  const size_t start = c->i;
  while (c->i < c->len) {
    const unsigned char ch = (unsigned char)c->s[c->i];
    if (ch == '"') {
      if (off != NULL) *off = start;
      if (out_len != NULL) *out_len = c->i - start;
      ++c->i;
      ++c->strings;
      return true;
    }
    if (ch < 0x20) return false;  // raw control characters are not JSON
    if (ch == '\\') {
      ++c->i;
      if (c->i >= c->len) return false;
      const char esc = c->s[c->i];
      if (esc == 'u') {
        if (!hex4(c, c->i + 1)) return false;
        c->i += 5;
        continue;
      }
      if (esc == '"' || esc == '\\' || esc == '/' || esc == 'b' || esc == 'f' || esc == 'n' ||
          esc == 'r' || esc == 't') {
        ++c->i;
        continue;
      }
      return false;
    }
    ++c->i;
  }
  return false;
}

static bool read_number(cur_t* c) {
  const size_t start = c->i;
  if (at(c, '-')) ++c->i;
  if (c->i >= c->len) return false;
  if (at(c, '0')) {
    ++c->i;
  } else if (c->s[c->i] >= '1' && c->s[c->i] <= '9') {
    while (c->i < c->len && c->s[c->i] >= '0' && c->s[c->i] <= '9') ++c->i;
  } else {
    return false;
  }
  if (at(c, '.')) {
    ++c->i;
    const size_t before = c->i;
    while (c->i < c->len && c->s[c->i] >= '0' && c->s[c->i] <= '9') ++c->i;
    if (c->i == before) return false;
  }
  if (at(c, 'e') || at(c, 'E')) {
    ++c->i;
    if (at(c, '+') || at(c, '-')) ++c->i;
    const size_t before = c->i;
    while (c->i < c->len && c->s[c->i] >= '0' && c->s[c->i] <= '9') ++c->i;
    if (c->i == before) return false;
  }
  return c->i > start;
}

static bool read_literal(cur_t* c, const char* word) {
  const size_t n = strlen(word);
  if (c->i + n > c->len) return false;
  if (memcmp(c->s + c->i, word, n) != 0) return false;
  c->i += n;
  return true;
}

// Skips any value without interpreting it. Used for props, where the shape
// matters but the content does not.
static bool skip_value(cur_t* c, int depth);

static bool skip_array(cur_t* c, int depth) {
  if (!eat(c, '[')) return false;
  skip_ws(c);
  if (eat(c, ']')) return true;
  for (;;) {
    if (!skip_value(c, depth + 1)) return false;
    skip_ws(c);
    if (eat(c, ',')) {
      skip_ws(c);
      continue;
    }
    return eat(c, ']');
  }
}

static bool skip_object(cur_t* c, int depth) {
  if (!eat(c, '{')) return false;
  skip_ws(c);
  if (eat(c, '}')) return true;
  for (;;) {
    if (!read_string(c, NULL, NULL)) return false;
    skip_ws(c);
    if (!eat(c, ':')) return false;
    if (!skip_value(c, depth + 1)) return false;
    skip_ws(c);
    if (eat(c, ',')) {
      skip_ws(c);
      continue;
    }
    return eat(c, '}');
  }
}

static bool skip_value(cur_t* c, int depth) {
  if (depth > 32) return false;  // deeper than any document we would accept
  skip_ws(c);
  if (c->i >= c->len) return false;
  const char ch = c->s[c->i];
  if (ch == '{') return skip_object(c, depth);
  if (ch == '[') return skip_array(c, depth);
  if (ch == '"') return read_string(c, NULL, NULL);
  if (read_literal(c, "true") || read_literal(c, "false") || read_literal(c, "null")) return true;
  return read_number(c);
}

// ---------------------------------------------------------------------------
// Identifiers, property names and expressions
// ---------------------------------------------------------------------------

static bool is_lower(char c) { return c >= 'a' && c <= 'z'; }
static bool is_digit(char c) { return c >= '0' && c <= '9'; }

static bool id_ok(const char* raw, size_t len) {
  if (len == 0 || len > UI_ID_MAX) return false;
  if (!is_lower(raw[0])) return false;
  for (size_t i = 1; i < len; ++i) {
    const char c = raw[i];
    if (!(is_lower(c) || is_digit(c) || c == '_' || c == '-')) return false;
  }
  return true;
}

static bool prop_name_ok(const char* raw, size_t len) {
  if (len == 0 || len > UI_PROP_NAME_MAX) return false;
  if (!is_lower(raw[0])) return false;
  for (size_t i = 1; i < len; ++i) {
    if (!(is_lower(raw[i]) || is_digit(raw[i]) || raw[i] == '_')) return false;
  }
  return true;
}

// The client evaluates `when` itself, and these are the names a hostile
// document reaches for when it wants the evaluator to walk into the page's
// scope instead of the document's state. The client refuses them by name; the
// board refuses them too, so a document that could never render is refused
// before the answer is sent rather than after it arrives.
static bool expr_name_reserved(const char* raw, size_t len) {
  static const char* const kReserved[] = {
      "__proto__", "constructor", "prototype", "__definegetter__",
      "__definesetter__", "__lookupgetter__", "hasownproperty", "tostring",
      "valueof"};
  for (size_t i = 0; i < sizeof(kReserved) / sizeof(kReserved[0]); ++i) {
    const char* word = kReserved[i];
    const size_t word_len = strlen(word);
    if (word_len != len) continue;
    bool same = true;
    for (size_t k = 0; k < len; ++k) {
      char a = raw[k];
      if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
      if (a != word[k]) { same = false; break; }
    }
    if (same) return true;
  }
  return false;
}

bool ui_expr_ok(const char* expr, size_t len) {
  if (expr == NULL || len == 0 || len > UI_EXPR_MAX) return false;
  size_t i = 0;
  size_t joins = 0;
  // term (('&&'|'||') term)*
  for (;;) {
    while (i < len && (expr[i] == ' ' || expr[i] == '\t')) ++i;
    if (i + 6 > len || memcmp(expr + i, "state.", 6) != 0) return false;
    i += 6;
    // A state name starts with a letter: `state.1a` would address a field the
    // client never sets, and accepting it would make the failure show up as
    // "the condition is always false" instead of "the expression is wrong".
    if (i >= len || !is_lower(expr[i])) return false;
    const size_t name_start = i;
    while (i < len && (is_lower(expr[i]) || is_digit(expr[i]) || expr[i] == '_')) ++i;
    if (i == name_start) return false;
    if (expr_name_reserved(expr + name_start, i - name_start)) return false;
    if (i < len && expr[i] == '.') {
      ++i;
      if (i >= len || !is_lower(expr[i])) return false;
      const size_t field_start = i;
      while (i < len && (is_lower(expr[i]) || is_digit(expr[i]) || expr[i] == '_')) ++i;
      if (i == field_start) return false;
      if (expr_name_reserved(expr + field_start, i - field_start)) return false;
    }
    while (i < len && (expr[i] == ' ' || expr[i] == '\t')) ++i;
    // optional comparison
    if (i < len) {
      const char c = expr[i];
      if (c == '=' || c == '!') {
        if (i + 1 >= len || expr[i + 1] != '=') return false;
        i += 2;
      } else if (c == '<' || c == '>') {
        ++i;
        if (i < len && expr[i] == '=') ++i;
      } else if (c == '&' || c == '|') {
        // no comparison; fall through to the join handling below
      } else {
        return false;
      }
      if (!(c == '&' || c == '|')) {
        while (i < len && (expr[i] == ' ' || expr[i] == '\t')) ++i;
        if (i >= len) return false;
        const char v = expr[i];
        if (v == '"') {
          ++i;
          while (i < len && expr[i] != '"') {
            if (expr[i] == '\\') ++i;
            ++i;
          }
          if (i >= len) return false;
          ++i;
        } else if (v == '-' || is_digit(v)) {
          const size_t before = i;
          if (expr[i] == '-') ++i;
          while (i < len && (is_digit(expr[i]) || expr[i] == '.')) ++i;
          if (i == before) return false;
        } else if (i + 4 <= len && memcmp(expr + i, "true", 4) == 0) {
          i += 4;
        } else if (i + 5 <= len && memcmp(expr + i, "false", 5) == 0) {
          i += 5;
        } else {
          return false;
        }
        while (i < len && (expr[i] == ' ' || expr[i] == '\t')) ++i;
      }
    }
    if (i >= len) return true;
    if (expr[i] == '&' && i + 1 < len && expr[i + 1] == '&') {
      i += 2;
      // The client parses a join by recursing one level, and stops at eight, so
      // seven joins is the deepest chain it can evaluate. Refusing the eighth
      // here is what keeps "the board said the document is fine" from becoming
      // "the page fell back to a code block".
      if (++joins > 7) return false;
      continue;
    }
    if (expr[i] == '|' && i + 1 < len && expr[i + 1] == '|') {
      i += 2;
      if (++joins > 7) return false;
      continue;
    }
    return false;
  }
}

// ---------------------------------------------------------------------------
// Decoding a JSON string span
// ---------------------------------------------------------------------------
// Two callers need the decoded bytes rather than the raw span: the expression
// validator (which must judge `state.a == "x"`, not `state.a == \"x\"`) and the
// Markdown writer. One implementation, so the two cannot disagree about what an
// escape means.

static unsigned hex_val(char c) {
  if (c >= '0' && c <= '9') return (unsigned)(c - '0');
  if (c >= 'a' && c <= 'f') return (unsigned)(c - 'a' + 10);
  if (c >= 'A' && c <= 'F') return (unsigned)(c - 'A' + 10);
  return 0;
}

// Decodes `raw[0..len)` into `out` (NUL-terminated when it fits). Returns the
// byte count, or SIZE_MAX when the decoded text does not fit `cap` — a caller
// that gets SIZE_MAX must refuse rather than work with a prefix, because a
// truncated expression or a truncated sentence is a different thing.
static size_t unescape_into(const char* raw, size_t len, char* out, size_t cap) {
  if (out == NULL || cap == 0) return SIZE_MAX;
  size_t used = 0;
  size_t i = 0;
  while (i < len) {
    char ch = raw[i];
    if (ch == '\\' && i + 1 < len) {
      const char esc = raw[i + 1];
      i += 2;
      switch (esc) {
        case '"': ch = '"'; break;
        case '\\': ch = '\\'; break;
        case '/': ch = '/'; break;
        case 'b': ch = '\b'; break;
        case 'f': ch = '\f'; break;
        case 'n': ch = '\n'; break;
        case 'r': ch = '\r'; break;
        case 't': ch = '\t'; break;
        case 'u': {
          if (i + 4 > len) return SIZE_MAX;
          const unsigned cp = (hex_val(raw[i]) << 12) | (hex_val(raw[i + 1]) << 8) |
                              (hex_val(raw[i + 2]) << 4) | hex_val(raw[i + 3]);
          i += 4;
          // Surrogates are not decoded: the two halves would have to be combined,
          // and a lone half must never reach the output as garbage. This is a
          // validator/render path, not a converter, so '?' is honest.
          if (cp >= 0xD800 && cp <= 0xDFFF) {
            ch = '?';
          } else if (cp < 0x80) {
            if (used + 1 >= cap) return SIZE_MAX;
            out[used++] = (char)cp;
            continue;
          } else if (cp < 0x800) {
            if (used + 2 >= cap) return SIZE_MAX;
            out[used++] = (char)(0xC0 | (cp >> 6));
            out[used++] = (char)(0x80 | (cp & 0x3F));
            continue;
          } else {
            if (used + 3 >= cap) return SIZE_MAX;
            out[used++] = (char)(0xE0 | (cp >> 12));
            out[used++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[used++] = (char)(0x80 | (cp & 0x3F));
            continue;
          }
          break;
        }
        default: ch = esc; break;
      }
    } else {
      ++i;
    }
    if (used + 1 >= cap) return SIZE_MAX;
    out[used++] = ch;
  }
  out[used] = '\0';
  return used;
}

// ---------------------------------------------------------------------------
// Validation
// ---------------------------------------------------------------------------

typedef struct {
  const ui_limits_t* lim;
  ui_report_t* rep;
  char* why;
  size_t why_cap;
  ui_error_t err;
  uint16_t nodes;
  uint16_t strings;
  // 见过的 id，最多 UI_MAX_NODES 条。存"源串里的偏移 + 长度"而不是字符副本：
  // 128 条只占 384 B，而 128 x 24 的字符数组要 3 KB —— 这个校验器跑在 HTTP 任务
  // 的栈上，不值得为它铺那么宽。文档上限 32 KB，偏移装得进 uint16。
  uint16_t id_off[UI_MAX_NODES];
  uint8_t id_len[UI_MAX_NODES];
  uint16_t id_count;
  // 每个节点看到的 props 键名（源串偏移 + 长度），等 t 出现之后才判断这个组件认不认。
  // JSON 里键的顺序不固定：props 完全可能写在 t 前面，所以不能就地判。按深度分槽，
  // 因为校验子节点时父节点那份记录必须还在。8 x 16 x 3 B ≈ 392 B，仍是栈上的小数组。
  uint16_t p_off[UI_MAX_DEPTH + 2][UI_PROPS_MAX];
  uint8_t p_len[UI_MAX_DEPTH + 2][UI_PROPS_MAX];
  uint8_t p_n[UI_MAX_DEPTH + 2];
} vctx_t;

static void set_why(vctx_t* v, const char* text, const char* extra, size_t extra_len) {
  if (v->why == NULL || v->why_cap == 0) return;
  size_t n = 0;
  const size_t cap = v->why_cap - 1;
  while (text[n] != '\0' && n < cap) {
    v->why[n] = text[n];
    ++n;
  }
  if (extra != NULL) {
    for (size_t i = 0; i < extra_len && n < cap; ++i) {
      const char c = extra[i];
      v->why[n++] = (c == '\n' || c == '\r' || c == '\t') ? ' ' : c;
    }
  }
  v->why[n] = '\0';
}

static bool fail(vctx_t* v, ui_error_t err, const char* text, const char* extra, size_t extra_len) {
  if (v->err == UI_OK) {
    v->err = err;
    set_why(v, text, extra, extra_len);
  }
  return false;
}

// 每个组件真正会读的 props（出处：src/UiRuntime.cpp 的渲染函数——容器 :560-650、
// 文本 :1077-1114、数据 :352-410/:880-909、输入 :420-533）。这张表只用来"数出写错的
// 键名"，不用来拒绝任何文档：渲染器对不认识的 prop 本来就是静默忽略，一份拼错一个键
// 的文档照样能画出来，把这件事写进报告比让它悄悄消失有用。名字比较走 name_eq 的折叠
// 规则（忽略大小写与 -/_），与组件名一致。
typedef struct {
  const char* name;
  const char* const* props;
} prop_set_t;

static const char* const kPropsNone[] = {NULL};
static const char* const kPropsCard[] = {"title", NULL};
static const char* const kPropsGrid[] = {"cols", NULL};
static const char* const kPropsTabs[] = {"tabs", NULL};
static const char* const kPropsForm[] = {"submit", NULL};
static const char* const kPropsText[] = {"text", NULL};
static const char* const kPropsCode[] = {"code", "text", "lang", NULL};
static const char* const kPropsMath[] = {"expr", "text", "value", NULL};
static const char* const kPropsTable[] = {"columns", "rows", NULL};
static const char* const kPropsMetric[] = {"calc", "label", "value", "unit", "delta", NULL};
static const char* const kPropsProgress[] = {"calc", "label", "value", "max", "text", NULL};
static const char* const kPropsBadge[] = {"text", "label", "tone", "kind", NULL};
static const char* const kPropsChart[] = {"fn", "xmin", "xmax", "labels", "type", "series", "window", "height",
                                          "width", "min", "max", "label", NULL};
static const char* const kPropsInput[] = {"label", "placeholder", "value", NULL};
static const char* const kPropsTextarea[] = {"label", "placeholder", "value", "rows", NULL};
static const char* const kPropsSelect[] = {"label", "options", "items", "value", NULL};
static const char* const kPropsCheckbox[] = {"label", "text", "value", NULL};
static const char* const kPropsRadio[] = {"label", "options", "items", "value", NULL};
static const char* const kPropsSegmented[] = {"options", "items", "value", NULL};
static const char* const kPropsGauge[] = {"calc", "label", "value", "unit", "min", "max", NULL};
static const char* const kPropsSlider[] = {"label", "min", "max", "step", "value", "unit", NULL};
static const char* const kPropsDate[] = {"label", "value", NULL};
static const char* const kPropsButton[] = {"text", "label", "value", "action", NULL};

// timeline 不读自己的 props，它读子节点的 time —— 所以 time 对任何组件都算已知。
static const char* const kPropsShared[] = {"time", "bind", NULL};

static const prop_set_t kPropSets[] = {
    {"card", kPropsCard},         {"column", kPropsNone},        {"row", kPropsNone},
    {"grid", kPropsGrid},         {"tabs", kPropsTabs},          {"accordion", kPropsNone},
    {"timeline", kPropsNone},     {"form", kPropsForm},          {"text", kPropsText},
    {"title", kPropsText},        {"markdown", kPropsText},      {"codeblock", kPropsCode},
    {"math", kPropsMath},         {"table", kPropsTable},        {"metric", kPropsMetric},
    {"progress", kPropsProgress}, {"badge", kPropsBadge},        {"chart", kPropsChart},
    {"input", kPropsInput},       {"textarea", kPropsTextarea},  {"select", kPropsSelect},
    {"checkbox", kPropsCheckbox}, {"radiogroup", kPropsRadio},   {"segmented", kPropsSegmented},
    {"switch", kPropsCheckbox}, {"stepper", kPropsSlider}, {"gauge", kPropsGauge},
    {"callout", kPropsBadge}, {"divider", kPropsText},
    {"slider", kPropsSlider},     {"datepicker", kPropsDate},    {"button", kPropsButton},
};

static const char* const* props_for(int comp_ix) {
  if (comp_ix < 0 || comp_ix >= UI_COMPONENT_COUNT) return kPropsNone;
  const char* want = kComps[comp_ix].name;
  for (size_t i = 0; i < sizeof(kPropSets) / sizeof(kPropSets[0]); ++i) {
    if (strcmp(kPropSets[i].name, want) == 0) return kPropSets[i].props;
  }
  return kPropsNone;
}

static bool prop_known(int comp_ix, const char* raw, size_t len) {
  for (size_t i = 0; kPropsShared[i] != NULL; ++i) {
    if (name_eq(raw, len, kPropsShared[i])) return true;
  }
  const char* const* list = props_for(comp_ix);
  for (size_t i = 0; list[i] != NULL; ++i) {
    if (name_eq(raw, len, list[i])) return true;
  }
  return false;
}

static bool validate_props(cur_t* c, vctx_t* v, int depth);
static bool validate_node(cur_t* c, vctx_t* v, int depth);

// Reads the string value of a node field. A value that does not even start as a
// string is the caller's error (`not_string`); a string whose escapes are broken
// is always a syntax error, because no field-specific code can be right about it
// — reporting "t is not a string" for `"t":"ca\qrd"` sends the reader looking at
// the wrong thing.
static bool read_field_string(cur_t* c, vctx_t* v, size_t* off, size_t* len, ui_error_t not_string,
                              const char* not_string_text) {
  skip_ws(c);
  if (!at(c, '"')) return fail(v, not_string, not_string_text, NULL, 0);
  if (!read_string(c, off, len)) return fail(v, UI_ERR_SYNTAX, "字符串没有闭合", NULL, 0);
  ++v->strings;
  return true;
}

static bool validate_prop_value(cur_t* c, vctx_t* v, const char* key, size_t key_len) {
  skip_ws(c);
  if (c->i >= c->len) return fail(v, UI_ERR_SYNTAX, "props 值缺失", NULL, 0);
  const char ch = c->s[c->i];
  if (name_eq(key, key_len, "bind")) {
    size_t off = 0, n = 0;
    if (!read_string(c, &off, &n) || !prop_name_ok(c->s + off, n))
      return fail(v, UI_ERR_PROP, "bind 需要小写状态名", NULL, 0);
    ++v->strings;
    return true;
  }
  // A value that starts with a delimiter was never written: that is a comma or
  // brace in the wrong place, not a property of an unsupported type, and saying
  // so is the difference between "fix your JSON" and "your value type is wrong".
  if (ch == ',' || ch == '}' || ch == ']' || ch == ':') {
    return fail(v, UI_ERR_SYNTAX, "props 值缺失", NULL, 0);
  }
  if (ch == '"') {
    size_t off = 0;
    size_t n = 0;
    if (!read_string(c, &off, &n)) return fail(v, UI_ERR_SYNTAX, "字符串没有闭合", NULL, 0);
    ++v->strings;
    size_t cap = v->lim->max_string;
    // A series is data, not a label: "1,2,3" repeated two thousand times is one
    // value and must not be held to the same 512 bytes as a caption.
    if (name_eq(key, key_len, "series") || name_eq(key, key_len, "labels")) cap = UI_SERIES_MAX;
    if (n > cap) {
      return fail(v, UI_ERR_STRING, cap == v->lim->max_string ? "字符串太长" : "数据太长（series 最多 8192 字节）",
                  c->s + off, n > 32 ? 32 : n);
    }
    return true;
  }
  // 4.4: a binding is the one object a prop may hold. Exactly {"bind":"name"},
  // one key, and the name follows the same rule the expression language uses,
  // because it addresses the same thing. Any other object is refused rather than
  // rendered as [object Object] — a model that writes {"bnd":...} would
  // otherwise get a panel with a mystery word in it and no error.
  if (ch == '{') {
    ++c->i;
    skip_ws(c);
    size_t koff = 0;
    size_t klen = 0;
    if (!read_string(c, &koff, &klen)) return fail(v, UI_ERR_SYNTAX, "绑定对象缺少键", NULL, 0);
    ++v->strings;
    if (!name_eq(c->s + koff, klen, "bind")) {
      return fail(v, UI_ERR_PROP, "props 里的对象只能是 {\"bind\":\"状态名\"}", c->s + koff,
                  klen > 24 ? 24 : klen);
    }
    skip_ws(c);
    if (!eat(c, ':')) return fail(v, UI_ERR_SYNTAX, "绑定缺少冒号", NULL, 0);
    skip_ws(c);
    if (!at(c, '"')) return fail(v, UI_ERR_PROP, "bind 的值要写成字符串", NULL, 0);
    size_t voff = 0;
    size_t vlen = 0;
    if (!read_string(c, &voff, &vlen)) return fail(v, UI_ERR_SYNTAX, "字符串没有闭合", NULL, 0);
    ++v->strings;
    if (!prop_name_ok(c->s + voff, vlen)) {
      return fail(v, UI_ERR_PROP, "bind 的状态名不合法（小写字母开头，只能有 a-z0-9_）", c->s + voff,
                  vlen > 24 ? 24 : vlen);
    }
    skip_ws(c);
    if (!eat(c, '}')) return fail(v, UI_ERR_PROP, "bind 对象只能有一个键", NULL, 0);
    return true;
  }
  if (ch == '[') {
    ++c->i;
    skip_ws(c);
    if (eat(c, ']')) return true;
    for (int k = 0;; ++k) {
      if (k >= UI_ARRAY_MAX) return fail(v, UI_ERR_PROP, "数组最多 16 项", NULL, 0);
      skip_ws(c);
      if (!at(c, '"')) return fail(v, UI_ERR_PROP, "数组里只能放字符串", NULL, 0);
      size_t off = 0;
      size_t n = 0;
      if (!read_string(c, &off, &n)) return fail(v, UI_ERR_SYNTAX, "字符串没有闭合", NULL, 0);
      ++v->strings;
      if (n > v->lim->max_string) {
        return fail(v, UI_ERR_STRING, "字符串太长", c->s + off, n > 32 ? 32 : n);
      }
      skip_ws(c);
      if (eat(c, ',')) continue;
      if (eat(c, ']')) return true;
      return fail(v, UI_ERR_SYNTAX, "数组缺少逗号或方括号", NULL, 0);
    }
  }
  // number, true, false, null
  if (read_literal(c, "true") || read_literal(c, "false") || read_literal(c, "null")) return true;
  if (read_number(c)) return true;
  return fail(v, UI_ERR_PROP, "props 值类型不支持", NULL, 0);
}

static bool validate_props(cur_t* c, vctx_t* v, int depth) {
  skip_ws(c);
  if (!eat(c, '{')) return fail(v, UI_ERR_SYNTAX, "props 不是对象", NULL, 0);
  skip_ws(c);
  if (eat(c, '}')) return true;
  int count = 0;
  for (;;) {
    skip_ws(c);
    size_t off = 0;
    size_t n = 0;
    if (!read_string(c, &off, &n)) return fail(v, UI_ERR_SYNTAX, "props 键不是字符串", NULL, 0);
    ++v->strings;
    if (!prop_name_ok(c->s + off, n)) {
      return fail(v, UI_ERR_PROP,
                    "props 键名不合法（只能小写字母、数字、下划线，小写字母开头）", c->s + off,
                    n > 24 ? 24 : n);
    }
    if (++count > v->lim->max_props) return fail(v, UI_ERR_PROP, "props 键太多", NULL, 0);
    if (depth >= 0 && depth <= UI_MAX_DEPTH + 1 && v->p_n[depth] < UI_PROPS_MAX) {
      v->p_off[depth][v->p_n[depth]] = (uint16_t)off;
      v->p_len[depth][v->p_n[depth]] = (uint8_t)n;
      ++v->p_n[depth];
    }
    skip_ws(c);
    if (!eat(c, ':')) return fail(v, UI_ERR_SYNTAX, "props 缺少冒号", NULL, 0);
    if (!validate_prop_value(c, v, c->s + off, n)) return false;
    skip_ws(c);
    if (eat(c, ',')) continue;
    if (eat(c, '}')) return true;
    return fail(v, UI_ERR_SYNTAX, "props 缺少逗号或花括号", NULL, 0);
  }
}

static bool validate_children(cur_t* c, vctx_t* v, int depth) {
  skip_ws(c);
  if (!eat(c, '[')) return fail(v, UI_ERR_SYNTAX, "children 不是数组", NULL, 0);
  skip_ws(c);
  if (eat(c, ']')) return true;
  int count = 0;
  for (;;) {
    if (++count > v->lim->max_children) return fail(v, UI_ERR_CHILDREN, "子组件太多", NULL, 0);
    skip_ws(c);
    if (!validate_node(c, v, depth + 1)) return false;
    skip_ws(c);
    if (eat(c, ',')) continue;
    if (eat(c, ']')) return true;
    return fail(v, UI_ERR_SYNTAX, "children 缺少逗号或方括号", NULL, 0);
  }
}

static bool validate_node(cur_t* c, vctx_t* v, int depth) {
  if (depth > v->lim->max_depth) return fail(v, UI_ERR_DEPTH, "嵌套超过上限", NULL, 0);
  if (v->nodes >= v->lim->max_nodes) return fail(v, UI_ERR_NODES, "组件数超过上限", NULL, 0);
  skip_ws(c);
  if (!eat(c, '{')) return fail(v, UI_ERR_SYNTAX, "组件不是对象", NULL, 0);
  if (depth >= 0 && depth <= UI_MAX_DEPTH + 1) v->p_n[depth] = 0;

  bool has_t = false, has_props = false, has_children = false;
  int type_ix = -1;
  skip_ws(c);
  if (eat(c, '}')) return fail(v, UI_ERR_COMPONENT, "组件缺少 t", NULL, 0);
  for (;;) {
    skip_ws(c);
    size_t off = 0;
    size_t n = 0;
    if (!read_string(c, &off, &n)) return fail(v, UI_ERR_SYNTAX, "键不是字符串", NULL, 0);
    ++v->strings;
    const char* key = c->s + off;
    skip_ws(c);
    if (!eat(c, ':')) return fail(v, UI_ERR_SYNTAX, "键后缺少冒号", NULL, 0);

    if ((name_eq(key, n, "t") || name_eq(key, n, "type"))) {
      size_t voff = 0;
      size_t vlen = 0;
      if (!read_field_string(c, v, &voff, &vlen, UI_ERR_COMPONENT, "t 不是字符串")) return false;
      const int ix = ui_component_lookup(c->s + voff, vlen);
      if (ix < 0) {
        return fail(v, UI_ERR_COMPONENT, "不认识的组件：", c->s + voff, vlen > 32 ? 32 : vlen);
      }
      type_ix = ix;
      if (has_t) return fail(v, UI_ERR_NODE_KEY, "t 出现了两次", NULL, 0);
      has_t = true;
      ++v->nodes;
      if (depth > (int)v->rep->max_depth) v->rep->max_depth = (uint16_t)depth;
      if (v->nodes > v->lim->max_nodes) return fail(v, UI_ERR_NODES, "组件数超过上限", NULL, 0);
    } else if (name_eq(key, n, "id")) {
      size_t voff = 0;
      size_t vlen = 0;
      if (!read_field_string(c, v, &voff, &vlen, UI_ERR_ID, "id 不是字符串")) return false;
      if (!id_ok(c->s + voff, vlen)) return fail(v, UI_ERR_ID, "id 不合法", c->s + voff, vlen > 32 ? 32 : vlen);
      // 重名要在这里挡住：浏览器那边 id 就是 DOM 的身份证，"绑定"和事件都靠它找人。
      // 两个节点同名时 getElementById 只会给第一个，第二个永远收不到状态 —— 这种
      // 文档看着是好的，行为是坏的。以前只有 ui_error_t 的注释写着"duplicate"，
      // 代码并不查（docs/UI-SCHEMA.md 把它列在缺口里）；现在真查。
      for (uint16_t i = 0; i < v->id_count; ++i) {
        if (v->id_len[i] == vlen && memcmp(c->s + v->id_off[i], c->s + voff, vlen) == 0) {
          return fail(v, UI_ERR_ID, "id 重名了：", c->s + voff, vlen > 32 ? 32 : vlen);
        }
      }
      if (v->id_count < UI_MAX_NODES && voff <= 0xFFFFu) {
        v->id_off[v->id_count] = (uint16_t)voff;
        v->id_len[v->id_count] = (uint8_t)vlen;
        ++v->id_count;
      }
    } else if ((name_eq(key, n, "props") || name_eq(key, n, "p"))) {
      if (has_props) return fail(v, UI_ERR_NODE_KEY, "props 重复", NULL, 0);
      has_props = true;
      if (!validate_props(c, v, depth)) return false;
    } else if ((name_eq(key, n, "children") || name_eq(key, n, "c"))) {
      if (has_children) return fail(v, UI_ERR_NODE_KEY, "children 重复", NULL, 0);
      has_children = true;
      if (!validate_children(c, v, depth)) return false;
    } else if (name_eq(key, n, "when")) {
      size_t voff = 0;
      size_t vlen = 0;
      if (!read_field_string(c, v, &voff, &vlen, UI_ERR_EXPR, "when 不是字符串")) return false;
      // The expression arrives JSON-escaped; the evaluator (and ui_expr_ok) work
      // on decoded text, so `state.tab == \"mem\"` is decoded before the shape is
      // judged. A decoded expression that cannot fit the buffer is too long to be
      // valid anyway.
      char expr[UI_EXPR_MAX + 4];
      const size_t decoded = unescape_into(c->s + voff, vlen, expr, sizeof(expr));
      if (decoded == SIZE_MAX || !ui_expr_ok(expr, decoded)) {
        return fail(v, UI_ERR_EXPR, "when 表达式不支持：", c->s + voff, vlen > 40 ? 40 : vlen);
      }
    } else {
      return fail(v, UI_ERR_NODE_KEY, "不认识的字段：", key, n > 24 ? 24 : n);
    }

    skip_ws(c);
    if (eat(c, ',')) continue;
    if (eat(c, '}')) break;
    return fail(v, UI_ERR_SYNTAX, "组件缺少逗号或花括号", NULL, 0);
  }
  if (!has_t) return fail(v, UI_ERR_COMPONENT, "组件缺少 t", NULL, 0);
  // 组件名与 props 键名到这里都齐了：数一下这个组件不认的键。只报告不拒绝，理由写在
  // kPropSets 上方。第一个不认识的键位置也记下来，调用方想改就改得动。
  if (type_ix >= 0 && depth >= 0 && depth <= UI_MAX_DEPTH + 1) {
    for (uint8_t i = 0; i < v->p_n[depth]; ++i) {
      const char* key = c->s + v->p_off[depth][i];
      const size_t klen = v->p_len[depth][i];
      if (prop_known(type_ix, key, klen)) continue;
      if (v->rep->unknown_props == 0) {
        v->rep->unknown_off = v->p_off[depth][i];
        v->rep->unknown_len = v->p_len[depth][i];
      }
      ++v->rep->unknown_props;
    }
  }
  return true;
}

ui_error_t ui_validate(const char* json, size_t len, const ui_limits_t* limits, ui_report_t* report,
                       char* why, size_t why_cap) {
  if (why != NULL && why_cap > 0) why[0] = '\0';
  if (report != NULL) {
    report->nodes = 0;
    report->max_depth = 0;
    report->bytes = 0;
    report->strings = 0;
    report->unknown_props = 0;
    report->unknown_off = 0;
    report->unknown_len = 0;
    report->unknown_root = 0;
    report->unknown_root_off = 0;
    report->unknown_root_len = 0;
  }
  if (json == NULL) return UI_ERR_SYNTAX;

  const ui_limits_t defaults = ui_limits_default();
  vctx_t v;
  v.lim = (limits != NULL) ? limits : &defaults;
  // The report is optional, but the walk needs somewhere to count into; a local
  // is cheaper than threading a null check through every counter.
  ui_report_t local;
  local.nodes = 0;
  local.max_depth = 0;
  local.bytes = 0;
  local.strings = 0;
  local.unknown_props = 0;
  local.unknown_off = 0;
  local.unknown_len = 0;
  v.rep = (report != NULL) ? report : &local;
  v.why = why;
  v.why_cap = why_cap;
  v.err = UI_OK;
  v.nodes = 0;
  v.strings = 0;
  // 不初始化这块，重复检查会拿栈上的垃圾当"已见过几条 id"，然后按垃圾偏移读。
  v.id_count = 0;

  if (len > v.lim->max_bytes) {
    fail(&v, UI_ERR_SIZE, "界面文档超过字节上限", NULL, 0);
    v.rep->bytes = len;
    return v.err;
  }

  cur_t c;
  cur_init(&c, json, len);
  skip_ws(&c);
  if (!eat(&c, '{')) {
    fail(&v, UI_ERR_ROOT, "顶层不是对象", NULL, 0);
    v.rep->bytes = (uint32_t)c.i;
    return v.err;
  }

  bool have_root = false;
  bool have_version = false;
  skip_ws(&c);
  if (eat(&c, '}')) {
    fail(&v, UI_ERR_ROOT, "顶层对象是空的", NULL, 0);
    v.rep->nodes = v.nodes;
    v.rep->bytes = (uint32_t)c.i;
    return v.err;
  }
  for (;;) {
    skip_ws(&c);
    size_t off = 0;
    size_t n = 0;
    if (!read_string(&c, &off, &n)) {
      fail(&v, UI_ERR_SYNTAX, "顶层键不是字符串", NULL, 0);
      break;
    }
    ++c.strings;
    const char* key = c.s + off;
    skip_ws(&c);
    if (!eat(&c, ':')) {
      fail(&v, UI_ERR_SYNTAX, "顶层键后缺少冒号", NULL, 0);
      break;
    }
    if (name_eq(key, n, "v")) {
      skip_ws(&c);
      const size_t before = c.i;
      if (!read_number(&c)) {
        fail(&v, UI_ERR_VERSION, "v 不是数字", NULL, 0);
        break;
      }
      const size_t digits = c.i - before;
      if (digits != 1 || c.s[before] != '1') {
        fail(&v, UI_ERR_VERSION, "只认 v:1，写的是：", c.s + before, digits > 8 ? 8 : digits);
        break;
      }
      have_version = true;
    } else if (name_eq(key, n, "title")) {
      size_t voff = 0;
      size_t vlen = 0;
      if (!read_field_string(&c, &v, &voff, &vlen, UI_ERR_SYNTAX, "title 不是字符串")) break;
      if (vlen > v.lim->max_string) {
        fail(&v, UI_ERR_STRING, "title 太长", c.s + voff, vlen > 32 ? 32 : vlen);
        break;
      }
    } else if (name_eq(key, n, "root")) {
      if (!validate_node(&c, &v, 1)) break;
      have_root = true;
    } else {
      // 顶层多余的键。以前这里是硬拒绝（"顶层只认 v / title / root"），代价是
      // 模型加一个 version 或 schema 就让整份界面作废——它拿到的只有一个中文
      // 报错，然后改用 Markdown，用户什么界面都看不到。渲染器本来就只读
      // v/title/root，所以改成和 props 里不认识的键一样：只报告，不拒绝。
      if (v.rep->unknown_root == 0) {
        v.rep->unknown_root_off = (uint16_t)off;
        v.rep->unknown_root_len = (uint8_t)(n > 24 ? 24 : n);
      }
      ++v.rep->unknown_root;
      if (!skip_value(&c, 0)) {
        fail(&v, UI_ERR_SYNTAX, "顶层多余键的值不完整", NULL, 0);
        break;
      }
    }
    skip_ws(&c);
    if (eat(&c, ',')) continue;
    if (eat(&c, '}')) break;
    fail(&v, UI_ERR_SYNTAX, "顶层缺少逗号或花括号", NULL, 0);
    break;
  }

  if (v.err == UI_OK) {
    skip_ws(&c);
    if (c.i != c.len) fail(&v, UI_ERR_SYNTAX, "文档末尾还有内容", NULL, 0);
    else if (!have_version) fail(&v, UI_ERR_ROOT, "缺少 v", NULL, 0);
    else if (!have_root) fail(&v, UI_ERR_ROOT, "缺少 root", NULL, 0);
  }

  v.rep->nodes = v.nodes;
  v.rep->strings = v.strings;
  v.rep->bytes = (uint32_t)c.i;
  return (v.err == UI_OK) ? UI_OK : v.err;
}

// ---------------------------------------------------------------------------
// Markdown fallback
// ---------------------------------------------------------------------------

typedef struct {
  char* out;
  size_t cap;
  size_t used;
  bool overflow;
} out_t;

static void put_bytes(out_t* o, const char* s, size_t n) {
  if (o->overflow) return;
  if (o->used + n >= o->cap) {
    o->overflow = true;
    return;
  }
  memcpy(o->out + o->used, s, n);
  o->used += n;
  o->out[o->used] = '\0';
}

static void put_str(out_t* o, const char* s) { put_bytes(o, s, strlen(s)); }

static void put_char(out_t* o, char ch) { put_bytes(o, &ch, 1); }

// Writes the decoded content of a JSON string span. \u escapes are decoded for
// the BMP so Chinese text that a model escaped still reads as Chinese; a
// surrogate pair becomes '?' rather than mojibake, because this is a fallback
// and losing one character is better than emitting half a codepoint.
static void put_json_string(out_t* o, const char* raw, size_t len) {
  size_t i = 0;
  while (i < len) {
    const char ch = raw[i];
    if (ch != '\\') {
      put_char(o, ch);
      ++i;
      continue;
    }
    ++i;
    if (i >= len) break;
    const char esc = raw[i];
    ++i;
    switch (esc) {
      case '"': put_char(o, '"'); break;
      case '\\': put_char(o, '\\'); break;
      case '/': put_char(o, '/'); break;
      case 'b': put_char(o, '\b'); break;
      case 'f': put_char(o, '\f'); break;
      case 'n': put_char(o, '\n'); break;
      case 'r': put_char(o, '\r'); break;
      case 't': put_char(o, '\t'); break;
      case 'u': {
        if (i + 4 > len) return;
        const unsigned cp = (hex_val(raw[i]) << 12) | (hex_val(raw[i + 1]) << 8) |
                            (hex_val(raw[i + 2]) << 4) | hex_val(raw[i + 3]);
        i += 4;
        if (cp >= 0xD800 && cp <= 0xDFFF) {
          put_char(o, '?');
        } else if (cp < 0x80) {
          put_char(o, (char)cp);
        } else if (cp < 0x800) {
          put_char(o, (char)(0xC0 | (cp >> 6)));
          put_char(o, (char)(0x80 | (cp & 0x3F)));
        } else {
          put_char(o, (char)(0xE0 | (cp >> 12)));
          put_char(o, (char)(0x80 | ((cp >> 6) & 0x3F)));
          put_char(o, (char)(0x80 | (cp & 0x3F)));
        }
        break;
      }
      default: put_char(o, esc); break;
    }
  }
}

// Finds "key" in the object whose opening brace is at c->i, and returns the raw
// span of its string value. Walks with skip_value so the renderer only decodes
// what it actually prints.
static bool find_string_prop(cur_t* c, const char* want, const char** raw, size_t* raw_len) {
  const size_t save = c->i;
  cur_t t = *c;
  skip_ws(&t);
  if (!eat(&t, '{')) {
    *c = t;
    return false;
  }
  skip_ws(&t);
  if (eat(&t, '}')) {
    *c = t;
    return false;
  }
  bool found = false;
  for (;;) {
    skip_ws(&t);
    size_t koff = 0;
    size_t klen = 0;
    if (!read_string(&t, &koff, &klen)) break;
    skip_ws(&t);
    if (!eat(&t, ':')) break;
    skip_ws(&t);
    if (name_eq(t.s + koff, klen, want) && at(&t, '"')) {
      size_t voff = 0;
      size_t vlen = 0;
      if (read_string(&t, &voff, &vlen)) {
        *raw = t.s + voff;
        *raw_len = vlen;
        found = true;
      }
    } else if (!skip_value(&t, 0)) {
      break;
    }
    skip_ws(&t);
    if (eat(&t, ',')) continue;
    eat(&t, '}');
    break;
  }
  *c = t;
  if (!found) c->i = save;
  return found;
}

static void render_node(cur_t* c, out_t* o, int depth);

// "- key=value" for every scalar property, so nothing the model wrote is lost
// even when the component has no Markdown equivalent.
static void render_props_inline(cur_t* c, out_t* o) {
  const size_t save = c->i;
  cur_t t = *c;
  skip_ws(&t);
  if (!eat(&t, '{')) {
    *c = t;
    return;
  }
  skip_ws(&t);
  if (eat(&t, '}')) {
    *c = t;
    return;
  }
  bool first = true;
  for (;;) {
    skip_ws(&t);
    size_t koff = 0;
    size_t klen = 0;
    if (!read_string(&t, &koff, &klen)) break;
    skip_ws(&t);
    if (!eat(&t, ':')) break;
    skip_ws(&t);
    if (!first) put_str(o, " · ");
    first = false;
    put_json_string(o, t.s + koff, klen);
    if (at(&t, '"')) {
      put_str(o, "=");
      size_t voff = 0;
      size_t vlen = 0;
      if (read_string(&t, &voff, &vlen)) put_json_string(o, t.s + voff, vlen);
    } else if (at(&t, '[')) {
      put_str(o, "=");
      size_t arr = t.i;
      cur_t a;
      cur_init(&a, t.s, t.len);
      a.i = arr + 1;
      bool first_item = true;
      for (;;) {
        skip_ws(&a);
        if (eat(&a, ']')) break;
        if (!first_item) put_str(o, "/");
        first_item = false;
        size_t voff = 0;
        size_t vlen = 0;
        if (!read_string(&a, &voff, &vlen)) break;
        put_json_string(o, a.s + voff, vlen);
        skip_ws(&a);
        if (eat(&a, ',')) continue;
        eat(&a, ']');
        break;
      }
      t.i = a.i;
      skip_value(&t, 0);
    } else if (at(&t, '{')) {
      // The fallback is what the reader actually ends up reading, so a bound
      // control has to say it follows state: {"bind":"tab"} as raw JSON reads
      // as a component that failed, not as "this tracks the tab".
      cur_t bind;
      cur_init(&bind, t.s, t.len);
      bind.i = t.i;
      const char* name = NULL;
      size_t name_len = 0;
      put_str(o, "=");
      if (find_string_prop(&bind, "bind", &name, &name_len)) {
        put_str(o, "(绑定 ");
        put_json_string(o, name, name_len);
        put_str(o, ")");
      } else {
        const size_t start = t.i;
        if (!skip_value(&t, 0)) break;
        put_bytes(o, t.s + start, t.i - start);
      }
      skip_value(&t, 0);
    } else {
      put_str(o, "=");
      const size_t start = t.i;
      if (!skip_value(&t, 0)) break;
      put_bytes(o, t.s + start, t.i - start);
    }
    skip_ws(&t);
    if (eat(&t, ',')) continue;
    eat(&t, '}');
    break;
  }
  *c = t;
  (void)save;
}

// The body of a text-bearing component lives in its `props` object, so the
// caller hands over the props span rather than the node: searching the node for
// "text" finds nothing and silently renders an empty paragraph.
static void render_text_like(cur_t* src, out_t* o, bool have_props, size_t props_at,
                             const char* prefix, const char* suffix) {
  if (have_props) {
    cur_t p;
    cur_init(&p, src->s, src->len);
    p.i = props_at;
    const char* raw = NULL;
    size_t raw_len = 0;
    if (find_string_prop(&p, "text", &raw, &raw_len) ||
        find_string_prop(&p, "value", &raw, &raw_len) ||
        find_string_prop(&p, "code", &raw, &raw_len)) {
      put_str(o, prefix);
      put_json_string(o, raw, raw_len);
      put_str(o, suffix);
      return;
    }
    // No obvious body: dump the properties so the content survives anyway.
    put_str(o, prefix);
    cur_t q;
    cur_init(&q, src->s, src->len);
    q.i = props_at;
    render_props_inline(&q, o);
    put_str(o, suffix);
    return;
  }
  put_str(o, prefix);
  put_str(o, suffix);
}

// A count, printed as a plain integer. Half of "0.002 点" was a real bug: the
// point count went through put_milli and read as two thousandths.
static void put_count(out_t* o, unsigned long n) {
  char digits[20];
  int dn = 0;
  if (n == 0) digits[dn++] = '0';
  while (n > 0) {
    digits[dn++] = (char)('0' + (n % 10u));
    n /= 10u;
  }
  char buf[20];
  int n2 = 0;
  while (dn > 0) buf[n2++] = digits[--dn];
  put_bytes(o, buf, (size_t)n2);
}

// Thousandths, because a chart series is parsed as fixed point: the board only
// needs a range and a count for the fallback, and float formatting would drag in
// a printf variant this file does not otherwise use.
static void put_milli(out_t* o, long milli) {
  if (milli < 0) {
    put_char(o, '-');
    milli = -milli;
  }
  char buf[24];
  int n = 0;
  unsigned long whole = (unsigned long)(milli / 1000);
  const unsigned long frac = (unsigned long)(milli % 1000);
  char digits[20];
  int dn = 0;
  if (whole == 0) {
    digits[dn++] = '0';
  }
  while (whole > 0) {
    digits[dn++] = (char)('0' + (whole % 10u));
    whole /= 10u;
  }
  while (dn > 0) buf[n++] = digits[--dn];
  if (frac != 0) {
    buf[n++] = '.';
    buf[n++] = (char)('0' + (frac / 100u));
    unsigned long rest = frac % 100u;
    if (rest != 0) {
      buf[n++] = (char)('0' + (rest / 10u));
      rest %= 10u;
      if (rest != 0) buf[n++] = (char)('0' + rest);
    }
  }
  put_bytes(o, buf, (size_t)n);
}

// One number out of "1,2,3" or "1 2.5 -3". Returns false when the next thing is
// not a number, which the caller reads as "stop counting".
static bool parse_series_value(const char* s, size_t len, size_t* i, long* out) {
  size_t p = *i;
  bool neg = false;
  if (p < len && (s[p] == '-' || s[p] == '+')) {
    neg = (s[p] == '-');
    ++p;
  }
  if (p >= len || !is_digit(s[p])) return false;
  long whole = 0;
  while (p < len && is_digit(s[p])) {
    if (whole < 100000000L) whole = whole * 10 + (long)(s[p] - '0');
    ++p;
  }
  long frac = 0;
  long scale = 1;
  if (p < len && s[p] == '.') {
    ++p;
    while (p < len && is_digit(s[p]) && scale < 1000) {
      frac = frac * 10 + (long)(s[p] - '0');
      scale *= 10;
      ++p;
    }
    while (p < len && is_digit(s[p])) ++p;  // beyond a thousandth decides nothing here
  }
  const long value = whole * 1000 + (frac * 1000) / scale;
  *out = neg ? -value : value;
  *i = p;
  return true;
}

// A chart has no Markdown equivalent, and printing two thousand numbers would
// bury the answer. What a reader needs from the fallback is the shape: which
// kind of chart, how many points, and the range they cover.
static void render_chart_summary(cur_t* src, out_t* o, bool have_props, size_t props_at) {
  const char* type_raw = NULL;
  size_t type_len = 0;
  const char* series = NULL;
  size_t series_len = 0;
  if (have_props) {
    cur_t p;
    cur_init(&p, src->s, src->len);
    p.i = props_at;
    if (!find_string_prop(&p, "type", &type_raw, &type_len)) type_raw = NULL;
    cur_t q;
    cur_init(&q, src->s, src->len);
    q.i = props_at;
    if (!find_string_prop(&q, "series", &series, &series_len)) series = NULL;
  }
  put_str(o, "- chart: ");
  if (type_raw != NULL) {
    char label[24];
    const size_t n = unescape_into(type_raw, type_len, label, sizeof(label));
    if (n != SIZE_MAX && n > 0 && n < sizeof(label)) {
      label[n] = '\0';
      put_str(o, label);
    } else {
      put_str(o, "line");
    }
  } else {
    put_str(o, "line");
  }
  size_t points = 0;
  long lo = 0;
  long hi = 0;
  if (series != NULL) {
    size_t i = 0;
    while (i < series_len) {
      const char ch = series[i];
      if (ch == ',' || ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r') {
        ++i;
        continue;
      }
      long v = 0;
      if (!parse_series_value(series, series_len, &i, &v)) break;
      if (points == 0 || v < lo) lo = v;
      if (points == 0 || v > hi) hi = v;
      ++points;
    }
  }
  put_str(o, " \xc2\xb7 ");
  put_count(o, (unsigned long)points);
  put_str(o, " \xe7\x82\xb9");
  if (points > 0) {
    put_str(o, " \xc2\xb7 \xe8\x8c\x83\xe5\x9b\xb4 ");
    put_milli(o, lo);
    put_str(o, " - ");
    put_milli(o, hi);
  }
  put_char(o, '\n');
}

// A formula has no Markdown rendering either. A code span is the one form that
// stays correct in every viewer and keeps the source the model wrote, so a
// reader can copy it back into the next question.
static void render_math(cur_t* src, out_t* o, bool have_props, size_t props_at) {
  const char* raw = NULL;
  size_t raw_len = 0;
  bool found = false;
  if (have_props) {
    static const char* const keys[] = {"expr", "text", "value"};
    for (size_t k = 0; k < 3 && !found; ++k) {
      cur_t p;
      cur_init(&p, src->s, src->len);
      p.i = props_at;
      found = find_string_prop(&p, keys[k], &raw, &raw_len);
    }
  }
  if (!found) {
    put_str(o, "`(\xe7\xa9\xba\xe5\x85\xac\xe5\xbc\x8f)`\n\n");
    return;
  }
  // A backtick inside the formula would end the span early; drop the decoration
  // rather than print a broken span.
  bool tick = false;
  for (size_t i = 0; i < raw_len; ++i) {
    if (raw[i] == '`') {
      tick = true;
      break;
    }
  }
  if (!tick) put_char(o, '`');
  put_json_string(o, raw, raw_len);
  if (!tick) put_char(o, '`');
  put_str(o, "\n\n");
}

static void render_node(cur_t* c, out_t* o, int depth) {
  if (depth > 64) return;
  skip_ws(c);
  if (!eat(c, '{')) return;

  // First pass: read t, and remember where the interesting sub-objects are.
  int comp = -1;
  size_t props_at = 0;
  size_t children_at = 0;
  size_t tname_at = 0;
  size_t tname_len = 0;
  bool have_props = false;
  bool have_children = false;

  {
    cur_t t = *c;
    skip_ws(&t);
    if (eat(&t, '}')) {
      *c = t;
      return;
    }
    for (;;) {
      skip_ws(&t);
      size_t koff = 0;
      size_t klen = 0;
      if (!read_string(&t, &koff, &klen)) break;
      skip_ws(&t);
      if (!eat(&t, ':')) break;
      skip_ws(&t);
      const char* key = t.s + koff;
      if ((name_eq(key, klen, "t") || name_eq(key, klen, "type")) && at(&t, '"')) {
        size_t voff = 0;
        size_t vlen = 0;
        if (read_string(&t, &voff, &vlen)) {
          tname_at = voff;
          tname_len = vlen;
          comp = ui_component_lookup(t.s + voff, vlen);
        }
      } else if ((name_eq(key, klen, "props") || name_eq(key, klen, "p")) && at(&t, '{')) {
        props_at = t.i;
        have_props = true;
        if (!skip_value(&t, 0)) break;
      } else if ((name_eq(key, klen, "children") || name_eq(key, klen, "c")) && at(&t, '[')) {
        children_at = t.i;
        have_children = true;
        if (!skip_value(&t, 0)) break;
      } else if (!skip_value(&t, 0)) {
        break;
      }
      skip_ws(&t);
      if (eat(&t, ',')) continue;
      eat(&t, '}');
      break;
    }
    *c = t;
  }

  const ui_component_t comp_enum = (comp >= 0) ? (ui_component_t)comp : UI_CARD;
  const ui_kind_t kind = (comp >= 0) ? ui_component_kind(comp_enum) : UI_KIND_CONTAINER;

  if (comp >= 0) {
    switch (comp_enum) {
      case UI_TITLE:
        render_text_like(c, o, have_props, props_at, "\n## ", "\n\n");
        break;
      case UI_CALLOUT:
      case UI_DIVIDER:
      case UI_TEXT:
        render_text_like(c, o, have_props, props_at, "", "\n\n");
        break;
      case UI_MARKDOWN:
        render_text_like(c, o, have_props, props_at, "", "\n\n");
        break;
      case UI_CODEBLOCK:
        render_text_like(c, o, have_props, props_at, "\n```\n", "\n```\n\n");
        break;
      case UI_MATH:
        render_math(c, o, have_props, props_at);
        break;
      case UI_CHART:
        render_chart_summary(c, o, have_props, props_at);
        break;
      case UI_SWITCH:
      case UI_GAUGE:
      case UI_STEPPER:
      case UI_METRIC:
      case UI_PROGRESS:
      case UI_BADGE:
      case UI_TABLE:
      case UI_BUTTON:
      case UI_SLIDER:
      case UI_INPUT:
      case UI_TEXTAREA:
      case UI_SELECT:
      case UI_CHECKBOX:
      case UI_RADIOGROUP:
      case UI_SEGMENTED:
      case UI_DATEPICKER:
        put_str(o, "- ");
        put_str(o, ui_component_name(comp_enum));
        put_str(o, ": ");
        if (have_props) {
          cur_t p;
          cur_init(&p, c->s, c->len);
          p.i = props_at;
          render_props_inline(&p, o);
        }
        put_char(o, '\n');
        break;
      default:
        // Containers: only their children matter.
        break;
    }
  } else {
    // Name the component even though nothing can render it: "未支持的组件" alone
    // leaves the reader unable to tell which of five nodes was dropped, and the
    // whole point of the fallback is that the answer still says what was asked.
    put_str(o, "- 未支持的组件 ");
    {
      char label[40];
      const size_t n = unescape_into(c->s + tname_at, tname_len, label, sizeof(label));
      if (n == SIZE_MAX || n >= sizeof(label)) {
        put_str(o, "(名字过长)");
      } else if (n == 0) {
        put_str(o, "(没有名字)");
      } else {
        label[n] = '\0';
        put_str(o, label);
      }
    }
    put_str(o, ":");
    if (have_props) {
      cur_t p;
      cur_init(&p, c->s, c->len);
      p.i = props_at;
      render_props_inline(&p, o);
    }
    put_char(o, '\n');
  }

  if (have_children) {
    size_t arr = children_at;
    cur_t a;
    cur_init(&a, c->s, c->len);
    a.i = arr + 1;
    bool first = true;
    for (;;) {
      skip_ws(&a);
      if (eat(&a, ']')) break;
      if (!first) put_char(o, '\n');
      first = false;
      render_node(&a, o, depth + 1);
      skip_ws(&a);
      if (eat(&a, ',')) continue;
      eat(&a, ']');
      break;
    }
    c->i = a.i;
    if (ui_component_is_container(comp_enum) && kind == UI_KIND_CONTAINER) put_char(o, '\n');
  }
}

size_t ui_to_markdown(const char* json, size_t len, char* out, size_t cap) {
  if (json == NULL || out == NULL || cap < 2) return 0;
  out[0] = '\0';

  cur_t c;
  cur_init(&c, json, len);
  skip_ws(&c);
  if (!eat(&c, '{')) return 0;

  out_t o;
  o.out = out;
  o.cap = cap;
  o.used = 0;
  o.overflow = false;

  skip_ws(&c);
  if (eat(&c, '}')) return 0;
  for (;;) {
    skip_ws(&c);
    size_t koff = 0;
    size_t klen = 0;
    if (!read_string(&c, &koff, &klen)) return 0;
    skip_ws(&c);
    if (!eat(&c, ':')) return 0;
    skip_ws(&c);
    const char* key = c.s + koff;
    if (name_eq(key, klen, "title") && at(&c, '"')) {
      size_t voff = 0;
      size_t vlen = 0;
      if (!read_string(&c, &voff, &vlen)) return 0;
      put_str(&o, "# ");
      put_json_string(&o, c.s + voff, vlen);
      put_str(&o, "\n\n");
    } else if (name_eq(key, klen, "root") && at(&c, '{')) {
      render_node(&c, &o, 0);
    } else if (!skip_value(&c, 0)) {
      return 0;
    }
    skip_ws(&c);
    if (eat(&c, ',')) continue;
    if (eat(&c, '}')) break;
    return 0;
  }
  if (o.overflow) {
    out[0] = '\0';
    return 0;
  }
  return o.used;
}
