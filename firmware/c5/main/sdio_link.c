// SDIO slave transport for the C5.
//
// The C5's SDIO slave pins are hard-wired by the chip's IOMUX slot 0, and this
// board's netlist follows those defaults exactly:
//
//   CLK GPIO9   CMD GPIO10   D0 GPIO8   D1 GPIO7   D2 GPIO14   D3 GPIO13
//
// which is what components/esp_hal_sd/esp32c5/include/soc/sdio_slave_pins.h
// declares for slot 0. There is therefore no GPIO matrix remap here: the driver
// takes no pin arguments at all, it just uses slot 0. Getting these numbers
// wrong is not possible at compile time, which is why the build verifies them
// against soc/sdio_slave_pins.h with a static assert.

#include "sdio_link.h"
#include "sdio_transport.h"

#include <string.h>
#include <stdatomic.h>

#include "sdkconfig.h"

// A disabled Kconfig bool does not emit a CONFIG_* definition.  Keep the
// source buildable in the packet-mode configuration instead of requiring a
// generated sdkconfig.h entry for the false case.
#ifndef CONFIG_C5_SDIO_TX_STREAM
#define CONFIG_C5_SDIO_TX_STREAM 0
#endif

#include "driver/sdio_slave.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "soc/sdio_slave_pins.h"
#include "soc/soc_caps.h"

static const char* TAG = "sdio_link";

// 1: the dev board's wires have no external resistors, so both ends enable their
// own weak pull-ups (~45k) to keep CMD/DAT idling high. 0 (TODO(PCB)): a real board
// carries 10k-47k resistors, and the internal ones in parallel only load the lines
// and eat the margin at high clock. The S3 end has the matching switch:
// SDIO_INTERNAL_PULLUP in include/Config.h.
#ifndef C5_SDIO_INTERNAL_PULLUP
#define C5_SDIO_INTERNAL_PULLUP 1
#endif

// The board's wiring, asserted against the chip defaults so a future chip
// revision with a different slot-0 mapping fails the build instead of failing
// mysteriously on the bench.
_Static_assert(SDIO_SLAVE_SLOT0_IOMUX_PIN_NUM_CLK == 9, "C5 SDIO CLK moved off GPIO9");
_Static_assert(SDIO_SLAVE_SLOT0_IOMUX_PIN_NUM_CMD == 10, "C5 SDIO CMD moved off GPIO10");
_Static_assert(SDIO_SLAVE_SLOT0_IOMUX_PIN_NUM_D0 == 8, "C5 SDIO D0 moved off GPIO8");
_Static_assert(SDIO_SLAVE_SLOT0_IOMUX_PIN_NUM_D1 == 7, "C5 SDIO D1 moved off GPIO7");
_Static_assert(SDIO_SLAVE_SLOT0_IOMUX_PIN_NUM_D2 == 14, "C5 SDIO D2 moved off GPIO14");
_Static_assert(SDIO_SLAVE_SLOT0_IOMUX_PIN_NUM_D3 == 13, "C5 SDIO D3 moved off GPIO13");

// Keep a packed full-MTU Ethernet frame within one DMA RX descriptor.
// The host negotiates this value; 512 remains available for same-board A/B.
#ifndef C5_SDIO_RX_BUFFER_SIZE
#define C5_SDIO_RX_BUFFER_SIZE CONFIG_C5_SDIO_RX_BUFFER_SIZE
#endif
#define LINK_RECV_BUF_SIZE C5_SDIO_RX_BUFFER_SIZE
_Static_assert(LINK_RECV_BUF_SIZE >= 128 && LINK_RECV_BUF_SIZE <= 4092 && LINK_RECV_BUF_SIZE % 4 == 0, "SDIO RX DMA size");
#define LINK_RECV_NUM       16
#define LINK_SEND_QUEUE     12
#define LINK_TX_SLOTS       16
#define LINK_RX_QUEUE_LEN   24
#define LINK_RX_TASK_STACK  4096
#define LINK_RX_TASK_PRIO   8

// Every send buffer handed to the driver stays owned by it until the matching
// sdio_slave_send_get_finished() call, so the pool has to be sized with the
// worst case queue depth in mind (LINK_SEND_QUEUE plus the frames still in flight).
//
// The layout answers a hard requirement of sdio_slave_send_queue(): the pointer it
// is given must be DMA capable AND 32-bit aligned, or it refuses with
// "buffer to send should be DMA capable and 32-bit aligned" (sdio_slave.c:618).
// With data[] first and a trailing bool the stride was 1035 bytes, so every slot
// but the first landed on a misaligned address and the link stayed silent -
// measured 2026-12-07 on the C5 UART: 30 identical refusals in 15 s.
typedef struct {
    uint8_t data[SDIO_DATA_PACKET_MAX] __attribute__((aligned(4)));
    bool in_use;
} __attribute__((aligned(4))) link_tx_slot_t;

