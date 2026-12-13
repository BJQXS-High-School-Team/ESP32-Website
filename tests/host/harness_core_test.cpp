#include <cstdio>
#include <cstring>
#include <string>

#include "harness_core.h"

static int gChecks = 0;
static int gFailed = 0;

static void checkEq(long got, long want, const char* what) {
  ++gChecks;
  if (got != want) {
    ++gFailed;
    std::printf("  FAIL %s: got %ld want %ld\n", what, got, want);
  }
}

static void checkStr(const char* got, const char* want, const char* what) {
  ++gChecks;
  if (std::strcmp(got, want) != 0) {
    ++gFailed;
    std::printf("  FAIL %s: got \"%s\" want \"%s\"\n", what, got, want);
  }
}

static void checkTrue(bool value, const char* what) { checkEq(value ? 1 : 0, 1, what); }

// ------------------------------------------------------------------- masks

static void test_masks() {
  checkEq(HARNESS_TOOL_COUNT, 36, "tool count");
  const harness_mask_t retired = ((harness_mask_t)1u << HARNESS_TOOL_OTA_STATUS) |
                                 ((harness_mask_t)1u << HARNESS_TOOL_OTA_PULL);
  checkTrue(harness_mask_all() == ((((harness_mask_t)1u << HARNESS_TOOL_COUNT) - 1u) & ~retired),
            "retired OTA bits stay reserved");

  const harness_mask_t admin = harness_default_mask(HARNESS_ROLE_ADMIN);
  const harness_mask_t user = harness_default_mask(HARNESS_ROLE_USER);
  // The admin-only set is written out here, in full, so that widening it is a
  // deliberate edit to a test rather than a bit that quietly appears in a mask.
  const harness_mask_t destructive =
      (harness_mask_t)(((harness_mask_t)1u << HARNESS_TOOL_PAGE_REMOVE) |
                       ((harness_mask_t)1u << HARNESS_TOOL_PAGE_UPLOAD) |
                       ((harness_mask_t)1u << HARNESS_TOOL_LOG_CLEAR) |
                       ((harness_mask_t)1u << HARNESS_TOOL_WORKSPACE_CREATE) |
                       ((harness_mask_t)1u << HARNESS_TOOL_FILE_WRITE) |
                       ((harness_mask_t)1u << HARNESS_TOOL_FILE_PATCH) |
                       ((harness_mask_t)1u << HARNESS_TOOL_APP_PUBLISH) |
                       ((harness_mask_t)1u << HARNESS_TOOL_WORKSPACE_REMOVE) |
                       ((harness_mask_t)1u << HARNESS_TOOL_KB_ADD) |
                       ((harness_mask_t)1u << HARNESS_TOOL_KB_REMOVE) |
                       ((harness_mask_t)1u << HARNESS_TOOL_WORKFLOW_CREATE) |
                       // Flashing the board from a chat message: reading the slot
                       // layout is harmless, writing it reboots, but the two are
                       // one decision, so both bits sit here.
                       // 快照分配 flash、回滚覆盖工作区全部文件、下线让公开地址变 404：
                       // 三个都和 file_write 一样改变存储的内容。
                       ((harness_mask_t)1u << HARNESS_TOOL_WORKSPACE_SNAPSHOT) |
                       ((harness_mask_t)1u << HARNESS_TOOL_WORKSPACE_ROLLBACK) |
                       ((harness_mask_t)1u << HARNESS_TOOL_APP_UNPUBLISH));
  checkTrue(admin == harness_mask_all(), "admin gets everything");
  checkTrue(user == (harness_mask_all() & ~destructive),
            "user loses the tools that change stored bytes");
  checkTrue((admin & ~user) == destructive, "the difference is exactly those tools");

  // Failing closed: an unknown or missing role must not be treated as admin.
  checkEq(harness_default_mask(0), user, "role 0 is the restricted set");
  checkEq(harness_default_mask(99), user, "an unknown role is the restricted set");
  checkEq(harness_default_mask(-1), user, "a negative role is the restricted set");

  checkTrue(harness_allowed(user, HARNESS_TOOL_FETCH_URL), "user may fetch a url");
  checkTrue(harness_allowed(user, HARNESS_TOOL_PAGE_WRITE), "user may publish a page");
  checkTrue(!harness_allowed(user, HARNESS_TOOL_LOG_CLEAR), "user may not clear the log");
  checkTrue(!harness_allowed(user, HARNESS_TOOL_PAGE_REMOVE), "user may not delete a page");
  checkTrue(!harness_allowed(user, HARNESS_TOOL_PAGE_UPLOAD), "user may not upload a page");
  checkTrue(harness_allowed(admin, HARNESS_TOOL_LOG_CLEAR), "admin may clear the log");
  // 知识库：读是所有人的，写是管理员的（写进去的每一篇都会改变别人得到的答案）。
  checkTrue(harness_allowed(user, HARNESS_TOOL_KB_SEARCH), "user may search the knowledge base");
  checkTrue(harness_allowed(user, HARNESS_TOOL_KB_LIST), "user may list it");
  checkTrue(harness_allowed(user, HARNESS_TOOL_WORKFLOW_LIST),
            "user may see when the board will act");
  checkTrue(!harness_allowed(user, HARNESS_TOOL_WORKFLOW_CREATE),
            "user may not create a schedule");
  checkTrue(!harness_allowed(user, HARNESS_TOOL_KB_ADD), "user may not add a document");
  // Keep names for historical checkpoints only.
  checkTrue(!harness_allowed(admin, HARNESS_TOOL_OTA_STATUS), "no slot status");
  checkTrue(!harness_allowed(admin, HARNESS_TOOL_OTA_PULL), "no OTA pulls");
  checkTrue(!harness_allowed(user, HARNESS_TOOL_OTA_STATUS), "user may not read the slot layout");
  checkTrue(!harness_allowed(user, HARNESS_TOOL_OTA_PULL), "user may not update the firmware");
  checkStr(harness_tool_name(HARNESS_TOOL_OTA_PULL), "ota_pull", "the name the model sees");
  checkEq(harness_tool_from_name("ota_status", 10), (int)HARNESS_TOOL_OTA_STATUS,
          "its name maps back to its bit");
  checkEq(harness_tool_from_name("ota_pull", 8), (int)HARNESS_TOOL_OTA_PULL,
          "and so does the other one");
  // 2026-12-09：GOAL.md 的「应用工具」里还有五个名字，文档写了、目录里没有。
  // 只读的两个普通人也要用；三个改存储的跟 file_write 同级。
  checkTrue(harness_allowed(user, HARNESS_TOOL_FILE_SEARCH), "user may search a project");
  checkTrue(harness_allowed(admin, HARNESS_TOOL_FILE_SEARCH), "admin may too");
  checkTrue(harness_allowed(user, HARNESS_TOOL_APP_PREVIEW), "user may ask where an app lives");
  checkTrue(!harness_allowed(user, HARNESS_TOOL_WORKSPACE_SNAPSHOT),
            "user may not spend flash on snapshots");
  checkTrue(harness_allowed(admin, HARNESS_TOOL_WORKSPACE_SNAPSHOT), "admin may snapshot");
  checkTrue(!harness_allowed(user, HARNESS_TOOL_WORKSPACE_ROLLBACK),
            "user may not overwrite the workspace");
  checkTrue(harness_allowed(admin, HARNESS_TOOL_WORKSPACE_ROLLBACK), "admin may roll back");
  checkTrue(!harness_allowed(user, HARNESS_TOOL_APP_UNPUBLISH), "user may not take an app down");
  checkTrue(harness_allowed(admin, HARNESS_TOOL_APP_UNPUBLISH), "admin may take it down");
  checkStr(harness_tool_name(HARNESS_TOOL_FILE_SEARCH), "file_search", "the name the model sees");
  checkStr(harness_tool_name(HARNESS_TOOL_APP_UNPUBLISH), "app_unpublish", "and this one");
  checkEq(harness_tool_from_name("workspace_snapshot", 18),
          (int)HARNESS_TOOL_WORKSPACE_SNAPSHOT, "the longest new name still maps back");
  checkEq(harness_tool_from_name("workspace_rollback", 18),
          (int)HARNESS_TOOL_WORKSPACE_ROLLBACK, "both 18-byte names map back");
  checkEq(harness_tool_from_name("app_preview", 11), (int)HARNESS_TOOL_APP_PREVIEW,
          "and the read-only one");
  // 位 31 以上不再掉出类型：这正是这次把 uint32 换成 uint64 的原因。
  checkTrue((harness_mask_all() & ((harness_mask_t)1u << 31)) != 0,
            "bit 31 is inside the mask");
  checkTrue((harness_mask_all() & ((harness_mask_t)1u << 35)) != 0,
            "and so is bit 35");
  checkTrue((harness_mask_all() & ((harness_mask_t)1u << 36)) == 0,
            "the bit above the table stays zero");
  checkTrue(!harness_allowed(user, HARNESS_TOOL_KB_REMOVE), "user may not delete a document");
  checkTrue(harness_allowed(admin, HARNESS_TOOL_KB_REMOVE), "admin may delete a document");

  // Out-of-range tools are refused on both sides of the mask.
  checkTrue(!harness_allowed(harness_mask_all(), (harness_tool_t)HARNESS_TOOL_COUNT),
            "bit above the table is not allowed");
  checkTrue(!harness_allowed(harness_mask_all(), (harness_tool_t)-1), "negative tool not allowed");
}

