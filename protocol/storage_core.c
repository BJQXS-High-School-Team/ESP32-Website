// storage_core.c -- policy for the LittleFS key/value store. See the header.
//
// No Arduino headers, no filesystem headers, no clock. Everything that can
// fail here fails the same way on a PC, which is why tests/host can drive it
// through storage_transport_t and cover the cases that matter: a truncated
// record, a full partition, a name that tries to escape its directory.

#include "storage_core.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// storage_core.c is compiled as C by three toolchains (xtensa, riscv, and the
// host g++ used by tests/host, which is C++). NULL works in all three;
// nullptr only in the last one.

// Paths are built into a fixed buffer rather than allocated. The longest is
// "/log/" + STORAGE_STREAM_MAX + ".log" + ".tmp" = 5 + 32 + 4 + 4 + 1 = 46.
#define PATH_MAX_LEN 64

// On-disk record header: payload length and CRC32, both little-endian.
#define REC_HEADER 4
#define REC_TRAILER 4

struct storage_core {
  storage_transport_t io;
  bool mounted;
  // Scratch for reading a record back. One record at a time, so a single
  // buffer is enough, and 2 KiB on the heap beats 2 KiB of stack in an HTTP
  // handler.
  uint8_t* record;
};

static uint32_t crc32_of(const void* data, size_t len) {
  // Table-free CRC-32 (IEEE 802.3). Byte-at-a-time is fast enough: a 2 KiB
  // record is 2048 iterations, and the flash write behind it costs far more.
  const uint8_t* p = (const uint8_t*)data;
  uint32_t crc = 0xFFFFFFFFu;
  for (size_t i = 0; i < len; ++i) {
    crc ^= p[i];
    for (int bit = 0; bit < 8; ++bit) {
      crc = (crc & 1u) ? (crc >> 1) ^ 0xEDB88320u : (crc >> 1);
    }
  }
  return crc ^ 0xFFFFFFFFu;
}

static void put_u32(uint8_t* out, uint32_t value) {
  out[0] = (uint8_t)(value & 0xFF);
  out[1] = (uint8_t)((value >> 8) & 0xFF);
  out[2] = (uint8_t)((value >> 16) & 0xFF);
  out[3] = (uint8_t)((value >> 24) & 0xFF);
}

static uint32_t get_u32(const uint8_t* in) {
  return (uint32_t)in[0] | ((uint32_t)in[1] << 8) | ((uint32_t)in[2] << 16) |
         ((uint32_t)in[3] << 24);
}

const char* storage_status_name(storage_status_t status) {
  switch (status) {
    case STORAGE_OK: return "ok";
    case STORAGE_ERR_INVALID_NAME: return "invalid-name";
    case STORAGE_ERR_NOT_FOUND: return "not-found";
    case STORAGE_ERR_TOO_LARGE: return "too-large";
    case STORAGE_ERR_NO_SPACE: return "no-space";
    case STORAGE_ERR_IO: return "io";
    case STORAGE_ERR_NOT_MOUNTED: return "not-mounted";
    case STORAGE_ERR_READ_ONLY: return "read-only";
  }
  return "unknown";
}

bool storage_temp_name(const char* name, size_t len) {
  if (name == NULL || len < 4) return false;
  const char* tail = name + len - 4;
  return tail[0] == '.' && tail[1] == 't' && tail[2] == 'm' && tail[3] == 'p';
}

bool storage_name_valid(const char* name) {
  if (name == NULL) return false;
  const size_t len = strlen(name);
  if (len == 0 || len > STORAGE_NAME_MAX) return false;
  // Anything that could walk out of the namespace, or confuse a shell.
  if (name[0] == '.' || name[0] == '/') return false;
  for (size_t i = 0; i < len; ++i) {
    const char c = name[i];
    if (c == '/' || c == '\\') return false;
    if (c == '.' && name[i + 1] == '.') return false;
    // Control characters, and anything outside printable ASCII except '_'
    // and '-'. Names come from HTTP paths and JSON keys; keeping them to one
    // narrow alphabet means a filesystem name never needs escaping.
    if ((unsigned char)c < 0x20 || (unsigned char)c > 0x7E) return false;
    if (c == ' ' || c == '*') return false;
  }
  return true;
}

static bool stream_valid(const char* stream) {
  return storage_name_valid(stream);
}

