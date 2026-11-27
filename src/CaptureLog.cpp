#include "CaptureLog.h"

#include <string.h>

namespace {

// True only for the one host the demo hijacks; mail./sso./the apex stay normal
// traffic and must not be highlighted as if they were captured by the spoof.
bool isHijackedHost(const char* host) {
  if (host == nullptr) return false;
  static const char kWanted[] = "www.iflytek.com";
  const size_t wantLen = sizeof(kWanted) - 1;
  size_t len = strlen(host);
  if (len > 0 && host[len - 1] == '.') --len;
  return len == wantLen && strncasecmp(host, kWanted, wantLen) == 0;
}

void copyField(char* dst, size_t cap, const String& src) {
  if (cap == 0) return;
  size_t n = src.length();
  if (n > cap - 1) n = cap - 1;
  memcpy(dst, src.c_str(), n);
  dst[n] = '\0';
}

}  // namespace

void CaptureLog::begin() {
  if (mutex_ == nullptr) {
    mutex_ = xSemaphoreCreateMutex();
  }
  clear();
}

void CaptureLog::add(CaptureKind kind, const String& host, const String& peer, uint16_t port,
                     const String& info, uint16_t bytes, bool decrypted, bool relayed) {
  if (mutex_ == nullptr) return;
  if (xSemaphoreTake(mutex_, portMAX_DELAY) != pdTRUE) return;

  const uint32_t now = millis();
  const bool isIflytek = isHijackedHost(host.c_str());

  switch (kind) {
    case CAP_DNS: stats_.dns++; break;
    case CAP_TLS: stats_.tls++; break;
    case CAP_HTTP: stats_.http++; break;
    case CAP_DOT: stats_.dot++; break;
    default: break;
  }
  if (decrypted) stats_.portal++;
  if (relayed) stats_.relay++;
  stats_.bytes += bytes;

  // Collapse repeated lookups/requests from the same peer/host into one row so
  // the 9-line list stays readable during browser burst traffic.
  if (size_ > 0) {
    CaptureEvent& newest = items_[head_];
    if (newest.kind == kind && newest.port == port &&
        strncmp(newest.host, host.c_str(), sizeof(newest.host)) == 0 &&
        strncmp(newest.peer, peer.c_str(), sizeof(newest.peer)) == 0 &&
        static_cast<uint32_t>(now - newest.lastMs) < CAPTURE_DEDUPE_MS) {
      newest.hits++;
      newest.lastMs = now;
      newest.bytes = bytes;
      newest.decrypted = newest.decrypted || decrypted;
      newest.relayed = newest.relayed || relayed;
      copyField(newest.info, sizeof(newest.info), info);
      version_++;
      xSemaphoreGive(mutex_);
      return;
    }
  }

  head_ = (head_ + 1) % CAPTURE_LOG_CAPACITY;
  if (size_ < CAPTURE_LOG_CAPACITY) size_++;

  CaptureEvent& e = items_[head_];
  e = CaptureEvent{};
  e.kind = kind;
  e.firstMs = now;
  e.lastMs = now;
  e.port = port;
  e.bytes = bytes;
  e.iflytek = isIflytek;
  e.decrypted = decrypted;
  e.relayed = relayed;
  copyField(e.host, sizeof(e.host), host);
  copyField(e.peer, sizeof(e.peer), peer);
  copyField(e.info, sizeof(e.info), info);

  version_++;
  xSemaphoreGive(mutex_);
}

size_t CaptureLog::snapshot(CaptureEvent* out, size_t max) const {
  if (out == nullptr || max == 0 || mutex_ == nullptr) return 0;
  if (xSemaphoreTake(mutex_, portMAX_DELAY) != pdTRUE) return 0;

  size_t n = size_ < max ? size_ : max;
  for (size_t i = 0; i < n; ++i) {
    const size_t idx = (head_ + CAPTURE_LOG_CAPACITY - i) % CAPTURE_LOG_CAPACITY;
    out[i] = items_[idx];
  }
  xSemaphoreGive(mutex_);
  return n;
}

CaptureStats CaptureLog::stats() const {
  CaptureStats copy;
  if (mutex_ == nullptr) return copy;
  if (xSemaphoreTake(mutex_, portMAX_DELAY) != pdTRUE) return copy;
  copy = stats_;
  xSemaphoreGive(mutex_);
  return copy;
}

uint32_t CaptureLog::version() const {
  if (mutex_ == nullptr) return 0;
  if (xSemaphoreTake(mutex_, portMAX_DELAY) != pdTRUE) return 0;
  const uint32_t v = version_;
  xSemaphoreGive(mutex_);
  return v;
}

void CaptureLog::clear() {
  if (mutex_ == nullptr) {
    memset(items_, 0, sizeof(items_));
    head_ = 0;
    size_ = 0;
    stats_ = CaptureStats{};
    version_++;
    return;
  }
  if (xSemaphoreTake(mutex_, portMAX_DELAY) != pdTRUE) return;
  memset(items_, 0, sizeof(items_));
  head_ = 0;
  size_ = 0;
  stats_ = CaptureStats{};
  version_++;
  xSemaphoreGive(mutex_);
}
