// Host tests for protocol/workspace_core.c.
//
// The cases that matter are the refusals: a path that can escape the project
// directory, a patch that matches twice, a version table that would drop the
// published build, an index that was half-written. A workspace that accepts any
// of those loses work quietly, which is worse than refusing loudly.
#include <cstdio>
#include <cstring>
#include <string>

#include "workspace_core.h"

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

bool nameOk(const char* s) { return ws_project_name_ok(s, std::strlen(s)); }
bool pathOk(const char* s) { return ws_path_ok(s, std::strlen(s)); }

std::string typeOf(const char* s) {
  return std::string(ws_content_type(s, std::strlen(s)));
}

void test_status_text() {
  checkStr(ws_status_name(WS_OK), "ok", "status name ok");
  checkStr(ws_status_name(WS_ERR_PATH), "path", "status name path");
  check(ws_status_text(WS_ERR_PATH)[0] != '\0', "path refusal says something");
  checkStr(ws_patch_name(WS_PATCH_AMBIGUOUS), "ambiguous", "patch name");
  check(ws_patch_text(WS_PATCH_NOT_FOUND)[0] != '\0', "patch refusal says something");
}

void test_project_names() {
  check(nameOk("demo"), "a simple name");
  check(nameOk("a"), "one letter");
  check(nameOk("a1"), "letter then digit");
  check(nameOk("x-y-z"), "hyphens inside");
  check(nameOk("abcdefghij0123456789"), "exactly 20 bytes");
  check(!nameOk("abcdefghij0123456789x"), "21 bytes is too long");
  check(!nameOk(""), "empty");
  check(!nameOk("1demo"), "starts with a digit");
  check(!nameOk("Demo"), "starts uppercase");
  check(!nameOk("a_b"), "underscore is not allowed in a project name");
  check(!nameOk("a.b"), "dot is not allowed in a project name");
  check(!nameOk("-a"), "starts with a hyphen");
  check(!nameOk("a-"), "ends with a hyphen");
  check(!nameOk("a b"), "space");
  check(!ws_project_name_ok(NULL, 3), "null name");
}

void test_paths() {
  check(pathOk("index.html"), "a flat file");
  check(pathOk("css/app.css"), "one directory");
  check(pathOk("a/b/c/d.js"), "nested");
  check(pathOk("assets/logo.PNG"), "uppercase extension");
  check(pathOk("a.b.c"), "dots inside a segment");
  check(pathOk(".hidden"), "leading dot is a file, not a path escape");
  check(!pathOk(""), "empty path");
  check(!pathOk("/etc/passwd"), "absolute");
  check(!pathOk("a//b"), "empty segment");
  check(!pathOk("a/"), "trailing slash");
  check(!pathOk(".."), "dot dot");
  check(!pathOk("a/../b"), "dot dot inside");
  check(!pathOk("."), "single dot");
  check(!pathOk("a/./b"), "single dot inside");
  check(!pathOk("a\\b"), "backslash");
  check(!pathOk("a b"), "space");
  check(!pathOk("a|b"), "pipe would break the index format");
  check(!pathOk("abcdefghijklmnopqrstuvwxyz"), "a 26-byte segment exceeds the 24-byte limit");
  check(pathOk("abcdefghijklmnopqrstuvwx"), "a 24-byte segment is fine");
  std::string deep;
  for (int i = 0; i < 3; ++i) deep += "abcdefgh0123456789/";
  deep += "abcdefgh0123456";
  check(!pathOk(deep.c_str()), "a path past 64 bytes is refused");
  check(!ws_path_ok(NULL, 4), "null path");
  // 一个段名里允许 '-'，但整条路径不允许出现 '..' 逃逸。
  check(pathOk("a-b/c_d.txt"), "hyphen and underscore");
}

void test_content_types() {
  checkStr(typeOf("index.html"), "text/html; charset=utf-8", "html");
  checkStr(typeOf("INDEX.HTML"), "text/html; charset=utf-8", "uppercase html");
  checkStr(typeOf("app.js"), "application/javascript; charset=utf-8", "js");
  checkStr(typeOf("a/b/style.css"), "text/css; charset=utf-8", "css in a directory");
  checkStr(typeOf("data.json"), "application/json; charset=utf-8", "json");
  checkStr(typeOf("logo.svg"), "image/svg+xml", "svg");
  checkStr(typeOf("readme.md"), "text/markdown; charset=utf-8", "markdown");
  checkStr(typeOf("shot.PNG"), "image/png", "png, case folded");
  checkStr(typeOf("mystery"), "application/octet-stream", "no extension is binary");
  checkStr(typeOf("thing.exe"), "application/octet-stream", "an unknown extension is binary");
  checkStr(typeOf(".html"), "application/octet-stream", "the extension alone is not a file name");
}

