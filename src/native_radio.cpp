#include "NetCompat.h"
#include "esp_heap_caps.h"
#include "esp_crt_bundle.h"
#include "esp_tls.h"
#include "esp_log.h"
#include "RoutePolicy.h"
#include "lwip/sockets.h"
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <new>

struct NativeSocket {
  int fd = -1;
  bool eof = false;
  ~NativeSocket() { if (fd >= 0) close(fd); }
};
WiFiClass WiFi;
EspClass ESP;
SerialClass Serial;

uint32_t EspClass::getFreeHeap() const { return heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT); }
uint32_t EspClass::getMaxAllocHeap() const { return heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT); }
void SerialClass::printf(const char* fmt, ...) {
  char b[384]; va_list ap; va_start(ap, fmt);
  vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
  esp_log_write(ESP_LOG_INFO, "portal", "%s", b);
}
IPAddress WiFiClass::localIP() const {
  const auto s = uplinkSnapshot(); uint32_t a = s.ip; return IPAddress(a);
}

WiFiClient::WiFiClient(int fd, IPAddress peer) : peer_(peer) {
  if (fd >= 0) { sock_ = std::make_shared<NativeSocket>(); sock_->fd = fd; }
}
static bool waitFd(int fd, bool out, uint32_t ms) {
  fd_set f; FD_ZERO(&f); FD_SET(fd, &f); timeval tv{int(ms/1000), int((ms%1000)*1000)};
  return select(fd + 1, out ? nullptr : &f, out ? &f : nullptr, nullptr, &tv) > 0;
}
bool WiFiClient::connectPinned(const char* host, uint16_t port, uint32_t ms, RouteEgress egress) {
  stop(); if (!host || !*host) return false;
  addrinfo hints{}, *res = nullptr; hints.ai_family = AF_INET; hints.ai_socktype = SOCK_STREAM;
  if (getaddrinfo(host, nullptr, &hints, &res) != 0 || !res) return false;
  int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP); if (fd < 0) { freeaddrinfo(res); return false; }
  sockaddr_in a{}; memcpy(&a, res->ai_addr, sizeof a); a.sin_port = htons(port); freeaddrinfo(res);
  if (!RoutePolicy::bindSocket(fd, egress, nullptr, 0)) {
    close(fd); return false;
  }
  int fl = fcntl(fd, F_GETFL, 0); fcntl(fd, F_SETFL, fl | O_NONBLOCK);
  int rc = ::connect(fd, (sockaddr*)&a, sizeof a);
  if (rc < 0 && errno == EINPROGRESS && waitFd(fd, true, ms)) { int e = 0; socklen_t n = sizeof e; getsockopt(fd, SOL_SOCKET, SO_ERROR, &e, &n); rc = e ? -1 : 0; }
  if (rc < 0) { close(fd); return false; }
  sock_ = std::make_shared<NativeSocket>(); sock_->fd = fd;
  peer_ = IPAddress(a.sin_addr.s_addr); return true;
}
bool WiFiClient::connect(const char* host, uint16_t port, uint32_t ms) {
  return connectPinned(host, port, ms, RoutePolicy::egressFor(host, port, nullptr));
}
void WiFiClient::setNoDelay(bool on) { if (sock_ && sock_->fd >= 0) { int v = on; setsockopt(sock_->fd, IPPROTO_TCP, TCP_NODELAY, &v, sizeof v); } }
void WiFiClient::stop() {
  // A socket can have several owners: the sniffer hands one copy to the relay
  // worker while its own local Client goes out of scope. Dropping one owner
  // must not close the descriptor under the other; NativeSocket closes it
  // when the last owner releases it.
  sock_.reset();
}
bool WiFiClient::connected() {
  if (!sock_ || sock_->fd < 0 || sock_->eof) return false;
  // A peer FIN makes select readable but does not change the local socket's
  // state. Peek without consuming so callers see a closed peer instead of
  // spinning until their timeout. MSG_DONTWAIT keeps this cheap and pollable.
  uint8_t probe = 0;
  int v = recv(sock_->fd, &probe, 1, MSG_PEEK | MSG_DONTWAIT);
  if (v == 0) {
    sock_->eof = true;
    return false;
  }
  if (v < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
    sock_->eof = true;
    return false;
  }
  return true;
}
bool WiFiClient::alive() const { return sock_ && sock_->fd >= 0 && !sock_->eof; }
int WiFiClient::available() {
  if (!connected()) return 0;
  int pending = 0;
  // Return the real queued byte count. The proxy and relay size their reads
  // from this value; reporting only 1 turned every transfer into byte-at-a-
  // time polling.
  if (ioctl(sock_->fd, FIONREAD, &pending) == 0 && pending > 0) return pending;
  return waitFd(sock_->fd, false, 0) ? 1 : 0;
}
int WiFiClient::read(uint8_t* b, size_t n) {
  if (!connected()) return -1;
  int v = recv(sock_->fd, b, n, MSG_DONTWAIT);
  if (v == 0) { sock_->eof = true; return -1; }
  return v < 0 && (errno == EAGAIN || errno == EWOULDBLOCK) ? 0 : v;
}
size_t WiFiClient::write(const uint8_t* b, size_t n) {
  size_t off = 0; if (!connected()) return 0;
  while (connected() && off < n) { int v = send(sock_->fd, b + off, n - off, 0); if (v > 0) off += v; else if (v < 0 && (errno == EAGAIN || errno == EWOULDBLOCK) && waitFd(sock_->fd, true, 5000)) continue; else { if (v < 0) sock_->eof = true; break; } }
  return off;
}

