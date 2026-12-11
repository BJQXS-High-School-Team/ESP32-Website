// App data: the storage a published app is allowed to have.
//
// The sandbox (5.5) took away everything an app used to reach: no portal
// session, no admin API, no localStorage. That was the point, but an app that
// cannot remember one number is a poster, not an application. This is the whole
// surface a published app gets back:
//
//   GET    /api/appdata?app=<project>&key=<k>&token=<t>
//   PUT    /api/appdata   {"app","key","value","token"}
//   PATCH  /api/appdata   {"<key>":"<value>", …}      （多个键，一次全成或全不动）
//   DELETE /api/appdata?app=<project>&key=<k>&token=<t>
//
// Every app carries a revision that goes up by one on each successful change.
// A caller that read revision 7 may send `rev=7` with its write; if someone else
// got there first the write is refused instead of silently overwriting the newer
// value. Without that, two visitors of the same published page are two writers
// and the last one to finish wins — the page shows one of them a number that was
// never true.
//
// The token is per project, so app A can never address app B's keys. It reaches
// the page by replacing the literal `__APP_TOKEN__` while `/a/<project>/…` is
// served — the visitor of a public app learns that app's token and nothing else,
// which is exactly the trust the app's own data already has.
//
// Everything here is pure: no storage, no sockets, no Arduino. The rules that
// decide "this write is allowed" are the part worth testing without a board.
#ifndef PROTOCOL_APPDATA_CORE_H
#define PROTOCOL_APPDATA_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// A key is a name, not a path: flat, lowercase, no separators that could be
// read as one. 32 bytes is enough for "highscore" and short enough that the
// storage name built from a hash of it still fits the 48-byte limit.
#define APPDATA_KEY_MAX 32

// One value is a JSON string or a few hundred numbers. 8 KB is a page of text;
// anything larger belongs in a workspace file, which is served and cached like
// an asset instead of being rewritten on every save.
#define APPDATA_VALUE_MAX (8 * 1024)

// Per app, all keys together. Four apps on one board share 7 MB of flash with
// pages, transcripts, workspaces and snapshots, so this is a budget, not a
// capacity: 32 KB × 4 apps is 1.6% of the filesystem.
#define APPDATA_APP_BYTES (32 * 1024)

// A count cap as well as a byte cap, because 24 tiny keys cost 24 storage
// entries and every entry is a directory lookup on LittleFS.
#define APPDATA_KEYS_MAX 24

#define APPDATA_TOKEN_LEN 16
#define APPDATA_STATUS_MAX 96

typedef enum {
  APPDATA_OK = 0,
  APPDATA_ERR_KEY = 1,
  APPDATA_ERR_TOKEN = 2,
  APPDATA_ERR_VALUE = 3,
  APPDATA_ERR_QUOTA = 4,
  APPDATA_ERR_KEYS = 5,
  APPDATA_ERR_APP = 6,
  // The app moved on while the caller was deciding what to write. Not the
  // caller's fault and not the app's: the answer is "read it again".
  APPDATA_ERR_CONFLICT = 7,
  // A PATCH body that is not one flat object of string pairs.
  APPDATA_ERR_JSON = 8,
} appdata_status_t;

// 1..32 bytes of [a-z0-9_.-], and the first byte must be a letter or a digit:
// a key starting with '.' would look like a dotfile to the storage listing, and
// a key starting with '-' cannot be told apart from a separator.
bool appdata_key_ok(const char* key, size_t len);

// Exactly APPDATA_TOKEN_LEN lowercase hex characters. Lowercase only, so two
// tokens that differ in case cannot both exist.
bool appdata_token_ok(const char* token, size_t len);

// Whether this write fits. `replacing` means the key already exists, so
// `used_bytes` must already have the old value subtracted by the caller — this
// function does not know the old size, and pretending it does is how quota
// accounting drifts.
appdata_status_t appdata_check_write(size_t value_len, uint32_t used_bytes,
                                     uint16_t key_count, bool replacing);

// A revision is written as decimal text: 1..10 digits, no sign, no spaces.
// Revisions start at 0 ("这个应用还没有数据"), so an empty record and revision 0
// mean the same thing and nobody has to migrate anything.
bool appdata_rev_ok(const char* text, size_t len);

// Parses the same text into a number. Returns false for anything appdata_rev_ok
// would refuse, plus values that do not fit in 32 bits.
bool appdata_rev_parse(const char* text, size_t len, uint32_t* out);

// "0" .. "4294967295" into `out`; returns how many bytes were written (0 if the
// buffer is too small). No snprintf here: this runs on a board where printf is
// 12 KB of flash and every call site already formats enough.
size_t appdata_rev_text(uint32_t rev, char* out, size_t cap);

// One member of a PATCH body. `key`/`value` point either into the body (no
// escapes, no copy) or into the scratch buffer the caller lent to the iterator;
// both stay valid only until the callback returns.
//
// Return APPDATA_OK to keep going, anything else to stop and make
// appdata_each_pair return that status.
typedef appdata_status_t (*appdata_pair_fn)(void* user, const char* key, size_t key_len,
                                            const char* value, size_t value_len);

// Walks a flat JSON object of string pairs: `{"a":"1","b":"two \"quotes\""}`.
//
// Flat on purpose: a nested value would need a JSON tree to write it back, and
// the storage format here is one string per key. Values must be strings — a
// number has to be quoted by the caller, which also stops `{"n":007}` from
// quietly becoming "7". Escapes are decoded into `scratch` (which the caller
// owns); a body without escapes costs no copies.
//
// `pairs` (may be NULL) receives the number of members seen. Parse errors are
// reported through `why`, because "PATCH 失败" without a byte offset is a
// riddle: the message names the offset.
appdata_status_t appdata_each_pair(const char* json, size_t len, appdata_pair_fn fn, void* user,
                                   char* scratch, size_t scratch_cap, size_t* pairs, char* why,
                                   size_t why_cap);

const char* appdata_status_name(appdata_status_t status);

// One Chinese sentence, for a transcript or a page. Never NULL.
const char* appdata_status_text(appdata_status_t status);

#ifdef __cplusplus
}
#endif

#endif  // PROTOCOL_APPDATA_CORE_H
