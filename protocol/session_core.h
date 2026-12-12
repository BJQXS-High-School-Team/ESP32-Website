// Conversation sessions — the index half.
//
// Phase 3.2 exists because of a specific defect, not for symmetry: the AI page
// keeps its transcript in the browser and POSTs the whole thing back on every
// turn. So the conversation lives in one tab, dies when the tab dies, and every
// request re-uploads text the device already had. The fix is for the device to
// own the transcript; this file owns the index that says which transcripts
// exist, what they are called, and which one forked from which.
//
// Deliberately NOT stored here: the turns themselves. The index is small and
// fixed-size (8 sessions in ~1.3 KB), the transcripts are variable and live in
// their own storage entries. Merging them would make every rename rewrite a
// transcript.
//
// A branch is a PARENT POINTER plus the turn it forked at, not a copied tree.
// The tree is derivable from the pointers, and a stored tree would eventually
// disagree with them — after a power cut in the middle of two writes, "the
// child says X but the parent says no children" is not a state anyone can
// repair. With pointers the worst case is an orphan, which the caller can see
// and delete.
//
// Pure C on purpose: built by xtensa C, riscv C and the host g++ test, so no
// nullptr, no bool in the ABI, no C++ casts.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SESS_MAX 8
#define SESS_ID_LEN 12
#define SESS_TITLE_MAX 40
#define SESS_BRANCH_NONE 0xFFFFu
#define SESS_ENTRY_HEADER_BYTES 2
#define SESS_RECORD_HEADER_BYTES 7
#define SESS_TRANSCRIPT_TRUNCATED 1u

// SESS_FLAG_BRANCH marks a session that forked from another. It is stored so a
// listing can draw the fork without chasing pointers it may not have loaded.
enum { SESS_FLAG_ARCHIVE = 1u << 0, SESS_FLAG_BRANCH = 1u << 1 };

typedef struct {
  uint8_t used;
  uint8_t flags;
  char id[SESS_ID_LEN + 1];
  char title[SESS_TITLE_MAX + 1];
  // Empty unless flags has SESS_FLAG_BRANCH. The parent may be gone (removed
  // and its subtree swept); the pointer is left as it was so an orphan is
  // visible instead of silently becoming a root.
  char parent[SESS_ID_LEN + 1];
  uint16_t branch_at;  // turns of the parent that the branch inherited
  uint16_t turns;
  uint32_t bytes;
  uint32_t created_s;
  uint32_t updated_s;
} session_meta_t;

typedef struct {
  session_meta_t items[SESS_MAX];
  uint32_t created_total;
  uint32_t removed_total;
} session_t;

typedef enum {
  SESS_OK = 0,
  SESS_ERR_FULL = 1,
  SESS_ERR_EXISTS = 2,
  SESS_ERR_NOT_FOUND = 3,
  SESS_ERR_INVALID = 4,
  SESS_ERR_PARENT = 5,
} session_status_t;

void session_init(session_t* s);

// Creates (or returns the index of) a session. `id` must be SESS_ID_LEN chars of
// [a-z0-9]; anything else is refused rather than truncated, because a truncated
// id would address a different transcript file. `parent` may be NULL.
// Returns the item index, or -1 with *why set.
int session_create(session_t* s, const char* id, const char* title, const char* parent,
                   uint16_t branch_at, uint32_t now_s, session_status_t* why);

int session_find(const session_t* s, const char* id);
bool session_rename(session_t* s, const char* id, const char* title, uint32_t now_s);
bool session_set_archive(session_t* s, const char* id, bool on, uint32_t now_s);

// Removes one session and returns how many entries were freed. Descendants are
// NOT swept here: the caller decides, and it needs the subtree first.
bool session_remove(session_t* s, const char* id);
size_t session_descendants(const session_t* s, const char* id, int* out, size_t cap);

// Records that turns were appended. Saturates the turn counter rather than
// wrapping: a session that reports 65535+ turns is odd, one that reports 0
// turns after 65536 would look empty.
bool session_touch(session_t* s, const char* id, uint16_t add_turns, uint32_t add_bytes,
                   uint32_t now_s);

// Indexes of visible sessions, newest-updated first, archived ones last. Cap
// bounds the output array; the return value is what was written.
size_t session_list(const session_t* s, int* out, size_t cap, bool include_archived);

// Case-insensitive substring match over the title. Returns how many matched.
size_t session_search(const session_t* s, const char* needle, int* out, size_t cap,
                      bool include_archived);

size_t session_count(const session_t* s);
size_t session_archived(const session_t* s);

const char* session_status_name(session_status_t st);

// How much of a turn to keep when it is longer than `budget` bytes.
//
// Two rules, both learned the hard way. The cut never lands inside a UTF-8 code
// point (a title cut mid-character is not a shorter title, it is invalid UTF-8
// that the page renders as a replacement glyph). And if the window ends inside a
// ```ui block, the whole block is dropped: half a fence reopens as "这段 UI 不是
// 合法 JSON" about a document that was fine when it was written, while a missing
// block just means the page has no widget to draw. Returns the byte count to
// keep, which is <= budget and <= len.
size_t session_keep_len(const char* text, size_t len, size_t budget);

// Validate the stored record boundaries and discard oldest complete records to
// fit limit bytes. Includes the two-byte file header; returns zero on corruption.
size_t session_trim_transcript(char* entry, size_t len, size_t limit);

#ifdef __cplusplus
}  // extern "C"
#endif
