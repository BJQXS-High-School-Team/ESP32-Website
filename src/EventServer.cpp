#include "EventServer.h"

#include <WiFi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "Config.h"
#include "EventBus.h"

// One task per open tab, blocked on the bus, so the board writes the moment
// something happens instead of waking every few seconds to find nothing did.

namespace EventServer {
namespace {

// A page that navigates away leaves the socket half-open for a while; the
// keep-alive tick is what notices, so it must be shorter than the browser's own
// patience but long enough not to wake the CPU for nothing.
constexpr uint32_t kKeepAliveMs = 15000;
constexpr size_t kStackBytes = 4096;

// Six subscriptions exist in the core, but six 4 KB stacks is 24 KB of heap for
// tabs nobody is looking at. Four is more than the three pages that use this.
constexpr uint8_t kMaxStreams = 4;

volatile uint8_t gActive = 0;

// Frames are assembled here, under the bus mutex, and written after it drops.
// A frame is bounded by EVENTBUS_MAX_PAYLOAD plus ~40 bytes of SSE scaffolding,
// so this holds at least four of the largest ones; if a burst does not fit the
// sink refuses and the core keeps the event for the next pass.
constexpr size_t kBatchBytes = 1024;

class ChunkedWriter {
 public:
  explicit ChunkedWriter(WiFiClient& client) : client_(client) {}

  // The status line and headers are NOT chunked - only the body is. Writing the
  // head through write() put a chunk-size line in front of "HTTP/1.1 200 OK",
  // which no client can parse: the bench showed the stream starting with
  // "b7\r\nHTTP/1.1 200 OK", so EventSource never opened and the whole endpoint
  // was dead on the wire while the page looked fine in a fake DOM.
  bool raw(const uint8_t* data, size_t len) { return send(data, len); }

  bool write(const uint8_t* data, size_t len) {
    if (len == 0) return true;
    if (!client_.connected()) return false;
    char head[12];
    const int n = snprintf(head, sizeof(head), "%x\r\n", static_cast<unsigned>(len));
    if (!send(reinterpret_cast<const uint8_t*>(head), static_cast<size_t>(n))) return false;
    if (!send(data, len)) return false;
    return send(reinterpret_cast<const uint8_t*>("\r\n"), 2);
  }

  bool finish() {
    const bool ok = send(reinterpret_cast<const uint8_t*>("0\r\n\r\n"), 5);
    client_.flush();
    return ok;
  }

  bool alive() const { return client_.connected(); }

 private:
  // A full socket buffer must not wedge the caller: the TLS-less portal writes
  // into a small lwIP window, and a page on a sleeping phone will stop reading.
  bool send(const uint8_t* data, size_t len) {
    size_t sent = 0;
    const uint32_t deadline = millis() + 8000;
    while (sent < len) {
      if (!client_.connected()) return false;
      const size_t n = client_.write(data + sent, len - sent);
      if (n == 0) {
        if (static_cast<int32_t>(millis() - deadline) > 0) return false;
        vTaskDelay(pdMS_TO_TICKS(2));
        continue;
      }
      sent += n;
    }
    return true;
  }