#define TX_SLOT_STRIDE_OK (sizeof(link_tx_slot_t) % 4 == 0)
_Static_assert(sizeof(link_tx_slot_t) % 4 == 0, "tx slot stride must keep data[] 4-byte aligned");

static DMA_ATTR uint8_t s_recv_buf[LINK_RECV_NUM][LINK_RECV_BUF_SIZE];
static DMA_ATTR link_tx_slot_t s_tx_slots[LINK_TX_SLOTS];

static QueueHandle_t s_rx_queue;
static TaskHandle_t s_rx_task;
static atomic_bool s_host_ready;
static atomic_bool s_syncing;
static atomic_uint s_senders;
static atomic_bool s_batch_enabled;
static sdio_stream_t s_rx_stream;
static link_counters_t s_counters;
static portMUX_TYPE s_counters_lock = portMUX_INITIALIZER_UNLOCKED;

enum {
    CNT_TX_FRAMES,
    CNT_RX_FRAMES,
    CNT_TX_BYTES,
    CNT_RX_BYTES,
    CNT_TX_DROPPED,
    CNT_RX_DROPPED,
    CNT_BAD_FRAMES,
};

static void counters_bump(int which, uint32_t delta) {
    portENTER_CRITICAL(&s_counters_lock);
    switch (which) {
        case CNT_TX_FRAMES: s_counters.tx_frames += delta; break;
        case CNT_RX_FRAMES: s_counters.rx_frames += delta; break;
        case CNT_TX_BYTES: s_counters.tx_bytes += delta; break;
        case CNT_RX_BYTES: s_counters.rx_bytes += delta; break;
        case CNT_TX_DROPPED: s_counters.tx_dropped += delta; break;
        case CNT_RX_DROPPED: s_counters.rx_dropped += delta; break;
        case CNT_BAD_FRAMES: s_counters.bad_frames += delta; break;
        default: break;
    }
    portEXIT_CRITICAL(&s_counters_lock);
}

void link_get_counters(link_counters_t* out) {
    portENTER_CRITICAL(&s_counters_lock);
    *out = s_counters;
    portEXIT_CRITICAL(&s_counters_lock);
}

bool link_host_ready(void) { return s_host_ready; }
void link_set_host_ready(bool ready) {
    // Only opt in after a new host explicitly acknowledges stream-safe framing.
    atomic_store(&s_batch_enabled,ready &&
        sdio_slave_read_reg(SDIO_HOST_BATCH_REG)==SDIO_HOST_BATCH_ENABLE);
    atomic_store(&s_host_ready,ready);
}
bool link_batch_enabled(void) { return atomic_load(&s_batch_enabled); }

QueueHandle_t link_rx_queue(void) { return s_rx_queue; }

// --- transmit -------------------------------------------------------------

static portMUX_TYPE s_slot_lock = portMUX_INITIALIZER_UNLOCKED;

static link_tx_slot_t* slot_acquire(bool control) {
    link_tx_slot_t* result = NULL;
    portENTER_CRITICAL(&s_slot_lock);
    for (int i = 0; i < (control ? LINK_TX_SLOTS : LINK_TX_SLOTS-2); ++i) {
        if (!s_tx_slots[i].in_use) {
            s_tx_slots[i].in_use = true;
            result = &s_tx_slots[i];
            break;
        }
    }
    portEXIT_CRITICAL(&s_slot_lock);
    return result;
}

static void slot_release(void* arg) {
    link_tx_slot_t* slot = (link_tx_slot_t*)arg;
    if (!slot) return;
    portENTER_CRITICAL(&s_slot_lock);
    slot->in_use = false;
    portEXIT_CRITICAL(&s_slot_lock);
}

// Returns finished send slots to the pool. Called from the send path and from
// the receive task, so a link that goes quiet still frees its buffers.
static void reclaim_sent(void) {
    for (;;) {
        void* arg = NULL;
        if (sdio_slave_send_get_finished(&arg, 0) != ESP_OK) return;
        slot_release(arg);
    }
}

