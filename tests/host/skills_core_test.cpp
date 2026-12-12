// Host tests for protocol/skills_core.c.
//
// The catalog here is deliberately unlike the shipped one (two keywords, a 3-byte
// CJK keyword, a skill with no keywords) so a test that accidentally depends on
// the real catalog cannot pass.
#include <cstdio>
#include <cstring>
#include <string>

#include "skills_core.h"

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

const char* kWeb[] = {"html", "css", NULL};
const char* kStudy[] = {"解释", "为什么", NULL};
const char* kChart[] = {"图表", "chart", "plot", NULL};
const char* kBoard[] = {"发布", "page_write", NULL};
const char* kQuiet[] = {NULL};

const skill_def_t kDefs[] = {
    {"web-development", "网页制作", "单页 HTML，响应式，无外部依赖", kWeb, 0x0001u, 1},
    {"study-assistant", "学习助手", "先讲原理再举例", kStudy, 0x0000u, 0},
    {"scientific-visualization", "科研图表", "可复现的图表与配色", kChart, 0x0002u, 2},
    {"page-publish", "板上发布", "用 page_write 发到板上", kBoard, 0x0008u, 3},
    {"quiet", "沉默", "没有关键词", kQuiet, 0x0000u, 9},
};

constexpr size_t kCount = sizeof(kDefs) / sizeof(kDefs[0]);

void test_index() {
  skill_state_t st;
  skills_state_init(&st);
  skill_plan_t plan = {};
  char buf[SKILLS_INDEX_MAX + 1];
  skills_index(kDefs,kCount,&st,&plan,buf,sizeof(buf));
  check(std::strstr(buf,"- quiet ") != nullptr, "no match still advertises skills");
  skills_set_enabled(&st,1,false);
  skills_plan(kDefs,kCount,&st,"html",4,&plan);
  skills_index(kDefs,kCount,&st,&plan,buf,sizeof(buf));
  check(std::strstr(buf,"* web-development ") != nullptr, "recommended marked");
  check(std::strstr(buf,"study-assistant") == nullptr, "disabled omitted");
  check(std::strstr(buf,"- quiet ") != nullptr, "unmatched retained");
  skills_index(kDefs,kCount,&st,&plan,buf,80);
  check(!buf[0], "no partial catalog");
  skills_state_from_mask(&st,0);
  check(!skills_index(kDefs,kCount,&st,&plan,buf,sizeof(buf)), "no empty heading");
}

void test_load_index() {
  const skill_def_t defs[] = {
      {"intelligent-ui", "智能界面", "", kQuiet, 0, 1},
      {"web-development", "网页制作", "", kQuiet, 0, 1}};
  const char* variants[] = {"intelligent-ui", "intelligent_ui", "ui", "iui",
      "* intelligent-ui", " Intelligent_UI ", "智能界面", "intelligent-ui 智能界面"};
  for (const char* id : variants)
    checkEq(skills_load_index(defs, 2, id, std::strlen(id)), 0, id);
  checkEq(skills_load_index(defs, 2, "web_development", 15), 1, "other id");
  for (const char* id : {"", "intelligent", "ui x", "ui-demo", "web", "* "})
    checkEq(skills_load_index(defs, 2, id, std::strlen(id)), -1, "no guessing");
  checkEq(skills_find(defs, 2, "ui", 2), -1, "no administrative aliases");
  checkEq(skills_load_index(kDefs, kCount, "ui", 2), -1, "no nonexistent targets");
}

