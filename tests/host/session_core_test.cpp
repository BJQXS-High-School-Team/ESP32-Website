// Host test for protocol/session_core.c — the conversation index.
//
// The cases that matter are the ones a user would notice as data loss: a title
// that silently became 未命名, a branch that claims history its parent never
// had, a delete that leaves a phantom session findable by its old id, and a
// listing that hides a live conversation behind an archived one.

#include <stdio.h>
#include <string.h>

#include "session_core.h"

static int gFailures = 0;
static int gChecks = 0;

#define CHECK(cond)                                                        \
  do {                                                                     \
    ++gChecks;                                                             \
    if (!(cond)) {                                                         \
      ++gFailures;                                                         \
      printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);             \
    }                                                                      \
  } while (0)

#define CHECK_EQ(a, b)                                                     \
  do {                                                                     \
    ++gChecks;                                                             \
    const long _a = (long)(a);                                             \
    const long _b = (long)(b);                                             \
    if (_a != _b) {                                                        \
      ++gFailures;                                                         \
      printf("  FAIL %s:%d  %s == %s  (%ld != %ld)\n", __FILE__, __LINE__, \
             #a, #b, _a, _b);                                              \
    }                                                                      \
  } while (0)

static const char* idAt(int n) {
  // One stable buffer per index, built once. A single shared static buffer looks
  // fine until a call passes two of these at once — argument evaluation order is
  // unspecified, so `session_create(idAt(2), ..., idAt(1), ...)` reads whatever
  // the last call wrote.
  static char table[100][SESS_ID_LEN + 1];
  static bool ready = false;
  if (!ready) {
    for (int i = 0; i < 100; ++i) snprintf(table[i], SESS_ID_LEN + 1, "sess%08d", i);
    ready = true;
  }
  return table[n % 100];
}

static void test_init(void) {
  session_t s;
  memset(&s, 0xA5, sizeof(s));
  session_init(&s);
  CHECK_EQ(session_count(&s), 0);
  CHECK_EQ(session_archived(&s), 0);
  CHECK_EQ(s.created_total, 0);
  CHECK_EQ(session_find(&s, idAt(1)), -1);
}

static void test_create(void) {
  session_t s;
  session_init(&s);
  session_status_t why = SESS_ERR_INVALID;

  const int a = session_create(&s, idAt(1), "第一次对话", NULL, 0, 100, &why);
  CHECK_EQ(a, 0);
  CHECK_EQ(why, SESS_OK);
  CHECK_EQ(session_count(&s), 1);
  CHECK(strcmp(s.items[0].title, "第一次对话") == 0);
  CHECK_EQ(s.items[0].created_s, 100);
  CHECK_EQ(s.items[0].updated_s, 100);
  CHECK_EQ(s.items[0].flags, 0);
  CHECK_EQ(s.items[0].turns, 0);
  CHECK_EQ(strlen(s.items[0].id), SESS_ID_LEN);

  // Same id again is the same session, not a second one: a page that retries a
  // create after a dropped response must not fill the table.
  const int again = session_create(&s, idAt(1), "另一个名字", NULL, 0, 200, &why);
  CHECK_EQ(again, a);
  CHECK_EQ(why, SESS_OK);
  CHECK_EQ(session_count(&s), 1);
  CHECK(strcmp(s.items[0].title, "第一次对话") == 0);

  // A missing or unusable title still produces something renderable.
  const int b = session_create(&s, idAt(2), NULL, NULL, 0, 101, &why);
  CHECK_EQ(b, 1);
  CHECK(strcmp(s.items[1].title, "未命名会话") == 0);
  const int c = session_create(&s, idAt(3), "", NULL, 0, 102, &why);
  CHECK_EQ(c, 2);
  CHECK(strcmp(s.items[2].title, "未命名会话") == 0);

  // Ids are refused, not truncated: "SESS0000009" upper-cased must not become
  // the same session as its lower-case twin.
  CHECK_EQ(session_create(&s, "SESS00000001", "x", NULL, 0, 103, &why), -1);
  CHECK_EQ(why, SESS_ERR_INVALID);
  CHECK_EQ(session_create(&s, "sess1", "x", NULL, 0, 103, &why), -1);
  CHECK_EQ(why, SESS_ERR_INVALID);
  CHECK_EQ(session_create(&s, "sess000000011", "x", NULL, 0, 103, &why), -1);
  CHECK_EQ(why, SESS_ERR_INVALID);
  CHECK_EQ(session_create(&s, "sess-0000001", "x", NULL, 0, 103, &why), -1);
  CHECK_EQ(why, SESS_ERR_INVALID);
  CHECK_EQ(session_create(&s, NULL, "x", NULL, 0, 103, &why), -1);
  CHECK_EQ(why, SESS_ERR_INVALID);
  CHECK_EQ(session_count(&s), 3);

  // Fill the table, then one more.
  for (int i = 4; i <= SESS_MAX; ++i) {
    CHECK_EQ(session_create(&s, idAt(i), "更多", NULL, 0, 200 + i, NULL), i - 1);
  }
  CHECK_EQ(session_count(&s), SESS_MAX);
  CHECK_EQ(session_create(&s, idAt(99), "溢出", NULL, 0, 900, &why), -1);
  CHECK_EQ(why, SESS_ERR_FULL);
  CHECK_EQ(s.created_total, SESS_MAX);
}

static void test_branch(void) {
  session_t s;
  session_init(&s);
  session_status_t why = SESS_OK;
  session_create(&s, idAt(1), "主线", NULL, 0, 100, &why);
  session_touch(&s, idAt(1), 5, 400, 200);

  const int fork = session_create(&s, idAt(2), "岔路", idAt(1), 3, 300, &why);
  CHECK_EQ(fork, 1);
  CHECK_EQ(why, SESS_OK);
  CHECK((s.items[1].flags & SESS_FLAG_BRANCH) != 0);
  CHECK(strcmp(s.items[1].parent, idAt(1)) == 0);
  CHECK_EQ(s.items[1].branch_at, 3);
  // The branch inherits the turns up to the fork point, so its count already
  // agrees with the transcript prefix the adapter copies.
  CHECK_EQ(s.items[1].turns, 3);

  // A fork point past the end of the parent is refused: it would claim history
  // the parent never had.
  CHECK_EQ(session_create(&s, idAt(3), "未来", idAt(1), 9, 300, &why), -1);
  CHECK_EQ(why, SESS_ERR_PARENT);
  // So is a parent that does not exist.
  CHECK_EQ(session_create(&s, idAt(3), "野孩子", idAt(7), 0, 300, &why), -1);
  CHECK_EQ(why, SESS_ERR_PARENT);
  // Forking at the very end is legal: that is "continue from here".
  CHECK_EQ(session_create(&s, idAt(3), "续写", idAt(1), 5, 300, &why), 2);
  CHECK_EQ(s.items[2].turns, 5);

  // Grandchildren are descendants too.
  session_create(&s, idAt(4), "孙辈", idAt(2), 3, 400, &why);
  int out[SESS_MAX];
  const size_t n = session_descendants(&s, idAt(1), out, SESS_MAX);
  CHECK_EQ(n, 3);
  CHECK(out[0] == 1);
  CHECK(out[1] == 2 || out[1] == 3);
  CHECK_EQ(session_descendants(&s, idAt(4), out, SESS_MAX), 0);
  // cap smaller than the subtree still reports the full count.
  CHECK_EQ(session_descendants(&s, idAt(1), out, 1), 3);
}

static void test_rename_archive(void) {
  session_t s;
  session_init(&s);
  session_create(&s, idAt(1), "旧名字", NULL, 0, 100, NULL);
  session_create(&s, idAt(2), "第二条", NULL, 0, 200, NULL);

  CHECK(session_rename(&s, idAt(1), "新名字", 500));
  CHECK(strcmp(s.items[0].title, "新名字") == 0);
  CHECK_EQ(s.items[0].updated_s, 500);
  // A bad rename changes nothing at all — not the title, not the timestamp.
  CHECK(!session_rename(&s, idAt(1), "", 600));
  CHECK(!session_rename(&s, idAt(1), "行\n内换行", 600));
  char longTitle[SESS_TITLE_MAX + 2];
  memset(longTitle, 'a', SESS_TITLE_MAX + 1);
  longTitle[SESS_TITLE_MAX + 1] = '\0';
  CHECK(!session_rename(&s, idAt(1), longTitle, 600));
  CHECK(strcmp(s.items[0].title, "新名字") == 0);
  CHECK_EQ(s.items[0].updated_s, 500);
  // Exactly the maximum length is fine.
  char exact[SESS_TITLE_MAX + 1];
  memset(exact, 'b', SESS_TITLE_MAX);
  exact[SESS_TITLE_MAX] = '\0';
  CHECK(session_rename(&s, idAt(1), exact, 700));
  CHECK_EQ(strlen(s.items[0].title), SESS_TITLE_MAX);

  CHECK(!session_rename(&s, idAt(9), "无此人", 700));

  CHECK(session_set_archive(&s, idAt(2), true, 800));
  CHECK((s.items[1].flags & SESS_FLAG_ARCHIVE) != 0);
  CHECK_EQ(session_archived(&s), 1);
  CHECK(session_set_archive(&s, idAt(2), false, 900));
  CHECK_EQ(session_archived(&s), 0);
  CHECK(!session_set_archive(&s, idAt(9), true, 900));
}

static void test_list_order(void) {
  session_t s;
  session_init(&s);
  session_create(&s, idAt(1), "最早", NULL, 0, 100, NULL);
  session_create(&s, idAt(2), "中间", NULL, 0, 200, NULL);
  session_create(&s, idAt(3), "最新", NULL, 0, 300, NULL);
  int out[SESS_MAX];

  size_t n = session_list(&s, out, SESS_MAX, true);
  CHECK_EQ(n, 3);
  CHECK_EQ(out[0], 2);  // 最新
  CHECK_EQ(out[1], 1);
  CHECK_EQ(out[2], 0);

  // Touching an old session lifts it to the top: "recently used" is what a
  // person means by sorting conversations.
  session_touch(&s, idAt(1), 1, 10, 400);
  n = session_list(&s, out, SESS_MAX, true);
  CHECK_EQ(out[0], 0);

  // Archived goes last even when it is the most recently touched.
  session_set_archive(&s, idAt(1), true, 999);
  n = session_list(&s, out, SESS_MAX, true);
  CHECK_EQ(n, 3);
  CHECK_EQ(out[2], 0);
  n = session_list(&s, out, SESS_MAX, false);
  CHECK_EQ(n, 2);

  // The cap keeps the NEWEST entries, not the lowest slot indexes.
  session_create(&s, idAt(4), "更晚", NULL, 0, 500, NULL);
  n = session_list(&s, out, 1, false);
  CHECK_EQ(n, 1);
  CHECK_EQ(out[0], 3);
}

static void test_search(void) {
  session_t s;
  session_init(&s);
  session_create(&s, idAt(1), "DeepSeek 调参", NULL, 0, 100, NULL);
  session_create(&s, idAt(2), "deepseek 第二次", NULL, 0, 200, NULL);
  session_create(&s, idAt(3), "STM32 串口", NULL, 0, 300, NULL);
  session_create(&s, idAt(4), "归档的老账", NULL, 0, 400, NULL);
  session_set_archive(&s, idAt(4), true, 500);

  int out[SESS_MAX];
  CHECK_EQ(session_search(&s, "deepseek", out, SESS_MAX, false), 2);
  CHECK_EQ(session_search(&s, "DEEP", out, SESS_MAX, false), 2);
  CHECK_EQ(session_search(&s, "串口", out, SESS_MAX, false), 1);
  CHECK_EQ(out[0], 2);
  CHECK_EQ(session_search(&s, "没有这个词", out, SESS_MAX, false), 0);
  CHECK_EQ(session_search(&s, "老账", out, SESS_MAX, false), 0);
  CHECK_EQ(session_search(&s, "老账", out, SESS_MAX, true), 1);
  // An empty needle lists rather than matching nothing.
  CHECK_EQ(session_search(&s, "", out, SESS_MAX, false), 3);
  CHECK_EQ(session_search(&s, NULL, out, SESS_MAX, false), 3);
}

static void test_remove(void) {
  session_t s;
  session_init(&s);
  session_create(&s, idAt(1), "父", NULL, 0, 100, NULL);
  session_create(&s, idAt(2), "子", idAt(1), 0, 200, NULL);
  session_touch(&s, idAt(1), 2, 50, 200);

  CHECK(!session_remove(&s, idAt(9)));
  // Removing the parent leaves the child in place with its pointer intact: an
  // orphan the listing can show is better than a silently promoted root.
  CHECK(session_remove(&s, idAt(1)));
  CHECK_EQ(session_find(&s, idAt(1)), -1);
  CHECK_EQ(session_find(&s, idAt(2)), 1);
  CHECK(strcmp(s.items[1].parent, idAt(1)) == 0);
  CHECK_EQ(session_count(&s), 1);
  // The freed slot carries no leftover id or title.
  CHECK_EQ(s.items[0].id[0], '\0');
  CHECK_EQ(s.items[0].title[0], '\0');
  CHECK_EQ(s.items[0].turns, 0);
  CHECK(!session_remove(&s, idAt(1)));

  // The slot is reusable and the counters survive.
  CHECK_EQ(session_create(&s, idAt(5), "新来的", NULL, 0, 900, NULL), 0);
  CHECK_EQ(s.removed_total, 1);
  CHECK_EQ(s.created_total, 3);
}

static void test_touch(void) {
  session_t s;
  session_init(&s);
  session_create(&s, idAt(1), "计数", NULL, 0, 100, NULL);
  CHECK(session_touch(&s, idAt(1), 2, 120, 200));
  CHECK_EQ(s.items[0].turns, 2);
  CHECK_EQ(s.items[0].bytes, 120);
  CHECK_EQ(s.items[0].updated_s, 200);
  // Turns saturate instead of wrapping: 0 turns after 65536 would look empty.
  CHECK(session_touch(&s, idAt(1), 0xFFFF, 0, 300));
  CHECK(session_touch(&s, idAt(1), 5, 0, 400));
  CHECK_EQ(s.items[0].turns, 0xFFFF);
  CHECK(!session_touch(&s, idAt(9), 1, 1, 400));

  session_status_t why = SESS_OK;
  CHECK_EQ(strcmp(session_status_name(why), "ok"), 0);
  CHECK_EQ(strcmp(session_status_name(SESS_ERR_FULL), "full"), 0);
  CHECK_EQ(strcmp(session_status_name(SESS_ERR_PARENT), "bad_parent"), 0);
  CHECK_EQ(strcmp(session_status_name((session_status_t)99), "?"), 0);
}

static void test_null_safety(void) {
  int out[1] = {-7};
  CHECK_EQ(session_find(NULL, idAt(1)), -1);
  CHECK_EQ(session_create(NULL, idAt(1), "x", NULL, 0, 0, NULL), -1);
  CHECK(!session_rename(NULL, idAt(1), "x", 0));
  CHECK(!session_set_archive(NULL, idAt(1), true, 0));
  CHECK(!session_remove(NULL, idAt(1)));
  CHECK(!session_touch(NULL, idAt(1), 1, 1, 0));
  CHECK_EQ(session_descendants(NULL, idAt(1), out, 1), 0);
  CHECK_EQ(session_list(NULL, out, 1, true), 0);
  CHECK_EQ(session_search(NULL, "x", out, 1, true), 0);
  CHECK_EQ(session_count(NULL), 0);
  CHECK_EQ(session_archived(NULL), 0);

  session_t s;
  session_init(&s);
  session_create(&s, idAt(1), "有", NULL, 0, 1, NULL);
  CHECK_EQ(session_list(&s, NULL, 4, true), 0);
  CHECK_EQ(session_list(&s, out, 0, true), 0);
  CHECK_EQ(session_descendants(&s, idAt(1), NULL, 4), 0);
}

// The window that a too-long turn is stored in. Two failures motivated it: a cut
// inside a code point (invalid UTF-8) and a cut inside a ```ui block (the page
// then reports valid-looking half JSON as "这段 UI 不是合法 JSON").
static void test_keep_len(void) {
  const char* plain = "0123456789";
  CHECK_EQ(session_keep_len(plain, 10, 100), 10);  // short enough: untouched
  CHECK_EQ(session_keep_len(plain, 10, 10), 10);   // exactly the budget
  CHECK_EQ(session_keep_len(plain, 10, 6), 6);     // cut on an ASCII boundary
  CHECK_EQ(session_keep_len(NULL, 10, 6), 0);
  CHECK_EQ(session_keep_len(plain, 0, 6), 0);

  // "中" is E4 B8 AD. A budget of 2 would land inside it, so the window gives
  // back the one whole character it can hold.
  const char* cn = "中中中";
  CHECK_EQ(session_keep_len(cn, 9, 2), 0);
  CHECK_EQ(session_keep_len(cn, 9, 4), 3);
  CHECK_EQ(session_keep_len(cn, 9, 5), 3);

  // A closed block survives: the reader gets a document it can render. The
  // budget below lands inside the last character (尾/巴 are 3 bytes each), so the
  // window stops at 28: one byte short of the block, no half code point, and the
  // fence is still whole.
  const char* closed = "答案\n```ui\n{\"a\":1}\n```\n尾巴";
  const size_t closedLen = strlen(closed);
  CHECK_EQ(session_keep_len(closed, closedLen, closedLen - 1), 28);
  CHECK_EQ(session_keep_len(closed, closedLen, 30), 28);
  CHECK_EQ(session_keep_len(closed, closedLen, 24), 24);  // before the block: untouched

  // An open block goes entirely, prose and all. The fence sits at byte 7 (答案 is
  // two 3-byte characters plus the newline).
  const char* open = "答案\n```ui\n{\"a\":1,\"b\":[1,2,";
  const size_t openLen = strlen(open);
  CHECK_EQ(session_keep_len(open, openLen, openLen - 4), 7);
  // A budget that ends inside the body still keeps the prose before it.
  CHECK_EQ(session_keep_len(open, openLen, 20), 7);

  // Only ```ui counts: a plain ``` fence is left alone.
  const char* code = "答案\n```c\nint x;";
  const size_t codeLen = strlen(code);
  CHECK_EQ(session_keep_len(code, codeLen, codeLen - 2), codeLen - 2);

  // The last block is the one that decides: an earlier closed block does not
  // protect a later open one.
  const char* two = "```ui\n{\"a\":1}\n```\n正文\n```ui\n{\"b\":2";
  const size_t twoLen = strlen(two);
  size_t fence = 0;
  for (size_t i = 0; i + 5 <= twoLen; ++i) {
    if (memcmp(two + i, "```ui", 5) == 0) fence = i;
  }
  CHECK(fence > 0);
  CHECK_EQ(session_keep_len(two, twoLen, twoLen - 3), fence);
  const char* native = "text\n```openui\nroot = Col([])\n```";
  const char* activity = "text\n```open-generative-ui\n{}\n```";
  CHECK_EQ(session_keep_len(native, strlen(native), strlen(native) - 2), 5);
  CHECK_EQ(session_keep_len(activity, strlen(activity), strlen(activity) - 2), 5);
}

static void test_trim_transcript(void) {
  char entry[] = {1, 2, 0, 2, 0, 0, 0, 0, 0, 'a', 'b',
                  1, 1, 0, 0, 0, 0, 0, 'c',
                  0, 1, 0, 0, 0, 0, 0, 'd'};
  const size_t len = sizeof(entry);
  CHECK_EQ(session_trim_transcript(entry, len, len), len);
  CHECK_EQ(entry[1], 2);
  CHECK_EQ(session_trim_transcript(entry, len, 18), 18);
  CHECK_EQ(entry[0], 1);
  CHECK_EQ(entry[1], 2 | SESS_TRANSCRIPT_TRUNCATED);
  CHECK_EQ(entry[2], 1);
  CHECK_EQ(entry[9], 'c');
  CHECK_EQ(entry[17], 'd');
  CHECK_EQ(session_trim_transcript(entry, 17, 17), 0);
  CHECK_EQ(session_trim_transcript(entry, 18, 9), 2);
  CHECK_EQ(entry[0], 1);
}

int main(void) {
  setvbuf(stdout, nullptr, _IONBF, 0);
  printf("session_core\n");
  test_init();
  test_create();
  test_branch();
  test_rename_archive();
  test_list_order();
  test_search();
  test_remove();
  test_touch();
  test_keep_len();
  test_trim_transcript();
  test_null_safety();
  if (gFailures == 0) {
    printf("  PASS session_core (%d checks)\n", gChecks);
    return 0;
  }
  printf("  FAILED session_core (%d failures / %d checks)\n", gFailures, gChecks);
  return 1;
}