static void test_names() {
  checkStr(harness_tool_name(HARNESS_TOOL_DEVICE_STATUS), "device_status", "first tool name");
  checkStr(harness_tool_name(HARNESS_TOOL_FETCH_URL), "fetch_url", "fetch tool name");
  checkStr(harness_tool_name(HARNESS_TOOL_SKILL_LOAD), "skill_load", "skill tool name");
  checkStr(harness_tool_name(HARNESS_TOOL_UI_RENDER), "ui_render", "ui tool name");
  checkStr(harness_tool_name(HARNESS_TOOL_WORKFLOW_LIST), "workflow_list",
           "last tool name");
  checkStr(harness_tool_name((harness_tool_t)99), "?", "out-of-range name");

  // Every name round-trips, and the lookup is bounded rather than NUL-terminated.
  for (int i = 0; i < HARNESS_TOOL_COUNT; ++i) {
    const char* name = harness_tool_name((harness_tool_t)i);
    checkEq(harness_tool_from_name(name, std::strlen(name)), i, "name round-trip");
  }
  checkEq(harness_tool_from_name("page_remov", 10), -1, "a prefix is not a match");
  checkEq(harness_tool_from_name("page_removexyz", 13), -1, "a longer name is not a match");
  checkEq(harness_tool_from_name("page_uploadx", 12), -1, "page_upload plus junk is not a match");
  checkEq(harness_tool_from_name(nullptr, 5), -1, "null name");
  checkEq(harness_tool_from_name("device_status", 0), -1, "empty name");

  // 262 bytes of names + 21 commas + the terminator.
  char buffer[512];
  // The length is derived from the table rather than typed in: a frozen number
  // here only ever proves that somebody updated the number.
  size_t expected = 0;
  for (int i = 0; i < HARNESS_TOOL_COUNT; ++i) {
    if (!harness_allowed(harness_mask_all(), (harness_tool_t)i)) continue;
    expected += std::strlen(harness_tool_name((harness_tool_t)i)) + (i > 0 ? 1u : 0u);
  }
  checkEq((long)harness_mask_names(harness_mask_all(), buffer, sizeof(buffer)), (long)expected,
          "all names length");
  checkTrue(std::strstr(buffer, "workspace_list,workspace_create,file_list,file_read,"
                                "file_write,file_patch,app_publish,workspace_remove") != nullptr,
            "the workspace tools are listed last, in table order");
  checkTrue(std::strstr(buffer, "device_status,capture_recent") == buffer, "list starts at tool 0");
  checkEq((long)harness_mask_names(0, buffer, sizeof(buffer)), 0, "empty mask");
  checkStr(buffer, "", "empty mask text");
  checkEq((long)harness_mask_names((uint16_t)(1u << HARNESS_TOOL_FETCH_URL), buffer, sizeof(buffer)),
          9, "single name");

  // A buffer too small for the next name must stop on a boundary, not mid-name.
  char small[29];
  const size_t used = harness_mask_names(harness_mask_all(), small, sizeof(small));
  checkEq((long)used, 28, "clipped to whole names");
  checkStr(small, "device_status,capture_recent", "clipped text ends on a boundary");
  char one[14];
  checkEq((long)harness_mask_names(harness_mask_all(), one, sizeof(one)), 13,
          "exactly one name fits");
  checkStr(one, "device_status", "one name and the terminator");
  checkEq((long)harness_mask_names(harness_mask_all(), nullptr, 10), 0, "null out");
  checkEq((long)harness_mask_names(harness_mask_all(), small, 0), 0, "no room");
}