void test_state() {
  skill_state_t st;
  skills_state_init(&st);
  // Every catalog bit on, including the ones past this catalog: the state is a
  // fixed-width mask, not a per-catalog list.
  checkEq(skills_enabled_mask(&st), 0xFF, "init enables every bit");
  check(skills_is_enabled(&st, 0), "index 0 enabled after init");
  check(skills_is_enabled(&st, static_cast<uint8_t>(SKILLS_MAX - 1)), "last index enabled");

  check(skills_set_enabled(&st, 2, false), "disable index 2");
  check(!skills_is_enabled(&st, 2), "index 2 is off");
  check(skills_enabled_mask(&st) == 0xFBu, "mask cleared only bit 2");
  check(skills_set_enabled(&st, 2, true), "re-enable index 2");
  checkEq(skills_enabled_mask(&st), 0xFF, "mask restored");

  check(!skills_set_enabled(&st, static_cast<uint8_t>(SKILLS_MAX), true), "index past SKILLS_MAX refused");
  check(!skills_set_enabled(nullptr, 0, true), "null state refused");
  check(!skills_is_enabled(nullptr, 0), "null state reads as disabled");

  skills_state_from_mask(&st, 0x05u);
  checkEq(skills_enabled_mask(&st), 0x05, "from_mask takes the mask verbatim");
  check(skills_is_enabled(&st, 0) && !skills_is_enabled(&st, 1) && skills_is_enabled(&st, 2),
        "from_mask bits land where asked");
}

void test_find() {
  checkEq(skills_find(kDefs, kCount, "web-development", 15), 0, "exact id found");
  checkEq(skills_find(kDefs, kCount, "study-assistant", 15), 1, "second id found");
  // A prefix must NOT address a skill: "page" and "page-publish" would be the
  // same request, and the tool argument is model-written.
  checkEq(skills_find(kDefs, kCount, "page", 4), -1, "prefix refused");
  checkEq(skills_find(kDefs, kCount, "page-publishx", 13), -1, "trailing junk refused");
  checkEq(skills_find(kDefs, kCount, "nope", 4), -1, "unknown id");
  checkEq(skills_find(kDefs, kCount, "web-development", 0), -1, "zero length refused");
  checkEq(skills_find(kDefs, kCount, nullptr, 3), -1, "null id refused");
  checkEq(skills_find(nullptr, kCount, "web-development", 15), -1, "null catalog refused");
  // A catalog shorter than SKILLS_MAX must not be searched past its end.
  checkEq(skills_find(kDefs, 2, "scientific-visualization", 24), -1, "search stops at count");
}

void test_score() {
  const char* q = "帮我用 HTML 做一个页面";
  checkEq(skills_score(kDefs, kCount, 0, q, std::strlen(q)), 11, "ascii keyword folded + priority");
  // CJK is matched byte-wise, so a 3-byte keyword needs all 3 bytes present.
  const char* q2 = "解释一下为什么";
  checkEq(skills_score(kDefs, kCount, 1, q2, std::strlen(q2)), 20, "two cjk hits");
  checkEq(skills_score(kDefs, kCount, 2, q2, std::strlen(q2)), 0, "unrelated skill scores zero");
  checkEq(skills_score(kDefs, kCount, 4, "沉默是金", 12), 0, "no keywords means no match");
  // Priority only decorates a match; it must never create one.
  checkEq(skills_score(kDefs, kCount, 4, "页面", 6), 0, "priority alone cannot match");
  checkEq(skills_score(kDefs, kCount, 0, "CSS", 3), 11, "uppercase question folds");
  checkEq(skills_score(kDefs, kCount, 0, nullptr, 0), 0, "null question");
  checkEq(skills_score(kDefs, kCount, 9, q, std::strlen(q)), 0, "index past catalog");
  checkEq(skills_score(kDefs, kCount, 0, "", 0), 0, "empty question");
}

