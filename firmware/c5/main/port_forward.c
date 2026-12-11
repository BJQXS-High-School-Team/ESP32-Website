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
//
// The target side is the *raw* API on purpose. The socket version of this file
// dialled with socket()/connect() and every attempt came back EHOSTUNREACH(113)
// even though, measured in the same second on the same board:
//   - the gateway's :80 accepted a connect (so the stack was healthy),
//   - sendto(10.7.0.2:80) succeeded (so the netif and its output worked),
//   - ip4_route() and ip4_route_src() both returned the uplink netif,
//   - and tcp_bind_netif(pcb, uplink) + tcp_connect() returned ERR_OK.
// Pinning the pcb to the netif therefore skips whatever lookup the socket layer
// gets wrong, and it is the same trick src/UpstreamRouter.cpp uses on the S3
// side by binding the source address. Bytes from the target arrive as pbufs in
// the tcpip thread; the pump task owns the client fd and moves them across.
#include "port_forward.h"
#include "esp_system.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/ip4.h"
#include "lwip/pbuf.h"
#include "lwip/sockets.h"
#include "lwip/tcp.h"
#include "lwip/tcpip.h"

static const char* TAG = "fwd";

// The S3's address on the SDIO wire (see uplink_netif.c: IP4_ADDR(&ip, 10,7,0,2)).
#define FORWARD_DEST_ADDR 0x0200070Au  // 10.7.0.2, network order
#define FORWARD_PORT 80
// Browsers keep websockets and idle keep-alives open; a connection that moves
// nothing for this long is closed so the task (and its stack) comes back. Thirty
// seconds was too generous: a sweep of fifteen pages left the slots held by the
// previous page's keep-alives, and the next page was refused with `busy` (the
// browser reported it as `session check never answered`).
static const uint32_t kIdleMs = 6000;
// 请求已经发上去、响应一个字节都还没下来时，允许等得更久。
//
// 6 秒对"聊完天就回收预连接"是对的，对 `/api/sync/export` 是致命的：那个端点
// 在板子上要跑 20 秒（它扫一遍 storage），期间两个方向都没有字节，于是这条
// 最慢的请求总是被中继在 6 秒处掐断——客户端看到的是 RemoteDisconnected，
// 而不是"板子正在打包"。测量：直接走 S3 自己的 STA 是 200、19 秒、12,910 B。
static const uint32_t kResponseWaitMs = 40000;
// 一条**已经开始回答**的连接又安静下来时，该等多久。
//
// 6 秒对"聊完天就回收预连接"是对的，对一条流是错的：`/agent` 的答案流在两次分块
// 之间、在模型想第二步的那次 TLS 握手期间，都会安静几秒。真实事故（2026-12-12）：
// 卡片答完、模型开始第二步，握手期间静默 6 秒以上，中继把连接回收，页面上是
// `network error`，而板子那一轮还在跑 —— 于是紧接着的下一轮拿到
// `HTTP 429 该账号已有任务在跑`。板子自己没有任何日志（run 正常结束）。
// 25 秒跨得过握手与思考；真死掉的标签页仍然只占槽 25 秒。
static const uint32_t kAnswerIdleMs = 25000;
static const uint32_t kSelectUs = 10000;
// A half-open socket that never answers should not pin a task forever.
static const uint32_t kDialTimeoutMs = 4000;
// One page load opens six sockets, which is why six was the cap. Eight was tried
// and the coprocessor restarted under a burst - but that restart turned out to be
// the stack copy of fwd_conn_t (see forward_task: lwIP was still inside on_recv()
// for a struct vTaskDelete() had already freed), not the slot count. With the
// struct on the heap the cap is what the C5's heap can carry: ten connections cost
// about 65 KB (4 KB of up buffer plus semaphores and a 5,120 byte stack each) and
// a fourteen page browser check needs about that many. Measured peak is logged
// every time it rises, so this number stops being a guess.
static const int kMaxClients = 10;
// Refusing a connection costs the browser a page; running the chip out of heap
// costs every page. Keep a floor between the two - but a floor set too high is
// just as expensive: 45,000 refused a plain 15 KB upload with
// "W fwd: busy, 0 connection(s) already open, heap 41992" while the chip was
// perfectly healthy (its free heap lives between 42 and 58 KB, and a big request
// in flight pushes it to the low end). One connection costs ~6 KB, so 20 KB left
// is room for three plus the lwIP pbufs the burst needs.
static const uint32_t kMinFreeHeap = 20000;
// Enough pbufs for one read-ahead while the client is slow; more than this and
// the target is faster than the panel, which a bounded window is supposed to
// show, not to hide in RAM.
#define kQueueMax 16