// -------------------------------------------------------------- checkpoints

static harness_checkpoint_t sample() {
  harness_checkpoint_t cp;
  harness_checkpoint_reset(&cp);
  cp.used = true;
  cp.account = 1;
  cp.state = (uint8_t)HARNESS_RUNNING;
  cp.step = 3;
  cp.turns = 7;
  cp.started_s = 1000;
  cp.saved_s = 1042;
  std::snprintf(cp.session, sizeof(cp.session), "%s", "ab12cd34ef56");
  std::snprintf(cp.last_tool, sizeof(cp.last_tool), "%s", "fetch_url");
  std::snprintf(cp.prompt, sizeof(cp.prompt), "%s", "read the docs");
  return cp;
}

// Builds a line around a body of the form "acct|state|step|turns|started|saved|session|tool|prompt"
// with a correct leading length, so a case can break exactly one field and
// nothing else.
static std::string makeLine(const std::string& body) {
  for (int digits = 1; digits <= 7; ++digits) {
    const int total = static_cast<int>(body.size()) + 3 + digits + 1;  // "v1|" digits "|"
    int seen = 1;
    int rest = total;
    while (rest >= 10) {
      rest /= 10;
      ++seen;
    }
    if (seen == digits) {
      char head[16];
      std::snprintf(head, sizeof(head), "v1|%d|", total);
      return std::string(head) + body;
    }
  }
  return std::string();
}