bool WiFiClientSecure::connectPinned(const char* host, uint16_t port, uint32_t ms, RouteEgress egress) {
  stop(); void* t = esp_tls_init(); if (!t) return false;
  esp_tls_cfg_t cfg{}; cfg.timeout_ms = ms;
  // esp_tls applies cfg.if_name with SO_BINDTODEVICE before connecting. The
  // name must include lwIP's numeric netif suffix (for example "c53"), not
  // just the two-character netif prefix. Otherwise setsockopt() returns
  // ENODEV and a caller could mistakenly fall back to the default route.
  struct ifreq ifr{};
  if (!RoutePolicy::deviceName(egress, ifr.ifr_name, sizeof ifr.ifr_name)) {
    esp_tls_conn_destroy((esp_tls_t*)t); return false;
  }
  cfg.if_name = &ifr;
  // Always pass the requested hostname so SNI is sent. In the legacy proxy's
  // insecure mode there is no trust anchor and the build's SKIP_SERVER_CERT_VERIFY
  // selects VERIFY_NONE; clearing skip_common_name would also drop SNI and break
  // virtual-hosted HTTPS origins behind CDNs.
  if (!insecure_) cfg.crt_bundle_attach = esp_crt_bundle_attach;
  if (esp_tls_conn_new_sync(host, strlen(host), port, &cfg, (esp_tls_t*)t) != 1) { esp_tls_conn_destroy((esp_tls_t*)t); return false; }
  int fd = -1; if (esp_tls_get_conn_sockfd((esp_tls_t*)t, &fd) != ESP_OK) { esp_tls_conn_destroy((esp_tls_t*)t); return false; }
  tls_ = t; fd_ = fd; connected_ = true; return true;
}
bool WiFiClientSecure::connect(const char* host, uint16_t port, uint32_t ms) {
  return connectPinned(host, port, ms, RoutePolicy::egressFor(host, port, nullptr));
}
  int WiFiClientSecure::available() {
    if (!connected_) return 0;
    int buffered = esp_tls_get_bytes_avail((esp_tls_t*)tls_);
    if (buffered > 0) return buffered;
    // The TLS layer may still need to consume a record from the socket. Give
    // callers a useful read size; esp_tls_conn_read returns the bytes actually
    // decrypted (or WANT_READ, which our read() maps to 0).
    return waitFd(fd_, false, 0) ? 16384 : 0;
  }