  WiFiClient& client_;
};

// State the sink needs during one pump() pass. Lives on the stream task's stack.
struct Batch {
  char bytes[kBatchBytes];
  size_t used;
  size_t events;
};

// Runs with the bus mutex held, so it must not write to the socket and must not
// publish. It only formats.
bool collect(void* ctx, const eventbus_event_t* ev) {
  Batch* batch = static_cast<Batch*>(ctx);
  if (ev == nullptr || batch == nullptr) return false;

  // SSE is line-oriented: a stray CR or LF inside `data:` would end the frame
  // early and the browser would drop the event. Publishers send JSON today and
  // JSON.stringify never emits a raw newline, but the bus is shared and the cost
  // of being wrong here is a silently missing update.
  char payload[EVENTBUS_MAX_PAYLOAD + 1];
  size_t out = 0;
  for (size_t i = 0; i < EVENTBUS_MAX_PAYLOAD && ev->payload[i] != '\0'; ++i) {
    const char c = ev->payload[i];
    payload[out++] = (c == '\r' || c == '\n') ? ' ' : c;
  }
  payload[out] = '\0';

  char frame[EVENTBUS_MAX_PAYLOAD + 64];
  const int n = snprintf(frame, sizeof(frame), "id: %lu\nevent: %s\ndata: %s\n\n",
                         static_cast<unsigned long>(ev->seq),
                         eventbus_topic_name(static_cast<eventbus_topic_t>(ev->topic)), payload);
  if (n <= 0) return false;
  const size_t len = static_cast<size_t>(n);
  if (len >= sizeof(frame) || batch->used + len > sizeof(batch->bytes)) {
    return false;  // retried next pass
  }
  memcpy(batch->bytes + batch->used, frame, len);
  batch->used += len;
  ++batch->events;
  return true;
}

struct Job {
  WiFiClient* client;
  uint32_t fromSeq;
  bool needsRestart;
  // The sink context is fixed when the subscription is created, so the batch it
  // fills has to outlive the loop iteration: it lives here, and every pass
  // clears it before pumping.
  Batch batch;
  // Milliseconds since the last frame went out, so the keep-alive ping keeps its
  // 15 s rhythm even though the wait itself is now sliced into one-second polls.
  uint32_t idleMs;
};

void taskBody(void* arg) {
  Job* job = static_cast<Job*>(arg);
  WiFiClient& client = *job->client;

  String head;
  head.reserve(240);
  head += F("HTTP/1.1 200 OK\r\nServer: esp32-trace\r\n");
  head += F("Content-Type: text/event-stream; charset=utf-8\r\n");
  head += F("Cache-Control: no-store\r\nX-Accel-Buffering: no\r\nConnection: close\r\n");
  head += F("Transfer-Encoding: chunked\r\n\r\n");

  ChunkedWriter out(client);
  bool alive = out.raw(reinterpret_cast<const uint8_t*>(head.c_str()), head.length());

  const uint8_t sub =
      alive ? EventBus::subscribe(EVENT_TOPIC_ALL, job->fromSeq, collect, &job->batch) : 0;
  if (sub == 0) {
    // The table is full: answer with a frame the page already understands rather
    // than a silent stream, so it falls back to its timer.
    const char* refuse = "event: busy\ndata: {\"retry\":true}\n\n";
    out.write(reinterpret_cast<const uint8_t*>(refuse), strlen(refuse));
    out.finish();
    client.stop();
    delete job->client;
    delete job;
    --gActive;
    vTaskDelete(nullptr);
    return;
  }

  if (alive && job->needsRestart) {
    // The browser's Last-Event-ID is older than anything still replayable. Tell
    // it to take a fresh snapshot; without this it would assume it missed
    // nothing and render stale numbers indefinitely.
    const char* restart = "event: restart\ndata: {}\n\n";
    alive = out.write(reinterpret_cast<const uint8_t*>(restart), strlen(restart));
  }

  while (alive) {
    job->batch.used = 0;
    job->batch.events = 0;
    EventBus::pump();
    if (job->batch.events > 0) {
      alive = out.write(reinterpret_cast<const uint8_t*>(job->batch.bytes), job->batch.used);
      continue;
    }
    if (EventBus::backlogFor(sub) > 0) {
      // Events are owed but none fitted in the batch. That cannot happen with the
      // sizes in play (a frame is at most EVENTBUS_MAX_PAYLOAD + 64), so treat it
      // as a signal that something is wrong and retry soon rather than sleep: a
      // 15 s stall here would look like a lost stream.
      vTaskDelay(pdMS_TO_TICKS(10));
      continue;
    }

    // Wait in short slices rather than one long one: a tab that goes away leaves
    // a socket occupied until something writes to it, and lwIP has 16 of them for
    // the whole device. Checking every second reaps a dead peer in about a second
    // instead of fifteen, and the keep-alive frame still goes out only on its own
    // schedule.
    const uint32_t slice = 1000;
    const bool woke = EventBus::waitForWork(slice);
    if (!woke) {
      if (!out.alive()) {
        alive = false;
        break;
      }
      job->idleMs += slice;
      if (job->idleMs >= kKeepAliveMs) {
        job->idleMs = 0;
        // An SSE comment: legal, ignored by the client, and it makes a dead peer
        // visible to the TCP stack instead of leaving a write-only zombie.
        const char* ping = ": ping\n\n";
        alive = out.write(reinterpret_cast<const uint8_t*>(ping), strlen(ping));
      }
    } else {
      job->idleMs = 0;
    }
    if (!out.alive()) alive = false;
  }

  EventBus::unsubscribe(sub);
  out.finish();
  client.stop();
  delete job->client;
  delete job;
  --gActive;
  vTaskDelete(nullptr);
}

}  // namespace

bool streamAsync(WiFiClient* client, const String& lastEventId) {
  if (client == nullptr) return false;
  if (gActive >= kMaxStreams) return false;
  if (!EventBus::begin()) return false;

  uint32_t from = 0;
  if (lastEventId.length() > 0) from = static_cast<uint32_t>(strtoul(lastEventId.c_str(), nullptr, 10));

  Job* job = new Job{client, from, from > 0 && !EventBus::canResume(from), {}, 0};
  if (job == nullptr) return false;
  ++gActive;
  if (xTaskCreatePinnedToCore(taskBody, "events", kStackBytes, job, 1, nullptr, 0) != pdPASS) {
    --gActive;
    delete job;
    return false;
  }
  return true;
}

uint8_t activeStreams() { return gActive; }

}  // namespace EventServer