void test_plan_basic() {
  skill_state_t st;
  skills_state_init(&st);
  skill_plan_t plan;

  skills_plan(kDefs, kCount, &st, "今天天气怎么样", 21, &plan);
  checkEq(plan.count, 0, "no match plans nothing");
  checkEq(plan.bytes, 0, "no match emits no bytes");
  checkEq(plan.overflow, 0, "no match overflows nothing");
  checkEq(plan.skipped_disabled, 0, "no match skips nothing");

  const char* q = "用 html 和 css 写一个页面";
  skills_plan(kDefs, kCount, &st, q, std::strlen(q), &plan);
  checkEq(plan.count, 1, "web skill matched");
  checkEq(plan.picked[0], 0, "picked the web skill");
  checkEq(plan.bytes > 0, 1, "block has bytes");
  checkEq(plan.skipped_disabled, 0, "nothing disabled");

  // Two skills: the study skill hits twice (解释 + 为什么 = 20), the chart skill
  // once plus priority 2 = 12, so study wins on score alone.
  const char* q2 = "解释为什么用图表";
  skills_plan(kDefs, kCount, &st, q2, std::strlen(q2), &plan);
  checkEq(plan.count, 2, "two skills matched");
  checkEq(plan.picked[0], 1, "higher score first");
  checkEq(plan.picked[1], 2, "second by score");
}

void test_plan_disabled() {
  skill_state_t st;
  skills_state_init(&st);
  skills_set_enabled(&st, 0, false);
  skill_plan_t plan;
  const char* q = "用 html 写页面";
  skills_plan(kDefs, kCount, &st, q, std::strlen(q), &plan);
  checkEq(plan.count, 0, "disabled skill is not picked");
  checkEq(plan.skipped_disabled, 1, "disabled-and-matching is counted");
  checkEq(plan.bytes, 0, "nothing to emit");

  // A disabled skill that would NOT have matched is not counted: the number is
  // meant to answer "did I turn off the right one".
  skills_set_enabled(&st, 4, false);
  skills_plan(kDefs, kCount, &st, q, std::strlen(q), &plan);
  checkEq(plan.skipped_disabled, 1, "irrelevant disabled skill not counted");
}

void test_plan_limit() {
  skill_state_t st;
  skills_state_init(&st);
  skill_plan_t plan;
  // A question that hits four skills at once: three is the cap, the fourth is
  // reported as overflow so the caller can say "and N more".
  const char* q = "html css 解释 图表 发布 page_write";
  skills_plan(kDefs, kCount, &st, q, std::strlen(q), &plan);
  checkEq(plan.count, 3, "pick cap respected");
  checkEq(plan.overflow, 1, "the fourth match is reported as overflow");
  // Scores: page-publish 发布+page_write+3 = 23, web html+css+1 = 21,
  // chart 图表+2 = 12, study 解释 = 10.
  checkEq(plan.picked[0], 3, "highest score first");
  checkEq(plan.picked[1], 0, "then web");
  checkEq(plan.picked[2], 2, "then chart");
  checkEq(plan.tools, 0x0001u | 0x0002u | 0x0008u, "tool masks union");
}

void test_plan_budget() {
  // Long summaries + a tiny budget: the block must shrink from the bottom of the
  // ranking instead of overflowing SKILLS_BLOCK_MAX.
  const char* kWord[] = {"同一个词", NULL};
  std::string longSummary(40, 'x');
  const skill_def_t defs[] = {
      {"a", "甲", longSummary.c_str(), kWord, 0, 5},
      {"b", "乙", longSummary.c_str(), kWord, 0, 4},
      {"c", "丙", longSummary.c_str(), kWord, 0, 3},
  };
  skill_state_t st;
  skills_state_init(&st);
  skill_plan_t plan;
  const char* q = "同一个词";
  skills_plan(defs, 3, &st, q, std::strlen(q), &plan);
  // heading (43) + 3 x (2+1+1+3+3+40+1 = 51) = 196, well under 512: nothing is
  // dropped, so this proves the budget is not accidentally tiny.
  checkEq(plan.count, 3, "fits without trimming");

  // Now force the trim with a catalog whose lines cannot all fit.
  std::string huge(200, 'y');
  const skill_def_t defs2[] = {
      {"a", "甲", huge.c_str(), kWord, 0, 5},
      {"b", "乙", huge.c_str(), kWord, 0, 4},
      {"c", "丙", huge.c_str(), kWord, 0, 3},
  };
  skills_plan(defs2, 3, &st, q, std::strlen(q), &plan);
  // heading 43 + line(2+1+1+3+3+200+1 = 211) = 254 fits; the second would make
  // 465 which also fits; the third would make 676 > 512.
  checkEq(plan.count, 2, "budget trims the tail");
  checkEq(plan.overflow, 1, "trimmed entry counts as overflow");
  check(plan.bytes <= SKILLS_BLOCK_MAX, "planned bytes respect the budget");
}