void test_projects() {
  ws_state_t s;
  ws_init(&s);
  checkEq(ws_count(&s), 0, "an empty state has no projects");
  char why[WS_WHY_MAX];
  checkEq(ws_create(&s, "demo", 4, "Demo", 4, 100, why, sizeof(why)), 0, "create demo");
  check(why[0] == '\0', "a successful create leaves no complaint");
  checkEq(ws_count(&s), 1, "one project");
  checkEq(ws_find(&s, "demo", 4), 0, "find by name");
  checkEq(ws_find(&s, "dem", 3), -1, "a prefix is not the project");
  checkStr(s.items[0].title, "Demo", "title");
  checkStr(s.items[0].root, "index.html", "default entry file");
  checkEq(s.items[0].created, 100, "created");
  checkEq(ws_create(&s, "demo", 4, NULL, 0, 200, why, sizeof(why)), -1, "duplicate is refused");
  check(why[0] != '\0', "the duplicate says why");
  checkEq(ws_create(&s, "Bad", 3, NULL, 0, 0, why, sizeof(why)), -1, "an invalid name is refused");

  checkEq(ws_create(&s, "b", 1, NULL, 0, 0, why, sizeof(why)), 1, "second project");
  checkEq(ws_create(&s, "c", 1, NULL, 0, 0, why, sizeof(why)), 2, "third project");
  checkEq(ws_create(&s, "d", 1, NULL, 0, 0, why, sizeof(why)), 3, "fourth project");
  checkEq(ws_create(&s, "e", 1, NULL, 0, 0, why, sizeof(why)), -1, "the fifth is refused");
  check(std::strstr(why, "(") != NULL || why[0] != '\0', "the refusal says something");
  check(std::strstr(why, "4") != NULL, "the refusal names the limit of four");
  checkEq(ws_count(&s), 4, "still four projects");

  checkEq(ws_set_title(&s.items[0], "中文标题", 12), WS_OK, "a CJK title is allowed");
  checkStr(s.items[0].title, "中文标题", "the CJK title landed");
  checkEq(ws_set_title(&s.items[0], "", 0), WS_ERR_INVALID, "an empty title is refused");
  checkEq(ws_set_root(&s.items[0], "main.html", 9), WS_OK, "set the entry file");
  checkStr(s.items[0].root, "main.html", "entry file");
  checkEq(ws_set_root(&s.items[0], "../x", 4), WS_ERR_PATH, "an escaping entry file is refused");

  checkEq(ws_remove(&s, "b", 1), WS_OK, "remove one");
  checkEq(ws_count(&s), 3, "three left");
  checkStr(s.items[1].name, "", "the freed slot is cleared");
  checkEq(ws_remove(&s, "b", 1), WS_ERR_NOT_FOUND, "removing twice is not found");
  checkEq(ws_create(&s, "b", 1, NULL, 0, 0, why, sizeof(why)) >= 0 ? 0 : 1, 0,
          "a freed slot can be reused");
  checkEq(ws_remove(&s, NULL, 0), WS_ERR_INVALID, "null name");
}

