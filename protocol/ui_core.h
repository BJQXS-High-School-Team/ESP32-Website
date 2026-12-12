// Declarative UI, the part that has to be decided before anything is stored.
//
// GOAL.md §9 asks for two ways to render an answer: a JSON component tree
// ("Declarative UI") and a whole HTML app ("Artifact"). This file is the first
// one's gate. It does not render anything — rendering belongs in the browser —
// it decides whether a model-written document is a document we are willing to
// serve, and what a reader should see if it is not.
//
// WHY A VALIDATOR AND NOT A PARSER THAT BUILDS A TREE
// The board has no reason to hold the tree: the client renders it, the board
// only has to refuse the ones that would make a browser or a reader unhappy.
// So this walks the bytes with a cursor and a depth counter, allocating nothing
// and adding no fields to mirror the JSON. The fallback renderer walks the same
// bytes, which is also why a rejected document still produces readable text:
// "超限降级为 Markdown" is not a second code path, it is the same walk with the
// limits switched off.
//
// WHAT A DOCUMENT LOOKS LIKE (schema v1)
//   {"v":1,"title":"…","root":{…}}
// A node is {"t":"text","id":"a1","props":{…},"children":[…]}:
//   Aliases: type for t, p for props, c for children. Use one spelling per field.
//   t         one of the names in ui_component_name(), required
//   id        optional, [a-z][a-z0-9_-]{0,23}, unique within the document
//   props     optional object, ≤ UI_PROPS_MAX keys, values are string (≤
//             UI_STRING_MAX bytes), number, bool, null, or an array of ≤
//             UI_ARRAY_MAX strings. Keys are [a-z][a-z0-9_]{0,23}.
//   children  optional array of ≤ UI_CHILDREN_MAX nodes
//   when      optional expression string; v1 only checks the shape (see
//             ui_expr_ok) — evaluating it is Phase 4.3's job
// Anything else at any level is a rejection, not a silent ignore: a model that
// invents a key will invent it again, and finding out at render time in a
// browser on the other side of the room is worse than finding out here.
//
// Pure C so the same code decides on the ESP32, on the C5 and in the host tests.
// No allocation, no Arduino, no clock, no logging.
#ifndef UI_CORE_H
#define UI_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Bounds. Chosen so that the worst legal document is still smaller than one
// tool result: 128 nodes × a short string each is ~8 KB, and the byte cap is the
// real backstop for a document made of long strings.
#define UI_MAX_NODES 128
#define UI_MAX_DEPTH 6
#define UI_DOC_MAX_BYTES (32 * 1024)
#define UI_STRING_MAX 512

// A chart carries its whole series inside ONE prop string ("1,2,3,..."), so the
// per-string cap cannot be 512 there: that is four numbers. This is still a hard
// bound, and the document cap below is what actually keeps the payload small.
#define UI_SERIES_MAX 8192
#define UI_PROPS_MAX 16
#define UI_CHILDREN_MAX 32
#define UI_ARRAY_MAX 16
#define UI_ID_MAX 24
#define UI_PROP_NAME_MAX 24
#define UI_EXPR_MAX 96
// Room for the reason, which ends up in a tool result the model reads.
#define UI_WHY_MAX 96

// Components, in the order GOAL.md §9.2/§9.3 lists them. The number is part of
// the wire format only in the sense that names are matched by string; the ids
// exist so the board can talk about a component (and so the renderer can have a
// switch) without strcmp-ing in three places.
typedef enum {
  UI_CARD = 0,
  UI_ROW,
  UI_COLUMN,
  UI_GRID,
  UI_TABS,
  UI_TEXT,
  UI_TITLE,
  UI_MARKDOWN,
  UI_TABLE,
  UI_METRIC,
  UI_PROGRESS,
  UI_BADGE,
  UI_ACCORDION,
  UI_TIMELINE,
  UI_CODEBLOCK,
  UI_BUTTON,
  UI_SLIDER,
  UI_INPUT,
  UI_TEXTAREA,
  UI_SELECT,
  UI_CHECKBOX,
  UI_RADIOGROUP,
  UI_SEGMENTED,
  UI_FORM,
  UI_DATEPICKER,
  UI_CHART,
  UI_MATH,
  UI_SWITCH, UI_STEPPER, UI_GAUGE, UI_CALLOUT, UI_DIVIDER,
  UI_COMPONENT_COUNT
} ui_component_t;