int WiFiClientSecure::read(uint8_t* b, size_t n) { if (!connected_) return -1; int v = esp_tls_conn_read((esp_tls_t*)tls_, b, n); if (v == ESP_TLS_ERR_SSL_WANT_READ || v == ESP_TLS_ERR_SSL_WANT_WRITE) return 0; if (v <= 0) { connected_ = false; return -1; } return v; }
size_t WiFiClientSecure::write(const uint8_t* b, size_t n) { size_t off = 0; while (connected_ && off < n) { int v = esp_tls_conn_write((esp_tls_t*)tls_, b + off, n - off); if (v > 0) off += v; else if (v == ESP_TLS_ERR_SSL_WANT_WRITE || v == ESP_TLS_ERR_SSL_WANT_READ) delay(1); else break; } return off; }
void WiFiClientSecure::stop() { if (tls_) { esp_tls_conn_destroy((esp_tls_t*)tls_); tls_ = nullptr; } fd_ = -1; connected_ = false; }

bool WiFiServer::begin(uint16_t port) {
  if (port) port_ = port;
  if (fd_ >= 0) close(fd_);
  fd_ = socket(AF_INET, SOCK_STREAM, 0);
  if (fd_ < 0) return false;
  int one = 1; setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
  sockaddr_in a{}; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_ANY); a.sin_port = htons(port_);
  if (bind(fd_, (sockaddr*)&a, sizeof a) != 0 || listen(fd_, 6) != 0) { close(fd_); fd_ = -1; return false; }
  int fl = fcntl(fd_, F_GETFL, 0); fcntl(fd_, F_SETFL, fl | O_NONBLOCK); return true;
}
WiFiClient WiFiServer::available() {
  if (fd_ < 0) return WiFiClient();
  sockaddr_in a{}; socklen_t n = sizeof a;
  int c = accept(fd_, (sockaddr*)&a, &n); if (c < 0) return WiFiClient();
  // Accepted sockets start blocking. Reads already use MSG_DONTWAIT, and the
  // write path understands EAGAIN, so make the descriptor non-blocking too:
  // one slow browser must not pin the capture task forever.
  int fl = fcntl(c, F_GETFL, 0); fcntl(c, F_SETFL, fl | O_NONBLOCK);
  IPAddress ip(a.sin_addr.s_addr); WiFiClient client(c, ip);
  if (nodelay_) client.setNoDelay(true);
  return client;
}
bool WiFiUDP::begin(uint16_t port) {
  if (fd_ >= 0) close(fd_);
  fd_ = socket(AF_INET, SOCK_DGRAM, 0);
  if (fd_ < 0) return false;
  sockaddr_in a{}; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_ANY); a.sin_port = htons(port);
  if (bind(fd_, (sockaddr*)&a, sizeof a) != 0) { close(fd_); fd_ = -1; return false; } return true;
}
int WiFiUDP::parsePacket() {
  if (fd_ < 0 || !waitFd(fd_, false, 0)) return 0;
  sockaddr_in a{}; socklen_t n = sizeof a;
  int v = recvfrom(fd_, packet_, sizeof packet_, 0, (sockaddr*)&a, &n); if (v <= 0) return 0;
  remote_ = IPAddress(a.sin_addr.s_addr); remotePort_ = ntohs(a.sin_port); packetLen_ = v; return v;
}
int WiFiUDP::read(uint8_t* b, size_t n) { size_t v = n < packetLen_ ? n : packetLen_; memcpy(b, packet_, v); if (v < packetLen_) memmove(packet_, packet_ + v, packetLen_ - v); packetLen_ -= v; return int(v); }
int WiFiUDP::beginPacket(const IPAddress& ip, uint16_t port) { remote_ = ip; remotePort_ = port; packetLen_ = 0; return fd_ >= 0 ? 1 : 0; }
size_t WiFiUDP::write(const uint8_t* b, size_t n) { size_t room = sizeof packet_ - packetLen_; size_t v = n < room ? n : room; memcpy(packet_ + packetLen_, b, v); packetLen_ += v; return v; }
int WiFiUDP::endPacket() { sockaddr_in a{}; a.sin_family = AF_INET; uint32_t be = remote_; memcpy(&a.sin_addr, &be, 4); a.sin_port = htons(remotePort_); return sendto(fd_, packet_, packetLen_, 0, (sockaddr*)&a, sizeof a) >= 0 ? 1 : 0; }
