#pragma once

#include "NativeText.h"

// The agent used to keep its conversation, its upstream requests and the whole
// page it just fetched in Arduino Strings - which live in the ~320 KB internal
// heap that mbedTLS also needs for its handshake buffers. This board carries
// 8 MB of PSRAM that sat mostly idle, so those buffers live there now: a long
// tool run can grow to hundreds of KB without starving TLS, and the limits
// that were tuned to "do not crash" can go up by an order of magnitude.
namespace Psram {

// Protect the network reserve while constructing a model request or reply.
// Other tasks keep their usual allocation policy.
class ExternalOnly {
 public:
  ExternalOnly();
  ~ExternalOnly();
  ExternalOnly(const ExternalOnly&) = delete;
  ExternalOnly& operator=(const ExternalOnly&) = delete;
 private:
  bool previous_;
};

// Octal PSRAM first, internal heap as the fallback: on a board without PSRAM
// the feature still works, it just keeps the old, smaller ceiling.
void* alloc(size_t bytes);
// Copies `oldBytes` into a fresh block of `newBytes` and frees the old one, so
// a buffer that started in the internal heap can still migrate to PSRAM.
// On allocation failure, returns nullptr and leaves the old block owned by the caller.
void* grow(void* block, size_t oldBytes, size_t newBytes);
void release(void* block);
size_t freeBytes();
bool present();

}  // namespace Psram

// A growable NUL-terminated byte buffer that prefers PSRAM. Cheap to append to,
// never shrinks on clear(), and hands its bytes out as `const char*` for the
// parsers that work on offsets.
class PsramString {
 public:
  PsramString() = default;
  ~PsramString() { Psram::release(data_); }

  PsramString(const PsramString&) = delete;
  PsramString& operator=(const PsramString&) = delete;

  bool reserve(size_t bytes);
  void clear();
  bool append(const char* text, size_t len);
  bool append(const char* text);
  bool append(const String& text) { return append(text.c_str(), text.length()); }
  bool append(char c);
  bool assign(const char* text, size_t len);
  bool assign(const String& text) { return assign(text.c_str(), text.length()); }

  // Drops everything after `len`; the buffer keeps its capacity.
  void truncate(size_t len);
  // Moves the end of the string to `len` (grow or shrink) within the current
  // capacity - used after an in-place edit moved bytes around.
  void setLength(size_t len);

  const char* c_str() const { return data_ != nullptr ? data_ : ""; }
  const char* data() const { return c_str(); }
  char* mutableData() { return data_; }
  size_t length() const { return length_; }
  size_t capacity() const { return capacity_; }
  bool empty() const { return length_ == 0; }
  // Sticky until clear(), including when a chained += ignored an error.
  bool failed() const { return failed_; }
  char operator[](size_t i) const { return i < length_ ? data_[i] : '\0'; }

  size_t indexOf(const char* needle, size_t from = 0) const;
  size_t indexOf(char needle, size_t from = 0) const;
  bool startsWith(const char* prefix) const;
  int toInt() const { return static_cast<int>(strtol(c_str(), nullptr, 10)); }
  String toString() const { return String(c_str()); }

  PsramString& operator+=(const PsramString& other) {
    append(other.c_str(), other.length());
    return *this;
  }
  PsramString& operator+=(const char* text) {
    append(text);
    return *this;
  }
  PsramString& operator+=(const String& text) {
    append(text);
    return *this;
  }
  PsramString& operator+=(char c) {
    append(c);
    return *this;
  }
  PsramString& operator+=(const __FlashStringHelper* text);
  PsramString& operator=(const String& text) {
    assign(text);
    return *this;
  }

 private:
  char* data_ = nullptr;
  size_t length_ = 0;
  size_t capacity_ = 0;
  bool failed_ = false;
};