static int s_clients;
static unsigned s_opened;
static unsigned s_bytes_up;
static unsigned s_bytes_down;

typedef struct {
  struct tcp_pcb* pcb;
  int client;
  SemaphoreHandle_t wake;     // pbuf queued, target closed, or connect finished
  SemaphoreHandle_t lock;     // guards the pbuf queue (tcpip thread vs pump task)
  struct pbuf* queue[kQueueMax];
  int q_head;
  int q_tail;
  int q_count;
  volatile bool target_dead;
  volatile bool connect_done;
  volatile err_t connect_err;
} fwd_conn_t;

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

// --- raw-API callbacks, all of them run on the tcpip thread ------------------

static err_t on_connected(void* arg, struct tcp_pcb* pcb, err_t err) {
  fwd_conn_t* c = (fwd_conn_t*)arg;
  if (c == NULL) return ERR_OK;
  c->connect_err = err;
  c->connect_done = true;
  if (err != ERR_OK) c->target_dead = true;
  xSemaphoreGive(c->wake);
  (void)pcb;
  return ERR_OK;
}

static err_t on_recv(void* arg, struct tcp_pcb* pcb, struct pbuf* p, err_t err) {
  fwd_conn_t* c = (fwd_conn_t*)arg;
  if (c == NULL) {
    if (p != NULL) pbuf_free(p);
    return ERR_OK;
  }
  (void)pcb;
  if (err != ERR_OK || p == NULL) {
    // NULL pbuf is the target's FIN: it said everything it had to say.
    if (p != NULL) pbuf_free(p);
    c->target_dead = true;
    xSemaphoreGive(c->wake);
    return ERR_OK;
  }
  xSemaphoreTake(c->lock, portMAX_DELAY);
  const bool room = c->q_count < kQueueMax;
  if (room) {
    c->queue[c->q_tail] = p;
    c->q_tail = (c->q_tail + 1) % kQueueMax;
    ++c->q_count;
  }
  xSemaphoreGive(c->lock);
  if (!room) {
    // The pump is behind by eight pbufs: drop the connection rather than hold
    // unbounded data or silently lose a byte of an http response.
    ESP_LOGW(TAG, "queue full, closing connection");
    pbuf_free(p);
    c->target_dead = true;
  }
  xSemaphoreGive(c->wake);
  return ERR_OK;
}

static void on_err(void* arg, err_t err) {
  fwd_conn_t* c = (fwd_conn_t*)arg;
  if (c == NULL) return;
  ESP_LOGW(TAG, "on_err %d (done=%d)", (int)err, (int)c->connect_done);
  // The pcb is already freed when this runs: forget it before anything else.
  c->pcb = NULL;
  c->target_dead = true;
  if (!c->connect_done) {
    c->connect_err = err;
    c->connect_done = true;
  }
  xSemaphoreGive(c->wake);
}

static err_t on_poll(void* arg, struct tcp_pcb* pcb) {
  (void)pcb;
  fwd_conn_t* c = (fwd_conn_t*)arg;
  if (c != NULL) xSemaphoreGive(c->wake);
  return ERR_OK;
}

// --- the pump ---------------------------------------------------------------

// Pops one queued pbuf. Returns NULL when nothing is queued.
static struct pbuf* pop_pbuf(fwd_conn_t* c) {
  struct pbuf* p = NULL;
  xSemaphoreTake(c->lock, portMAX_DELAY);
  if (c->q_count > 0) {
    p = c->queue[c->q_head];
    c->queue[c->q_head] = NULL;
    c->q_head = (c->q_head + 1) % kQueueMax;
    --c->q_count;
  }
  xSemaphoreGive(c->lock);
  return p;
}