static void test_serialize_roundtrip() {
  harness_checkpoint_t cp = sample();
  char line[512];
  const size_t len = harness_checkpoint_serialize(&cp, line, sizeof(line));
  checkTrue(len > 0, "serialize succeeds");
  // The declared length is the whole line, so it has to agree with what was written.
  checkStr(line, makeLine("1|1|3|7|1000|1042|ab12cd34ef56|fetch_url|read the docs").c_str(),
           "serialized line");
  checkEq((long)len, (long)std::strlen(line), "length excludes the terminator");

  harness_checkpoint_t back;
  char why[HARNESS_REASON_MAX];
  checkTrue(harness_checkpoint_parse(line, len, &back, why, sizeof(why)), "parse succeeds");
  checkTrue(back.used, "parsed is used");
  checkEq(back.account, 1, "account survives");
  checkEq(back.state, HARNESS_RUNNING, "state survives");
  checkEq(back.step, 3, "step survives");
  checkEq(back.turns, 7, "turns survive");
  checkEq((long)back.started_s, 1000, "started survives");
  checkEq((long)back.saved_s, 1042, "saved survives");
  checkStr(back.session, "ab12cd34ef56", "session survives");
  checkStr(back.last_tool, "fetch_url", "tool survives");
  checkStr(back.prompt, "read the docs", "prompt survives");
}

