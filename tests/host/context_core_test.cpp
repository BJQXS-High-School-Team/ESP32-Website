// Host test for protocol/context_core.c. The interesting cases are not "does it
// compress" but "what does it refuse to lose", so most of these assert on the
// edges: the pinned system prompt, the newest user turn, the minimum window,
// and a clip that must not split a Chinese character.

#include <cstdio>
#include <cstring>
#include <string>

#include "context_core.h"

namespace {

int gChecks = 0;
int gFailed = 0;

void checkTrue(bool ok, const char* what) {
  ++gChecks;
  if (!ok) {
    ++gFailed;
    std::printf("  FAIL %s\n", what);
  }
}

void checkEq(long got, long want, const char* what) {
  ++gChecks;
  if (got != want) {
    ++gFailed;
    std::printf("  FAIL %s: got %ld want %ld\n", what, got, want);
  }
}

void checkStr(const std::string& got, const char* want, const char* what) {
  ++gChecks;
  if (got != want) {
    ++gFailed;
    std::printf("  FAIL %s: got \"%s\" want \"%s\"\n", what, got.c_str(), want);
  }
}

context_msg_t msg(context_kind_t kind, uint16_t bytes, bool pinned = false) {
  context_msg_t m{};
  m.used = 1;
  m.kind = static_cast<uint8_t>(kind);
  m.pinned = pinned ? 1 : 0;
  m.bytes = bytes;
  return m;
}

void test_total() {
  const context_msg_t none[] = {};
  checkEq(context_total(none, 0), 0, "no messages totals zero");

  const context_msg_t list[] = {msg(CONTEXT_KIND_SYSTEM, 100), msg(CONTEXT_KIND_USER, 50),
                                msg(CONTEXT_KIND_ASSISTANT, 0)};
  checkEq(context_total(list, 3), 100 + 50 + 0 + 3 * CONTEXT_HEADER_BYTES,
          "total counts the framing");
  context_msg_t unused = msg(CONTEXT_KIND_USER, 999);
  unused.used = 0;
  checkEq(context_total(&unused, 1), 0, "unused slots are skipped");
  checkEq(context_total(nullptr, 5), 0, "null list totals zero");
}

void test_fits() {
  const context_msg_t list[] = {msg(CONTEXT_KIND_SYSTEM, 100, true),
                                msg(CONTEXT_KIND_USER, 100, true)};
  context_limits_t limits{};
  limits.budget = 8192;
  context_plan_t plan{};
  context_plan(&limits, list, 2, &plan);
  checkEq(plan.compressed, 0, "small conversation is not compressed");
  checkEq(plan.after, context_total(list, 2), "nothing was dropped");
  checkEq(plan.drop_count, 0, "no drops");
  checkEq(plan.clip_count, 0, "no clips");
  checkEq(plan.overflow, 0, "fits");

  // Zero budget means "no opinion", not "everything must go": a caller that has
  // not configured a limit must not have its conversation thrown away.
  context_limits_t none{};
  context_plan(&none, list, 2, &plan);
  checkEq(plan.compressed, 0, "no budget means no compression");
  checkEq(plan.after, context_total(list, 2), "no budget keeps everything");
}

void test_tool_clip_first() {
  // Two big tool results and two small turns, over a budget that the tool
  // results alone can fix.
  const context_msg_t list[] = {msg(CONTEXT_KIND_SYSTEM, 200, true),
                                msg(CONTEXT_KIND_TOOL, 8000),
                                msg(CONTEXT_KIND_ASSISTANT, 40),
                                msg(CONTEXT_KIND_TOOL, 8000),
                                msg(CONTEXT_KIND_USER, 40, true)};
  context_limits_t limits{};
  limits.budget = 10000;
  limits.keep_recent = 4;
  context_plan_t plan{};
  context_plan(&limits, list, 5, &plan);

  checkEq(plan.clip_count, 2, "both tool results clipped");
  checkEq(plan.drop_count, 0, "no messages dropped when clipping is enough");
  checkEq(plan.compressed, 1, "plan is a compression");
  checkEq(plan.overflow, 0, "clipping alone made it fit");
  checkTrue(plan.after <= limits.budget, "after is under budget");
  checkTrue(plan.note[0] != '\0', "note explains what happened");

  // One tool result big enough to be worth clipping, the other already small:
  // only the big one is counted.
  const context_msg_t mixed[] = {msg(CONTEXT_KIND_SYSTEM, 200, true),
                                 msg(CONTEXT_KIND_TOOL, 4000), msg(CONTEXT_KIND_TOOL, 100),
                                 msg(CONTEXT_KIND_USER, 40, true)};
  context_limits_t tight{};
  tight.budget = 3000;
  context_plan(&tight, mixed, 4, &plan);
  checkEq(plan.clip_count, 1, "only the oversized tool result is clipped");
}

void test_drop_oldest() {
  // Nothing to clip: all the weight is in old turns.
  const context_msg_t list[] = {msg(CONTEXT_KIND_SYSTEM, 200, true),
                                msg(CONTEXT_KIND_USER, 2000),
                                msg(CONTEXT_KIND_ASSISTANT, 2000),
                                msg(CONTEXT_KIND_USER, 500),
                                msg(CONTEXT_KIND_ASSISTANT, 500),
                                msg(CONTEXT_KIND_USER, 100, true)};
  context_limits_t limits{};
  limits.budget = 4000;
  context_plan_t plan{};
  context_plan(&limits, list, 6, &plan);
  checkTrue(plan.drop_count >= 1, "old turns were dropped");
  checkEq(plan.clip_count, 0, "nothing to clip");
  checkTrue(plan.keep_from > 0, "keep_from moved forward");
  checkEq(plan.after <= limits.budget, 1, "fits after dropping");
  checkEq(plan.overflow, 0, "no overflow");

  // keep_from is an INDEX, not a count: index 0 is pinned, so the first message
  // that can be dropped is 1 and keep_from is 2. Everything before keep_from is
  // either pinned or dropped, and the number of drops is exactly the number of
  // unpinned messages in that range.
  int unpinnedBefore = 0;
  for (uint16_t i = 0; i < plan.keep_from; ++i) {
    if (!list[i].pinned) ++unpinnedBefore;
  }
  checkEq(plan.keep_from, 2, "keep_from lands after the first dropped message");
  checkEq(unpinnedBefore, plan.drop_count, "every unpinned message in the dropped range went");
  checkEq(list[0].pinned, 1, "the system prompt is still inside the kept window");
}

void test_minimum_window() {
  // Two messages that are each larger than the budget and both pinned: the plan
  // must report overflow rather than drop the question.
  const context_msg_t list[] = {msg(CONTEXT_KIND_SYSTEM, 5000, true),
                                msg(CONTEXT_KIND_USER, 5000, true)};
  context_limits_t limits{};
  limits.budget = 1000;
  context_plan_t plan{};
  context_plan(&limits, list, 2, &plan);
  checkEq(plan.drop_count, 0, "pinned-only conversation drops nothing");
  checkEq(plan.overflow, 1, "and says it does not fit");
  checkTrue(std::strstr(plan.note, "超限") != nullptr, "note names the overflow");
}

void test_hard_cap_wins() {
  const context_msg_t list[] = {msg(CONTEXT_KIND_SYSTEM, 100, true), msg(CONTEXT_KIND_TOOL, 20000),
                                msg(CONTEXT_KIND_USER, 10, true)};
  context_limits_t limits{};
  limits.budget = 100000;
  limits.hard_cap = 4096;
  context_plan_t plan{};
  context_plan(&limits, list, 3, &plan);
  checkEq(plan.clip_count, 1, "the board's own cap forces a clip even under the provider budget");
  checkTrue(plan.after <= 4096, "after respects the smaller of the two limits");

  // A hard cap larger than the provider budget must not loosen it.
  context_limits_t loose{};
  loose.budget = 3000;
  loose.hard_cap = 999999;
  context_plan(&loose, list, 3, &plan);
  checkTrue(plan.after <= 3000, "the provider budget still wins when it is smaller");
}

void test_clip() {
  char out[256];
  const char* small = "hello";
  checkEq(context_clip(small, 5, 64, out, sizeof(out)), 5, "small body copied as-is");
  checkStr(out, "hello", "small body unchanged");

  std::string big(4000, 'a');
  const size_t len = context_clip(big.data(), big.size(), 200, out, sizeof(out));
  checkTrue(len > 0 && len < sizeof(out), "clip fits the buffer");
  checkEq(std::strlen(out), len, "clip returns the strlen");
  checkEq(out[0], 'a', "clip keeps the head");
  checkEq(out[len - 1], 'a', "clip keeps the tail");
  checkTrue(std::strstr(out, "省略") != nullptr, "clip carries a marker");
  checkTrue(std::strstr(out, "3800") != nullptr, "marker names the dropped bytes");
  checkEq(static_cast<long>(len), 4000L - 3800L + static_cast<long>(std::strlen(
                                                                        "\n\n…[省略 3800 字节]\n\n")),
          "kept head and tail add up to the original minus the drop");

  // Buffer too small for head+marker+tail: the head is all that fits, and the
  // result still terminates.
  char tight[32];
  const size_t got = context_clip(big.data(), big.size(), 200, tight, sizeof(tight));
  checkTrue(got < sizeof(tight), "tight buffer is respected");
  checkEq(tight[got], '\0', "tight buffer is terminated");

  // A body that is already shorter than the keep size but longer than the
  // buffer still has to be clipped.
  context_clip("abcdefghij", 10, 64, tight, 4);
  checkEq(std::strlen(tight) <= 3, 1, "even a short body respects a tiny buffer");

  char empty[8];
  checkEq(context_clip(nullptr, 0, 10, empty, sizeof(empty)), 0, "null body");
  checkStr(empty, "", "null body writes empty");
  checkEq(context_clip(small, 5, 64, nullptr, 0), 0, "null out");
}

void test_utf8() {
  // "中文" is E4B8AD E69687: cutting between the two characters is fine, cutting
  // inside one is not.
  const char* cjk = "\xE4\xB8\xAD\xE6\x96\x87\xE4\xB8\xAD";
  checkEq(context_utf8_prefix(cjk, 3), 3, "prefix at a character boundary");
  const size_t stepped = context_utf8_prefix(cjk, 4);
  checkEq(stepped, 3, "prefix steps back over a continuation byte");
  checkEq(context_utf8_prefix(cjk, 0), 0, "prefix of nothing");
  checkEq(context_utf8_prefix(nullptr, 4), 0, "prefix of null");

  std::string body;
  for (int i = 0; i < 400; ++i) body += "\xE4\xB8\xAD";  // 中 x400 = 1200 bytes
  char out[128];
  const size_t len = context_clip(body.data(), body.size(), 60, out, sizeof(out));
  checkEq(len % 3, 0, "clip of CJK text stays on a 3-byte boundary");
  // No U+FFFD anywhere: every byte sequence is still a whole character.
  bool clean = true;
  for (size_t i = 0; i < len;) {
    const unsigned char c = static_cast<unsigned char>(out[i]);
    if (c == 0xEF && i + 2 < len && static_cast<unsigned char>(out[i + 1]) == 0xBF &&
        static_cast<unsigned char>(out[i + 2]) == 0xBD) {
      clean = false;
      break;
    }
    i += (c < 0x80) ? 1 : 3;
  }
  checkTrue(clean, "clip never emits U+FFFD");
}

void test_marker() {
  char buf[64];
  checkEq(context_marker(0, buf, sizeof(buf)), 0, "no drop means no marker");
  checkStr(buf, "", "zero drop writes empty");
  const size_t n = context_marker(12345, buf, sizeof(buf));
  checkTrue(n > 0, "marker written");
  checkTrue(std::strstr(buf, "12345") != nullptr, "marker names the number");
  checkEq(context_marker(1, buf, 4) < 4, 1, "short buffer still terminates");
  checkEq(context_marker(1, nullptr, 8), 0, "null out");
}

void test_null_and_empty() {
  context_plan_t plan{};
  context_plan(nullptr, nullptr, 0, &plan);
  checkEq(plan.before, 0, "null everything");
  checkTrue(plan.note[0] != '\0', "null case still explains itself");
  context_plan(nullptr, nullptr, 0, nullptr);  // must not crash
  checkTrue(true, "null out does not crash");

  const context_msg_t list[] = {msg(CONTEXT_KIND_USER, 10)};
  std::memset(&plan, 0xAA, sizeof(plan));
  context_plan(nullptr, list, 1, &plan);
  checkEq(plan.compressed, 0, "no limits means no compression");
  checkEq(plan.before, 10 + CONTEXT_HEADER_BYTES, "before is still reported");
}

}  // namespace

int main() {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  const size_t lens[] = {4096,4096,4096,300,120};
  size_t slots[5] = {};
  checkEq(context_history(lens,5,6000,slots),5,"a long answer keeps prior questions");
  checkTrue(slots[0]>=slots[1] && slots[1]>=1200,"recent turns preferred");
  checkEq(slots[0]+slots[1]+slots[2]+slots[3]+slots[4]+40,6000,"fits budget");
  checkEq(context_history(lens,5,0,slots),0,"no room");
  checkEq(context_history(lens,5,20000,slots),5,"all fit");
  checkEq(slots[0],4096,"no unnecessary clipping");
  test_total();
  test_fits();
  test_tool_clip_first();
  test_drop_oldest();
  test_minimum_window();
  test_hard_cap_wins();
  test_clip();
  test_utf8();
  test_marker();
  test_null_and_empty();

  if (gFailed == 0) {
    std::printf("PASS context_core (%d checks)\n", gChecks);
    return 0;
  }
  std::printf("FAIL context_core (%d of %d checks failed)\n", gFailed, gChecks);
  return 1;
}