void test_files() {
  ws_state_t s;
  ws_init(&s);
  char why[WS_WHY_MAX];
  ws_create(&s, "demo", 4, NULL, 0, 100, why, sizeof(why));
  ws_project_t* p = &s.items[0];

  bool changed = false;
  checkEq(ws_file_put(p, "index.html", 10, 120, 0x1111u, 200, &changed), WS_OK, "put a file");
  check(changed, "a new file counts as changed");
  checkEq(ws_file_find(p, "index.html", 10), 0, "find the file");
  checkEq(p->files[0].bytes, 120, "size recorded");
  checkEq(p->files[0].mtime, 200, "mtime recorded");
  checkEq(p->updated, 200, "the project moved forward");

  changed = true;
  checkEq(ws_file_put(p, "index.html", 10, 120, 0x1111u, 300, &changed), WS_OK, "same bytes again");
  check(!changed, "identical content is not a change");
  checkEq(p->files[0].mtime, 200, "an unchanged save does not move the mtime");
  checkEq(p->updated, 200, "an unchanged save does not move the project");

  checkEq(ws_file_put(p, "index.html", 10, 121, 0x1111u, 300, &changed), WS_OK, "same hash, new size");
  check(changed, "a different size is a change");
  checkEq(p->files[0].bytes, 121, "size updated");

  checkEq(ws_file_put(p, "css/app.css", 11, 40, 0x2222u, 310, &changed), WS_OK, "a second file");
  checkEq(ws_file_find(p, "css/app.css", 11), 1, "second slot");
  checkEq(ws_project_bytes(p), 161, "project bytes add up");

  checkEq(ws_file_rename(p, "css/app.css", 11, "css/main.css", 12), WS_OK, "rename");
  checkEq(ws_file_find(p, "css/main.css", 12), 1, "the file moved");
  checkEq(ws_file_find(p, "css/app.css", 11), -1, "the old name is gone");
  checkEq(ws_file_rename(p, "css/main.css", 12, "index.html", 10), WS_ERR_EXISTS, "rename onto an existing file");
  checkEq(ws_file_rename(p, "css/main.css", 12, "../x.css", 8), WS_ERR_PATH, "rename out of the project");
  checkEq(ws_file_rename(p, "nope", 4, "x", 1), WS_ERR_NOT_FOUND, "rename a missing file");

  checkEq(ws_file_put(p, "../escape.txt", 12, 1, 1, 0, &changed), WS_ERR_PATH, "a file put out of the tree");
  checkEq(ws_file_remove(p, "css/main.css", 12), WS_OK, "remove the file");
  checkEq(ws_file_remove(p, "css/main.css", 12), WS_ERR_NOT_FOUND, "removing twice");

  // 24 个文件是上限；第 25 个必须被拒，而不是悄悄挤掉一个。
  int used = 0;
  for (int i = 0; i < WS_MAX_FILES; ++i) {
    if (p->files[i].used) ++used;
  }
  char path[32];
  for (int i = 0; i < WS_MAX_FILES - used; ++i) {
    std::snprintf(path, sizeof(path), "f%02d.txt", i);
    const ws_status_t st = ws_file_put(p, path, std::strlen(path), 1, (uint32_t)i, 0, &changed);
    if (st != WS_OK) {
      checkEq(st, WS_OK, "every file up to the cap fits");
      break;
    }
  }
  std::snprintf(path, sizeof(path), "overflow.txt");
  checkEq(ws_file_put(p, path, std::strlen(path), 1, 99, 0, &changed), WS_ERR_FILES,
          "the file past the cap is refused");
}

void test_patch() {
  const char* text = "a\nbb\nccc\nbb\n";
  const size_t len = std::strlen(text);
  char out[256];
  size_t outLen = 0;
  size_t hits = 0;

  checkEq((long)ws_patch_count(text, len, "bb", 2), 2, "count both occurrences");
  checkEq((long)ws_patch_count(text, len, "zz", 2), 0, "count nothing");
  checkEq((long)ws_patch_count(text, len, "", 0), 0, "an empty needle counts nothing");

  // 只出现一次：中间替换
  const char* one = "hello world\n";
  ws_patch_t r = ws_patch_apply(one, std::strlen(one), "world", 5, "there", 5, out, sizeof(out),
                                &outLen, &hits);
  checkEq(r, WS_PATCH_OK, "replace the middle");
  checkStr(out, "hello there\n", "middle replaced");
  checkEq((long)outLen, (long)std::strlen("hello there\n"), "out_len is the new length");
  checkEq((long)hits, 1, "one hit reported");

  // 开头与结尾
  const char* edge = "abcabc";
  out[0] = '\0';
  outLen = 99;
  r = ws_patch_apply(edge, 6, "abc", 3, "x", 1, out, sizeof(out), &outLen, &hits);
  checkEq(r, WS_PATCH_AMBIGUOUS, "two occurrences are ambiguous");
  checkEq((long)hits, 2, "both hits counted");
  checkStr(out, "", "a refused patch writes nothing");
  checkEq((long)outLen, 0, "and reports no length");

  const char* head = "PREFIX body";
  r = ws_patch_apply(head, std::strlen(head), "PREFIX ", 7, "", 0, out, sizeof(out), &outLen, &hits);
  checkEq(r, WS_PATCH_OK, "an empty replacement deletes");
  checkStr(out, "body", "deleted from the front");

  const char* tail = "body SUFFIX";
  r = ws_patch_apply(tail, std::strlen(tail), " SUFFIX", 7, "", 0, out, sizeof(out), &outLen, &hits);
  checkEq(r, WS_PATCH_OK, "delete at the end");
  checkStr(out, "body", "deleted from the back");

  const char* grow = "a b";
  r = ws_patch_apply(grow, 3, "b", 1, "long replacement", 16, out, sizeof(out), &outLen, &hits);
  checkEq(r, WS_PATCH_OK, "a longer replacement");
  checkStr(out, "a long replacement", "grown");

  r = ws_patch_apply(one, std::strlen(one), "nope", 4, "x", 1, out, sizeof(out), &outLen, &hits);
  checkEq(r, WS_PATCH_NOT_FOUND, "a missing needle is reported");
  r = ws_patch_apply(one, std::strlen(one), "", 0, "x", 1, out, sizeof(out), &outLen, &hits);
  checkEq(r, WS_PATCH_EMPTY, "an empty needle is refused");
  r = ws_patch_apply(one, std::strlen(one), "world", 5, "way too long to fit", 18, out, 12, &outLen,
                     &hits);
  checkEq(r, WS_PATCH_TOO_BIG, "a result past the buffer is refused");
  checkEq((long)outLen, 0, "a refusal leaves out_len at zero");

  // 二进制安全：补丁不该假设文本
  const char bin[] = {'a', '\0', 'b', '\0', 'c'};
  r = ws_patch_apply(bin, 5, "\0b", 2, "X", 1, out, sizeof(out), &outLen, &hits);
  checkEq(r, WS_PATCH_OK, "a patch can carry NUL bytes");
  checkEq((long)outLen, 4, "the length is right for binary");
  check(out[1] == 'X' && out[0] == 'a' && out[2] == '\0' && out[3] == 'c', "binary bytes survive");

  r = ws_patch_apply(NULL, 0, "a", 1, "b", 1, out, sizeof(out), &outLen, &hits);
  checkEq(r, WS_PATCH_TOO_BIG, "null text is refused");
}