// Count only calls inside the driver. Do not block the TCP/IP thread
// behind a control sender waiting for a descriptor.
static esp_err_t submit(link_tx_slot_t* slot, size_t bytes, TickType_t wait) {
    atomic_fetch_add(&s_senders,1);
    esp_err_t ret = atomic_load(&s_syncing) ? ESP_ERR_INVALID_STATE :
                    sdio_slave_send_queue(slot->data, bytes, slot, wait);
    atomic_fetch_sub(&s_senders,1);
    return ret;
}

esp_err_t link_send_msg(uint8_t* scratch, size_t scratch_cap, uint8_t type, uint16_t seq,
                        const void* payload, size_t payload_len, uint32_t wait_ms) {
    if (scratch == NULL) return ESP_ERR_INVALID_ARG;

    reclaim_sent();

    // Encode straight into scratch first: a payload that does not fit is
    // rejected without consuming a DMA slot.
    const size_t frame_len = proto_encode(scratch, scratch_cap, type, seq, payload, payload_len);
    if (frame_len == 0) return ESP_ERR_INVALID_SIZE;

    // A full DMA pool used to skip the driver's queue timeout entirely.
    // Bound the combined wait for a free slot and enqueue. Only the command
    // dispatcher may sleep here, never the Wi-Fi RX or log forwarding path.
    TickType_t wait = pdMS_TO_TICKS(wait_ms);
    link_tx_slot_t* slot = slot_acquire(type != PROTO_MSG_DATA);
    if (!slot && (type == PROTO_MSG_EVT_SCAN || type == PROTO_MSG_ACK)) {
        const TickType_t start = xTaskGetTickCount();
        const TickType_t limit = wait;
        while (!slot && wait) {
            vTaskDelay(1);
            reclaim_sent();
            slot = slot_acquire(type != PROTO_MSG_DATA);
            const TickType_t elapsed = xTaskGetTickCount() - start;
            wait = elapsed >= limit ? 0 : limit - elapsed;
        }
    }
    if (slot == NULL) {
        counters_bump(CNT_TX_DROPPED, 1);
        return ESP_ERR_NO_MEM;
    }
    memcpy(slot->data, scratch, frame_len);

    // ESSL pads to a 4-byte boundary on its own, but a length that is already a
    // multiple of four keeps every transaction on the fast path.
    const size_t padded = (frame_len + 3u) & ~(size_t)3u;
    memset(slot->data + frame_len, 0, padded - frame_len);
    const esp_err_t err = submit(slot, padded, wait);
    if (err != ESP_OK) {
        slot_release(slot);
        counters_bump(CNT_TX_DROPPED, 1);
        return err;
    }
    counters_bump(CNT_TX_FRAMES, 1);
    counters_bump(CNT_TX_BYTES, (uint32_t)padded);
    return ESP_OK;
}

// --- receive --------------------------------------------------------------

// DMA descriptors are returned immediately after feeding the stream. No chain
// has to remain reserved while the next part of a large host batch arrives.
static bool deliver_frame(void* context,const uint8_t* data,size_t len) {
    (void)context;
    uint8_t type=0; uint16_t seq=0;
    if(!proto_decode(data,len,&type,&seq,NULL,NULL)) {
        counters_bump(CNT_BAD_FRAMES,1); return false;
    }
    link_frame_t frame;
    frame.type=type; frame.seq=seq; frame.len=(uint16_t)len;
    memcpy(frame.data,data,len);
    if(xQueueSend(s_rx_queue,&frame,0)!=pdTRUE) counters_bump(CNT_RX_DROPPED,1);
    else { counters_bump(CNT_RX_FRAMES,1); counters_bump(CNT_RX_BYTES,(uint32_t)len); }
    return true;
}
static void sync_host(void) {
    atomic_store(&s_syncing,true);
    link_set_host_ready(false);
    while (atomic_load(&s_senders)) vTaskDelay(1);
    sdio_slave_stop();
    esp_err_t err = sdio_slave_reset();
    reclaim_sent();
    sdio_stream_reset(&s_rx_stream);
    sdio_slave_write_reg(SDIO_HOST_BATCH_REG,0);
    if (err==ESP_OK) err=sdio_slave_start();
    atomic_store(&s_syncing,false);
    sdio_slave_write_reg(SDIO_SYNC_REG,err==ESP_OK ? SDIO_SYNC_ACK : 0);
    ESP_LOGI(TAG,"SDIO epoch: %s",esp_err_to_name(err));
}

