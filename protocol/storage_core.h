// StorageService -- the LittleFS-backed key/value store GOAL.md 13.2 asks for.
//
// Two halves, split the same way C5Link is split:
//
//   storage_core.c   the policy: name validation, namespace rules, atomic
//                    write ordering, the append-only log format, quota
//                    accounting, and recovery from a half-written record.
//                    No Arduino, no filesystem, no clock -- driven by a
//                    vtable, so tests/host can run it against a memory FS.
//
//   StorageService   the transport: mounts LittleFS on the "littlefs"
//                    partition and implements that vtable with File calls.
//
// The split exists because the interesting failures are all policy failures.
// A write that lands while the device loses power leaves a truncated record;
// a name with ".." in it escapes the namespace; a log that only appends and
// never compacts fills a 7 MiB partition and then cannot even record that it
// is full. None of that needs an ESP32 to reproduce.
//
// Layout on the filesystem:
//
//   /cfg/<name>        settings, replaced atomically (write tmp, rename)
//   /log/<stream>.log  append-only records with a 4-byte length prefix and a
//                      trailing CRC, compacted in place when they outgrow
//                      their budget
//
// Records are appended with a length header that is only ever trusted after
// the CRC of the body matches. That is what makes recovery after a power cut
// a matter of truncating at the last good record instead of validating JSON
// and hoping.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Names are what the web layer passes in, so validate before touching flash.
#define STORAGE_NAME_MAX 48
// A value large enough for a conversation page or a settings blob, small
// enough that one write cannot monopolise a flash block. The limit is
// enforced on write, not on read: a file written by an older build with a
// larger cap must still be readable.
#define STORAGE_VALUE_MAX (64 * 1024)
// One appended log record. Larger than a chat message needs, smaller than the
// 4 KiB sector LittleFS actually allocates, so a record never straddles two.
#define STORAGE_RECORD_MAX 2048
// A stream is compacted once it passes this, down to STORAGE_LOG_KEEP_BYTES.
// Compaction drops the OLDEST records: an append-only log with no deletions
// cannot be shrunk by rewriting what is already there, so the only useful
// bound is "keep the recent half". That is also what the caller wants --
// GOAL.md 13.2 says recent conversations, not every conversation ever.
#define STORAGE_LOG_MAX_BYTES (512 * 1024)
#define STORAGE_LOG_KEEP_BYTES (256 * 1024)
#define STORAGE_STREAM_MAX 32

typedef enum {
  STORAGE_OK = 0,
  STORAGE_ERR_INVALID_NAME,
  STORAGE_ERR_NOT_FOUND,
  STORAGE_ERR_TOO_LARGE,
  STORAGE_ERR_NO_SPACE,
  STORAGE_ERR_IO,
  STORAGE_ERR_NOT_MOUNTED,
  STORAGE_ERR_READ_ONLY,
} storage_status_t;

const char* storage_status_name(storage_status_t status);

// ---------------------------------------------------------------- transport
//
// Every call returns the number of bytes transferred or a negative value on
// failure. Implementations do not need to be reentrant: storage_core never
// calls two of these at once. The Arduino adapter wraps the whole service in
// a recursive mutex anyway, because HTTP handlers on two cores will call
// storage_put() concurrently.
typedef struct {
  // Opens path for read. Returns 0 on success, negative on failure.
  int (*open_read)(void* ctx, const char* path);
  int (*read)(void* ctx, int handle, void* buf, size_t len);
  void (*close)(void* ctx, int handle);
  // Writes path from scratch, truncating anything already there. Used for the
  // temp file of an atomic replace; a partial write leaves only that temp.
  int (*write_all)(void* ctx, const char* path, const void* data, size_t len);
  // Appends to path, creating it. Returns bytes written or negative.
  int (*append)(void* ctx, const char* path, const void* data, size_t len);
  int (*remove)(void* ctx, const char* path);
  // Replaces dst with src. Must be atomic as far as a crash is concerned:
  // LittleFS rename is, which is why the temp file is used at all.
  int (*rename)(void* ctx, const char* src, const char* dst);
  // Bytes available for new writes, and the size of an existing file.
  size_t (*free_bytes)(void* ctx);
  int (*size)(void* ctx, const char* path, size_t* out);
  // Size of a handle that is already open. Optional: when it is set,
  // storage_get() opens the file once instead of stat-then-open. On
  // LittleFS each of those is a flash metadata read costing tens of
  // milliseconds, and the board was paying three per object (exists,
  // stat, open) -- which is how a 47-object sync status turned into
  // fifteen seconds. When it is NULL the older two-call path is used,
  // so a transport that cannot size an open handle still works.
  int (*size_of)(void* ctx, int handle, size_t* out);
  // Names of the files inside a directory, one per line, NUL terminated.
  // Returns the count, or negative on failure. Needed because the transport
  // is otherwise path-addressed and nothing would know a setting exists.
  int (*list_names)(void* ctx, const char* dir, char* out, size_t cap,
                    size_t* out_len);
  void* ctx;
} storage_transport_t;