static void test_prompt_edges() {
  harness_checkpoint_t cp = sample();
  // A '|' inside the prompt is safe because the prompt is the last field.
  std::snprintf(cp.prompt, sizeof(cp.prompt), "%s", "a|b|c");
  char line[512];
  harness_checkpoint_serialize(&cp, line, sizeof(line));
  harness_checkpoint_t back;
  char why[HARNESS_REASON_MAX];
  checkTrue(harness_checkpoint_parse(line, std::strlen(line), &back, why, sizeof(why)),
            "pipe in prompt parses");
  checkStr(back.prompt, "a|b|c", "pipe in prompt survives");

  // Newlines are folded: a checkpoint is one line.
  std::snprintf(cp.prompt, sizeof(cp.prompt), "line1\nline2");
  harness_checkpoint_serialize(&cp, line, sizeof(line));
  checkTrue(std::strchr(line, '\n') == nullptr, "no newline in the line");
  checkTrue(harness_checkpoint_parse(line, std::strlen(line), &back, why, sizeof(why)),
            "folded prompt parses");
  checkStr(back.prompt, "line1 line2", "newline became a space");

  // An empty prompt and an empty tool are legal: a run can die before it calls one.
  std::snprintf(cp.prompt, sizeof(cp.prompt), "%s", "");
  std::snprintf(cp.last_tool, sizeof(cp.last_tool), "%s", "");
  harness_checkpoint_serialize(&cp, line, sizeof(line));
  checkTrue(harness_checkpoint_parse(line, std::strlen(line), &back, why, sizeof(why)),
            "empty fields parse");
  checkStr(back.prompt, "", "empty prompt");
  checkStr(back.last_tool, "", "empty tool");
}

static void test_serialize_bounds() {
  harness_checkpoint_t cp = sample();
  char tiny[16];
  checkEq((long)harness_checkpoint_serialize(&cp, tiny, sizeof(tiny)), 0, "too small refused");
  checkStr(tiny, "", "refused write leaves an empty string");
  checkEq((long)harness_checkpoint_serialize(nullptr, tiny, sizeof(tiny)), 0, "null checkpoint");
  char line[512];
  checkEq((long)harness_checkpoint_serialize(&cp, nullptr, sizeof(line)), 0, "null out");

  // A prompt longer than the field is clipped on the way in, not on the way out.
  harness_checkpoint_t wide = sample();
  std::memset(wide.prompt, 'x', sizeof(wide.prompt) - 1);
  wide.prompt[sizeof(wide.prompt) - 1] = '\0';
  const size_t len = harness_checkpoint_serialize(&wide, line, sizeof(line));
  checkTrue(len > 0, "long prompt still fits the line");
  harness_checkpoint_t back;
  char why[HARNESS_REASON_MAX];
  checkTrue(harness_checkpoint_parse(line, len, &back, why, sizeof(why)), "long prompt parses");
  checkEq((long)std::strlen(back.prompt), HARNESS_PROMPT_MAX - 1, "prompt clipped at the field");
}