storage_core_t* storage_core_new(const storage_transport_t* transport) {
  if (transport == NULL) return NULL;
  storage_core_t* core = (storage_core_t*)calloc(1, sizeof(storage_core_t));
  if (core == NULL) return NULL;
  core->io = *transport;
  core->mounted = false;
  core->record = (uint8_t*)malloc(STORAGE_RECORD_MAX + REC_HEADER + REC_TRAILER);
  if (core->record == NULL) {
    free(core);
    return NULL;
  }
  return core;
}

void storage_core_free(storage_core_t* core) {
  if (core == NULL) return;
  free(core->record);
  free(core);
}

void storage_core_set_mounted(storage_core_t* core, bool mounted) {
  if (core != NULL) core->mounted = mounted;
}

bool storage_core_mounted(const storage_core_t* core) {
  return core != NULL && core->mounted;
}

size_t storage_free_bytes(storage_core_t* core) {
  if (core == NULL || !core->mounted || core->io.free_bytes == NULL) return 0;
  return core->io.free_bytes(core->io.ctx);
}

static bool core_ready(storage_core_t* core) {
  return core != NULL && core->mounted && core->io.read != NULL;
}

// ------------------------------------------------------------------- config

static int path_for_setting(const char* name, char* out, size_t cap) {
  if (!storage_name_valid(name)) return -1;
  const int n = snprintf(out, cap, "/cfg/%s", name);
  return (n > 0 && (size_t)n < cap) ? 0 : -1;
}

storage_status_t storage_put(storage_core_t* core, const char* name,
                             const void* data, size_t len) {
  if (!core_ready(core)) return STORAGE_ERR_NOT_MOUNTED;
  if (data == NULL && len > 0) return STORAGE_ERR_IO;
  if (len > STORAGE_VALUE_MAX) return STORAGE_ERR_TOO_LARGE;
  char path[PATH_MAX_LEN];
  char tmp[PATH_MAX_LEN];
  if (path_for_setting(name, path, sizeof(path)) != 0) {
    return STORAGE_ERR_INVALID_NAME;
  }
  const int n = snprintf(tmp, sizeof(tmp), "%s.tmp", path);
  if (n <= 0 || (size_t)n >= sizeof(tmp)) return STORAGE_ERR_INVALID_NAME;
  if (core->io.free_bytes != NULL &&
      core->io.free_bytes(core->io.ctx) < len + 4096) {
    return STORAGE_ERR_NO_SPACE;
  }
  // Write the temp file in full, then swap it in. A power cut between the two
  // leaves the old value and a stray .tmp, which the next put overwrites.
  if (core->io.write_all(core->io.ctx, tmp, data, len) < 0) return STORAGE_ERR_IO;
  if (core->io.rename == NULL) return STORAGE_ERR_IO;
  if (core->io.rename(core->io.ctx, tmp, path) < 0) return STORAGE_ERR_IO;
  return STORAGE_OK;
}

storage_status_t storage_get(storage_core_t* core, const char* name, void* out,
                             size_t cap, size_t* out_len) {
  if (out_len != NULL) *out_len = 0;
  if (!core_ready(core)) return STORAGE_ERR_NOT_MOUNTED;
  if (out == NULL) return STORAGE_ERR_IO;
  char path[PATH_MAX_LEN];
  if (path_for_setting(name, path, sizeof(path)) != 0) {
    return STORAGE_ERR_INVALID_NAME;
  }
  char sz_path[PATH_MAX_LEN];
  // Only a transport that cannot size an open handle needs the separate
  // stat, and on LittleFS that stat is a second open/close.
  if (core->io.size_of == NULL && core->io.size != NULL) {
    // Ask for the size first: a 64 KiB value cannot be read into a 4 KiB
    // buffer, and discovering that after the read has already written past
    // the end is too late.
    const int n = snprintf(sz_path, sizeof(sz_path), "%s", path);
    if (n <= 0 || (size_t)n >= sizeof(sz_path)) return STORAGE_ERR_IO;
    size_t size = 0;
    if (core->io.size(core->io.ctx, sz_path, &size) != 0) {
      return STORAGE_ERR_NOT_FOUND;
    }
    if (size > cap) return STORAGE_ERR_TOO_LARGE;
  }
  const int handle = core->io.open_read(core->io.ctx, path);
  if (handle < 0) return STORAGE_ERR_NOT_FOUND;
  if (core->io.size_of != NULL) {
    size_t size = 0;
    if (core->io.size_of(core->io.ctx, handle, &size) != 0) {
      core->io.close(core->io.ctx, handle);
      return STORAGE_ERR_IO;
    }
    // Same refusal the stat path gives: a value bigger than the caller's
    // buffer is never half-copied into it.
    if (size > cap) {
      core->io.close(core->io.ctx, handle);
      return STORAGE_ERR_TOO_LARGE;
    }
  }
  size_t total = 0;
  uint8_t probe = 0;
  for (;;) {
    if (total < cap) {
      const int got = core->io.read(core->io.ctx, handle, (uint8_t*)out + total,
                                    cap - total);
      if (got < 0) {
        core->io.close(core->io.ctx, handle);
        return STORAGE_ERR_IO;
      }
      if (got == 0) break;  // clean end of file
      total += (size_t)got;
      continue;
    }
    // The buffer is exactly full. One more byte decides between "the value
    // happens to be cap bytes long" (a success) and "the value is longer"
    // (a refusal). Without this probe a caller that sizes its buffer exactly
    // would never be able to read anything.
    const int extra = core->io.read(core->io.ctx, handle, &probe, 1);
    if (extra < 0) {
      core->io.close(core->io.ctx, handle);
      return STORAGE_ERR_IO;
    }
    if (extra == 0) break;
    core->io.close(core->io.ctx, handle);
    return STORAGE_ERR_TOO_LARGE;
  }
  core->io.close(core->io.ctx, handle);
  if (out_len != NULL) *out_len = total;
  return STORAGE_OK;
}

