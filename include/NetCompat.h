#pragma once

// Native transport shim for the capture/proxy modules restored from the
// Arduino tree. Sockets and inclusive certificates keep the same shape the
// old code used: Client::available/read/write, WiFiClientSecure, WiFiServer.
#include "NativeText.h"
#include "native_io.h"
#include "RoutePolicy.h"
#include <memory>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

class IPAddress {
  uint8_t octet_[4]{};
 public:
  IPAddress() = default;
  IPAddress(uint8_t a, uint8_t b, uint8_t c, uint8_t d) : octet_{a,b,c,d} {}
  explicit IPAddress(uint32_t be) {
    memcpy(octet_, &be, 4);
  }
  operator uint32_t() const { uint32_t v; memcpy(&v, octet_, 4); return v; }
  bool operator==(const IPAddress& o) const { return memcmp(octet_, o.octet_, 4) == 0; }
  uint8_t operator[](int i) const { return i >= 0 && i < 4 ? octet_[i] : 0; }
  String toString() const {
    char b[18]; snprintf(b, sizeof b, "%u.%u.%u.%u", octet_[0], octet_[1], octet_[2], octet_[3]);
    return String(b);
  }
};

enum { WL_CONNECTED = 3, WL_DISCONNECTED = 6 };

class Client {
 public:
  virtual ~Client() = default;
  virtual int available() = 0;
  virtual bool connected() = 0;
  virtual int read(uint8_t* b, size_t n) = 0;
  virtual int read() = 0;
  virtual size_t write(const uint8_t* b, size_t n) = 0;
  virtual size_t print(const String& s) = 0;
  virtual void flush() {}
  virtual void stop() = 0;
  virtual void setTimeout(uint32_t) {}
};

struct NativeSocket;
class WiFiClient : public Client {
  std::shared_ptr<NativeSocket> sock_;
  IPAddress peer_;
 public:
  WiFiClient() = default;
  explicit WiFiClient(int fd, IPAddress peer = {});
  bool alive() const;
  bool operator!() const { return !alive(); }
  explicit operator bool() const { return alive(); }
  bool connect(const char* host, uint16_t port, uint32_t ms = 5000);
  // Explicit egress, with no RouteTable lookup and no STA fallback.
  bool connectPinned(const char* host, uint16_t port, uint32_t ms, RouteEgress egress);
  void setNoDelay(bool on);
  IPAddress remoteIP() const { return peer_; }
  int available() override;
  bool connected() override;
  int read(uint8_t* b, size_t n) override;
  int read() override { uint8_t c; return read(&c, 1) == 1 ? c : -1; }
  size_t write(const uint8_t* b, size_t n) override;
  size_t print(const String& s) override { return write((const uint8_t*)s.c_str(), s.length()); }
  void stop() override;
  ~WiFiClient() override { stop(); }
};

class WiFiClientSecure : public Client {
  void* tls_ = nullptr;
  int fd_ = -1;
  bool connected_ = false;
  bool insecure_ = false;
 public:
  void setInsecure() { insecure_ = true; }
  void setHandshakeTimeout(unsigned) {}
  bool connect(const char* host, uint16_t port, uint32_t ms = 5000);
  // Explicit egress, with no RouteTable lookup and no STA fallback.
  bool connectPinned(const char* host, uint16_t port, uint32_t ms, RouteEgress egress, const char* serverName = nullptr);
  int available() override;
  bool connected() override { return connected_; }
  int read(uint8_t* b, size_t n) override;
  int read() override { uint8_t c; return read(&c, 1) == 1 ? c : -1; }
  size_t write(const uint8_t* b, size_t n) override;
  size_t print(const String& s) override { return write((const uint8_t*)s.c_str(), s.length()); }
  void stop() override;
  ~WiFiClientSecure() override { stop(); }
};

class WiFiServer {
  int fd_ = -1;
  uint16_t port_ = 0;
  bool nodelay_ = false;
 public:
  explicit WiFiServer(uint16_t port = 0) : port_(port) {}
  bool begin(uint16_t port = 0);
  bool setNoDelay(bool on) { nodelay_ = on; return true; }
  WiFiClient available();
};

class WiFiUDP {
  int fd_ = -1;
  IPAddress remote_;
  uint16_t remotePort_ = 0;
  uint8_t packet_[1400]{};
  size_t packetLen_ = 0;
 public:
  bool begin(uint16_t port);
  int parsePacket();
  int read(uint8_t* b, size_t n);
  IPAddress remoteIP() const { return remote_; }
  uint16_t remotePort() const { return remotePort_; }
  int beginPacket(const IPAddress& ip, uint16_t port);
  size_t write(const uint8_t* b, size_t n);
  int endPacket();
};

class WiFiClass {
 public:
  int status() const { return deviceNet.uplinkUp() ? WL_CONNECTED : WL_DISCONNECTED; }
  IPAddress softAPIP() const { return IPAddress(192,168,4,1); }
  IPAddress localIP() const;
  IPAddress dnsIP(int which = 0) const {
    const auto s = uplinkSnapshot();
    return IPAddress(which == 0 ? s.dns_primary : s.dns_secondary);
  }
};
extern WiFiClass WiFi;

class EspClass {
 public:
  uint32_t getFreeHeap() const;
  uint32_t getMaxAllocHeap() const;
};
extern EspClass ESP;

class SerialClass {
 public:
  void printf(const char* fmt, ...) __attribute__((format(printf,2,3)));
  void println(const char* s) { printf("%s\n", s); }
};
extern SerialClass Serial;