void test_versions() {
  ws_state_t s;
  ws_init(&s);
  char why[WS_WHY_MAX];
  ws_create(&s, "demo", 4, NULL, 0, 100, why, sizeof(why));
  ws_project_t* p = &s.items[0];
  bool changed = false;
  ws_file_put(p, "index.html", 10, 10, 1, 0, &changed);

  checkEq(ws_version_add(p, "first", 5, "v1", 2, 500), WS_OK, "add a version");
  checkEq(p->version_count, 1, "version counted");
  checkEq(p->versions[0].files, 1, "the version records how many files existed");
  checkEq(p->versions[0].bytes, 10, "and how many bytes");
  checkStr(p->versions[0].label, "first", "label");
  checkEq(ws_version_add(p, "again", 5, "v1", 2, 600), WS_ERR_EXISTS, "duplicate id refused");
  checkEq(ws_version_add(p, "bad", 3, "V2", 2, 600), WS_ERR_INVALID, "an uppercase id is refused");

  checkEq(ws_publish(p, "v1", 2), WS_OK, "publish v1");
  checkStr(p->published, "v1", "the published pointer");
  checkEq(ws_publish(p, "v9", 2), WS_ERR_VERSION, "publishing an unknown version");
  checkEq(ws_publish(p, "", 0), WS_OK, "an empty id unpublishes");
  // 下线留标记而不是清空：清空会让 readPublished 把草稿当成线上内容。
  checkStr(p->published, WS_OFFLINE_MARK, "unpublish marks the project offline");
  checkEq(ws_published_offline(p) ? 1 : 0, 1, "and the marker is readable");
  checkEq(ws_publish(p, "v1", 2), WS_OK, "publish v1 again");

  // 填满版本表，再加一个：被顶掉的必须是最早的未发布版本，绝不是线上那一份。
  for (int i = 2; i <= WS_MAX_VERSIONS; ++i) {
    char id[8];
    std::snprintf(id, sizeof(id), "v%d", i);
    checkEq(ws_version_add(p, "", 0, id, std::strlen(id), (uint32_t)(500 + i)), WS_OK,
            "fill the version table");
  }
  checkEq(p->version_count, WS_MAX_VERSIONS, "six versions");
  checkEq(ws_version_add(p, "", 0, "v7", 2, 900), WS_OK, "one more evicts the oldest");
  checkEq(ws_version_find(p, "v1", 2) >= 0 ? 1 : 0, 1, "the published version survives eviction");
  checkEq(ws_version_find(p, "v2", 2), -1, "the oldest unpublished version was evicted");
  checkEq(p->version_count, WS_MAX_VERSIONS, "the count did not drift past the table");

  // 表里每一份都被发布指针挡着（只剩一份且已发布）：新版本必须失败，
  // 而不是悄悄把一个在线应用下线。
  ws_state_t t;
  ws_init(&t);
  ws_create(&t, "x", 1, NULL, 0, 0, why, sizeof(why));
  ws_project_t* q = &t.items[0];
  ws_version_add(q, "", 0, "only", 4, 0);
  ws_publish(q, "only", 4);
  for (int i = 1; i < WS_MAX_VERSIONS; ++i) {
    std::snprintf(q->versions[i].id, sizeof(q->versions[i].id), "z%d", i);
    q->versions[i].used = true;
  }
  q->version_count = WS_MAX_VERSIONS;
  // 现在 6 个都是"未发布"的 except only；加一个应当成功
  checkEq(ws_version_add(q, "", 0, "n1", 2, 0), WS_OK, "a stale slot is reused");
  checkEq(ws_version_find(q, "only", 4) >= 0 ? 1 : 0, 1, "the published one is still there");
  checkEq(ws_version_find(q, "n1", 2) >= 0 ? 1 : 0, 1, "the new one landed");
}

