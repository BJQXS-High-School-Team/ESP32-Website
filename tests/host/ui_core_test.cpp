// Host tests for protocol/ui_core.c.
//
// Two things are being tested here and they are different in kind:
//  - the validator, which must refuse exactly the documents we named and say
//    which rule broke, because that sentence ends up in a transcript the model
//    reads and tries again from;
//  - the Markdown fallback, which must keep the CONTENT of a document it may
//    refuse. A fallback that drops text is worse than no fallback: the reader
//    cannot tell a summarised answer from a lost one.
#include <cstdio>
#include <cstring>
#include <string>

#include "ui_core.h"

namespace {

int gChecks = 0;
int gFailures = 0;

void check(bool ok, const char* what) {
  ++gChecks;
  if (ok) return;
  ++gFailures;
  std::printf("  FAIL %s\n", what);
}

void checkEq(long got, long want, const char* what) {
  ++gChecks;
  if (got == want) return;
  ++gFailures;
  std::printf("  FAIL %s (got %ld, want %ld)\n", what, got, want);
}

void checkStr(const std::string& got, const std::string& want, const char* what) {
  ++gChecks;
  if (got == want) return;
  ++gFailures;
  std::printf("  FAIL %s\n    got  [%s]\n    want [%s]\n", what, got.c_str(), want.c_str());
}

ui_error_t val(const char* json, char* why = nullptr, size_t cap = 0, ui_report_t* rep = nullptr) {
  return ui_validate(json, std::strlen(json), nullptr, rep, why, cap);
}

// Asserts both the code and that a reason was written, because a refusal with an
// empty `why` is the same as no refusal as far as the model is concerned.
void checkReject(const char* json, ui_error_t want, const char* what) {
  char why[UI_WHY_MAX];
  why[0] = '\0';
  const ui_error_t got = val(json, why, sizeof(why));
  ++gChecks;
  if (got == want && why[0] != '\0') return;
  ++gFailures;
  std::printf("  FAIL %s (got %s, want %s, why \"%s\")\n", what, ui_error_name(got),
              ui_error_name(want), why);
}

void checkAccept(const char* json, const char* what) {
  char why[UI_WHY_MAX];
  why[0] = '\0';
  const ui_error_t got = val(json, why, sizeof(why));
  ++gChecks;
  if (got == UI_OK) return;
  ++gFailures;
  std::printf("  FAIL %s (refused with %s: %s)\n", what, ui_error_name(got), why);
}

std::string nest(int levels) {
  std::string out = "{\"v\":1,\"root\":";
  for (int i = 0; i < levels; ++i) out += "{\"t\":\"card\",\"children\":[";
  out += "{\"t\":\"text\"}";
  for (int i = 0; i < levels; ++i) out += "]}";
  out += "}";
  return out;
}

void test_limits_default() {
  const ui_limits_t l = ui_limits_default();
  checkEq(l.max_nodes, UI_MAX_NODES, "default node cap");
  checkEq(l.max_depth, UI_MAX_DEPTH, "default depth cap");
  checkEq(l.max_string, UI_STRING_MAX, "default string cap");
  checkEq(l.max_bytes, UI_DOC_MAX_BYTES, "default byte cap");
  checkEq(l.max_props, UI_PROPS_MAX, "default props cap");
  checkEq(l.max_children, UI_CHILDREN_MAX, "default children cap");
}

void test_components() {
  checkEq(UI_COMPONENT_COUNT, 32, "component count");
  checkStr(ui_component_name(UI_CARD), "card", "first name");
  checkStr(ui_component_name(UI_DATEPICKER), "datepicker", "last datepicker");
  checkStr(ui_component_name(UI_CHART), "chart", "chart name");
  checkStr(ui_component_name(UI_MATH), "math", "math name");
  checkStr(ui_component_name(static_cast<ui_component_t>(UI_COMPONENT_COUNT - 1)), "divider", "last name");
  checkStr(ui_component_name(UI_COMPONENT_COUNT), "?", "name out of range");
  checkStr(ui_component_name((ui_component_t)-3), "?", "negative name");
  checkEq(ui_component_kind(UI_CARD), UI_KIND_CONTAINER, "card is a container");
  checkEq(ui_component_kind(UI_TEXT), UI_KIND_TEXT, "text is text");
  checkEq(ui_component_kind(UI_TABLE), UI_KIND_DATA, "table is data");
  checkEq(ui_component_kind(UI_CHECKBOX), UI_KIND_INPUT, "checkbox is input");
  checkEq(ui_component_kind(UI_CHART), UI_KIND_DATA, "chart is data");
  checkEq(ui_component_kind(UI_MATH), UI_KIND_TEXT, "math is text");
  check(ui_component_is_container(UI_FORM), "form is a container");
  check(!ui_component_is_container(UI_BUTTON), "button is not a container");

  // Lookup folds case and ignores separators: a model that writes RadioGroup
  // must not lose a whole document over a hyphen.
  checkEq(ui_component_lookup("card", 4), UI_CARD, "lookup exact");
  checkEq(ui_component_lookup("RadioGroup", 10), UI_RADIOGROUP, "lookup camel case");
  checkEq(ui_component_lookup("radio-group", 11), UI_RADIOGROUP, "lookup kebab");
  checkEq(ui_component_lookup("radio_group", 11), UI_RADIOGROUP, "lookup snake");
  checkEq(ui_component_lookup("CodeBlock", 9), UI_CODEBLOCK, "lookup codeblock");
  checkEq(ui_component_lookup("DATEPICKER", 10), UI_DATEPICKER, "lookup upper");
  checkEq(ui_component_lookup("Chart", 5), UI_CHART, "lookup chart");
  // Models shorten "column"; the alias has to resolve, or the validator drops a
  // document the renderer would have drawn.
  checkEq(ui_component_lookup("col", 3), UI_COLUMN, "lookup col alias");
  checkEq(ui_component_lookup("cols", 4), UI_COLUMN, "lookup cols alias");
  checkEq(ui_component_lookup("stack", 5), UI_COLUMN, "lookup stack alias");
  checkEq(ui_component_lookup("math", 4), UI_MATH, "lookup math");
  checkEq(ui_component_lookup("cards", 5), -1, "lookup plural refused");
  checkEq(ui_component_lookup("car", 3), -1, "lookup prefix refused");
  checkEq(ui_component_lookup("", 0), -1, "lookup empty");
  checkEq(ui_component_lookup(nullptr, 3), -1, "lookup null");
}

void test_valid_documents() {
  ui_report_t rep;
  checkAccept("{\"v\":1,\"root\":{\"t\":\"card\"}}", "minimal document");
  checkEq(val("{\"v\":1,\"root\":{\"t\":\"card\"}}", nullptr, 0, &rep), UI_OK, "minimal again");
  checkEq(rep.nodes, 1, "minimal node count");
  checkEq(rep.max_depth, 1, "minimal depth");

  checkAccept("{\"v\":1,\"title\":\"报表\",\"root\":{\"t\":\"card\",\"children\":[]}}",
              "empty children array");

  const char* full =
      "{\"v\":1,\"title\":\"本月\",\"root\":{\"t\":\"column\",\"id\":\"root\","
      "\"props\":{\"gap\":4,\"tight\":true,\"note\":null,\"tags\":[\"a\",\"b\"]},"
      "\"children\":["
      "{\"t\":\"title\",\"props\":{\"text\":\"概况\"}},"
      "{\"t\":\"metric\",\"id\":\"m1\",\"props\":{\"label\":\"内存\",\"value\":42,\"unit\":\"kB\"}},"
      "{\"t\":\"card\",\"when\":\"state.tab == \\\"mem\\\"\",\"children\":["
      "{\"t\":\"text\",\"props\":{\"text\":\"剩余 93 KB\"}}]}]}}";
  checkEq(ui_validate(full, std::strlen(full), nullptr, &rep, nullptr, 0), UI_OK, "full document");
  checkEq(rep.nodes, 5, "full node count");
  checkEq(rep.max_depth, 3, "full depth");

  // Keys fold like component names do, so "T" and "TITLE" are still t/title.
  checkAccept("{\"V\":1,\"ROOT\":{\"T\":\"card\"}}", "uppercase keys tolerated");
  // Whitespace anywhere a token boundary allows it.
  checkAccept("  {\n\"v\" :\t1 ,\n \"root\" : { \"t\" : \"card\" } }\n ", "whitespace tolerated");
}

void test_syntax() {
  checkReject("", UI_ERR_ROOT, "empty input");
  checkReject("[]", UI_ERR_ROOT, "array at top level");
  checkReject("{}", UI_ERR_ROOT, "empty object");
  checkReject("{\"v\":1,\"root\":{\"t\":\"card\"}", UI_ERR_SYNTAX, "missing closing brace");
  checkReject("{\"v\":1,\"root\":{\"t\":\"card\"}}}", UI_ERR_SYNTAX, "trailing junk");
  checkReject("{\"v\":1,\"root\":{\"t\":\"card\"}} x", UI_ERR_SYNTAX, "trailing text");
  checkReject("{\"v\":1,\"root\":{\"t\":\"card\",}}", UI_ERR_SYNTAX, "trailing comma in node");
  checkReject("{\"v\":1,\"root\":{\"t\":\"card\",\"props\":{\"a\":,}}}", UI_ERR_SYNTAX,
              "missing value");
  checkReject("{\"v\":1,\"root\":{\"t\":\"ca\\qrd\"}}", UI_ERR_SYNTAX, "bad escape");
  checkReject("{\"v\":1,\"root\":{\"t\":\"card\"},,}", UI_ERR_SYNTAX, "double comma");
  checkReject("{\"v\":1,\"root\":{\"t\":\"card\"}", UI_ERR_SYNTAX, "unbalanced");
}

void test_root_keys() {
  checkReject("{\"v\":1}", UI_ERR_ROOT, "missing root");
  checkReject("{\"root\":{\"t\":\"card\"}}", UI_ERR_ROOT, "missing version");
  checkReject("{\"v\":1,\"root\":\"card\"}", UI_ERR_SYNTAX, "root is a string");
  // An extra top-level key is reported, not fatal: the renderer only reads v/title/
  // root, and refusing the whole document for a stray "version" cost the model a
  // retry and the user the panel. Same philosophy as unknown props.
  {
    ui_report_t rep;
    const char* doc = "{\"v\":1,\"root\":{\"t\":\"card\"},\"version\":1}";
    checkEq(ui_validate(doc, std::strlen(doc), nullptr, &rep, nullptr, 0), UI_OK,
            "unknown top key tolerated");
    checkEq(rep.unknown_root, 1, "unknown top key counted");
    checkEq(rep.unknown_root_len, 7, "unknown top key named");
    checkEq(std::memcmp(doc + rep.unknown_root_off, "version", 7), 0, "unknown top key offset");
  }
  checkReject("{\"v\":1,\"root\":{\"t\":\"card\"},\"Title\":5}", UI_ERR_SYNTAX, "title not string");
}

void test_version() {
  checkReject("{\"v\":2,\"root\":{\"t\":\"card\"}}", UI_ERR_VERSION, "version 2");
  checkReject("{\"v\":1.0,\"root\":{\"t\":\"card\"}}", UI_ERR_VERSION, "version 1.0");
  checkReject("{\"v\":\"1\",\"root\":{\"t\":\"card\"}}", UI_ERR_VERSION, "version as string");
  checkReject("{\"v\":true,\"root\":{\"t\":\"card\"}}", UI_ERR_VERSION, "version as bool");
  checkAccept("{\"v\":1,\"v\":1,\"root\":{\"t\":\"card\"}}", "repeated version is harmless");
}

void test_component_errors() {
  checkReject("{\"v\":1,\"root\":{\"t\":\"chart3d\"}}", UI_ERR_COMPONENT, "unknown component");
  checkReject("{\"v\":1,\"root\":{}}", UI_ERR_COMPONENT, "missing t");
  checkReject("{\"v\":1,\"root\":{\"props\":{}}}", UI_ERR_COMPONENT, "node without t");
  checkReject("{\"v\":1,\"root\":{\"t\":3}}", UI_ERR_COMPONENT, "t is a number");
  checkReject("{\"v\":1,\"root\":{\"t\":\"card\",\"t\":\"card\"}}", UI_ERR_NODE_KEY,
              "t twice is a key error");
}

void test_node_keys() {
  checkReject("{\"v\":1,\"root\":{\"t\":\"card\",\"style\":\"x\"}}", UI_ERR_NODE_KEY,
              "unknown node key");
  checkReject("{\"v\":1,\"root\":{\"t\":\"card\",\"child\":[]}}", UI_ERR_NODE_KEY,
              "misspelled children");
  char why[UI_WHY_MAX];
  val("{\"v\":1,\"root\":{\"t\":\"card\",\"style\":\"x\"}}", why, sizeof(why));
  check(std::strstr(why, "style") != nullptr, "why names the offending key");
}

void test_props() {
  checkAccept("{\"v\":1,\"root\":{\"t\":\"card\",\"props\":{}}}", "empty props");
  checkAccept("{\"v\":1,\"root\":{\"t\":\"card\",\"props\":{\"n\":1,\"f\":-2.5,\"e\":1e9,"
              "\"b\":false,\"z\":null,\"s\":\"x\",\"a\":[\"p\",\"q\"]}}}",
              "every allowed value type");
  checkReject("{\"v\":1,\"root\":{\"t\":\"card\",\"props\":{\"Bad\":1}}}", UI_ERR_PROP,
              "uppercase prop name");
  checkReject("{\"v\":1,\"root\":{\"t\":\"card\",\"props\":{\"a-b\":1}}}", UI_ERR_PROP,
              "hyphen in prop name");
  checkReject("{\"v\":1,\"root\":{\"t\":\"card\",\"props\":{\"a\":{\"b\":1}}}}", UI_ERR_PROP,
              "nested object as prop");
  checkReject("{\"v\":1,\"root\":{\"t\":\"card\",\"props\":{\"a\":[1,2]}}}", UI_ERR_PROP,
              "array of numbers as prop");
  checkReject("{\"v\":1,\"root\":{\"t\":\"card\",\"props\":{\"a\":[true]}}}", UI_ERR_PROP,
              "array of bools as prop");

  // 4.4 bindings: {"bind":"name"} is the only object a prop may hold.
  checkAccept("{\"v\":1,\"root\":{\"t\":\"slider\",\"props\":{\"value\":{\"bind\":\"level\"}}}}",
              "a bound prop");
  checkReject("{\"v\":1,\"root\":{\"t\":\"slider\",\"props\":{\"value\":{\"bind\":\"Level\"}}}}",
              UI_ERR_PROP, "bound name with an uppercase letter");
  checkReject("{\"v\":1,\"root\":{\"t\":\"slider\",\"props\":{\"value\":{\"bnd\":\"level\"}}}}",
              UI_ERR_PROP, "misspelled bind key");
  checkReject("{\"v\":1,\"root\":{\"t\":\"slider\",\"props\":{\"value\":{\"bind\":\"a\",\"x\":1}}}}",
              UI_ERR_PROP, "bind with a second key");
  checkReject("{\"v\":1,\"root\":{\"t\":\"slider\",\"props\":{\"value\":{\"bind\":1}}}}", UI_ERR_PROP,
              "bind with a number");
  checkReject("{\"v\":1,\"root\":{\"t\":\"slider\",\"props\":{\"value\":{\"bind\":\"a b\"}}}}",
              UI_ERR_PROP, "bind name with a space");

  // 17 properties: one past the cap.
  std::string many = "{\"v\":1,\"root\":{\"t\":\"card\",\"props\":{";
  for (int i = 0; i < 17; ++i) {
    if (i > 0) many += ",";
    many += "\"k";
    many += std::to_string(i).c_str();
    many += "\":1";
  }
  many += "}}}";
  checkReject(many.c_str(), UI_ERR_PROP, "too many props");

  std::string wide = "{\"v\":1,\"root\":{\"t\":\"card\",\"props\":{\"a\":[";
  for (int i = 0; i < 17; ++i) {
    if (i > 0) wide += ",";
    wide += "\"x\"";
  }
  wide += "]}}}";
  checkReject(wide.c_str(), UI_ERR_PROP, "array past the item cap");

  std::string longString = "{\"v\":1,\"root\":{\"t\":\"text\",\"props\":{\"text\":\"";
  longString.append(UI_STRING_MAX + 1, 'a');
  longString += "\"}}}";
  checkReject(longString.c_str(), UI_ERR_STRING, "string past the cap");

  std::string exact = "{\"v\":1,\"root\":{\"t\":\"text\",\"props\":{\"text\":\"";
  exact.append(UI_STRING_MAX, 'a');
  exact += "\"}}}";
  checkAccept(exact.c_str(), "string exactly at the cap");

  std::string longTitle = "{\"v\":1,\"title\":\"";
  longTitle.append(UI_STRING_MAX + 1, 'a');
  longTitle += "\",\"root\":{\"t\":\"card\"}}";
  checkReject(longTitle.c_str(), UI_ERR_STRING, "title past the cap");
}

void test_depth_and_size() {
  ui_report_t rep;
  char why[UI_WHY_MAX];
  // nest(n) is the root card plus n-1 nested cards and a text leaf, so its depth
  // is n + 1 and its node count is n + 1: five levels of card reaches the cap of
  // six only when the leaf is counted.
  const std::string six = nest(5);
  checkEq(ui_validate(six.c_str(), six.size(), nullptr, &rep, why, sizeof(why)), UI_OK,
          "six levels fit");
  checkEq(rep.max_depth, 6, "six levels deep");
  checkEq(rep.nodes, 6, "five cards and a leaf");

  const std::string seven = nest(6);
  checkEq(ui_validate(seven.c_str(), seven.size(), nullptr, &rep, why, sizeof(why)), UI_ERR_DEPTH,
          "seven levels refused");
  checkEq(rep.nodes, 6, "refusal still reports what it counted");
}

void test_nodes_and_children() {
  // A flat-but-wide tree: root + 32 children, each with 3 children = 129 nodes.
  std::string wide = "{\"v\":1,\"root\":{\"t\":\"card\",\"children\":[";
  for (int i = 0; i < 32; ++i) {
    if (i > 0) wide += ",";
    wide += "{\"t\":\"card\",\"children\":[{\"t\":\"text\"},{\"t\":\"text\"},{\"t\":\"text\"}]}";
  }
  wide += "]}}";
  checkReject(wide.c_str(), UI_ERR_NODES, "129 nodes refused");

  std::string exact = "{\"v\":1,\"root\":{\"t\":\"card\",\"children\":[";
  for (int i = 0; i < 32; ++i) {
    if (i > 0) exact += ",";
    if (i == 0) {
      exact += "{\"t\":\"card\",\"children\":[{\"t\":\"text\"},{\"t\":\"text\"},{\"t\":\"text\"}]}";
    } else {
      exact += "{\"t\":\"card\",\"children\":[{\"t\":\"text\"},{\"t\":\"text\"},{\"t\":\"text\"}]}";
    }
  }
  exact += "]}}";
  // 1 + 32 + 96 = 129 nodes, still one too many: the cap is the cap.
  checkReject(exact.c_str(), UI_ERR_NODES, "wide tree over the cap");

  std::string ok = "{\"v\":1,\"root\":{\"t\":\"card\",\"children\":[";
  for (int i = 0; i < 31; ++i) {
    if (i > 0) ok += ",";
    ok += "{\"t\":\"card\",\"children\":[{\"t\":\"text\"},{\"t\":\"text\"},{\"t\":\"text\"}]}";
  }
  ok += "]}}";
  checkAccept(ok.c_str(), "125 nodes fit");

  std::string kids = "{\"v\":1,\"root\":{\"t\":\"card\",\"children\":[";
  for (int i = 0; i < 33; ++i) {
    if (i > 0) kids += ",";
    kids += "{\"t\":\"text\"}";
  }
  kids += "]}}";
  checkReject(kids.c_str(), UI_ERR_CHILDREN, "33 children refused");

  std::string doc = "{\"v\":1,\"title\":\"";
  doc.append(UI_DOC_MAX_BYTES + 1, 'a');
  doc += "\",\"root\":{\"t\":\"card\"}}";
  checkReject(doc.c_str(), UI_ERR_SIZE, "document past the byte cap");

  // A caller that asks for less gets less: the limits are per call.
  ui_limits_t tight = ui_limits_default();
  tight.max_nodes = 2;
  const std::string three = "{\"v\":1,\"root\":{\"t\":\"card\",\"children\":[{\"t\":\"card\","
                            "\"children\":[{\"t\":\"text\"}]}]}}";
  checkEq(ui_validate(three.c_str(), three.size(), &tight, nullptr, nullptr, 0), UI_ERR_NODES,
          "per-call node cap");
}

void test_ids() {
  checkAccept("{\"v\":1,\"root\":{\"t\":\"card\",\"id\":\"a1\"}}", "id with digit");
  checkAccept("{\"v\":1,\"root\":{\"t\":\"card\",\"id\":\"a-b_c\"}}", "id with separators");
  checkReject("{\"v\":1,\"root\":{\"t\":\"card\",\"id\":\"A1\"}}", UI_ERR_ID, "uppercase id");
  checkReject("{\"v\":1,\"root\":{\"t\":\"card\",\"id\":\"1a\"}}", UI_ERR_ID, "digit first");
  checkReject("{\"v\":1,\"root\":{\"t\":\"card\",\"id\":\"a b\"}}", UI_ERR_ID, "space in id");
  checkReject("{\"v\":1,\"root\":{\"t\":\"card\",\"id\":5}}", UI_ERR_ID, "id is a number");

  std::string longId = "{\"v\":1,\"root\":{\"t\":\"card\",\"id\":\"";
  longId.append(UI_ID_MAX + 1, 'a');
  longId += "\"}}";
  checkReject(longId.c_str(), UI_ERR_ID, "id past the cap");

  // 重名：浏览器那边 id 就是 DOM 的身份证，"绑定"和事件都靠它找人。两个节点同名时
  // getElementById 只给第一个，第二个永远收不到状态 —— 文档看着是好的，行为是坏的，
  // 所以校验器必须当场拒绝，而不是留给运行时去撞。
  checkReject("{\"v\":1,\"root\":{\"t\":\"card\",\"id\":\"a\",\"children\":["
              "{\"t\":\"text\",\"id\":\"a\"}]}}",
              UI_ERR_ID, "the same id twice in one document");
  checkReject("{\"v\":1,\"root\":{\"t\":\"card\",\"children\":["
              "{\"t\":\"row\",\"children\":[{\"t\":\"text\",\"id\":\"deep\"}]},"
              "{\"t\":\"text\",\"id\":\"deep\"}]}}",
              UI_ERR_ID, "the same id at different depths");
  checkAccept("{\"v\":1,\"root\":{\"t\":\"card\",\"id\":\"a\",\"children\":["
              "{\"t\":\"text\",\"id\":\"b\"}]}}",
              "two different ids are fine");
  checkAccept("{\"v\":1,\"root\":{\"t\":\"card\",\"id\":\"a\",\"children\":["
              "{\"t\":\"text\",\"id\":\"ab\"},{\"t\":\"text\",\"id\":\"a-b\"}]}}",
              "ids sharing a prefix are not duplicates");
  // 名字像但不同名：比较的是整段字节，不是前缀。
  checkAccept("{\"v\":1,\"root\":{\"t\":\"card\",\"children\":["
              "{\"t\":\"text\",\"id\":\"x1\"},{\"t\":\"text\",\"id\":\"x2\"}]}}",
              "distinct ids pass");
}

void test_expressions() {
  check(ui_expr_ok("state.tab", 9), "state.name");
  check(ui_expr_ok("state.tab.mem", 13), "state.name.field");
  check(ui_expr_ok("state.a == \"x\"", 14), "equality with a string");
  check(ui_expr_ok("state.n >= 3", 12), "comparison with a number");
  check(ui_expr_ok("state.n > -1.5", 14), "comparison with a negative number");
  check(ui_expr_ok("state.b == true", 15), "comparison with true");
  check(ui_expr_ok("state.b != false", 16), "inequality with false");
  check(ui_expr_ok("state.a && state.b", 18), "two terms");
  check(ui_expr_ok("state.a==\"x\"||state.b", 21), "no spaces and both joins");
  check(ui_expr_ok("state.a && state.b == 3 && state.c", 34), "three terms");
  check(ui_expr_ok("  state.a  ", 11), "surrounding space");
  // The client recurses one level per join and stops at eight levels, so seven
  // joins is the deepest chain it can evaluate; the eighth is refused here
  // instead of costing an answer.
  {
    std::string seven = "state.a";
    for (int k = 0; k < 7; ++k) seven += " && state.b";
    check(ui_expr_ok(seven.c_str(), seven.size()), "seven joins are what the client can evaluate");
    const std::string eight = seven + " && state.c";
    check(!ui_expr_ok(eight.c_str(), eight.size()), "an eighth join is refused");
  }

  check(!ui_expr_ok("tab", 3), "bare name");
  check(!ui_expr_ok("state.", 6), "no name after the dot");
  check(!ui_expr_ok("state.a.", 8), "dangling dot");
  check(!ui_expr_ok("state.a.length > 3", 19), "two dots");
  check(!ui_expr_ok("state.a + 1", 11), "arithmetic");
  check(!ui_expr_ok("state.a == 'x'", 14), "single quotes");
  check(!ui_expr_ok("state.a ==", 10), "missing value");
  check(!ui_expr_ok("state.a &&", 10), "trailing join");
  check(!ui_expr_ok("eval(1)", 7), "no calls");
  check(!ui_expr_ok("state.a == \"unterminated", 24), "unterminated string");
  check(!ui_expr_ok("state.1a", 8), "name starting with a digit");
  // Reserved names: the client refuses these by name, so the board must too —
  // otherwise a document that can never render still costs a whole answer.
  check(!ui_expr_ok("state.constructor", 17), "constructor as the name");
  check(!ui_expr_ok("state.a.constructor", 19), "constructor as the field");
  check(!ui_expr_ok("state.prototype", 15), "prototype as the name");
  check(!ui_expr_ok("state.a.tostring", 16), "tostring as the field");
  check(!ui_expr_ok("state.a.hasownproperty", 22), "hasownproperty as the field");
  check(ui_expr_ok("state.constructors", 18), "a longer name that only starts alike");
  check(ui_expr_ok("state.a.to_string", 16), "and a field with an underscore");
  check(!ui_expr_ok(nullptr, 3), "null expression");
  check(!ui_expr_ok("state.a", 0), "zero length");

  std::string tooLong(UI_EXPR_MAX + 1, 'a');
  check(!ui_expr_ok(tooLong.c_str(), tooLong.size()), "expression past the cap");
}

std::string render(const char* json) {
  char buf[4096];
  buf[0] = '\0';
  const size_t n = ui_to_markdown(json, std::strlen(json), buf, sizeof(buf));
  if (n == 0) return std::string();
  return std::string(buf, n);
}

void test_markdown() {
  const std::string doc =
      "{\"v\":1,\"title\":\"本月概览\",\"root\":{\"t\":\"card\",\"children\":["
      "{\"t\":\"title\",\"props\":{\"text\":\"内存\"}},"
      "{\"t\":\"text\",\"props\":{\"value\":\"还剩 93 KB\"}},"
      "{\"t\":\"metric\",\"props\":{\"label\":\"堆\",\"value\":42,\"unit\":\"kB\"}},"
      "{\"t\":\"codeblock\",\"props\":{\"code\":\"int x = 1;\"}},"
      "{\"t\":\"badge\",\"props\":{\"text\":\"正常\"}}]}}";
  const std::string md = render(doc.c_str());
  check(!md.empty(), "markdown rendered");
  check(md.find("# 本月概览") != std::string::npos, "title becomes a heading");
  check(md.find("## 内存") != std::string::npos, "title component becomes a sub-heading");
  check(md.find("还剩 93 KB") != std::string::npos, "text value kept");
  check(md.find("- metric: label=堆 · value=42 · unit=kB") != std::string::npos,
        "metric flattens to key=value");
  check(md.find("```") != std::string::npos, "codeblock is fenced");
  check(md.find("int x = 1;") != std::string::npos, "code kept");
  check(md.find("- badge: text=正常") != std::string::npos, "badge kept");
  check(md.find("## 内存") < md.find("还剩 93 KB"), "document order preserved");

  // Escapes are decoded so the reader sees text, not JSON.
  checkStr(render("{\"v\":1,\"root\":{\"t\":\"text\",\"props\":{\"text\":\"a\\nb\\\"c\"}}}"),
           "a\nb\"c\n\n", "escapes decoded");
  checkStr(render("{\"v\":1,\"root\":{\"t\":\"text\",\"props\":{\"text\":\"\\u4e2d\\u6587\"}}}"),
           "中文\n\n", "\\u escapes decoded");
  checkStr(render("{\"v\":1,\"root\":{\"t\":\"text\",\"props\":{\"text\":\"\\ud83d\\ude00\"}}}"),
           "??\n\n", "a surrogate pair degrades to question marks");

  // A bound control in the fallback says what it follows. Printing the raw JSON
  // would read as a component that failed rather than as one tied to state.
  checkStr(render("{\"v\":1,\"root\":{\"t\":\"slider\",\"props\":{\"label\":\"音量\","
                  "\"value\":{\"bind\":\"volume\"}}}}"),
           "- slider: label=音量 · value=(绑定 volume)\n", "binding reads as a reference");

  // Containers contribute children only, and unknown components keep their props
  // (a refused document is exactly the case the fallback exists for).
  checkStr(render("{\"v\":1,\"root\":{\"t\":\"row\",\"children\":[{\"t\":\"text\","
                  "\"props\":{\"text\":\"左\"}},{\"t\":\"text\",\"props\":{\"text\":\"右\"}}]}}"),
           "左\n\n\n右\n\n\n", "row renders children in order");
  const std::string unknown = render("{\"v\":1,\"root\":{\"t\":\"card\",\"children\":["
                                     "{\"t\":\"carousel\",\"props\":{\"text\":\"轮播\"}}]}}");
  check(unknown.find("未支持的组件") != std::string::npos, "unknown component is named");
  // The NAME has to appear, not just the sentence: a document with five nodes
  // and one unknown component is otherwise unreadable about which one was lost.
  check(unknown.find("carousel") != std::string::npos, "unknown component keeps its own name");
  check(unknown.find("轮播") != std::string::npos, "unknown component keeps its content");

  // A buffer too small must fail rather than truncate mid-document.
  char small[16];
  checkEq(ui_to_markdown(doc.c_str(), doc.size(), small, sizeof(small)), 0, "small buffer refuses");
  checkStr(small, "", "small buffer left empty");

  checkEq(ui_to_markdown("[]", 2, small, sizeof(small)), 0, "non-object renders nothing");
  checkEq(ui_to_markdown(nullptr, 4, small, sizeof(small)), 0, "null json");
  checkEq(ui_to_markdown("{}", 2, nullptr, 10), 0, "null out");

  // A document with no root still renders its title: partial is better than none.
  checkStr(render("{\"title\":\"只有标题\"}"), "# 只有标题\n\n", "title without a root");
}

void test_chart_and_math() {
  // 4.5: a chart is data, so the document only carries the numbers and the
  // server-side fallback carries the SHAPE. Two thousand numbers in a Markdown
  // answer would bury the sentence the reader asked for.
  checkAccept("{\"v\":1,\"root\":{\"t\":\"chart\",\"props\":{\"type\":\"line\",\"series\":\"1,2,3,4\"}}}",
              "chart accepted");
  checkStr(render("{\"v\":1,\"root\":{\"t\":\"chart\",\"props\":{\"type\":\"line\","
                  "\"series\":\"1,2,3,4\"}}}"),
           "- chart: line \xc2\xb7 4 \xe7\x82\xb9 \xc2\xb7 \xe8\x8c\x83\xe5\x9b\xb4 1 - 4\n",
           "chart becomes a one-line summary");
  checkStr(render("{\"v\":1,\"root\":{\"t\":\"chart\",\"props\":{\"series\":\"7\"}}}"),
           "- chart: line \xc2\xb7 1 \xe7\x82\xb9 \xc2\xb7 \xe8\x8c\x83\xe5\x9b\xb4 7 - 7\n",
           "chart defaults to line");
  checkStr(render("{\"v\":1,\"root\":{\"t\":\"chart\",\"props\":{\"type\":\"bar\","
                  "\"series\":\"1.5, 2.25, -3\"}}}"),
           "- chart: bar \xc2\xb7 3 \xe7\x82\xb9 \xc2\xb7 \xe8\x8c\x83\xe5\x9b\xb4 -3 - 2.25\n",
           "decimals survive and the range is signed");
  checkStr(render("{\"v\":1,\"root\":{\"t\":\"chart\",\"props\":{\"series\":\"\"}}}"),
           "- chart: line \xc2\xb7 0 \xe7\x82\xb9\n", "an empty series says zero points");
  // Junk stops the count instead of being skipped: a series that is half text is
  // a series the model got wrong, and reporting a bigger number would hide that.
  checkStr(render("{\"v\":1,\"root\":{\"t\":\"chart\",\"props\":{\"series\":\"1,2,oops,4\"}}}"),
           "- chart: line \xc2\xb7 2 \xe7\x82\xb9 \xc2\xb7 \xe8\x8c\x83\xe5\x9b\xb4 1 - 2\n",
           "junk ends the series");

  // The per-string cap cannot apply to a series: 600 numbers is data, while 600
  // bytes of label is a run-on caption and stays refused.
  std::string many = "\"1";
  for (int i = 0; i < 600; ++i) many += ",1";
  many += "\"";
  const std::string chartOk = "{\"v\":1,\"root\":{\"t\":\"chart\",\"props\":{\"series\":" + many + "}}}";
  checkAccept(chartOk.c_str(), "a long series is data, not a label");
  std::string huge = "\"1";
  for (int i = 0; i < 4200; ++i) huge += ",1";
  huge += "\"";
  const std::string chartHuge = "{\"v\":1,\"root\":{\"t\":\"chart\",\"props\":{\"series\":" + huge + "}}}";
  checkReject(chartHuge.c_str(), UI_ERR_STRING, "a series past the data cap is refused");
  std::string longLabel = "\"";
  longLabel.append(600, 'x');
  longLabel += "\"";
  const std::string labelDoc = "{\"v\":1,\"root\":{\"t\":\"text\",\"props\":{\"text\":" + longLabel + "}}}";
  checkReject(labelDoc.c_str(), UI_ERR_STRING, "a long text is still refused");

  // math: a formula has no Markdown rendering, and a code span is the form that
  // survives every viewer while keeping the source the model wrote.
  checkAccept("{\"v\":1,\"root\":{\"t\":\"math\",\"props\":{\"expr\":\"E=mc^2\"}}}", "math accepted");
  checkStr(render("{\"v\":1,\"root\":{\"t\":\"math\",\"props\":{\"expr\":\"E=mc^2\"}}}"),
           "`E=mc^2`\n\n", "math renders as a code span");
  checkStr(render("{\"v\":1,\"root\":{\"t\":\"math\",\"props\":{\"text\":\"a+b\"}}}"),
           "`a+b`\n\n", "math falls back to text");
  checkStr(render("{\"v\":1,\"root\":{\"t\":\"math\",\"props\":{\"value\":\"x\"}}}"),
           "`x`\n\n", "math falls back to value");
  checkStr(render("{\"v\":1,\"root\":{\"t\":\"math\"}}"),
           "`(\xe7\xa9\xba\xe5\x85\xac\xe5\xbc\x8f)`\n\n", "empty math says so");
  // A backtick inside the formula would end the span early.
  const std::string tick = render("{\"v\":1,\"root\":{\"t\":\"math\",\"props\":{\"expr\":\"a`b\"}}}");
  checkStr(tick, "a`b\n\n", "a backtick inside a formula drops the decoration");
  checkStr(render("{\"v\":1,\"root\":{\"t\":\"card\",\"children\":["
                  "{\"t\":\"chart\",\"props\":{\"series\":\"1,2\"}},"
                  "{\"t\":\"math\",\"props\":{\"expr\":\"y=x\"}},"
                  "{\"t\":\"text\",\"props\":{\"text\":\"after\"}}]}}"),
           "- chart: line \xc2\xb7 2 \xe7\x82\xb9 \xc2\xb7 \xe8\x8c\x83\xe5\x9b\xb4 1 - 2\n"
           "\n"
           "`y=x`\n\n"
           "\n"
           "after\n\n"
           "\n",
           "chart and math keep document order");
}

void test_error_texts() {
  const ui_error_t all[] = {UI_OK,        UI_ERR_SYNTAX, UI_ERR_SIZE,   UI_ERR_ROOT,
                            UI_ERR_VERSION, UI_ERR_COMPONENT, UI_ERR_NODE_KEY, UI_ERR_PROP,
                            UI_ERR_DEPTH, UI_ERR_NODES, UI_ERR_STRING, UI_ERR_CHILDREN,
                            UI_ERR_ID,   UI_ERR_EXPR};
  for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); ++i) {
    check(std::strlen(ui_error_name(all[i])) > 1, "error has a name");
    check(std::strlen(ui_error_text(all[i])) > 4, "error has a sentence");
  }
  check(std::strcmp(ui_error_name(UI_OK), ui_error_name(UI_ERR_SYNTAX)) != 0, "names differ");
  checkStr(ui_error_text(UI_ERR_DEPTH), "嵌套太深：把它拆成几个卡片", "depth sentence");
}