storage_status_t storage_erase(storage_core_t* core, const char* name) {
  if (!core_ready(core)) return STORAGE_ERR_NOT_MOUNTED;
  char path[PATH_MAX_LEN];
  if (path_for_setting(name, path, sizeof(path)) != 0) {
    return STORAGE_ERR_INVALID_NAME;
  }
  if (core->io.remove == NULL) return STORAGE_ERR_IO;
  // A missing file is the desired end state, so a failed remove only matters
  // if something is actually there and cannot be deleted.
  if (core->io.remove(core->io.ctx, path) < 0) {
    size_t size = 0;
    if (core->io.size != NULL &&
        core->io.size(core->io.ctx, path, &size) != 0) {
      return STORAGE_OK;
    }
    return STORAGE_ERR_IO;
  }
  return STORAGE_OK;
}

storage_status_t storage_list(storage_core_t* core, char* out, size_t cap,
                              size_t* out_len) {
  if (out_len != NULL) *out_len = 0;
  if (!core_ready(core)) return STORAGE_ERR_NOT_MOUNTED;
  if (out == NULL || cap == 0) return STORAGE_ERR_IO;
  if (core->io.list_names == NULL) return STORAGE_ERR_IO;
  size_t written = 0;
  const int count = core->io.list_names(core->io.ctx, "/cfg", out, cap, &written);
  if (count < 0) return STORAGE_ERR_IO;
  if (out_len != NULL) *out_len = written;
  return STORAGE_OK;
}

// ---------------------------------------------------------------------- log

static int path_for_log(const char* stream, char* out, size_t cap) {
  if (!stream_valid(stream)) return -1;
  const int n = snprintf(out, cap, "/log/%s.log", stream);
  return (n > 0 && (size_t)n < cap) ? 0 : -1;
}

// Walks the stream from the beginning, stopping at the first record whose
// length does not fit or whose CRC disagrees. Returns that offset: everything
// before it is intact, everything at or after it is garbage left by a power
// cut and must be discarded. Called on every append, which sounds expensive
// and is not -- appends into a flash filesystem are already milliseconds, and
// a stream with a corrupt tail only gets walked to the corruption.
static size_t scan_end(storage_core_t* core, const char* path, size_t* records,
                       size_t* last_offset) {
  size_t records_seen = 0;
  size_t good_end = 0;
  size_t offset = 0;
  if (last_offset != NULL) *last_offset = 0;
  const int handle = core->io.open_read(core->io.ctx, path);
  if (handle < 0) {
    if (records != NULL) *records = 0;
    return 0;
  }
  for (;;) {
    uint8_t header[REC_HEADER];
    const int got = core->io.read(core->io.ctx, handle, header, REC_HEADER);
    if (got != REC_HEADER) break;
    const uint32_t len = get_u32(header);
    if (len > STORAGE_RECORD_MAX) break;
    const int body = core->io.read(core->io.ctx, handle, core->record, len);
    if (body != (int)len) break;
    uint8_t trailer[REC_TRAILER];
    const int tail = core->io.read(core->io.ctx, handle, trailer, REC_TRAILER);
    if (tail != REC_TRAILER) break;
    if (get_u32(trailer) != crc32_of(core->record, len)) break;
    if (last_offset != NULL) *last_offset = offset;
    offset += REC_HEADER + len + REC_TRAILER;
    good_end = offset;
    ++records_seen;
  }
  core->io.close(core->io.ctx, handle);
  if (records != NULL) *records = records_seen;
  return good_end;
}