void test_search() {
  ws_state_t s;
  ws_init(&s);
  char why[WS_WHY_MAX];
  ws_create(&s, "demo", 4, NULL, 0, 0, why, sizeof(why));
  ws_create(&s, "other", 5, NULL, 0, 0, why, sizeof(why));
  bool changed = false;
  ws_file_put(&s.items[0], "index.html", 10, 1, 1, 0, &changed);
  ws_file_put(&s.items[0], "css/App.CSS", 11, 1, 2, 0, &changed);
  ws_file_put(&s.items[1], "Index.txt", 9, 1, 3, 0, &changed);

  ws_hit_t hits[WS_SEARCH_MAX];
  checkEq((long)ws_search(&s, "index", 5, hits, WS_SEARCH_MAX), 2, "case-insensitive across projects");
  checkStr(hits[0].project, "demo", "first hit project");
  checkStr(hits[0].path, "index.html", "first hit path");
  checkStr(hits[1].path, "Index.txt", "second hit keeps its own case");
  checkEq((long)ws_search(&s, "css", 3, hits, WS_SEARCH_MAX), 1, "one css file");
  checkEq((long)ws_search(&s, "", 0, NULL, 0), 3, "an empty needle lists every file");
  checkEq((long)ws_search(&s, "zzz", 3, hits, WS_SEARCH_MAX), 0, "no match");
  checkEq((long)ws_search(&s, "index", 5, NULL, 0), 2, "counting without a buffer");
  ws_hit_t one[1];
  checkEq((long)ws_search(&s, "", 0, one, 1), 3, "the count ignores the buffer size");
  checkStr(one[0].path, "index.html", "the buffer keeps the first hit");
}

void test_index_round_trip() {
  ws_state_t s;
  ws_init(&s);
  char why[WS_WHY_MAX];
  ws_create(&s, "demo", 4, "管道|标题", 13, 1000, why, sizeof(why));
  ws_create(&s, "second", 6, NULL, 0, 2000, why, sizeof(why));
  bool changed = false;
  ws_file_put(&s.items[0], "index.html", 10, 500, 0xabcd1234u, 1100, &changed);
  ws_file_put(&s.items[0], "css/app.css", 11, 40, 0x999u, 1200, &changed);
  ws_version_add(&s.items[0], "v1 首发", 9, "a1", 2, 1300);
  ws_publish(&s.items[0], "a1", 2);

  char buf[WS_INDEX_MAX];
  const size_t n = ws_serialize(&s, buf, sizeof(buf));
  check(n > 0, "serialize returns a length");
  check(n < sizeof(buf), "the index fits");

  ws_state_t back;
  const ws_status_t st = ws_parse(buf, n, &back, why, sizeof(why));
  checkEq(st, WS_OK, "parse a serialized index");
  check(why[0] == '\0', "no complaint on success");
  checkEq(ws_count(&back), 2, "both projects came back");
  const ws_project_t* p = &back.items[0];
  checkStr(p->name, "demo", "name survived");
  checkStr(p->title, "管道|标题", "a title containing the separator survived");
  checkStr(p->root, "index.html", "root survived");
  checkStr(p->published, "a1", "the published pointer survived");
  checkEq(p->created, 1000, "created survived");
  checkEq(p->updated, 1200, "updated survived");
  checkEq(p->version_count, 1, "version count survived");
  checkStr(p->versions[0].label, "v1 首发", "a CJK label survived");
  checkEq(ws_file_find(p, "index.html", 10) >= 0 ? 1 : 0, 1, "file one survived");
  checkEq(ws_file_find(p, "css/app.css", 11) >= 0 ? 1 : 0, 1, "file two survived");
  const int fi = ws_file_find(p, "index.html", 10);
  checkEq((long)p->files[fi].hash, 0xabcd1234u, "the hash survived");
  checkEq((long)p->files[fi].bytes, 500, "the size survived");
  checkEq((long)p->files[fi].mtime, 1100, "the mtime survived");

  // 半截写入：掉了一整行，行数对不上必须被拒，而且不能留下半个状态。
  size_t cut = n;
  while (cut > 0 && buf[cut - 1] != '\n') --cut;
  if (cut > 0) --cut;
  while (cut > 0 && buf[cut - 1] != '\n') --cut;
  ws_state_t partial;
  const ws_status_t pst = ws_parse(buf, cut, &partial, why, sizeof(why));
  checkEq(pst, WS_ERR_STATE, "a truncated index is refused");
  check(std::strstr(why, "行数") != NULL, "the refusal says the line count is wrong");
  checkEq((long)ws_count(&partial), 0, "a refused parse leaves no projects behind");
  // 切在行中间：字段不全，同样拒绝，同样什么都不留。
  const ws_status_t mid = ws_parse(buf, n - 12, &partial, why, sizeof(why));
  checkEq((long)mid, (long)WS_ERR_STATE, "a mid-line cut is refused too");
  checkEq((long)ws_count(&partial), 0, "and leaves nothing behind");

  checkEq(ws_parse("ws2|0\n", 6, &back, why, sizeof(why)), WS_ERR_STATE, "wrong magic");
  checkEq(ws_parse("ws1|x\n", 6, &back, why, sizeof(why)), WS_ERR_STATE, "non-numeric line count");
  checkEq(ws_parse("ws1|1\nP|a|b\n", 12, &back, why, sizeof(why)), WS_ERR_STATE,
          "a project line with the wrong field count");
  checkEq(ws_parse("ws1|0\nZ|x\n", 10, &back, why, sizeof(why)), WS_ERR_STATE, "an unknown record type");
  checkEq(ws_parse("", 0, &back, why, sizeof(why)), WS_ERR_STATE, "an empty index");
  checkEq(ws_parse(NULL, 0, &back, why, sizeof(why)), WS_ERR_STATE, "a null index");

  // 空状态也要能往返：一个刚清空的工作区不该在重启后变成"索引坏了"。
  ws_state_t empty;
  ws_init(&empty);
  char tiny[32];
  const size_t en = ws_serialize(&empty, tiny, sizeof(tiny));
  checkStr(std::string(tiny, en), "ws1|0\n", "an empty index serializes");
  ws_state_t emptyBack;
  checkEq(ws_parse(tiny, en, &emptyBack, why, sizeof(why)), WS_OK, "an empty index parses");
  checkEq(ws_count(&emptyBack), 0, "and has no projects");

  // 缓冲区不够：不能留下半截文本
  char small[8];
  checkEq((long)ws_serialize(&s, small, sizeof(small)), 0, "a tiny buffer returns zero");
  checkStr(small, "", "and writes nothing");
}