static void link_rx_task(void* arg) {
    (void)arg;
    TickType_t last_yield=xTaskGetTickCount();
    for(;;) {
        if (sdio_slave_read_reg(SDIO_SYNC_REG)==SDIO_SYNC_REQUEST) sync_host();
        sdio_slave_buf_handle_t handle=NULL;
        esp_err_t err=sdio_slave_recv_packet(&handle,pdMS_TO_TICKS(20));
        if(err==ESP_ERR_TIMEOUT) { reclaim_sent(); continue; }
        if(err!=ESP_OK && err!=ESP_ERR_NOT_FINISHED) {
            counters_bump(CNT_RX_DROPPED,1); sdio_stream_reset(&s_rx_stream); continue;
        }
        size_t len=0;
        uint8_t* bytes=sdio_slave_recv_get_buf(handle,&len);
        if(bytes && len) sdio_stream_feed(&s_rx_stream,bytes,len,deliver_frame,NULL);
        if(sdio_slave_recv_load_buf(handle)!=ESP_OK) counters_bump(CNT_RX_DROPPED,1);
        reclaim_sent();
        // Return DMA ownership before yielding; permit idle/watchdog progress
        // even when host traffic never lets the receive queue empty.
        if(xTaskGetTickCount()-last_yield>=pdMS_TO_TICKS(20)) {
            vTaskDelay(1); last_yield=xTaskGetTickCount();
        }
    }
}

// One complete Ethernet packet owns a DMA slot until the S3 reads both of its
// existing protocol fragments. A busy queue can no longer send half a packet.
esp_err_t link_send_ethernet(const uint8_t* frame,size_t len,uint16_t packet_id) {
    if(!link_host_ready() || !link_batch_enabled()) return ESP_ERR_INVALID_STATE;
    reclaim_sent();
    link_tx_slot_t* slot=slot_acquire(false);
    if(!slot) { counters_bump(CNT_TX_DROPPED,1); return ESP_ERR_NO_MEM; }
    size_t n=sdio_pack_data(slot->data,sizeof slot->data,packet_id,frame,len);
    if(!n) { slot_release(slot); return ESP_ERR_INVALID_SIZE; }
    esp_err_t err=submit(slot,n,0);
    if(err!=ESP_OK) { slot_release(slot); counters_bump(CNT_TX_DROPPED,1); return err; }
    counters_bump(CNT_TX_FRAMES,1); counters_bump(CNT_TX_BYTES,(uint32_t)n);
    return ESP_OK;
}

// --- init -----------------------------------------------------------------