// Drains one pbuf into the client. False means the client is gone.
static bool pump_down(fwd_conn_t* c, struct pbuf* p) {
  uint8_t chunk[512];
  u16_t off = 0;
  // The only loop in this file that used to have no way out: a client socket
  // that never becomes writable (its peer stopped reading, or the browser tab
  // is gone while the kernel still holds the socket) made this task retry
  // every two milliseconds for as long as the board was up. That task then
  // never reaches cleanup, so its 5 KB stack and every pbuf of the peer's
  // unread request - 25 KB in the case that found this - stayed pinned, and
  // the chip ran out of heap with one connection open: heap 5,824, largest
  // int 1,472, no pbuf, ARP unanswered, four requests timing out in a row
  // (2026-12-12). Five seconds is longer than any browser takes to read 512
  // bytes it asked for.
  uint32_t blocked_since = 0;
  while (off < p->tot_len) {
    const u16_t n = (u16_t)((p->tot_len - off) > sizeof(chunk) ? sizeof(chunk) : (p->tot_len - off));
    if (pbuf_copy_partial(p, chunk, n, off) != n) return false;
    int sent = 0;
    while (sent < n) {
      const int w = send(c->client, chunk + sent, n - sent, 0);
      if (w > 0) {
        sent += w;
        blocked_since = 0;
        s_bytes_down += (unsigned)w;
        continue;
      }
      if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
        const uint32_t now = xTaskGetTickCount();
        if (blocked_since == 0) {
          blocked_since = now;
        } else if ((now - blocked_since) * portTICK_PERIOD_MS > 5000) {
          ESP_LOGW(TAG, "client stopped reading %u B into a %u byte response, dropping it",
                   (unsigned)p->tot_len, (unsigned)off);
          return false;
        }
        vTaskDelay(pdMS_TO_TICKS(2));
        continue;
      }
      return false;
    }
    off = (u16_t)(off + n);
  }
  // Only now is the target allowed to send more: that window is the backpressure.
  if (c->pcb != NULL) {
    LOCK_TCPIP_CORE();
    if (c->pcb != NULL) tcp_recved(c->pcb, p->tot_len);
    UNLOCK_TCPIP_CORE();
  }
  pbuf_free(p);
  return true;
}

// Pushes the client's bytes into the target. Returns the number consumed, or -1
// when the pcb is gone.
static int pump_up(fwd_conn_t* c, const uint8_t* data, int len) {
  int sent = 0;
  while (sent < len) {
    // tcp_sndbuf() dereferences the pcb, so it belongs inside the core lock too.
    // Unlocked, on_err() could free the pcb between the NULL check and the
    // dereference - that race was the "Load access fault" panic that showed up
    // one line after "on_err -14" in the UART dump.
    err_t err = ERR_MEM;
    int room = 0;
    int want = 0;
    LOCK_TCPIP_CORE();
    if (c->pcb == NULL) {
      UNLOCK_TCPIP_CORE();
      return -1;
    }
    room = (int)tcp_sndbuf(c->pcb);
    if (room > 0) {
      want = (len - sent) > room ? room : (len - sent);
      err = tcp_write(c->pcb, data + sent, (u16_t)want, TCP_WRITE_FLAG_COPY);
      if (err == ERR_OK) tcp_output(c->pcb);
    }
    UNLOCK_TCPIP_CORE();
    if (room <= 0 || err == ERR_MEM) {
      // The window is the place to look when the chip stops answering: whatever
      // is already written into the pcb stays there (TCP_WRITE_FLAG_COPY), and if
      // the far side never ACKs it, that memory is pinned until lwIP gives up on
      // the retransmissions - about ninety seconds on this build. Printing what
      // is queued turns "48 KB vanished" into "one pcb is holding 25 KB".
      static uint32_t last_say;
      const uint32_t now = xTaskGetTickCount();
      if ((now - last_say) * portTICK_PERIOD_MS > 2000) {
        last_say = now;
        LOCK_TCPIP_CORE();
        const unsigned queued = c->pcb != NULL ? (unsigned)c->pcb->snd_queuelen : 0u;
        const int state = c->pcb != NULL ? (int)c->pcb->state : -1;
        UNLOCK_TCPIP_CORE();
        ESP_LOGW(TAG, "window closed: %d of %d written, snd_queuelen %u, state %d",
                 sent, len, queued, state);
      }
      break;  // window closed; retry later
    }
    if (err != ERR_OK) return -1;
    sent += want;
    s_bytes_up += (unsigned)want;
  }
  return sent;
}

// Runs on the tcpip thread once the connection is finished, the only point where
// no callback can still be touching this struct.
static void release_conn_cb(void* arg) {
  fwd_conn_t* c = (fwd_conn_t*)arg;
  if (c == NULL) return;
  if (c->lock != NULL) vSemaphoreDelete(c->lock);
  if (c->wake != NULL) vSemaphoreDelete(c->wake);
  free(c);
}