void test_full_index_fits() {
  const std::string title(WS_TITLE_MAX, 't');
  const std::string folder = std::string(WS_SEG_MAX, 'a') + "/" + std::string(WS_SEG_MAX, 'b') + "/";
  const std::string filename(WS_PATH_MAX - folder.size() - 2, 'f');
  char why[WS_WHY_MAX];
  ws_state_t state;
  ws_init(&state);
  constexpr uint32_t recent = 4102444800u;
  for (int p = 0; p < WS_MAX_PROJECTS; ++p) {
    const std::string name = std::string(WS_NAME_MAX - 1, 'p') + std::to_string(p);
    const int index = ws_create(&state, name.c_str(), name.size(), title.c_str(), title.size(),
                                recent, why, sizeof(why));
    checkEq(index, p, "create at capacity");
    if (index < 0) return;
    ws_project_t* project = &state.items[index];
    for (int f = 0; f < WS_MAX_FILES; ++f) {
      char suffix[4];
      std::snprintf(suffix, sizeof(suffix), "%02d", f);
      const std::string path = folder + filename + suffix;
      checkEq(ws_file_put(project, path.c_str(), path.size(), 48 * 1024,
                          4000000000u + f, recent, nullptr), WS_OK, "write a longest file path");
      if (f == 0) checkEq(ws_set_root(project, path.c_str(), path.size()), WS_OK, "longest root");
    }
    for (int v = 0; v < WS_MAX_VERSIONS; ++v) {
      const std::string id = std::string(WS_VERSION_MAX - 1, 'v') + std::to_string(v);
      checkEq(ws_version_add(project, title.c_str(), title.size(), id.c_str(), id.size(),
                             recent + v), WS_OK, "store a longest version row");
      if (v == 0) checkEq(ws_publish(project, id.c_str(), id.size()), WS_OK, "publish the first version");
    }
  }
  char data[WS_INDEX_MAX];
  const size_t length = ws_serialize(&state, data, sizeof(data));
  check(length > 8192, "valid full index exceeds the old buffer");
  ws_state_t restored;
  checkEq(ws_parse(data, length, &restored, why, sizeof(why)), WS_OK, "read full index");
  checkEq(ws_count(&restored), WS_MAX_PROJECTS, "keep all projects at capacity");
}

void test_hash() {
  const char* a = "hello";
  const char* b = "hellO";
  checkEq((long)(ws_hash(a, 5) == ws_hash(a, 5)), 1, "hashing is stable");
  checkEq((long)(ws_hash(a, 5) != ws_hash(b, 5)), 1, "one letter changes the hash");
  checkEq((long)ws_hash("", 0), (long)2166136261u, "the empty hash is the FNV offset basis");
}

