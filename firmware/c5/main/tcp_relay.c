// See tcp_relay.h for why this exists at all.
#include "tcp_relay.h"

#include <errno.h>
#include <stdbool.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "lwip/ip4_addr.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"

static const char* TAG = "c5relay";

static const uint16_t kRelayPort = 1080;
static const uint32_t kRelayAddr = 0x0100070Au;  // 10.7.0.1, network order
static const int kDialTimeoutMs = 4000;
static const int kPumpIdleMs = 20000;
// How long the pump waits for either side before counting a quiet tick.
static const int kPumpSelectUs = 20000;

static bool s_ready;
static unsigned s_opened;
static unsigned s_failed;

static void set_timeouts(int fd, int ms) {
  struct timeval tv;
  tv.tv_sec = ms / 1000;
  tv.tv_usec = (ms % 1000) * 1000;
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
}

// Reads one CRLF-terminated line. Returns its length, or -1 on timeout/error.
static int read_line(int fd, char* out, size_t cap) {
  size_t got = 0;
  while (got + 1 < cap) {
    char ch = 0;
    const int n = recv(fd, &ch, 1, 0);
    if (n <= 0) return -1;
    if (ch == '\n') break;
    if (ch != '\r') out[got++] = ch;
  }
  out[got] = '\0';
  return (int)got;
}

// "CONNECT 192.168.1.50:8099" -> address + port.
static bool parse_connect(const char* line, uint32_t* addr, uint16_t* port) {
  if (strncmp(line, "CONNECT ", 8) != 0) return false;
  const char* spec = line + 8;
  const char* colon = strrchr(spec, ':');
  if (colon == NULL) return false;
  ip4_addr_t ip;
  char host[24];
  const size_t len = (size_t)(colon - spec);
  if (len == 0 || len >= sizeof(host)) return false;
  memcpy(host, spec, len);
  host[len] = '\0';
  if (ip4addr_aton(host, &ip) == 0) return false;
  const int p = atoi(colon + 1);
  if (p <= 0 || p > 65535) return false;
  *addr = ip4_addr_get_u32(&ip);
  *port = (uint16_t)p;
  return true;
}

static void reply(int fd, const char* text) {
  send(fd, text, strlen(text), 0);
}

// One client, one request, then it is a dumb pipe in both directions.
static void serve(int client) {
  set_timeouts(client, 4000);
  char line[64];
  if (read_line(client, line, sizeof(line)) <= 0) {
    close(client);
    return;
  }
  uint32_t addr = 0;
  uint16_t port = 0;
  if (!parse_connect(line, &addr, &port)) {
    ++s_failed;
    reply(client, "ERR request\r\n");
    close(client);
    return;
  }

  const int target = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (target < 0) {
    ++s_failed;
    reply(client, "ERR socket\r\n");
    close(client);
    return;
  }
  set_timeouts(target, kDialTimeoutMs);
  struct sockaddr_in dest = {};
  dest.sin_family = AF_INET;
  dest.sin_port = htons(port);
  dest.sin_addr.s_addr = addr;  // already network order
  if (connect(target, (struct sockaddr*)&dest, sizeof(dest)) != 0) {
    const int err = errno;
    ++s_failed;
    ESP_LOGW(TAG, "dial %s -> errno %d", line + 8, err);
    char why[24];
    snprintf(why, sizeof(why), "ERR %d\r\n", err);
    reply(client, why);
    close(target);
    close(client);
    return;
  }
  ++s_opened;
  reply(client, "OK\r\n");
  ESP_LOGI(TAG, "pipe open -> %s (#%u)", line + 8, s_opened);

  set_timeouts(client, 200);
  set_timeouts(target, 200);
  static uint8_t buf[1024];
  unsigned up = 0;
  unsigned down = 0;
  int idle = 0;
  bool client_open = true;
  bool target_open = true;
  while (client_open && target_open) {
    // Ask who has something to say before reading either side. Reading both in
    // turn meant every iteration paid the empty side's 200 ms receive timeout,
    // which measured as 5 kB/s through a link that can do far better.
    fd_set readable;
    FD_ZERO(&readable);
    if (client_open) FD_SET(client, &readable);
    if (target_open) FD_SET(target, &readable);
    struct timeval wait = {0, kPumpSelectUs};
    const int ready = select((client > target ? client : target) + 1, &readable, NULL, NULL, &wait);
    if (ready < 0) {
      if (errno == EINTR) continue;
      break;
    }
    bool moved = false;
    if (client_open && FD_ISSET(client, &readable)) {
      const int n = recv(client, buf, sizeof(buf), 0);
      if (n > 0) {
        up += (unsigned)n;
        int sent = 0;
        while (sent < n) {
          const int w = send(target, buf + sent, n - sent, 0);
          if (w <= 0) break;
          sent += w;
        }
        moved = true;
      } else if (n == 0) {
        client_open = false;
      } else if (errno != EAGAIN && errno != EWOULDBLOCK) {
        client_open = false;
      }
    }
    if (target_open && FD_ISSET(target, &readable)) {
      const int n = recv(target, buf, sizeof(buf), 0);
      if (n > 0) {
        down += (unsigned)n;
        int sent = 0;
        while (sent < n) {
          const int w = send(client, buf + sent, n - sent, 0);
          if (w <= 0) break;
          sent += w;
        }
        moved = true;
      } else if (n == 0) {
        target_open = false;
      } else if (errno != EAGAIN && errno != EWOULDBLOCK) {
        target_open = false;
      }
    }
    if (moved) {
      idle = 0;
    } else {
      idle += kPumpSelectUs / 1000;
      if (idle > kPumpIdleMs) break;
    }
  }
  ESP_LOGI(TAG, "pipe closed: %u B up, %u B down", up, down);
  close(target);
  close(client);
}

static void relay_task(void* arg) {
  (void)arg;
  const int listen_fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (listen_fd < 0) {
    ESP_LOGE(TAG, "socket failed, errno %d", errno);
    vTaskDelete(NULL);
    return;
  }
  int on = 1;
  setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
  struct sockaddr_in me = {};
  me.sin_family = AF_INET;
  me.sin_port = htons(kRelayPort);
  me.sin_addr.s_addr = kRelayAddr;
  if (bind(listen_fd, (struct sockaddr*)&me, sizeof(me)) != 0) {
    ESP_LOGE(TAG, "bind 10.7.0.1:%u failed, errno %d", kRelayPort, errno);
    close(listen_fd);
    vTaskDelete(NULL);
    return;
  }
  if (listen(listen_fd, 2) != 0) {
    ESP_LOGE(TAG, "listen failed, errno %d", errno);
    close(listen_fd);
    vTaskDelete(NULL);
    return;
  }
  fcntl(listen_fd, F_SETFL, O_NONBLOCK);
  s_ready = true;
  ESP_LOGI(TAG, "relay listening on 10.7.0.1:%u", kRelayPort);

  for (;;) {
    const int client = accept(listen_fd, NULL, NULL);
    if (client < 0) {
      vTaskDelay(pdMS_TO_TICKS(50));
      continue;
    }
    serve(client);
  }
}

esp_err_t tcp_relay_start(void) {
  if (s_ready) return ESP_OK;
  if (xTaskCreatePinnedToCore(relay_task, "relay", 6144, NULL, 4, NULL, 0) != pdPASS) {
    return ESP_ERR_NO_MEM;
  }
  return ESP_OK;
}

bool tcp_relay_ready(void) { return s_ready; }