void test_null_safety() {
  ui_report_t rep;
  checkEq(ui_validate(nullptr, 0, nullptr, &rep, nullptr, 0), UI_ERR_SYNTAX, "null json");
  const char* ok = "{\"v\":1,\"root\":{\"t\":\"card\"}}";
  checkEq(ui_validate(ok, std::strlen(ok), nullptr, nullptr, nullptr, 0), UI_OK,
          "no report, no why");
  // A truncated length is a syntax error, not a read past the end.
  checkEq(ui_validate(ok, 10, nullptr, &rep, nullptr, 0), UI_ERR_SYNTAX, "short length");
}

void test_unknown_props() {
  checkAccept(R"({"v":1,"root":{"type":"column","c":[{"t":"stepper","p":{"bind":"n","value":2}},{"t":"gauge","p":{"value":{"bind":"n"}}},{"t":"switch"},{"t":"callout"},{"t":"divider"}]}})", "compact components");
  check(render(R"({"v":1,"root":{"t":"card","c":[{"type":"callout","p":{"text":"hello"}}]}})").find("hello") != std::string::npos, "compact markdown");

  // 每个文档都要有 v 与 root，否则先被 UI_ERR_ROOT 挡下来，数不到 prop。
  auto doc = [](const std::string& body) { return std::string("{\"v\":1,\"root\":") + body + "}"; };

  ui_report_t rep;
  const char* computed = R"JSON({"v":1,"root":{"t":"column","c":[{"t":"metric","p":{"calc":"state.a^2"}},{"t":"chart","p":{"fn":"sin(x);cos(x)","xmin":-3,"xmax":3,"labels":"a,b"}},{"t":"chart","p":{"type":"scatter","series":"1:2,3:4"}}]}})JSON";
  checkEq(val(computed, nullptr, 0, &rep), UI_OK, "computed dashboard");
  checkEq(rep.unknown_props, 0, "computed props known");
  const std::string metric = doc("{\"t\":\"metric\",\"props\":{\"label\":\"内存\",\"value\":\"68 KB\"}}");
  checkEq(val(metric.c_str(), nullptr, 0, &rep), UI_OK, "metric with documented props");
  checkEq(rep.unknown_props, 0, "nothing unknown");

  // 拼错一个键名不该拒文档（渲染器本来就静默忽略），但必须数得出来。
  const std::string typo = doc("{\"t\":\"text\",\"props\":{\"txt\":\"hi\"}}");
  checkEq(val(typo.c_str(), nullptr, 0, &rep), UI_OK, "a wrong prop name is not a refusal");
  checkEq(rep.unknown_props, 1, "one unknown prop");
  checkEq(rep.unknown_len, 3, "unknown prop length");
  checkStr(std::string(typo.c_str() + rep.unknown_off, rep.unknown_len), "txt", "unknown prop slice");

  // 键的顺序不固定：props 写在 t 前面一样数得出来。
  const std::string before = doc("{\"props\":{\"bogus\":1},\"t\":\"badge\"}");
  checkEq(val(before.c_str(), nullptr, 0, &rep), UI_OK, "props before t");
  checkEq(rep.unknown_props, 1, "props before t still counted");

  // chart 的八个键是表里最长的一张。
  const std::string chart = doc(
      "{\"t\":\"chart\",\"props\":{\"type\":\"line\",\"series\":\"1,2\",\"window\":8,"
      "\"height\":120,\"width\":300,\"min\":0,\"max\":9,\"label\":\"电压\"}}");
  checkEq(val(chart.c_str(), nullptr, 0, &rep), UI_OK, "chart with every documented prop");
  checkEq(rep.unknown_props, 0, "chart has no surprises");

  // 子节点的键算进同一份报告；time 是 timeline 子节点读的，对任何组件都算已知。
  const std::string child = doc(
      "{\"t\":\"card\",\"props\":{\"title\":\"x\"},\"children\":[{\"t\":\"text\","
      "\"props\":{\"time\":\"09:12\",\"txet\":\"oops\"}}]}");
  checkEq(val(child.c_str(), nullptr, 0, &rep), UI_OK, "nested typo");
  checkEq(rep.unknown_props, 1, "nested unknown counted once");
  checkStr(std::string(child.c_str() + rep.unknown_off, rep.unknown_len), "txet", "nested slice");

  // slider 的六个键（含 min/max/unit）都在表里。
  const std::string slider = doc(
      "{\"t\":\"slider\",\"props\":{\"label\":\"阈值\",\"min\":0,\"max\":100,"
      "\"step\":5,\"value\":40,\"unit\":\"%\"}}");
  checkEq(val(slider.c_str(), nullptr, 0, &rep), UI_OK, "slider with every documented prop");
  checkEq(rep.unknown_props, 0, "slider clean");

  // 没给报告时走本地记账，不能崩。
  checkEq(val(typo.c_str(), nullptr, 0, nullptr), UI_OK, "unknown prop without a report");

  // 每个组件在表里都要有自己的名字：漏一个的后果是它所有的键都被当成不认识。
  struct { const char* t; const char* prop; } pairs[] = {
      {"card", "title"},      {"grid", "cols"},          {"tabs", "tabs"},
      {"form", "submit"},     {"title", "text"},         {"markdown", "text"},
      {"codeblock", "lang"},  {"math", "expr"},          {"table", "rows"},
      {"progress", "max"},    {"input", "placeholder"},  {"textarea", "rows"},
      {"select", "options"},  {"checkbox", "text"},      {"radiogroup", "items"},
      {"segmented", "value"}, {"datepicker", "value"},   {"button", "action"},
  };
  for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); ++i) {
    const std::string one = doc(std::string("{\"t\":\"") + pairs[i].t + "\",\"props\":{\"" +
                                pairs[i].prop + "\":0}}");
    checkEq(val(one.c_str(), nullptr, 0, &rep), UI_OK, pairs[i].t);
    checkEq(rep.unknown_props, 0, pairs[i].t);
  }
}

}  // namespace

int main() {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  test_limits_default();
  test_components();
  test_valid_documents();
  test_syntax();
  test_root_keys();
  test_version();
  test_component_errors();
  test_node_keys();
  test_props();
  test_unknown_props();
  test_depth_and_size();
  test_nodes_and_children();
  test_ids();
  test_expressions();
  test_chart_and_math();
  test_markdown();
  test_error_texts();
  test_null_safety();

  std::printf("%s ui_core (%d checks)\n", gFailures == 0 ? "PASS" : "FAIL", gChecks);
  return gFailures == 0 ? 0 : 1;
}