static void test_parse_rejects() {
  harness_checkpoint_t back;
  char why[HARNESS_REASON_MAX];

  checkTrue(!harness_checkpoint_parse(nullptr, 4, &back, why, sizeof(why)), "null text");
  checkTrue(!harness_checkpoint_parse("", 0, &back, why, sizeof(why)), "empty text");
  checkStr(why, "empty", "empty reason");

  checkTrue(!harness_checkpoint_parse("v2|1|1|3|7|1|2|a|b|c", 20, &back, why, sizeof(why)),
            "version 2 refused");
  checkStr(why, "not a v1 checkpoint", "version reason");
  checkTrue(!harness_checkpoint_parse("garbage", 7, &back, why, sizeof(why)), "garbage refused");

  // A missing field is caught by the separator check.
  std::string line = makeLine("1|1|3|7|1000|1042|ab12cd34ef56|fetch_url");
  checkTrue(!line.empty(), "built a line without a prompt");
  checkTrue(!harness_checkpoint_parse(line.c_str(), line.size(), &back, why, sizeof(why)),
            "missing prompt field");
  checkStr(why, "malformed", "missing field reason");

  // A field that is not a number: the declared length is right, so the number
  // reader is what has to refuse it.
  const std::string badNumber = makeLine("1|x|3|7|1|2|ab12cd34ef56|fetch_url|q");
  checkTrue(!harness_checkpoint_parse(badNumber.c_str(), badNumber.size(), &back, why,
                                      sizeof(why)),
            "non-numeric state");
  checkStr(why, "malformed", "non-numeric state reason");

  // Build a well-formed line and then break exactly one thing in it.
  const std::string good = makeLine("1|1|3|7|1000|1042|ab12cd34ef56|fetch_url|read the docs");
  checkTrue(!good.empty(), "reference line builds");
  checkTrue(harness_checkpoint_parse(good.c_str(), good.size(), &back, why, sizeof(why)),
            "reference line parses");

  // One byte short: the declared length no longer matches.
  checkTrue(!harness_checkpoint_parse(good.c_str(), good.size() - 1, &back, why, sizeof(why)),
            "a line one byte short is refused");
  checkEq(std::strncmp(why, "length ", 7) == 0 ? 1 : 0, 1, "short line is named as a length mismatch");

  // An unknown state is named in the reason so the log says which value arrived.
  std::string badState = makeLine("1|9|3|7|1000|1042|ab12cd34ef56|fetch_url|q");
  checkTrue(!harness_checkpoint_parse(badState.c_str(), badState.size(), &back, why, sizeof(why)),
            "state 9 refused");
  checkStr(why, "unknown state 9", "unknown state reason");

  // A cut line is refused rather than half-read: without the length field this
  // parsed happily and reported a shorter question than the user asked.
  checkTrue(!harness_checkpoint_parse(good.c_str(), good.size() - 20, &back, why, sizeof(why)),
            "a cut line is refused");

  // A session id longer than the field is refused rather than truncated. The
  // length is consistent, so only the field bound can reject this.
  const std::string longId = makeLine("1|1|3|7|1000|1042|0123456789abcde|fetch_url|q");
  checkTrue(!harness_checkpoint_parse(longId.c_str(), longId.size(), &back, why, sizeof(why)),
            "over-long session refused");

  // A value with a trailing newline (a store that appends one) is accepted.
  std::string withNewline = good + "\n";
  checkTrue(harness_checkpoint_parse(withNewline.c_str(), withNewline.size(), &back, why,
                                     sizeof(why)),
            "trailing newline ok");
  checkStr(back.prompt, "read the docs", "prompt without the newline");

  // Every refusal leaves the output reset rather than half-filled.
  checkTrue(!harness_checkpoint_parse("garbage", 7, &back, why, sizeof(why)), "garbage again");
  checkTrue(!back.used, "refusal leaves the checkpoint unused");
  checkEq(back.step, 0, "refusal zeroes step");
}

static void test_states() {
  checkStr(harness_state_name(HARNESS_IDLE), "idle", "idle");
  checkStr(harness_state_name(HARNESS_RUNNING), "running", "running");
  checkStr(harness_state_name(HARNESS_PAUSED), "paused", "paused");
  checkStr(harness_state_name(HARNESS_DONE), "done", "done");
  checkStr(harness_state_name(HARNESS_FAILED), "failed", "failed");
  checkStr(harness_state_name(HARNESS_INTERRUPTED), "interrupted", "interrupted");
  checkStr(harness_state_name((harness_state_t)99), "?", "unknown state name");

  checkTrue(harness_state_is_live(HARNESS_RUNNING), "running is live");
  checkTrue(harness_state_is_live(HARNESS_PAUSED), "paused is live");
  checkTrue(!harness_state_is_live(HARNESS_DONE), "done is not live");
  checkTrue(!harness_state_is_live(HARNESS_INTERRUPTED), "interrupted is not live");

  // A run that was live at power-off becomes interrupted; a finished one is left
  // alone, so the page can still say what the last run did.
  harness_checkpoint_t cp = sample();
  checkTrue(harness_checkpoint_adopt(&cp), "running becomes interrupted");
  checkEq(cp.state, HARNESS_INTERRUPTED, "adopted state");
  checkTrue(!harness_checkpoint_adopt(&cp), "adopt is idempotent");

  cp.state = (uint8_t)HARNESS_PAUSED;
  checkTrue(harness_checkpoint_adopt(&cp), "paused becomes interrupted");
  cp.state = (uint8_t)HARNESS_DONE;
  checkTrue(!harness_checkpoint_adopt(&cp), "done is untouched");
  checkEq(cp.state, HARNESS_DONE, "done keeps its state");
  cp.used = false;
  checkTrue(!harness_checkpoint_adopt(&cp), "unused is untouched");
  checkTrue(!harness_checkpoint_adopt(nullptr), "null checkpoint");
}