// Drops the oldest records until what remains fits keep_bytes, writing the
// survivors to a temp file and renaming it in. A stream that cannot be
// compacted (all of its records still exceed keep_bytes) is left alone: the
// alternative is deleting the newest data to satisfy a byte count.
static storage_status_t compact_to(storage_core_t* core, const char* path,
                                   size_t keep_bytes) {
  char tmp[PATH_MAX_LEN];
  if (snprintf(tmp, sizeof(tmp), "%s.tmp", path) >= (int)sizeof(tmp)) {
    return STORAGE_ERR_INVALID_NAME;
  }
  // First pass: find where to start keeping. Walk from the front, tracking
  // offsets, then re-walk from that offset.
  size_t total = 0;
  if (core->io.size == NULL ||
      core->io.size(core->io.ctx, path, &total) != 0 || total <= keep_bytes) {
    return STORAGE_OK;
  }
  size_t keep_from = 0;
  {
    size_t offset = 0;
    const int handle = core->io.open_read(core->io.ctx, path);
    if (handle < 0) return STORAGE_ERR_IO;
    for (;;) {
      uint8_t header[REC_HEADER];
      if (core->io.read(core->io.ctx, handle, header, REC_HEADER) != REC_HEADER) break;
      const uint32_t len = get_u32(header);
      if (len > STORAGE_RECORD_MAX) break;
      if (core->io.read(core->io.ctx, handle, core->record, len) != (int)len) break;
      uint8_t trailer[REC_TRAILER];
      if (core->io.read(core->io.ctx, handle, trailer, REC_TRAILER) != REC_TRAILER) break;
      if (get_u32(trailer) != crc32_of(core->record, len)) break;
      const size_t next = offset + REC_HEADER + len + REC_TRAILER;
      // Keep at least one record past the point where the remainder already
      // fits, so a stream trimmed to exactly the limit does not immediately
      // need trimming again.
      if (total - next <= keep_bytes) break;
      offset = next;
      keep_from = next;
    }
    core->io.close(core->io.ctx, handle);
  }
  if (keep_from == 0) return STORAGE_OK;  // nothing to drop

  // Second pass: copy the survivors.
  if (core->io.write_all(core->io.ctx, tmp, NULL, 0) < 0) return STORAGE_ERR_IO;
  size_t copied = 0;
  {
    const int in = core->io.open_read(core->io.ctx, path);
    if (in < 0) return STORAGE_ERR_IO;
    // Seek by consuming: the transport has no seek, and the distances here are
    // hundreds of kilobytes, not tens of megabytes.
    size_t skipped = 0;
    while (skipped < keep_from) {
      const size_t want = (keep_from - skipped) < REC_HEADER ? (keep_from - skipped)
                                                             : REC_HEADER;
      uint8_t junk[REC_HEADER];
      if (core->io.read(core->io.ctx, in, junk, want) != (int)want) {
        core->io.close(core->io.ctx, in);
        return STORAGE_ERR_IO;
      }
      skipped += want;
    }
    for (;;) {
      uint8_t header[REC_HEADER];
      if (core->io.read(core->io.ctx, in, header, REC_HEADER) != REC_HEADER) break;
      const uint32_t len = get_u32(header);
      if (len > STORAGE_RECORD_MAX) break;
      if (core->io.read(core->io.ctx, in, core->record, len) != (int)len) break;
      uint8_t trailer[REC_TRAILER];
      if (core->io.read(core->io.ctx, in, trailer, REC_TRAILER) != REC_TRAILER) break;
      if (get_u32(trailer) != crc32_of(core->record, len)) break;
      // Caller-provided record buffer would be simpler, but append takes three
      // calls because the header and trailer are not contiguous with the body
      // in memory -- the payload came from the caller, not from a buffer we
      // control.
      if (core->io.append(core->io.ctx, tmp, header, REC_HEADER) < 0 ||
          core->io.append(core->io.ctx, tmp, core->record, len) < 0 ||
          core->io.append(core->io.ctx, tmp, trailer, REC_TRAILER) < 0) {
        core->io.close(core->io.ctx, in);
        return STORAGE_ERR_IO;
      }
      copied += REC_HEADER + len + REC_TRAILER;
    }
    core->io.close(core->io.ctx, in);
  }
  if (copied == 0) {
    // Everything was dropped; an empty temp file is the right result.
    if (core->io.rename(core->io.ctx, tmp, path) < 0) return STORAGE_ERR_IO;
    return STORAGE_OK;
  }
  if (core->io.rename(core->io.ctx, tmp, path) < 0) return STORAGE_ERR_IO;
  return STORAGE_OK;
}