static void forward_task(void* arg) {
  const int client = (int)(intptr_t)arg;
  // Declared up here because every early exit is a goto cleanup.
  uint32_t heap_dial = 0;
  ++s_opened;
  // Heap, not the task stack: lwIP's callbacks read this struct from the tcpip
  // thread and it has to outlive the pump task by a moment. The stack copy was
  // freed by vTaskDelete() while lwIP was still inside on_recv()/on_err() for
  // the same connection - the "Load access fault" that killed the coprocessor
  // on the second inbound request every time.
  fwd_conn_t* c = (fwd_conn_t*)calloc(1, sizeof(fwd_conn_t));
  if (c == NULL) {
    int fd = client;
    close_client(&fd);
    --s_clients;
    vTaskDelete(NULL);
    return;
  }
  c->client = client;
  c->wake = xSemaphoreCreateBinary();
  c->lock = xSemaphoreCreateMutex();
  uint8_t* up = (uint8_t*)malloc(1024);
  if (c->wake == NULL || c->lock == NULL || up == NULL) {
    ESP_LOGE(TAG, "out of memory for a connection");
    goto cleanup;
  }

  {
    // Route once, then pin the pcb to that netif: tcp_connect() skips its own
    // lookup when netif_idx is set, which is exactly the step that refused.
    const ip4_addr_t dest = {.addr = FORWARD_DEST_ADDR};
    // tcp_connect() wants an ip_addr_t (address *and* type), not the 4-byte
    // ip4_addr_t. Casting the ip4_addr_t made lwIP copy a garbage type into
    // pcb->remote_ip: the SYN still went out with the right address bytes, but
    // tcp_input()'s `ip_addr_eq(&pcb->remote_ip, ip_current_src_addr())` never
    // matched, so every SYN-ACK was dropped and the pcb sat in SYN_SENT.
    ip_addr_t remote;
    IP_ADDR4(&remote, 10, 7, 0, 2);
    struct netif* via = ip4_route(&dest);
    if (via == NULL) {
      ESP_LOGW(TAG, "no route to 10.7.0.2");
      goto cleanup;
    }
    // The whole setup runs with the core locked, and that is not cosmetic: on
    // this wire the S3 answers a SYN in well under a millisecond, so an unlocked
    // tcp_connect() can have its SYN-ACK arrive while the pcb is still being
    // registered - tcp_input finds no owner, answers RST, and the pcb sits in
    // SYN_SENT until the dial timeout (measured: rcv_nxt stayed 0 while the
    // SYN-ACK had already been accepted on the "sd" interface).
    struct tcp_pcb* pcb = NULL;
    err_t err = ERR_MEM;
    LOCK_TCPIP_CORE();
    pcb = tcp_new();
    if (pcb != NULL) {
      tcp_bind_netif(pcb, via);
      tcp_arg(pcb, c);
      tcp_recv(pcb, on_recv);
      tcp_err(pcb, on_err);
      tcp_poll(pcb, on_poll, 2);
      tcp_nagle_disable(pcb);
      c->pcb = pcb;
      err = tcp_connect(pcb, &remote, FORWARD_PORT, on_connected);
      // tcp_bind_netif() only existed to skip tcp_connect()'s route lookup. It
      // must be cleared right after, because tcp_input() skips every active pcb
      // whose netif_idx differs from the netif the segment arrived on - and the
      // SYN-ACK was then dropped by our own filter, leaving the pcb in SYN_SENT
      // with rcv_nxt 0 while the frame was demonstrably accepted on "sd".
      if (err == ERR_OK) tcp_bind_netif(pcb, NULL);
    }
    UNLOCK_TCPIP_CORE();
    if (pcb == NULL) {
      ESP_LOGW(TAG, "tcp_new failed");
      goto cleanup;
    }
    if (err != ERR_OK) {
      ESP_LOGW(TAG, "tcp_connect 10.7.0.2:%d err=%d", FORWARD_PORT, (int)err);
      LOCK_TCPIP_CORE();
      tcp_abort(pcb);
      UNLOCK_TCPIP_CORE();
      c->pcb = NULL;
      goto cleanup;
    }
    if (xSemaphoreTake(c->wake, pdMS_TO_TICKS(kDialTimeoutMs)) != pdTRUE || !c->connect_done ||
        c->pcb == NULL) {
      ESP_LOGW(TAG, "dial 10.7.0.2:%d timed out (state=%d local=%u remote=%u snd=%lx rcv=%lx done=%d)",
               FORWARD_PORT, c->pcb != NULL ? (int)c->pcb->state : -1,
               c->pcb != NULL ? (unsigned)c->pcb->local_port : 0,
               c->pcb != NULL ? (unsigned)c->pcb->remote_port : 0,
               c->pcb != NULL ? (unsigned long)c->pcb->snd_nxt : 0ul,
               c->pcb != NULL ? (unsigned long)c->pcb->rcv_nxt : 0ul,
               (int)c->connect_done);
      if (c->pcb != NULL) {
        LOCK_TCPIP_CORE();
        tcp_abort(c->pcb);
        UNLOCK_TCPIP_CORE();
        c->pcb = NULL;
      }
      goto cleanup;
    }
    if (c->connect_err != ERR_OK) {
      ESP_LOGW(TAG, "dial 10.7.0.2:%d refused, err=%d", FORWARD_PORT, (int)c->connect_err);
      goto cleanup;
    }
    // No second wait here: the take above already returned with connect_done set
    // and connect_err == ERR_OK. The duplicate take that used to sit in its place
    // only ever returned when tcp_poll() fired its wake ~500 ms later, and by then
    // the S3 had already closed the connection: HttpPortal::poll() gives an empty
    // socket 400 ms (see the comment at src/HttpPortal.cpp:544) and this task had
    // not sent the first request byte yet.
    static bool dial_logged = false;
  if (!dial_logged) {
    dial_logged = true;
    ESP_LOGI(TAG, "dial 10.7.0.2:%d connected via %c%c", FORWARD_PORT, via->name[0], via->name[1]);
  }
  }

  set_timeouts(client, 200);
  // Where the heap goes is the whole question when the board stops answering:
  // six rejected 25 KB uploads used to cost ~14 KB and leave the coprocessor
  // unable to allocate a pbuf at all ("no pbuf for 54 B"). One line per
  // connection turns that into a per-request number (2026-12-12).
  heap_dial = esp_get_free_heap_size();
  {
    uint32_t last = xTaskGetTickCount();
    bool client_open = true;
    bool answered = false;   // 目标已经回过至少一个字节
    bool asked = false;      // 客户端已经发过至少一个字节
    int up_len = 0;
    int up_off = 0;
    while (true) {
      bool moved = false;

      // Drain the whole queue, not one pbuf per pass: an http response arrives as
      // a burst of small segments, and one-pbuf-per-pass (each pass also paying a
      // 10 ms select on the client) filled the eight slot queue and dropped the
      // connection right in the middle of the first response.
      struct pbuf* p = NULL;
      while ((p = pop_pbuf(c)) != NULL) {
        if (!pump_down(c, p)) {
          client_open = false;
          break;
        }
        moved = true;
        answered = true;
      }
      if (!client_open) break;

      if (up_len > 0) {
        asked = true;
        const int n = pump_up(c, up + up_off, up_len - up_off);
        if (n < 0) break;
        up_off += n;
        if (up_off >= up_len) {
          up_len = 0;
          up_off = 0;
        }
        if (n > 0) moved = true;
      }

      if (client_open && up_len == 0) {
        fd_set readable;
        FD_ZERO(&readable);
        FD_SET(client, &readable);
        struct timeval wait = {0, kSelectUs};
        const int ready = select(client + 1, &readable, NULL, NULL, &wait);
        if (ready > 0 && FD_ISSET(client, &readable)) {
          const int n = recv(client, up, 1024, 0);
          if (n > 0) {
            up_len = n;
            up_off = 0;
            moved = true;
          } else if (n == 0) {
            client_open = false;  // browser finished its request
          } else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
            client_open = false;
          }
        }
      }

      // Mid-flight floor. The admission check above only sees the heap before a
      // connection starts; the expensive part happens while it runs - a 25 KB
      // upload pins pbufs faster than the far side ACKs them, and once the heap
      // is under one pbuf the chip stops answering ARP, so the door disappears
      // instead of the request failing. Dropping this connection returns those
      // pbufs (the client gets an RST and can retry); there is no way to buy a
      // page at the price of the whole board (2026-12-12).
      if (esp_get_free_heap_size() < 12000) {
        ESP_LOGW(TAG, "heap %u, dropping this connection",
                 (unsigned)esp_get_free_heap_size());
        c->target_dead = true;
        break;
      }
      if (c->target_dead && c->q_count == 0 && up_len == 0) break;
      if (!client_open && c->target_dead) break;
      if (moved) {
        last = xTaskGetTickCount();
      } else {
        // 三种连接三种耐心：没发过请求的（浏览器预连接）6 秒；问过但一个字
        // 都没回的（`/api/sync/export` 在板子上要跑 20 秒）40 秒；已经开始
        // 回的（SSE 的分块之间、模型思考时）25 秒。
        uint32_t budget = kIdleMs;
        if (asked && !answered) {
          budget = kResponseWaitMs;
        } else if (answered) {
          budget = kAnswerIdleMs;
        }
        if ((xTaskGetTickCount() - last) * portTICK_PERIOD_MS > budget) break;
      }
      // Nothing else to do this pass: sleep on the wake semaphore, which the
      // tcpip thread gives on every incoming pbuf or close.
      if (!moved) xSemaphoreTake(c->wake, pdMS_TO_TICKS(5));
    }
  }

