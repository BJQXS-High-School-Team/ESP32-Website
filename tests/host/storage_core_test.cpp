// Host tests for storage_core: the policy half of the LittleFS store.
//
// The transport below is a RAM filesystem with exactly the failure modes that
// matter: a write can be told to fail part-way, a record can be truncated
// behind the store's back (that is what a power cut leaves), and the free
// space can run out. Everything else here is the store's own logic.

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "../protocol/storage_core.h"

static int g_failures = 0;
#define CHECK(cond)                                                            \
  do {                                                                         \
    if (!(cond)) {                                                             \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);              \
      ++g_failures;                                                            \
    }                                                                          \
  } while (0)

// MinGW's printf has no %lld, so the values print as unsigned long.
#define CHECK_EQ(a, b)                                                         \
  do {                                                                         \
    const long long va = (long long)(a);                                       \
    const long long vb = (long long)(b);                                       \
    if (va != vb) {                                                            \
      std::printf("FAIL %s:%d: %s == %s (%lu != %lu)\n", __FILE__, __LINE__,   \
                  #a, #b, (unsigned long)va, (unsigned long)vb);               \
      ++g_failures;                                                            \
    }                                                                          \
  } while (0)

namespace {

// A RAM filesystem. paths[] records which path owns a slot (so listing can
// filter by directory the way a real filesystem does) and files[] holds the
// bytes.
struct MemFs {
  std::string paths[32];
  std::string files[32];
  bool present[32] = {false};
  int handles[8] = {-1};
  size_t cursor[8] = {0};
  size_t free_left = 7u * 1024u * 1024u;
  // When >= 0, every append call from that index on fails after writing half
  // its bytes. A brown-out in the middle of a record, without a real flash.
  int fail_append_at = -1;
  int append_calls = 0;
  int fail_write_at = -1;
  int write_calls = 0;
  // Counted so a test can prove how many filesystem round trips a read
  // costs. On LittleFS each one is a flash metadata read.
  int open_calls = 0;
  int stat_calls = 0;

  int find(const char* path) const {
    for (int i = 0; i < 32; ++i) {
      if (present[i] && paths[i] == path) return i;
    }
    return -1;
  }
  int slot_for(const char* path) {
    const int found = find(path);
    if (found >= 0) return found;
    for (int i = 0; i < 32; ++i) {
      if (!present[i]) {
        present[i] = true;
        paths[i] = path;
        files[i].clear();
        return i;
      }
    }
    return -1;
  }
};

int fs_open_read(void* ctx, const char* path) {
  MemFs* fs = (MemFs*)ctx;
  ++fs->open_calls;
  const int slot = fs->find(path);
  if (slot < 0) return -1;
  for (int h = 0; h < 8; ++h) {
    if (fs->handles[h] < 0) {
      fs->handles[h] = slot;
      fs->cursor[h] = 0;
      return h;
    }
  }
  return -1;
}

int fs_read(void* ctx, int handle, void* buf, size_t len) {
  MemFs* fs = (MemFs*)ctx;
  if (handle < 0 || handle >= 8 || fs->handles[handle] < 0) return -1;
  const std::string& data = fs->files[fs->handles[handle]];
  const size_t left = data.size() - fs->cursor[handle];
  const size_t take = len < left ? len : left;
  if (take > 0) {
    std::memcpy(buf, data.data() + fs->cursor[handle], take);
    fs->cursor[handle] += take;
  }
  return (int)take;
}

void fs_close(void* ctx, int handle) {
  MemFs* fs = (MemFs*)ctx;
  if (handle >= 0 && handle < 8) fs->handles[handle] = -1;
}

int fs_write_all(void* ctx, const char* path, const void* data, size_t len) {
  MemFs* fs = (MemFs*)ctx;
  // The counter only advances while a failure is armed, so setting it to 0
  // means "the very next write fails" no matter how many came before.
  if (fs->fail_write_at >= 0 && fs->write_calls++ == fs->fail_write_at) return -1;
  const int slot = fs->slot_for(path);
  if (slot < 0) return -1;
  if (len > fs->free_left) return -1;
  fs->files[slot].assign(data != nullptr ? (const char*)data : "", len);
  return (int)len;
}

int fs_append(void* ctx, const char* path, const void* data, size_t len) {
  MemFs* fs = (MemFs*)ctx;
  const int call = fs->append_calls++;
  if (fs->fail_append_at >= 0 && call >= fs->fail_append_at) {
    // Half the bytes land: that is what a truncated record looks like.
    const int slot = fs->slot_for(path);
    if (slot < 0) return -1;
    fs->files[slot].append((const char*)data, len / 2);
    return -1;
  }
  const int slot = fs->slot_for(path);
  if (slot < 0) return -1;
  if (len > fs->free_left) return -1;
  fs->free_left -= len;
  fs->files[slot].append((const char*)data, len);
  return (int)len;
}

int fs_remove(void* ctx, const char* path) {
  MemFs* fs = (MemFs*)ctx;
  const int slot = fs->find(path);
  if (slot < 0) return -1;
  fs->present[slot] = false;
  fs->files[slot].clear();
  fs->paths[slot].clear();
  return 0;
}

int fs_rename(void* ctx, const char* src, const char* dst) {
  MemFs* fs = (MemFs*)ctx;
  const int from = fs->find(src);
  if (from < 0) return -1;
  const int to = fs->slot_for(dst);
  if (to < 0) return -1;
  fs->files[to] = fs->files[from];
  if (to != from) {
    fs->present[from] = false;
    fs->files[from].clear();
    fs->paths[from].clear();
  }
  return 0;
}

size_t fs_free_bytes(void* ctx) { return ((MemFs*)ctx)->free_left; }

int fs_size(void* ctx, const char* path, size_t* out) {
  MemFs* fs = (MemFs*)ctx;
  ++fs->stat_calls;
  const int slot = fs->find(path);
  if (slot < 0) return -1;
  *out = fs->files[slot].size();
  return 0;
}

int fs_size_of(void* ctx, int handle, size_t* out) {
  MemFs* fs = (MemFs*)ctx;
  if (handle < 0 || handle >= 8 || fs->handles[handle] < 0) return -1;
  *out = fs->files[fs->handles[handle]].size();
  return 0;
}

int fs_list_names(void* ctx, const char* dir, char* out, size_t cap,
                  size_t* out_len) {
  MemFs* fs = (MemFs*)ctx;
  const size_t prefix = std::strlen(dir);
  size_t written = 0;
  int count = 0;
  for (int i = 0; i < 32; ++i) {
    if (!fs->present[i]) continue;
    const std::string& p = fs->paths[i];
    if (p.size() <= prefix + 1) continue;
    if (p.compare(0, prefix, dir) != 0 || p[prefix] != '/') continue;
    const std::string name = p.substr(prefix + 1);
    if (name.size() > 4 && name.compare(name.size() - 4, 4, ".tmp") == 0) {
      continue;  // temp files are not settings
    }
    if (written + name.size() + 1 > cap) break;
    std::memcpy(out + written, name.data(), name.size());
    written += name.size();
    out[written++] = '\n';
    ++count;
  }
  if (out_len != nullptr) *out_len = written;
  return count;
}

storage_transport_t make_transport(MemFs* fs) {
  storage_transport_t t;
  std::memset(&t, 0, sizeof(t));
  t.open_read = fs_open_read;
  t.read = fs_read;
  t.close = fs_close;
  t.write_all = fs_write_all;
  t.append = fs_append;
  t.remove = fs_remove;
  t.rename = fs_rename;
  t.free_bytes = fs_free_bytes;
  t.size = fs_size;
  t.size_of = fs_size_of;
  t.list_names = fs_list_names;
  t.ctx = fs;
  return t;
}

// A store with the mount flag set, which is the normal state after boot.
// Unmounted behaviour gets its own test.
struct Fixture {
  MemFs fs;
  storage_transport_t transport;
  storage_core_t* core = nullptr;
  // canSizeOpenHandle=false models a transport that only offers stat(path),
  // which is the older two-call read path.
  explicit Fixture(bool canSizeOpenHandle = true) {
    transport = make_transport(&fs);
    if (!canSizeOpenHandle) transport.size_of = nullptr;
    core = storage_core_new(&transport);
    storage_core_set_mounted(core, true);
  }
  ~Fixture() { storage_core_free(core); }
};

// Replays a whole stream through the resumable reader and splits the records
// out, exercising the same path the HTTP handler will use.
std::vector<std::string> read_all(Fixture& f, const char* stream,
                                 size_t chunk = 4096) {
  std::vector<std::string> out;
  std::vector<char> buf(chunk);
  size_t from = 0;
  for (int guard = 0; guard < 512; ++guard) {
    size_t got = 0;
    size_t next = from;
    const storage_status_t st = storage_log_read(f.core, stream, from,
                                                 buf.data(), buf.size(), &got, &next);
    if (st != STORAGE_OK || got == 0) break;
    size_t at = 0;
    while (at + 4 <= got) {
      const uint32_t len = (uint8_t)buf[at] | ((uint8_t)buf[at + 1] << 8) |
                           ((uint8_t)buf[at + 2] << 16) |
                           ((uint32_t)(uint8_t)buf[at + 3] << 24);
      if (at + 4 + len > got) break;
      out.push_back(std::string(buf.data() + at + 4, len));
      at += 4 + len;
    }
    if (next <= from) break;
    from = next;
  }
  return out;
}

// ---------------------------------------------------------------- name rules

void test_name_validation() {
  CHECK(storage_name_valid("wifi-config"));
  CHECK(storage_name_valid("a"));
  CHECK(storage_name_valid("chat_2024-01-01T00:00:00Z"));

  CHECK(!storage_name_valid(nullptr));
  CHECK(!storage_name_valid(""));
  CHECK(!storage_name_valid(".."));
  CHECK(!storage_name_valid("a..b"));  // traversal without a slash is still traversal
  CHECK(!storage_name_valid("../etc"));
  CHECK(!storage_name_valid("/abs"));
  CHECK(!storage_name_valid("a/b"));
  CHECK(!storage_name_valid("a\\b"));
  CHECK(!storage_name_valid("has space"));
  CHECK(!storage_name_valid("tab\there"));
  CHECK(!storage_name_valid("star*"));

  char long_name[STORAGE_NAME_MAX + 2];
  std::memset(long_name, 'x', sizeof(long_name));
  long_name[STORAGE_NAME_MAX + 1] = '\0';
  CHECK(!storage_name_valid(long_name));  // one past the limit
  long_name[STORAGE_NAME_MAX] = '\0';
  CHECK(storage_name_valid(long_name));  // exactly at the limit
}

void test_status_names() {
  CHECK(std::strcmp(storage_status_name(STORAGE_OK), "ok") == 0);
  CHECK(std::strcmp(storage_status_name(STORAGE_ERR_NOT_FOUND), "not-found") == 0);
  CHECK(std::strcmp(storage_status_name(STORAGE_ERR_NO_SPACE), "no-space") == 0);
  CHECK(std::strcmp(storage_status_name((storage_status_t)99), "unknown") == 0);
}

// -------------------------------------------------------------------- config

// A write that loses power between writing "<name>.tmp" and renaming it leaves that
// temp file behind. The boot sweep finds them with this predicate, so the predicate
// has to be exact: a false positive deletes real data, a false negative leaks a
// half-file into listings, backups and cloud sync.
void test_temp_name() {
  CHECK(storage_temp_name("wsp.tmp", 7));  // wsp.tmp is a temp
  CHECK(storage_temp_name("a.tmp", 5));  // a.tmp is a temp
  CHECK(storage_temp_name(".tmp", 4));  // bare .tmp is a temp
  CHECK(!storage_temp_name("wsp", 3));  // wsp is not a temp
  CHECK(!storage_temp_name("tmp", 3));  // tmp alone is not a temp
  CHECK(!storage_temp_name("x.tmpx", 6));  // x.tmpx is not a temp
  CHECK(!storage_temp_name("page.tmp2", 9));  // page.tmp2 is not a temp
  CHECK(!storage_temp_name("TMP", 3));  // TMP is not a temp
  CHECK(!storage_temp_name("tmp.", 4));  // tmp. is not a temp
  CHECK(!storage_temp_name(NULL, 4));  // null is not a temp
  CHECK(!storage_temp_name("wsp.tmp", 3));  // length decides, not the tail
}

void test_put_get_roundtrip() {
  Fixture f;
  const char* value = "{\"ssid\":\"lab\"}";
  CHECK_EQ(storage_put(f.core, "wifi", value, std::strlen(value)), STORAGE_OK);

  char out[256];
  size_t len = 0;
  CHECK_EQ(storage_get(f.core, "wifi", out, sizeof(out), &len), STORAGE_OK);
  CHECK_EQ(len, std::strlen(value));
  if (len == std::strlen(value)) CHECK(std::memcmp(out, value, len) == 0);
}

void test_put_overwrites_atomically() {
  Fixture f;
  CHECK_EQ(storage_put(f.core, "k", "first", 5), STORAGE_OK);
  CHECK_EQ(storage_put(f.core, "k", "second-longer", 13), STORAGE_OK);
  char out[64];
  size_t len = 0;
  CHECK_EQ(storage_get(f.core, "k", out, sizeof(out), &len), STORAGE_OK);
  CHECK_EQ(len, 13);
  if (len == 13) CHECK(std::memcmp(out, "second-longer", 13) == 0);
  // The temp file that carried the second write must be gone.
  CHECK_EQ(f.fs.find("/cfg/k.tmp"), -1);
}

void test_put_atomic_survives_crash_before_rename() {
  Fixture f;
  CHECK_EQ(storage_put(f.core, "k", "committed", 9), STORAGE_OK);
  // The next put fails while writing the temp file, which is exactly where a
  // power cut lands. The committed value must be untouched. The counter only
  // runs while armed, so 0 means "the very next write".
  f.fs.fail_write_at = 0;
  CHECK_EQ(storage_put(f.core, "k", "half-written", 12), STORAGE_ERR_IO);
  char out[64];
  size_t len = 0;
  CHECK_EQ(storage_get(f.core, "k", out, sizeof(out), &len), STORAGE_OK);
  CHECK_EQ(len, 9);
  if (len == 9) CHECK(std::memcmp(out, "committed", 9) == 0);
}

void test_get_missing_and_oversize() {
  Fixture f;
  char out[16];
  size_t len = 123;
  CHECK_EQ(storage_get(f.core, "absent", out, sizeof(out), &len),
           STORAGE_ERR_NOT_FOUND);
  CHECK_EQ(len, 0);  // cleared even on failure, so callers cannot read stale counts

  CHECK_EQ(storage_put(f.core, "big", "0123456789abcdef", 16), STORAGE_OK);
  // A value larger than the caller's buffer is refused, not truncated.
  CHECK_EQ(storage_get(f.core, "big", out, 8, &len), STORAGE_ERR_TOO_LARGE);
  CHECK_EQ(storage_get(f.core, "big", out, 16, &len), STORAGE_OK);
  CHECK_EQ(len, 16);
}

// A read must cost one open and zero stats. The board's sync status page walked
// 47 objects and every object paid exists+stat+open, which on LittleFS is three
// flash metadata reads; that is where the fifteen seconds went.
void test_get_opens_once() {
  Fixture f;
  CHECK_EQ(storage_put(f.core, "one", "abcdef", 6), STORAGE_OK);
  char out[16];
  size_t len = 0;
  f.fs.open_calls = 0;
  f.fs.stat_calls = 0;
  CHECK_EQ(storage_get(f.core, "one", out, sizeof(out), &len), STORAGE_OK);
  CHECK_EQ(len, 6);
  CHECK_EQ(f.fs.open_calls, 1);
  CHECK_EQ(f.fs.stat_calls, 0);
  // Oversize is still refused, and still without touching the caller's buffer.
  f.fs.open_calls = 0;
  std::memset(out, 'z', sizeof(out));
  CHECK_EQ(storage_get(f.core, "one", out, 3, &len), STORAGE_ERR_TOO_LARGE);
  CHECK_EQ(f.fs.open_calls, 1);
  CHECK_EQ(out[0], 'z');
  CHECK_EQ(len, 0);
  // A missing name is still NOT_FOUND, not IO.
  CHECK_EQ(storage_get(f.core, "gone", out, sizeof(out), &len),
           STORAGE_ERR_NOT_FOUND);
  // And the older two-call path still works for transports without size_of.
  Fixture g(false);
  CHECK_EQ(storage_put(g.core, "one", "abcdef", 6), STORAGE_OK);
  g.fs.stat_calls = 0;
  CHECK_EQ(storage_get(g.core, "one", out, sizeof(out), &len), STORAGE_OK);
  CHECK_EQ(len, 6);
  CHECK_EQ(g.fs.stat_calls, 1);
}

void test_value_too_large_rejected_on_write() {
  Fixture f;
  std::vector<char> huge(STORAGE_VALUE_MAX + 1, 'x');
  CHECK_EQ(storage_put(f.core, "huge", huge.data(), huge.size()),
           STORAGE_ERR_TOO_LARGE);
  CHECK_EQ(f.fs.find("/cfg/huge"), -1);  // nothing was written at all
  std::vector<char> at_limit(STORAGE_VALUE_MAX, 'y');
  CHECK_EQ(storage_put(f.core, "limit", at_limit.data(), at_limit.size()),
           STORAGE_OK);
}

void test_erase() {
  Fixture f;
  CHECK_EQ(storage_put(f.core, "gone", "x", 1), STORAGE_OK);
  CHECK_EQ(storage_erase(f.core, "gone"), STORAGE_OK);
  char out[8];
  size_t len = 0;
  CHECK_EQ(storage_get(f.core, "gone", out, sizeof(out), &len),
           STORAGE_ERR_NOT_FOUND);
  // Erasing something already absent reports success: the end state is what
  // the caller asked for.
  CHECK_EQ(storage_erase(f.core, "gone"), STORAGE_OK);
}

void test_invalid_names_rejected_everywhere() {
  Fixture f;
  char out[8];
  size_t len = 0;
  CHECK_EQ(storage_put(f.core, "../x", "v", 1), STORAGE_ERR_INVALID_NAME);
  CHECK_EQ(storage_get(f.core, "a/b", out, sizeof(out), &len),
           STORAGE_ERR_INVALID_NAME);
  CHECK_EQ(storage_erase(f.core, ""), STORAGE_ERR_INVALID_NAME);
  CHECK_EQ(storage_log_append(f.core, "..", "v", 1), STORAGE_ERR_INVALID_NAME);
  CHECK_EQ(storage_log_read(f.core, "a\\b", 0, out, sizeof(out), &len, nullptr),
           STORAGE_ERR_INVALID_NAME);
}

void test_list() {
  Fixture f;
  CHECK_EQ(storage_put(f.core, "alpha", "1", 1), STORAGE_OK);
  CHECK_EQ(storage_put(f.core, "beta", "2", 1), STORAGE_OK);
  CHECK_EQ(storage_put(f.core, "gamma", "3", 1), STORAGE_OK);
  char out[256];
  size_t len = 0;
  CHECK_EQ(storage_list(f.core, out, sizeof(out), &len), STORAGE_OK);
  const std::string list(out, len);
  CHECK(list.find("alpha\n") != std::string::npos);
  CHECK(list.find("beta\n") != std::string::npos);
  CHECK(list.find("gamma\n") != std::string::npos);
  CHECK(list.find(".tmp") == std::string::npos);
}

void test_unmounted_store_fails_everywhere() {
  MemFs fs;
  storage_transport_t t = make_transport(&fs);
  storage_core_t* core = storage_core_new(&t);
  CHECK(!storage_core_mounted(core));
  char out[16];
  size_t len = 0;
  // Every entry point refuses before touching the transport, so a board whose
  // filesystem failed to mount degrades to read-only rather than crashing.
  CHECK_EQ(storage_put(core, "k", "v", 1), STORAGE_ERR_NOT_MOUNTED);
  CHECK_EQ(storage_get(core, "k", out, sizeof(out), &len), STORAGE_ERR_NOT_MOUNTED);
  CHECK_EQ(storage_erase(core, "k"), STORAGE_ERR_NOT_MOUNTED);
  CHECK_EQ(storage_list(core, out, sizeof(out), &len), STORAGE_ERR_NOT_MOUNTED);
  CHECK_EQ(storage_log_append(core, "s", "v", 1), STORAGE_ERR_NOT_MOUNTED);
  CHECK_EQ(storage_log_read(core, "s", 0, out, sizeof(out), &len, nullptr),
           STORAGE_ERR_NOT_MOUNTED);
  CHECK_EQ(storage_log_truncate(core, "s"), STORAGE_ERR_NOT_MOUNTED);
  CHECK_EQ(storage_compact(core, "s"), STORAGE_ERR_NOT_MOUNTED);
  CHECK_EQ(storage_free_bytes(core), 0);
  storage_core_free(core);
}

void test_no_space() {
  Fixture f;
  f.fs.free_left = 4096;  // below the store's own safety margin
  CHECK_EQ(storage_put(f.core, "k", "v", 1), STORAGE_ERR_NO_SPACE);
  CHECK_EQ(storage_log_append(f.core, "s", "v", 1), STORAGE_ERR_NO_SPACE);
}

// ----------------------------------------------------------------------- log

void test_log_append_and_read() {
  Fixture f;
  CHECK_EQ(storage_log_append(f.core, "chat", "one", 3), STORAGE_OK);
  CHECK_EQ(storage_log_append(f.core, "chat", "two", 3), STORAGE_OK);
  CHECK_EQ(storage_log_append(f.core, "chat", "three", 5), STORAGE_OK);
  const std::vector<std::string> got = read_all(f, "chat");
  CHECK_EQ(got.size(), 3);
  if (got.size() == 3) {
    CHECK(got[0] == "one");
    CHECK(got[1] == "two");
    CHECK(got[2] == "three");
  }
}

void test_log_streams_are_separate() {
  Fixture f;
  CHECK_EQ(storage_log_append(f.core, "a", "alpha", 5), STORAGE_OK);
  CHECK_EQ(storage_log_append(f.core, "b", "beta", 4), STORAGE_OK);
  const std::vector<std::string> a = read_all(f, "a");
  const std::vector<std::string> b = read_all(f, "b");
  CHECK_EQ(a.size(), 1);
  CHECK_EQ(b.size(), 1);
  if (!a.empty()) CHECK(a[0] == "alpha");
  if (!b.empty()) CHECK(b[0] == "beta");
}

void test_log_empty_and_missing() {
  Fixture f;
  // Reading a stream that was never written is not an error, it is an empty
  // history.
  CHECK_EQ(read_all(f, "never").size(), 0);
  size_t records = 99;
  size_t bytes = 99;
  CHECK_EQ(storage_log_stats(f.core, "never", &records, &bytes), STORAGE_OK);
  CHECK_EQ(records, 0);
  CHECK_EQ(bytes, 0);
}

void test_log_truncate() {
  Fixture f;
  CHECK_EQ(storage_log_append(f.core, "chat", "one", 3), STORAGE_OK);
  CHECK_EQ(storage_log_truncate(f.core, "chat"), STORAGE_OK);
  CHECK_EQ(read_all(f, "chat").size(), 0);
  // Appending after a truncate starts a fresh stream rather than resurrecting
  // the old bytes.
  CHECK_EQ(storage_log_append(f.core, "chat", "new", 3), STORAGE_OK);
  const std::vector<std::string> got = read_all(f, "chat");
  CHECK_EQ(got.size(), 1);
  if (!got.empty()) CHECK(got[0] == "new");
}

void test_log_rejects_oversize_record() {
  Fixture f;
  std::vector<char> huge(STORAGE_RECORD_MAX + 1, 'x');
  CHECK_EQ(storage_log_append(f.core, "chat", huge.data(), huge.size()),
           STORAGE_ERR_TOO_LARGE);
  CHECK_EQ(storage_log_append(f.core, "chat", nullptr, 0), STORAGE_ERR_IO);
  CHECK_EQ(read_all(f, "chat").size(), 0);
}

void test_log_stats() {
  Fixture f;
  CHECK_EQ(storage_log_append(f.core, "chat", "one", 3), STORAGE_OK);
  CHECK_EQ(storage_log_append(f.core, "chat", "two", 3), STORAGE_OK);
  size_t records = 0;
  size_t bytes = 0;
  CHECK_EQ(storage_log_stats(f.core, "chat", &records, &bytes), STORAGE_OK);
  CHECK_EQ(records, 2);
  // Four header bytes and four trailer bytes per record on top of the payload.
  CHECK_EQ(bytes, 3 + 8 + 3 + 8);
}

// The case the whole record format exists for: a record that was being
// written when the power died. Appending must detect the short tail, discard
// it, and keep the records before it.
void test_log_recovers_from_truncated_tail() {
  Fixture f;
  CHECK_EQ(storage_log_append(f.core, "chat", "good-one", 8), STORAGE_OK);
  CHECK_EQ(storage_log_append(f.core, "chat", "good-two", 8), STORAGE_OK);
  // Two records x three appends = six calls, so the seventh starts the third
  // record -- and it is the one that gets cut in half.
  f.fs.fail_append_at = 6;
  CHECK_EQ(storage_log_append(f.core, "chat", "truncated", 9), STORAGE_ERR_IO);
  const std::vector<std::string> got = read_all(f, "chat");
  CHECK_EQ(got.size(), 2);
  if (got.size() == 2) {
    CHECK(got[0] == "good-one");
    CHECK(got[1] == "good-two");
  }
  // And the store heals on the next append instead of carrying the junk.
  f.fs.fail_append_at = -1;
  CHECK_EQ(storage_log_append(f.core, "chat", "good-three", 10), STORAGE_OK);
  const std::vector<std::string> after = read_all(f, "chat");
  CHECK_EQ(after.size(), 3);
  if (after.size() == 3) CHECK(after[2] == "good-three");
}

void test_log_rejects_corrupt_crc() {
  Fixture f;
  CHECK_EQ(storage_log_append(f.core, "chat", "payload", 7), STORAGE_OK);
  // Flip a bit inside the record body behind the store's back, the way a
  // failing flash cell would.
  const int slot = f.fs.find("/log/chat.log");
  CHECK(slot >= 0);
  if (slot >= 0) f.fs.files[slot][5] = (char)(f.fs.files[slot][5] ^ 0xFF);
  CHECK_EQ(read_all(f, "chat").size(), 0);  // CRC rejects it
  size_t records = 99;
  CHECK_EQ(storage_log_stats(f.core, "chat", &records, nullptr), STORAGE_OK);
  CHECK_EQ(records, 0);
}

void test_log_resumable_read() {
  Fixture f;
  // Forty records read through a buffer that fits only a few at a time. The
  // cursor has to advance every round or the loop would spin forever, and
  // every record has to arrive exactly once and in order.
  for (int i = 0; i < 40; ++i) {
    char rec[16];
    const int n = std::snprintf(rec, sizeof(rec), "rec-%02d", i);
    CHECK_EQ(storage_log_append(f.core, "chat", rec, (size_t)n), STORAGE_OK);
  }
  std::vector<char> small(64);
  size_t from = 0;
  int seen = 0;
  int last = -1;
  for (int guard = 0; guard < 200; ++guard) {
    size_t got = 0;
    size_t next = from;
    const storage_status_t st =
        storage_log_read(f.core, "chat", from, small.data(), small.size(), &got, &next);
    if (st != STORAGE_OK || got == 0) break;
    size_t at = 0;
    while (at + 4 <= got) {
      const uint32_t len = (uint8_t)small[at] | ((uint8_t)small[at + 1] << 8) |
                           ((uint8_t)small[at + 2] << 16) |
                           ((uint32_t)(uint8_t)small[at + 3] << 24);
      if (at + 4 + len > got) break;
      const std::string s(small.data() + at + 4, len);
      CHECK_EQ(std::atoi(s.c_str() + 4), last + 1);
      last = std::atoi(s.c_str() + 4);
      ++seen;
      at += 4 + len;
    }
    CHECK(next > from);
    if (next <= from) break;
    from = next;
  }
  CHECK_EQ(seen, 40);
  CHECK_EQ(last, 39);
}

void test_log_compaction_drops_oldest() {
  Fixture f;
  // Fill past the budget so an append triggers compaction on its own.
  std::string big(2048, 'z');
  const size_t per_record = 4 + 2048 + 4;
  const int to_fill = (int)(STORAGE_LOG_MAX_BYTES / per_record) + 4;
  for (int i = 0; i < to_fill; ++i) {
    CHECK_EQ(storage_log_append(f.core, "chat", big.data(), big.size()), STORAGE_OK);
  }
  size_t records = 0;
  size_t bytes = 0;
  CHECK_EQ(storage_log_stats(f.core, "chat", &records, &bytes), STORAGE_OK);
  // The stream must have been trimmed near the keep budget: at or below the
  // hard ceiling, and not so far below it that compaction threw away more
  // than it had to.
  CHECK(bytes <= STORAGE_LOG_MAX_BYTES);
  CHECK(bytes + per_record >= STORAGE_LOG_KEEP_BYTES);
  CHECK(records > 0);
}

void test_free_bytes_passthrough() {
  Fixture f;
  CHECK_EQ(storage_free_bytes(f.core), f.fs.free_left);
  f.fs.free_left = 1234;
  CHECK_EQ(storage_free_bytes(f.core), f.fs.free_left);
}

void test_null_arguments() {
  CHECK_EQ(storage_put(nullptr, "k", "v", 1), STORAGE_ERR_NOT_MOUNTED);
  CHECK(storage_core_new(nullptr) == nullptr);
  storage_core_free(nullptr);
  CHECK_EQ(storage_free_bytes(nullptr), 0);
}

}  // namespace

int main() {
  test_name_validation();
  test_status_names();
  test_temp_name();
  test_put_get_roundtrip();
  test_put_overwrites_atomically();
  test_put_atomic_survives_crash_before_rename();
  test_get_missing_and_oversize();
  test_get_opens_once();
  test_value_too_large_rejected_on_write();
  test_erase();
  test_invalid_names_rejected_everywhere();
  test_list();
  test_unmounted_store_fails_everywhere();
  test_no_space();
  test_log_append_and_read();
  test_log_streams_are_separate();
  test_log_empty_and_missing();
  test_log_truncate();
  test_log_rejects_oversize_record();
  test_log_stats();
  test_log_recovers_from_truncated_tail();
  test_log_rejects_corrupt_crc();
  test_log_resumable_read();
  test_log_compaction_drops_oldest();
  test_free_bytes_passthrough();
  test_null_arguments();

  if (g_failures == 0) {
    std::printf("PASS storage_core\n");
    return 0;
  }
  std::printf("%d failure(s)\n", g_failures);
  return 1;
}