storage_status_t storage_log_append(storage_core_t* core, const char* stream,
                                    const void* data, size_t len) {
  if (!core_ready(core)) return STORAGE_ERR_NOT_MOUNTED;
  if (data == NULL || len == 0) return STORAGE_ERR_IO;
  if (len > STORAGE_RECORD_MAX) return STORAGE_ERR_TOO_LARGE;
  char path[PATH_MAX_LEN];
  if (path_for_log(stream, path, sizeof(path)) != 0) {
    return STORAGE_ERR_INVALID_NAME;
  }
  size_t records = 0;
  size_t good_end = scan_end(core, path, &records, NULL);
  size_t on_disk = 0;
  const bool have_size =
      core->io.size != NULL && core->io.size(core->io.ctx, path, &on_disk) == 0;
  // A file longer than the intact prefix holds a truncated record at the end.
  // Rewriting just the prefix is the cheapest correct repair and it is what
  // makes the log self-healing after a brown-out.
  if (have_size && on_disk > good_end) {
    storage_compact(core, stream);
  } else if (have_size && on_disk + REC_HEADER + len + REC_TRAILER >
                              STORAGE_LOG_MAX_BYTES) {
    compact_to(core, path, STORAGE_LOG_KEEP_BYTES);
  }
  if (core->io.free_bytes != NULL &&
      core->io.free_bytes(core->io.ctx) < len + 4096) {
    return STORAGE_ERR_NO_SPACE;
  }
  uint8_t header[REC_HEADER];
  put_u32(header, (uint32_t)len);
  const uint32_t crc = crc32_of(data, len);
  uint8_t trailer[REC_TRAILER];
  put_u32(trailer, crc);
  if (core->io.append(core->io.ctx, path, header, REC_HEADER) < 0) {
    return STORAGE_ERR_IO;
  }
  if (core->io.append(core->io.ctx, path, data, len) < 0) return STORAGE_ERR_IO;
  if (core->io.append(core->io.ctx, path, trailer, REC_TRAILER) < 0) {
    return STORAGE_ERR_IO;
  }
  return STORAGE_OK;
}

storage_status_t storage_log_read(storage_core_t* core, const char* stream,
                                  size_t from, void* out, size_t max_bytes,
                                  size_t* out_len, size_t* next_from) {
  if (out_len != NULL) *out_len = 0;
  if (next_from != NULL) *next_from = from;
  if (!core_ready(core)) return STORAGE_ERR_NOT_MOUNTED;
  if (out == NULL) return STORAGE_ERR_IO;
  char path[PATH_MAX_LEN];
  if (path_for_log(stream, path, sizeof(path)) != 0) {
    return STORAGE_ERR_INVALID_NAME;
  }
  const int handle = core->io.open_read(core->io.ctx, path);
  if (handle < 0) return STORAGE_ERR_NOT_FOUND;
  size_t offset = 0;
  size_t written = 0;
  while (offset < from) {
    uint8_t junk[REC_HEADER];
    const size_t want = (from - offset) < REC_HEADER ? (from - offset) : REC_HEADER;
    if (core->io.read(core->io.ctx, handle, junk, want) != (int)want) {
      core->io.close(core->io.ctx, handle);
      return STORAGE_OK;  // asked past the end: empty result, not an error
    }
    offset += want;
  }
  for (;;) {
    // Room for the record plus its 4-byte length prefix, since callers
    // stream the frames straight out and want whole records only.
    if (written + REC_HEADER >= max_bytes) break;
    uint8_t header[REC_HEADER];
    if (core->io.read(core->io.ctx, handle, header, REC_HEADER) != REC_HEADER) break;
    const uint32_t len = get_u32(header);
    if (len > STORAGE_RECORD_MAX) break;
    if (written + REC_HEADER + len > max_bytes) {
      // Put the header back by not consuming it: the next call starts here.
      core->io.close(core->io.ctx, handle);
      if (next_from != NULL) *next_from = offset;
      if (out_len != NULL) *out_len = written;
      return STORAGE_OK;
    }
    if (core->io.read(core->io.ctx, handle, core->record, len) != (int)len) break;
    uint8_t trailer[REC_TRAILER];
    if (core->io.read(core->io.ctx, handle, trailer, REC_TRAILER) != REC_TRAILER) break;
    if (get_u32(trailer) != crc32_of(core->record, len)) break;
    put_u32((uint8_t*)out + written, len);
    memcpy((uint8_t*)out + written + REC_HEADER, core->record, len);
    written += REC_HEADER + len;
    offset += REC_HEADER + len + REC_TRAILER;
  }
  core->io.close(core->io.ctx, handle);
  if (out_len != NULL) *out_len = written;
  if (next_from != NULL) *next_from = offset;
  return STORAGE_OK;
}