void test_block() {
  skill_state_t st;
  skills_state_init(&st);
  skill_plan_t plan;
  const char* q = "用 html 写个页面";
  skills_plan(kDefs, kCount, &st, q, std::strlen(q), &plan);

  char buf[SKILLS_BLOCK_MAX + 8];
  const size_t wrote = skills_block(kDefs, kCount, &plan, buf, sizeof(buf));
  checkEq(wrote, plan.bytes, "written length equals planned length");
  checkEq(std::strlen(buf), wrote, "NUL-terminated exactly at the length");
  check(std::strstr(buf, "skill_load") != nullptr, "heading tells the model how to fetch a body");
  check(std::strstr(buf, "web-development") != nullptr, "line carries the id");
  check(std::strstr(buf, "网页制作") != nullptr, "line carries the name");
  check(std::strstr(buf, "单页 HTML") != nullptr, "line carries the summary");
  check(buf[0] == static_cast<char>(0xE5), "block starts with the heading, not a line");

  // A buffer one byte short of the plan must write nothing at all rather than a
  // truncated block: a half line reads as a skill with a short summary.
  char tight[64];
  checkEq(skills_block(kDefs, kCount, &plan, tight, plan.bytes), 0, "short buffer writes nothing");
  checkEq(tight[0], 0, "short buffer is left empty");

  // Nothing matched: no heading either, because an empty heading is prompt
  // budget spent on saying nothing.
  skills_plan(kDefs, kCount, &st, "无关的话", 12, &plan);
  checkEq(skills_block(kDefs, kCount, &plan, buf, sizeof(buf)), 0, "empty plan emits nothing");
  checkEq(buf[0], 0, "empty plan leaves the buffer empty");

  checkEq(skills_block(kDefs, kCount, &plan, nullptr, 100), 0, "null buffer refused");
  checkEq(skills_block(kDefs, kCount, &plan, buf, 0), 0, "zero cap refused");
  checkEq(skills_block(kDefs, kCount, nullptr, buf, sizeof(buf)), 0, "null plan refused");
}

void test_names() {
  checkStr(skills_name(kDefs, kCount, 0), "网页制作", "name by index");
  checkStr(skills_id(kDefs, kCount, 0), "web-development", "id by index");
  checkStr(skills_name(kDefs, kCount, 99), "?", "name out of range");
  checkStr(skills_id(kDefs, kCount, 99), "?", "id out of range");
  checkStr(skills_name(nullptr, 0, 0), "?", "null catalog name");
}

void test_null_safety() {
  skill_plan_t plan;
  skill_state_t st;
  skills_state_init(&st);
  skills_plan(nullptr, kCount, &st, "hi", 2, &plan);
  checkEq(plan.count, 0, "null catalog plans nothing");
  skills_plan(kDefs, kCount, nullptr, "hi", 2, &plan);
  checkEq(plan.count, 0, "null state plans nothing");
  skills_plan(kDefs, kCount, &st, nullptr, 5, &plan);
  checkEq(plan.count, 0, "null question plans nothing");
  skills_plan(kDefs, kCount, &st, "hi", 2, nullptr);
  check(true, "null out does not crash");
}

}  // namespace

int main() {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  test_load_index();
  test_index();
  test_state();
  test_find();
  test_score();
  test_plan_basic();
  test_plan_disabled();
  test_plan_limit();
  test_plan_budget();
  test_block();
  test_names();
  test_null_safety();

  std::printf("%s skills_core (%d checks)\n", gFailures == 0 ? "PASS" : "FAIL", gChecks);
  return gFailures == 0 ? 0 : 1;
}
