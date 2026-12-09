// Inbound http on the C5, forwarded to the S3 across the SDIO wire.
//
// Why a proxy and not the lwIP portmap: the portmap table lives inside lwIP's
// NAPT and only exists after ip_napt_init(), which the enable path runs - on
// this board the enable never reported success, so the entry was never
// registered and every connection to the C5's own port 80 was refused. A user
// space pump has one moving part instead of four (NAPT on, table allocated,
// entry present, return path rewritten) and it can be logged.
//
// The listener sits on the C5's station interface, so the board keeps answering
// on the address the router gave it even though the S3 has no station of its
// own. One task per accepted connection: a browser opens half a dozen sockets
// and a single shared pump would make the panel feel broken.
#include "port_forward.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"

static const char* TAG = "fwd";

// The S3's address on the SDIO wire (see uplink_netif.c: IP4_ADDR(&ip, 10,7,0,2)).
#define FORWARD_DEST_ADDR 0x0200070Au  // 10.7.0.2, network order
#define FORWARD_PORT 80
// Browsers keep websockets and idle keep-alives open; a connection that moves
// nothing for this long is closed so the task (and its 2.4 KB) comes back.
static const uint32_t kIdleMs = 30000;
static const uint32_t kPumpSelectUs = 20000;
// A half-open socket that never answers should not pin a task forever.
static const uint32_t kDialTimeoutMs = 4000;
static const int kMaxClients = 6;

static int s_clients;
static unsigned s_opened;
static unsigned s_bytes_up;
static unsigned s_bytes_down;

static void set_timeouts(int fd, int ms) {
  struct timeval tv;
  tv.tv_sec = ms / 1000;
  tv.tv_usec = (ms % 1000) * 1000;
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
}

static void close_client(int* fd) {
  if (*fd >= 0) close(*fd);
  *fd = -1;
}

static void forward_task(void* arg) {
  const int client = (int)(intptr_t)arg;
  ++s_opened;
  int target = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  // Bind the source to the uplink netif's own address. Without it lwIP picks a
  // route for 10.7.0.2 from the default netif (the station), fails, and connect
  // comes back as EHOSTUNREACH even though .2 is on-link on the SDIO wire.
  struct sockaddr_in src_addr = {0};
  src_addr.sin_family = AF_INET;
  src_addr.sin_port = 0;
  src_addr.sin_addr.s_addr = 0x0100070Au;  // 10.7.0.1
  if (target >= 0) {
    bind(target, (struct sockaddr*)&src_addr, sizeof(src_addr));
  }
  struct sockaddr_in dest = {0};
  dest.sin_family = AF_INET;
  dest.sin_port = htons(FORWARD_PORT);
  dest.sin_addr.s_addr = FORWARD_DEST_ADDR;
  set_timeouts(target < 0 ? client : target, kDialTimeoutMs);
  if (target < 0 || connect(target, (struct sockaddr*)&dest, sizeof(dest)) != 0) {
    ESP_LOGW(TAG, "dial 10.7.0.2:%d failed, errno %d", FORWARD_PORT, errno);
    close_client(&target);
    close(client);
    --s_clients;
    vTaskDelete(NULL);
    return;
  }

  // 1 KB each way keeps a whole http request or the first part of a page in one
  // read/write pair without paying for two big buffers per connection.
  uint8_t* up = malloc(1024);
  uint8_t* down = malloc(1024);
  if (up == NULL || down == NULL) {
    free(up);
    free(down);
    close(target);
    close(client);
    --s_clients;
    vTaskDelete(NULL);
    return;
  }
  set_timeouts(client, 200);
  set_timeouts(target, 200);

  bool client_open = true;
  bool target_open = true;
  uint32_t last = xTaskGetTickCount();
  while (client_open && target_open) {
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
      const int n = recv(client, up, 1024, 0);
      if (n > 0) {
        s_bytes_up += (unsigned)n;
        int sent = 0;
        while (sent < n) {
          const int w = send(target, up + sent, n - sent, 0);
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
      const int n = recv(target, down, 1024, 0);
      if (n > 0) {
        s_bytes_down += (unsigned)n;
        int sent = 0;
        while (sent < n) {
          const int w = send(client, down + sent, n - sent, 0);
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
      last = xTaskGetTickCount();
    } else if ((xTaskGetTickCount() - last) * portTICK_PERIOD_MS > kIdleMs) {
      break;
    }
  }
  free(up);
  free(down);
  close(target);
  close(client);
  --s_clients;
  vTaskDelete(NULL);
}

static void listen_task(void* arg) {
  (void)arg;
  const int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (fd < 0) {
    ESP_LOGE(TAG, "socket failed, errno %d", errno);
    vTaskDelete(NULL);
    return;
  }
  int on = 1;
  setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
  struct sockaddr_in me = {0};
  me.sin_family = AF_INET;
  me.sin_port = htons(FORWARD_PORT);
  me.sin_addr.s_addr = htonl(INADDR_ANY);
  if (bind(fd, (struct sockaddr*)&me, sizeof(me)) != 0) {
    ESP_LOGE(TAG, "bind :%d failed, errno %d", FORWARD_PORT, errno);
    close(fd);
    vTaskDelete(NULL);
    return;
  }
  if (listen(fd, 4) != 0) {
    ESP_LOGE(TAG, "listen failed, errno %d", errno);
    close(fd);
    vTaskDelete(NULL);
    return;
  }
  fcntl(fd, F_SETFL, O_NONBLOCK);
  ESP_LOGW(TAG, "http:%d -> 10.7.0.2:%d ready", FORWARD_PORT, FORWARD_PORT);
  for (;;) {
    const int client = accept(fd, NULL, NULL);
    if (client < 0) {
      vTaskDelay(pdMS_TO_TICKS(50));
      continue;
    }
    if (s_clients >= kMaxClients) {
      // Refusing is honest: the S3 serves one connection at a time anyway and a
      // queue of half-open sockets only hides that from the browser.
      ESP_LOGW(TAG, "busy, %d connection(s) already open", s_clients);
      close(client);
      continue;
    }
    ++s_clients;
    if (xTaskCreate(forward_task, "fwd", 4096, (void*)(intptr_t)client, 4, NULL) != pdPASS) {
      --s_clients;
      close(client);
    }
  }
}

esp_err_t port_forward_start(void) {
  if (xTaskCreate(listen_task, "fwdlisten", 4096, NULL, 4, NULL) != pdPASS) {
    return ESP_ERR_NO_MEM;
  }
  return ESP_OK;
}