storage_status_t storage_log_truncate(storage_core_t* core, const char* stream) {
  if (!core_ready(core)) return STORAGE_ERR_NOT_MOUNTED;
  char path[PATH_MAX_LEN];
  if (path_for_log(stream, path, sizeof(path)) != 0) {
    return STORAGE_ERR_INVALID_NAME;
  }
  if (core->io.write_all == NULL) return STORAGE_ERR_IO;
  // Truncate by writing zero bytes; a caller reading an empty stream stops at
  // the first short header read, which the scan already handles.
  if (core->io.write_all(core->io.ctx, path, NULL, 0) < 0) return STORAGE_ERR_IO;
  return STORAGE_OK;
}

storage_status_t storage_log_stats(storage_core_t* core, const char* stream,
                                   size_t* records, size_t* bytes) {
  if (records != NULL) *records = 0;
  if (bytes != NULL) *bytes = 0;
  if (!core_ready(core)) return STORAGE_ERR_NOT_MOUNTED;
  char path[PATH_MAX_LEN];
  if (path_for_log(stream, path, sizeof(path)) != 0) {
    return STORAGE_ERR_INVALID_NAME;
  }
  size_t count = 0;
  const size_t good = scan_end(core, path, &count, NULL);
  if (records != NULL) *records = count;
  if (bytes != NULL) *bytes = good;
  return STORAGE_OK;
}

storage_status_t storage_compact(storage_core_t* core, const char* stream) {
  if (!core_ready(core)) return STORAGE_ERR_NOT_MOUNTED;
  char path[PATH_MAX_LEN];
  if (path_for_log(stream, path, sizeof(path)) != 0) {
    return STORAGE_ERR_INVALID_NAME;
  }
  size_t count = 0;
  const size_t good = scan_end(core, path, &count, NULL);
  size_t on_disk = 0;
  if (core->io.size == NULL) return STORAGE_ERR_IO;
  if (core->io.size(core->io.ctx, path, &on_disk) != 0) return STORAGE_ERR_NOT_FOUND;
  if (on_disk <= good) return STORAGE_OK;  // nothing to repair
  // Rewrite only the intact prefix, dropping the corrupt tail.
  char tmp[PATH_MAX_LEN];
  if (snprintf(tmp, sizeof(tmp), "%s.tmp", path) >= (int)sizeof(tmp)) {
    return STORAGE_ERR_INVALID_NAME;
  }
  if (core->io.write_all(core->io.ctx, tmp, NULL, 0) < 0) return STORAGE_ERR_IO;
  const int in = core->io.open_read(core->io.ctx, path);
  if (in < 0) return STORAGE_ERR_IO;
  size_t offset = 0;
  while (offset < good) {
    uint8_t header[REC_HEADER];
    if (core->io.read(core->io.ctx, in, header, REC_HEADER) != REC_HEADER) break;
    const uint32_t len = get_u32(header);
    if (len > STORAGE_RECORD_MAX) break;
    if (core->io.read(core->io.ctx, in, core->record, len) != (int)len) break;
    uint8_t trailer[REC_TRAILER];
    if (core->io.read(core->io.ctx, in, trailer, REC_TRAILER) != REC_TRAILER) break;
    if (core->io.append(core->io.ctx, tmp, header, REC_HEADER) < 0 ||
        core->io.append(core->io.ctx, tmp, core->record, len) < 0 ||
        core->io.append(core->io.ctx, tmp, trailer, REC_TRAILER) < 0) {
      core->io.close(core->io.ctx, in);
      return STORAGE_ERR_IO;
    }
    offset += REC_HEADER + len + REC_TRAILER;
  }
  core->io.close(core->io.ctx, in);
  if (core->io.rename(core->io.ctx, tmp, path) < 0) return STORAGE_ERR_IO;
  return STORAGE_OK;
}