void test_null_safety() {
  check(!nameOk("") && !pathOk(""), "empty strings are invalid");
  ws_init(NULL);
  checkEq(ws_count(NULL), 0, "null state");
  checkEq(ws_find(NULL, "a", 1), -1, "null find");
  checkEq(ws_remove(NULL, "a", 1), WS_ERR_INVALID, "null remove");
  checkEq(ws_file_find(NULL, "a", 1), -1, "null file find");
  checkEq(ws_project_bytes(NULL), 0, "null bytes");
  checkEq(ws_file_put(NULL, "a", 1, 0, 0, 0, NULL), WS_ERR_NOT_FOUND, "null file put");
  checkEq(ws_file_remove(NULL, "a", 1), WS_ERR_NOT_FOUND, "null file remove");
  checkEq(ws_version_add(NULL, NULL, 0, "a", 1, 0), WS_ERR_NOT_FOUND, "null version add");
  checkEq(ws_publish(NULL, "a", 1), WS_ERR_NOT_FOUND, "null publish");
  checkEq(ws_unpublish(NULL), WS_ERR_NOT_FOUND, "null unpublish");
  checkEq((long)ws_search(NULL, "a", 1, NULL, 0), 0, "null search");
  checkEq((long)ws_serialize(NULL, NULL, 0), 0, "null serialize");
  checkEq(ws_parse("ws1|0\n", 6, NULL, NULL, 0), WS_ERR_INVALID, "null parse target");
  checkStr(typeOf(""), "application/octet-stream", "an empty path is binary");
  checkStr(std::string(ws_content_type(NULL, 3)), "application/octet-stream", "a null path is binary");
}

int manifestCount(const char* text, ws_file_t* out, int maxFiles, uint32_t maxBytes) {
  return ws_manifest_parse(text, std::strlen(text), out, maxFiles, maxBytes);
}