// -------------------------------------------------------- 3.4 confirmations
//
// Two questions, two tables. The role mask says whether an account MAY; this one
// says whether a person should WATCH. Keeping them apart is the whole point of
// the feature, so the test pins both: every confirm-gated tool must also be
// admin-gated (a guest cannot be asked about something they cannot do), and the
// everyday writers must NOT be gated (a confirmation on every file_write trains
// people to click through, which is worse than no confirmation).
static void test_confirm() {
  const harness_mask_t confirm = harness_confirm_mask();
  checkEq(confirm & ~harness_mask_all(), 0, "confirm mask is a subset of the tools");
  checkEq(confirm & ~harness_default_mask(HARNESS_ROLE_ADMIN), 0,
          "everything that asks is also admin-only");

  const int expected[] = {HARNESS_TOOL_PAGE_REMOVE, HARNESS_TOOL_LOG_CLEAR,
                          HARNESS_TOOL_WORKSPACE_REMOVE,
                          HARNESS_TOOL_WORKSPACE_ROLLBACK,
                          HARNESS_TOOL_APP_UNPUBLISH};
  const int n = static_cast<int>(sizeof(expected) / sizeof(expected[0]));
  harness_mask_t marked = 0;
  for (int i = 0; i < n; ++i) marked |= (harness_mask_t)1u << expected[i];
  checkEq(confirm, marked, "the list is exactly what we decided to ask about");

  for (int i = 0; i < n; ++i) {
    checkTrue(harness_needs_confirm(expected[i]),
              harness_tool_name(static_cast<harness_tool_t>(expected[i])));
  }
  const int everyday[] = {HARNESS_TOOL_FILE_WRITE, HARNESS_TOOL_FILE_PATCH,
                          HARNESS_TOOL_FILE_READ, HARNESS_TOOL_WORKSPACE_CREATE,
                          HARNESS_TOOL_PAGE_WRITE, HARNESS_TOOL_APP_PUBLISH,
                          HARNESS_TOOL_WORKSPACE_SNAPSHOT};
  for (int i = 0; i < static_cast<int>(sizeof(everyday) / sizeof(everyday[0])); ++i) {
    checkTrue(!harness_needs_confirm(everyday[i]),
              harness_tool_name(static_cast<harness_tool_t>(everyday[i])));
  }
  // A name that is not in the table cannot be confirmed: the role gate skips it
  // too, so "-1" and "past the end" have to answer false rather than read memory.
  checkTrue(!harness_needs_confirm(-1), "no such tool: -1");
  checkTrue(!harness_needs_confirm(HARNESS_TOOL_COUNT), "no such tool: past the end");
}

int main() {
  std::setvbuf(stdout, nullptr, _IONBF, 0);

  test_masks();
  test_names();
  test_serialize_roundtrip();
  test_prompt_edges();
  test_serialize_bounds();
  test_parse_rejects();
  test_states();
  test_confirm();

  if (gFailed == 0) {
    std::printf("PASS harness_core (%d checks)\n", gChecks);
    return 0;
  }
  std::printf("FAIL harness_core (%d of %d checks failed)\n", gFailed, gChecks);
  return 1;
}
