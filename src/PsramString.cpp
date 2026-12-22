#include "PsramString.h"

#include <esp_heap_caps.h>

namespace Psram {
namespace {

constexpr size_t kMinBytes = 256;
thread_local bool externalOnly = false;

}  // namespace

ExternalOnly::ExternalOnly() : previous_(externalOnly) { externalOnly = true; }
ExternalOnly::~ExternalOnly() { externalOnly = previous_; }

void* alloc(size_t bytes) {
  if (bytes < kMinBytes) bytes = kMinBytes;
  void* block = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (block == nullptr && !externalOnly) block = heap_caps_malloc(bytes, MALLOC_CAP_8BIT);
  return block;
}

void* grow(void* block, size_t oldBytes, size_t newBytes) {
  if (newBytes <= oldBytes) return block;
  void* fresh = alloc(newBytes);
  if (fresh == nullptr) return nullptr;  // The caller still owns the old block.
  if (block != nullptr && oldBytes > 0) memcpy(fresh, block, oldBytes);
  release(block);
  return fresh;
}

void release(void* block) {
  if (block != nullptr) free(block);
}

size_t freeBytes() { return heap_caps_get_free_size(MALLOC_CAP_SPIRAM); }

bool present() { return heap_caps_get_total_size(MALLOC_CAP_SPIRAM) > 0; }

}  // namespace Psram

bool PsramString::reserve(size_t bytes) {
  if (bytes == SIZE_MAX) { failed_ = true; return false; }
  if (bytes + 1 <= capacity_) return true;
  // Grow geometrically, not to the exact size asked for. A JSON field is read
  // one character at a time, so exact growth turns a 192 KB page into 192,000
  // reallocations and ~19 GB of memcpy - which is not slow, it is a hang, and it
  // fragments the PSRAM it is copying into on the way.
  size_t want = bytes + 1;
  if (capacity_ > 0 && want < capacity_ * 2) want = capacity_ * 2;
  char* fresh = static_cast<char*>(Psram::grow(data_, capacity_, want));
  if (fresh == nullptr) { failed_ = true; return false; }
  data_ = fresh;
  capacity_ = want;
  if (length_ == 0) data_[0] = '\0';
  return true;
}

void PsramString::clear() {
  failed_ = false;
  length_ = 0;
  if (data_ != nullptr) data_[0] = '\0';
}

bool PsramString::append(const char* text, size_t len) {
  if (len == 0) return true;
  if (len > SIZE_MAX - length_) { failed_ = true; return false; }
  if (!reserve(length_ + len)) return false;
  memcpy(data_ + length_, text, len);
  length_ += len;
  data_[length_] = '\0';
  return true;
}

bool PsramString::append(const char* text) {
  return text == nullptr ? true : append(text, strlen(text));
}

bool PsramString::append(char c) { return append(&c, 1); }

bool PsramString::assign(const char* text, size_t len) {
  clear();
  return append(text, len);
}

void PsramString::truncate(size_t len) {
  if (len >= length_) return;
  setLength(len);
}

void PsramString::setLength(size_t len) {
  if (len + 1 > capacity_) return;
  length_ = len;
  if (data_ != nullptr) data_[len] = '\0';
}

size_t PsramString::indexOf(const char* needle, size_t from) const {
  if (needle == nullptr || data_ == nullptr || from >= length_) return length_;
  const size_t needleLen = strlen(needle);
  if (needleLen == 0 || needleLen > length_ - from) return length_;
  const char* hit = static_cast<const char*>(memmem(data_ + from, length_ - from, needle, needleLen));
  return hit == nullptr ? length_ : static_cast<size_t>(hit - data_);
}

size_t PsramString::indexOf(char needle, size_t from) const {
  if (data_ == nullptr || from >= length_) return length_;
  const char* hit = static_cast<const char*>(memchr(data_ + from, needle, length_ - from));
  return hit == nullptr ? length_ : static_cast<size_t>(hit - data_);
}

bool PsramString::startsWith(const char* prefix) const {
  if (prefix == nullptr) return false;
  const size_t len = strlen(prefix);
  return len <= length_ && memcmp(c_str(), prefix, len) == 0;
}

PsramString& PsramString::operator+=(const __FlashStringHelper* text) {
  if (text != nullptr) {
    const char* raw = reinterpret_cast<const char*>(text);
    append(raw);
  }
  return *this;
}