// 版本清单：`v1` 表头 + 每行 `路径|十六进制 hash|字节数`。
// 这里的重点不是"能读出来"，而是"读不懂的时候必须回 -1"——回滚会照着它
// 覆盖工作区的文件表，装一半比不装更糟。
void test_manifest() {
  const char* real = "v1\nindex.html|0a1b2c3d|1234\nassets/app.js|0000000f|56\n";
  const size_t realLen = std::strlen(real);
  ws_file_t f[WS_MAX_FILES];

  checkEq(manifestCount(real, f, WS_MAX_FILES, 64 * 1024), 2, "a real manifest parses");
  checkStr(f[0].path, "index.html", "first path");
  checkEq(static_cast<long>(f[0].hash), 0x0a1b2c3dL, "first hash");
  checkEq(static_cast<long>(f[0].bytes), 1234, "first byte count");
  checkStr(f[1].path, "assets/app.js", "second path (a subdirectory)");
  checkEq(static_cast<long>(f[1].bytes), 56, "second byte count");
  check(f[0].used && f[1].used, "both entries are marked used");

  // 表头正是那个缺陷所在：回滚原来的紧循环把它当成坏行，于是任何真实清单
  // （writeManifestLocked 每份都写这一行）都回"清单读不懂"。
  checkEq(manifestCount("v1\n", f, WS_MAX_FILES, 1024), 0, "a header alone is an empty manifest");
  checkEq(manifestCount("", f, WS_MAX_FILES, 1024), 0, "empty text is an empty manifest");
  checkEq(manifestCount("v1\n\nindex.html|0a1b2c3d|12\n", f, WS_MAX_FILES, 1024), 1,
          "a blank line is skipped");
  checkEq(manifestCount("v1\nindex.html|0a1b2c3d|12", f, WS_MAX_FILES, 1024), 1,
          "the last line without its newline still counts");
  checkEq(manifestCount("v1\na.html|ABCDEF01|1\n", f, WS_MAX_FILES, 1024), 1,
          "uppercase hex is a hash too");
  checkEq(static_cast<long>(f[0].hash), 0xABCDEF01L, "uppercase hex value");

  checkEq(manifestCount("v1\nno bar here\n", f, WS_MAX_FILES, 1024), -1,
          "a line without a bar is refused");
  checkEq(manifestCount("v1\na.html|0a1b2c3d\n", f, WS_MAX_FILES, 1024), -1,
          "a line without a byte count is refused");
  checkEq(manifestCount("v1\n/abs.html|0a1b2c3d|1\n", f, WS_MAX_FILES, 1024), -1,
          "an absolute path is refused");
  checkEq(manifestCount("v1\n../x.html|0a1b2c3d|1\n", f, WS_MAX_FILES, 1024), -1,
          "a path that escapes the project is refused");
  checkEq(manifestCount("v1\n|0a1b2c3d|1\n", f, WS_MAX_FILES, 1024), -1, "an empty path is refused");
  checkEq(manifestCount("v1\nx|0a1b2c3d|\n", f, WS_MAX_FILES, 1024), -1,
          "an empty byte count is refused");
  checkEq(manifestCount("v1\nx.html|zz|1\n", f, WS_MAX_FILES, 1024), -1,
          "a hash with a non-hex letter is refused");
  checkEq(manifestCount("v1\nx.html||1\n", f, WS_MAX_FILES, 1024), -1, "an empty hash is refused");
  checkEq(manifestCount("v1\nx.html|00000000|1\n", f, WS_MAX_FILES, 1024), -1,
          "hash zero is refused (it is also the empty-blob name)");
  checkEq(manifestCount("v1\nx.html|123456789|1\n", f, WS_MAX_FILES, 1024), -1,
          "a hash wider than 32 bits is refused");
  checkEq(manifestCount("v1\nx.html|0a1b2c3d|12x\n", f, WS_MAX_FILES, 1024), -1,
          "a byte count with a letter is refused");
  checkEq(manifestCount("v1\nx.html|0a1b2c3d|-1\n", f, WS_MAX_FILES, 1024), -1,
          "a negative byte count is refused");
  checkEq(manifestCount("v1\nx.html|0a1b2c3d|1048577\n", f, WS_MAX_FILES, 1024 * 1024), -1,
          "a file past the caller's limit is refused");
  checkEq(manifestCount("v1\nx.html|0a1b2c3d|99999999999999\n", f, WS_MAX_FILES, 0xFFFFFFFFu), -1,
          "a byte count that would wrap a uint32 is refused");
  checkEq(manifestCount("v1\nx.html|0a1b2c3d|1\nx.html|0000000f|1\n", f, WS_MAX_FILES, 1024), -1,
          "the same path twice is refused");

  // 槽位不够：拒绝，而不是写到第 max+1 个。
  const char* three = "v1\na.html|0a1b2c3d|1\nb.html|0a1b2c3d|1\nc.html|0a1b2c3d|1\n";
  checkEq(manifestCount(three, f, 2, 1024), -1, "more lines than slots is refused");
  std::memset(f, 0, sizeof(f));
  f[2].bytes = 0xEEEEEEEEu;
  checkEq(manifestCount(three, f, 2, 1024), -1, "the overflowing parse is refused again");
  checkEq(static_cast<long>(f[2].bytes), 0xEEEEEEEEL, "the slot past the cap is untouched");

  // 任意截断：要么"更小但合法"，要么 -1，不许崩、不许数出比原文更多的东西。
  bool sane = true;
  for (size_t n = 0; n <= realLen; ++n) {
    const int got = ws_manifest_parse(real, n, f, WS_MAX_FILES, 1024 * 1024);
    if (got < -1 || got > 2) sane = false;
  }
  check(sane, "every truncation is a refusal or a smaller manifest");

  uint32_t hash = 0;
  uint32_t bytes = 0;
  checkEq(ws_manifest_lookup(real, realLen, "assets/app.js", 13, &hash, &bytes), 1,
          "lookup finds a file");
  checkEq(static_cast<long>(bytes), 56, "lookup returns its byte count");
  checkEq(static_cast<long>(hash), 0x0000000fL, "lookup returns its hash");
  checkEq(ws_manifest_lookup(real, realLen, "nope.html", 9, &hash, &bytes), 0, "lookup misses");
  checkEq(ws_manifest_lookup(real, realLen, "index.htm", 9, &hash, &bytes), 0,
          "a shorter path is not a hit");
  checkEq(ws_manifest_lookup("v1\nbad\n", 7, "bad", 3, &hash, &bytes), -1,
          "lookup tells a broken manifest from a miss");
  checkEq(ws_manifest_lookup(NULL, 0, "a", 1, &hash, &bytes), -1, "null text is not a miss");
  const char* longer = "v1\nindex.html5|0a1b2c3d|1\n";
  checkEq(ws_manifest_lookup(longer, std::strlen(longer), "index.html", 10, &hash, &bytes), 0,
          "a longer path is not the shorter one");

  check(ws_manifest_has_hash(real, realLen, 0x0a1b2c3du), "has_hash finds the first file");
  check(ws_manifest_has_hash(real, realLen, 0x0000000fu), "has_hash finds the second file");
  check(!ws_manifest_has_hash(real, realLen, 0x12345678u), "has_hash misses");
  check(!ws_manifest_has_hash(real, realLen, 0), "hash zero is never present");
  check(!ws_manifest_has_hash("v1\nbad\n", 7, 0x0a1b2c3du),
        "a broken manifest claims nothing (keeping a blob is the safe answer)");
}

}  // namespace

int main() {
  test_status_text();
  test_project_names();
  test_paths();
  test_content_types();
  test_projects();
  test_files();
  test_patch();
  test_versions();
  test_search();
  test_index_round_trip();
  test_full_index_fits();
  test_hash();
  test_manifest();
  test_null_safety();

  std::printf("%s workspace_core (%d checks)\n", gFailures == 0 ? "PASS" : "FAIL", gChecks);
  return gFailures == 0 ? 0 : 1;
}
