// Application management: what each app owns and what went wrong with it.
//
// The board can already publish an app (5.3), freeze a version (5.4), sandbox the page
// (5.5) and give it quota'd storage (5.5). What it could not do is answer the two
// questions an owner actually asks: "how much is this app using" and "why did it
// break". This file is the arithmetic for both, and nothing else: it never touches
// flash, never formats JSON and never logs.
//
// Two decisions worth stating:
//
//   * Error records live in RAM only. An app that throws on every paint would fill
//     flash with its own noise, and a reboot that clears the noise is a feature: if a
//     fault survives a reboot, it will be reported again within a minute.
//   * Statistics are recomputed from the stores, never counted incrementally. A
//     counter that drifts is worse than a walk over 24 files, and the walk already
//     happens once per request.
#ifndef PROTOCOL_APPMGR_CORE_H
#define PROTOCOL_APPMGR_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// The projects the workspace allows, the files a project allows, and the bytes this
// layer is willing to call "full". The workspace numbers are the real caps; these
// exist so the arithmetic can refuse before the store does, with a message that says
// which limit was hit.
#define APMGR_MAX_APPS 4
#define APMGR_NAME_MAX 20
#define APMGR_PATH_MAX 64
#define APMGR_VERSION_MAX 12
#define APMGR_TEXT_MAX 160
#define APMGR_RING 8
#define APMGR_KIND_MAX 8
#define APMGR_WHY_MAX 96
#define APMGR_FILE_MAX 24
#define APMGR_BYTES_MAX (96 * 1024)

// Why an app is in the log. The list is short on purpose: a taxonomy nobody reads is
// the same as no taxonomy.
typedef enum {
    APMGR_RUNTIME = 0,  // the page said so itself
    APMGR_NETWORK = 1,  // fetch failed inside the sandbox
    APMGR_QUOTA = 2,    // refused: too many files, too many bytes
    APMGR_NOTFOUND = 3, // asked for something the app does not have
    APMGR_PUBLISH = 4,  // publish or snapshot failed
    APMGR_AUTH = 5,     // wrong token, wrong account
    APMGR_STORAGE = 6,  // the store itself failed
    APMGR_KIND_COUNT = 7
} apmgr_kind_t;

typedef enum {
    APMGR_OK = 0,
    APMGR_ERR_FULL = 1,
    APMGR_ERR_EXISTS = 2,
    APMGR_ERR_NOT_FOUND = 3,
    APMGR_ERR_INVALID = 4,
    APMGR_ERR_FILES = 5,
    APMGR_ERR_BYTES = 6
} apmgr_status_t;

typedef struct {
    uint32_t at;          // epoch seconds
    uint8_t kind;         // apmgr_kind_t
    uint16_t len;         // bytes of text actually stored
    char text[APMGR_TEXT_MAX + 1];
} apmgr_error_t;

typedef struct {
    bool used;
    char name[APMGR_NAME_MAX + 1];
    char published[APMGR_VERSION_MAX + 1];  // empty when this app is offline
    uint16_t files;
    uint32_t bytes;
    uint8_t versions;
    uint16_t data_keys;
    uint32_t data_bytes;
    uint32_t updated;      // last edit, from the workspace index
    uint32_t errors;       // total since boot, not just what the ring still holds
    uint32_t last_error;   // epoch of the newest record, 0 when there is none
    uint8_t head;          // ring write cursor
    uint8_t count;         // records in the ring
    apmgr_error_t ring[APMGR_RING];
} apmgr_app_t;

typedef struct {
    apmgr_app_t items[APMGR_MAX_APPS];
} apmgr_state_t;

// Limits are passed in rather than read from the constants so a caller can tighten
// them per request (the HTTP layer does) without a second code path.
typedef struct {
    uint16_t max_files;
    uint32_t max_bytes;
} apmgr_limits_t;

void apmgr_init(apmgr_state_t* s);
apmgr_limits_t apmgr_limits_default(void);

const char* apmgr_kind_name(apmgr_kind_t kind);
const char* apmgr_kind_text(apmgr_kind_t kind);
apmgr_kind_t apmgr_kind_from(const char* name, size_t len);

const char* apmgr_status_name(apmgr_status_t st);
const char* apmgr_status_text(apmgr_status_t st);

bool apmgr_name_ok(const char* name, size_t len);

apmgr_app_t* apmgr_find(apmgr_state_t* s, const char* name);
const apmgr_app_t* apmgr_find_const(const apmgr_state_t* s, const char* name);
apmgr_app_t* apmgr_upsert(apmgr_state_t* s, const char* name, apmgr_status_t* st);
bool apmgr_remove(apmgr_state_t* s, const char* name);

// Replace the statistics of one app. Kept separate from upsert because stats are
// recomputed on every request while the record itself lives as long as the app does.
void apmgr_set_stats(apmgr_app_t* app, uint16_t files, uint32_t bytes, uint8_t versions,
                     const char* published, uint16_t data_keys, uint32_t data_bytes,
                     uint32_t updated);

// Refuse before the store does, with the limit that was hit in the message.
apmgr_status_t apmgr_check(apmgr_limits_t lim, uint16_t files, uint32_t bytes,
                           uint16_t add_files, uint32_t add_bytes);

// Push one record. The ring is oldest-dropped: eight recent reasons explain a fault,
// eight hundred do not.
void apmgr_note_error(apmgr_app_t* app, apmgr_kind_t kind, const char* text, size_t len,
                      uint32_t now);

// Newest first, into the caller's array. Returns how many were written.
size_t apmgr_recent(const apmgr_app_t* app, apmgr_error_t* out, size_t cap);

#ifdef __cplusplus
}
#endif

#endif  // PROTOCOL_APPMGR_CORE_H