esp_err_t link_init(void) {
    s_rx_queue = xQueueCreate(LINK_RX_QUEUE_LEN, sizeof(link_frame_t));
    if (s_rx_queue == NULL) return ESP_ERR_NO_MEM;

    sdio_slave_config_t config = {
        // NSEND_PSAMPLE, not PSEND_PSAMPLE: the slave samples the host's data on the
    // negative edge. With PSEND_PSAMPLE the host read our frames fine (reads only
    // need the slave to drive at the right time) but every host->slave write came
    // back ESP_ERR_INVALID_CRC / ESP_ERR_TIMEOUT - measured 2026-12-07 at both
    // 10 MHz 4-bit and 1 MHz 4-bit, so it was not a speed limit. A one-directional
    // failure like that is a sampling-edge mismatch, not a wiring fault: the same
    // wires carry our traffic perfectly in the other direction.
    .timing = SDIO_SLAVE_TIMING_NSEND_PSAMPLE,
        // Packet mode advertises only one queued slot at a time. Stream mode
        // allows the host to amortize CMD53/ISR overhead across an RX burst;
        // protocol frame boundaries are recovered by sdio_stream_feed().
        .sending_mode = CONFIG_C5_SDIO_TX_STREAM ? SDIO_SLAVE_SEND_STREAM : SDIO_SLAVE_SEND_PACKET,
        // Twice our own slot count on purpose. The driver pushes one entry per
        // finished buffer into a return queue of this depth, and the host does
        // occasionally abort a whole batch at once (it resets the card when the
        // S3 reboots). With the depth equal to the slot count such a burst has
        // nowhere to go and the ISR asserts: `assert failed: sdio_intr_send
        // sdio_slave.c:598 (ret == pdTRUE)` -> `rst:0xc (SW_CPU)`, measured
        // 2026-12-12 while the test sweep was uploading a package. The extra
        // descriptors cost a few hundred bytes of internal RAM; the alternative
        // was a coprocessor that reboots when its partner does.
        .send_queue_size = LINK_SEND_QUEUE * 2,
        .recv_buffer_size = LINK_RECV_BUF_SIZE,
        .event_cb = NULL,
        // Dev-board bring-up only: with no external resistors the bus floats and the
        // slave never answers (measured 2026-12-07: without this flag the S3 sat at
        // `sdmmc_init_ocr: send_op_cond (1) returned 0x107`; with it, 4-bit enumerated
        // from 1 MHz to 40 MHz).
        //
        // TODO(PCB): turn this OFF on the finished board. A PCB carries real pull-ups
        // on CMD/DAT (10k-47k), and the internal ones (~45k) then just sit in parallel
        // with them, loading the lines and eating the margin at 40 MHz. Same on the S3
        // side: drop SDMMC_SLOT_FLAG_INTERNAL_PULLUP in src/C5Link.cpp.
        // Flip C5_SDIO_INTERNAL_PULLUP to 0 (top of this file) once the board
        // has real pull-ups; nothing else needs to change. HIGH_SPEED is 0 in
        // this IDF version and stays here as documentation of intent.
        .flags = SDIO_SLAVE_FLAG_HIGH_SPEED |
                 (C5_SDIO_INTERNAL_PULLUP ? SDIO_SLAVE_FLAG_INTERNAL_PULLUP : 0),
    };

    esp_err_t err = sdio_slave_initialize(&config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "sdio_slave_initialize failed: %s", esp_err_to_name(err));
        return err;
    }

    for (int i = 0; i < LINK_RECV_NUM; ++i) {
        sdio_slave_buf_handle_t handle = sdio_slave_recv_register_buf(s_recv_buf[i]);
        if (handle == NULL) return ESP_ERR_NO_MEM;
        err = sdio_slave_recv_load_buf(handle);
        if (err != ESP_OK) return err;
    }

    // Only the "new packet" source is needed: the data path is driven by packet
    // arrival, not by a general purpose interrupt, so control traffic cannot be
    // starved by an interrupt storm.
    sdio_slave_set_host_intena(SDIO_SLAVE_HOSTINT_SEND_NEW_PACKET);

    const sdio_caps_t caps={LINK_RECV_BUF_SIZE,LINK_RECV_NUM,
        SDIO_FEATURE_BATCH | SDIO_FEATURE_RESYNC | (CONFIG_C5_SDIO_TX_STREAM ? SDIO_FEATURE_STREAM : 0)};
    uint8_t capability[SDIO_CAPS_BYTES];
    sdio_caps_encode(capability,&caps);
    ESP_ERROR_CHECK(sdio_slave_write_reg(SDIO_HOST_BATCH_REG,0));
    ESP_ERROR_CHECK(sdio_slave_write_reg(SDIO_SYNC_REG,0));
    // Commit the magic last so a host never accepts a partially written record.
    for(int i=SDIO_CAPS_BYTES-1;i>=0;--i)
        ESP_ERROR_CHECK(sdio_slave_write_reg(SDIO_CAPS_REG+i,capability[i]));
    sdio_stream_reset(&s_rx_stream);
    err = sdio_slave_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "sdio_slave_start failed: %s", esp_err_to_name(err));
        return err;
    }

    if (xTaskCreate(link_rx_task, "sdio_rx", LINK_RX_TASK_STACK, NULL, LINK_RX_TASK_PRIO,
                    &s_rx_task) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }

    // The bus width is the host's call: the S3 climbs 1-bit first and only goes
    // to 4-bit when the wiring cooperates, so this line reports the pins it was
    // given and leaves the width to `c5link` on the host side.
    ESP_LOGI(TAG, "slave up: CLK=%d CMD=%d D0=%d D1=%d D2=%d D3=%d, rx_buf=%d x%d, tx=%s",
             SDIO_SLAVE_SLOT0_IOMUX_PIN_NUM_CLK, SDIO_SLAVE_SLOT0_IOMUX_PIN_NUM_CMD,
             SDIO_SLAVE_SLOT0_IOMUX_PIN_NUM_D0, SDIO_SLAVE_SLOT0_IOMUX_PIN_NUM_D1,
             SDIO_SLAVE_SLOT0_IOMUX_PIN_NUM_D2, SDIO_SLAVE_SLOT0_IOMUX_PIN_NUM_D3,
             LINK_RECV_BUF_SIZE, LINK_RECV_NUM, CONFIG_C5_SDIO_TX_STREAM ? "stream" : "packet");
    return ESP_OK;
}