// What a component is for, so the fallback renderer and the depth rules can
// treat them in classes rather than one at a time.
typedef enum {
  UI_KIND_CONTAINER = 0,  // holds children, contributes no text of its own
  UI_KIND_TEXT,           // contributes text
  UI_KIND_DATA,           // renders values: table, metric, progress, badge…
  UI_KIND_INPUT,          // the reader can change it
} ui_kind_t;

// Why a document was refused. Ordered so that the first failure found is the one
// reported; the caller only ever sees one reason, which is what a model can act
// on.
typedef enum {
  UI_OK = 0,
  UI_ERR_SYNTAX,     // not JSON, or a form JSON does not allow
  UI_ERR_SIZE,       // longer than the byte cap
  UI_ERR_ROOT,       // missing v/root, or root is not a node
  UI_ERR_VERSION,    // v is not the version we speak
  UI_ERR_COMPONENT,  // unknown "t"
  UI_ERR_NODE_KEY,   // a key we do not accept on a node
  UI_ERR_PROP,       // a property key/value outside the v1 rules
  UI_ERR_DEPTH,      // deeper than UI_MAX_DEPTH
  UI_ERR_NODES,      // more nodes than UI_MAX_NODES
  UI_ERR_STRING,     // a string longer than UI_STRING_MAX
  UI_ERR_CHILDREN,   // more children than UI_CHILDREN_MAX
  UI_ERR_ID,         // malformed or duplicate id
  UI_ERR_EXPR,       // "when" is not a shape we will evaluate later
} ui_error_t;

// What the validator found. `nodes` counts every object that had a "t", so it is
// the number the client will have to instantiate; `bytes` is the input length
// actually consumed.
typedef struct {
  uint16_t nodes;
  uint16_t max_depth;
  uint32_t bytes;
  uint16_t strings;      // how many strings were seen (cheap, useful in tests)
  uint16_t unknown_props;  // props 里这个组件不认识的键（只报告，不拒绝）
  // 第一个不认识的键名在输入里的位置（偏移相对传给 ui_validate 的那块正文），
  // 想把它原样念出来的人自己切，不必在这里再复制一份字符。
  uint16_t unknown_off;
  uint8_t unknown_len;
  // 顶层的多余键（version/schema/type 之类）：与 unknown_props 同一套哲学——只报告，
  // 不拒绝。渲染器本来就只读 v/title/root，为一个多余的键把整份界面作废，换来的
  // 只是模型重试一轮。
  uint16_t unknown_root;
  uint16_t unknown_root_off;
  uint8_t unknown_root_len;
} ui_report_t;

// Per-call limits. Pass ui_limits_default() unless a caller has a reason.
typedef struct {
  uint16_t max_nodes;
  uint8_t max_depth;
  uint16_t max_string;
  uint16_t max_bytes;
  uint8_t max_props;
  uint8_t max_children;
} ui_limits_t;

ui_limits_t ui_limits_default(void);

// Validates a document. Returns UI_OK, or the first reason it stopped, with a
// short explanation in `why` (may be NULL). `report` may be NULL; when given it
// is filled even on failure, so a caller can tell "refused at node 40" from
// "refused at the first byte".
ui_error_t ui_validate(const char* json, size_t len, const ui_limits_t* limits, ui_report_t* report,
                       char* why, size_t why_cap);

const char* ui_error_name(ui_error_t err);
// A sentence for the model/user, in Chinese, because it ends up in a transcript.
const char* ui_error_text(ui_error_t err);

// The component table.
const char* ui_component_name(ui_component_t comp);
ui_kind_t ui_component_kind(ui_component_t comp);
// -1 when the name is not a component. `len` is explicit so a slice of a larger
// buffer can be looked up without copying it.
int ui_component_lookup(const char* name, size_t len);
bool ui_component_is_container(ui_component_t comp);

// The v1 expression shape: `state.<name>`, `state.<name>.<field>`, optionally
// compared (`==`, `!=`, `<`, `>`, `<=`, `>=`) with a quoted string, a number or
// true/false, and joined with `&&`/`||`. No calls, no arithmetic, no member
// access beyond one dot pair. Rejecting here is what keeps Phase 4.3 honest:
// whatever the evaluator later accepts, it will be a subset of this.
bool ui_expr_ok(const char* expr, size_t len);

// Renders the document as Markdown. Always succeeds on a document whose JSON is
// sound; unknown components contribute only their children, and the limits are
// not enforced (that is the point of a fallback). Returns the length written, or
// 0 when the JSON is not walkable or `out` is too small — a half-rendered answer
// would be worse than a plain "这份界面没能渲染".
size_t ui_to_markdown(const char* json, size_t len, char* out, size_t cap);

#ifdef __cplusplus
}
#endif

#endif  // UI_CORE_H