cleanup:
  // Order matters: detach the callbacks first, then free the pcb, then close the
  // fd - the pump task owns both ends of the pipe until this point.
  if (c->pcb != NULL) {
    LOCK_TCPIP_CORE();
    if (c->pcb != NULL) {
      tcp_arg(c->pcb, NULL);
      tcp_recv(c->pcb, NULL);
      tcp_err(c->pcb, NULL);
      tcp_poll(c->pcb, NULL, 0);
      // abort, not close: tcp_close() on a pcb that still has unacked data
      // returns ERR_MEM and parks the pcb in FIN_WAIT, and its send buffer -
      // 25 KB of a refused upload, copied in with TCP_WRITE_FLAG_COPY - stays
      // pinned until retransmission gives up minutes later. That is the shape
      // of the wedge: heap 6188, largest int 1472, no pbuf, ARP unanswered
      // (2026-12-12, eight uploads in a row left it there). A proxy has no
      // reason to be graceful about a connection it already answered.
      tcp_abort(c->pcb);
      c->pcb = NULL;
    }
    UNLOCK_TCPIP_CORE();
  }
  struct pbuf* rest = NULL;
  while ((rest = pop_pbuf(c)) != NULL) pbuf_free(rest);
  free(up);
  const uint32_t heap_freed = esp_get_free_heap_size();
  close_client(&c->client);
  const uint32_t heap_client = esp_get_free_heap_size();
  // The locks and the struct go back from the tcpip thread: when
  // release_conn_cb() runs, every callback for this connection has returned, so
  // nothing can be waiting on a mutex that no longer exists.
  tcpip_callback_with_block(release_conn_cb, c, 1);
  ESP_LOGW(TAG, "conn done: heap dial %u -> freed %u -> client %u -> release %u",
           (unsigned)heap_dial, (unsigned)heap_freed, (unsigned)heap_client,
           (unsigned)esp_get_free_heap_size());
  --s_clients;
  vTaskDelete(NULL);
}

void port_forward_stats(int* clients, unsigned* opened, unsigned* up, unsigned* down) {
  if (clients != NULL) *clients = s_clients;
  if (opened != NULL) *opened = s_opened;
  if (up != NULL) *up = s_bytes_up;
  if (down != NULL) *down = s_bytes_down;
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
  if (listen(fd, 12) != 0) {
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
    if (s_clients >= kMaxClients || esp_get_free_heap_size() < kMinFreeHeap) {
      // Refusing is honest: the S3 serves one connection at a time anyway and a
      // queue of half-open sockets only hides that from the browser.
      ESP_LOGW(TAG, "busy, %d connection(s) already open, heap %u", s_clients,
               (unsigned)esp_get_free_heap_size());
      close(client);
      continue;
    }
    ++s_clients;
    // How many sockets a real browser keeps open is the number this cap should be
    // sized from; log every new high-water mark instead of guessing again.
    static int peak;
    if (s_clients > peak) {
      peak = s_clients;
      ESP_LOGW(TAG, "clients %d (peak), heap %u", s_clients, (unsigned)esp_get_free_heap_size());
    }
    if (xTaskCreate(forward_task, "fwd", 5120, (void*)(intptr_t)client, 4, NULL) != pdPASS) {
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