// ------------------------------------------------------------------- config
//
// Settings live one file per name. put() is the atomic path: it writes
// "<path>.tmp", syncs, then renames over the real file, so a reader either
// sees the old value or the new one and never a half-written buffer.

struct storage_core;
typedef struct storage_core storage_core_t;

storage_core_t* storage_core_new(const storage_transport_t* transport);
void storage_core_free(storage_core_t* core);

// True when the transport has a filesystem behind it. Every other call fails
// with STORAGE_ERR_NOT_MOUNTED while this is false, so callers can check once
// at boot and otherwise ignore the storage being absent.
void storage_core_set_mounted(storage_core_t* core, bool mounted);
bool storage_core_mounted(const storage_core_t* core);

// Rejects "..", leading '/', '\\', control characters, and anything over
// STORAGE_NAME_MAX. Exposed because the web layer wants to answer with a 400
// rather than a 500.
bool storage_name_valid(const char* name);

// True for the temporary name a write leaves behind when it loses power between
// writing the bytes and renaming them into place: "<name>.tmp". Nothing else in this
// codebase ends a name in ".tmp", so at mount a sweep of these names can only be
// cleaning up an interrupted write -- and if it does not, that stray half-file gets
// listed, backed up and synced as though it were data.
bool storage_temp_name(const char* name, size_t len);

storage_status_t storage_put(storage_core_t* core, const char* name,
                             const void* data, size_t len);
// Reads into out, which must have room for at least STORAGE_VALUE_MAX bytes.
// *out_len receives the real size. A file larger than cap is an error rather
// than a truncation: silently shortening a settings blob would be worse than
// refusing to load it.
storage_status_t storage_get(storage_core_t* core, const char* name,
                             void* out, size_t cap, size_t* out_len);
storage_status_t storage_erase(storage_core_t* core, const char* name);
// Writes the names of every stored setting to out, one per line, NUL
// terminated. Truncates the list rather than the last name if it does not fit,
// because a half-written name is worse than a short list.
storage_status_t storage_list(storage_core_t* core, char* out, size_t cap,
                              size_t* out_len);

// ---------------------------------------------------------------------- log
//
// Append-only streams. This is what chat history, agent checkpoints and
// system logs use: appending is much cheaper than rewriting, and replay after
// a crash stops at the last record whose CRC matches.
//
// On-disk record: uint32 little-endian length, then length bytes of payload,
// then uint32 little-endian CRC32 of the payload. A record whose length or
// CRC does not fit what is on disk is treated as the end of the stream and
// truncated on the next append.

storage_status_t storage_log_append(storage_core_t* core, const char* stream,
                                    const void* data, size_t len);
// Replays up to max_bytes of the stream into out from byte offset `from`,
// copying whole records only. *out_len gets the bytes written and *next_from
// the offset to pass next time. A caller that runs out of room gets the
// records that fit; the offset is what makes the replay resumable.
storage_status_t storage_log_read(storage_core_t* core, const char* stream,
                                  size_t from, void* out, size_t max_bytes,
                                  size_t* out_len, size_t* next_from);
// Drops the stream entirely. Used by "clear history".
storage_status_t storage_log_truncate(storage_core_t* core, const char* stream);
// Records currently in the stream, and the stream's size on disk.
storage_status_t storage_log_stats(storage_core_t* core, const char* stream,
                                   size_t* records, size_t* bytes);

// Rewrites the stream containing only the records still readable. Called
// automatically when an append would push the file past its budget; exposed
// because the settings page offers a manual "compact now".
storage_status_t storage_compact(storage_core_t* core, const char* stream);

// Free bytes reported by the transport, and the bytes storage_core believes
// are live. The difference is what the system monitor prints.
size_t storage_free_bytes(storage_core_t* core);

#ifdef __cplusplus
}
#endif
