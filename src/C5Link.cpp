#include "C5Link.h"
#include "AiClient.h"

#include <driver/gpio.h>
// sdmmc_defs.h 才有 CCCR 的寄存器号（SD_IO_CCCR_FN_ENABLE 等）；sdmmc_cmd.h
// 只带类型定义，见该头文件里唯一一行 #include "sd_protocol_types.h"。
#include <driver/sdmmc_defs.h>
#include <driver/sdmmc_host.h>
#include <esp_err.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <sdmmc_cmd.h>

// ESSL by relative path, not by -I order, and wrapped in extern "C" locally.
//
// Two separate traps, both worth a line of explanation:
//
// 1. The ESP32-S3 has no SDIO *slave* block, so neither shipped copy of the
//    driver has a usable SDIO backend: the Arduino package's prebuilt
//    libesp_serial_slave_link.a contains an empty essl_sdio.c.obj, and ESP-IDF
//    4.4.7 guards the whole of essl_sdio.c with #if SOC_SDIO_SLAVE_SUPPORTED.
//    The backend therefore comes from vendor/essl/, and the path has to be
//    spelled out here rather than placed on the -I list, because PlatformIO
//    applies the project's build_flags to the vendored ESP-IDF sources as well
//    and the 5.5 headers make the 4.4.7 component's essl.c stop compiling.
//
// 2. The 4.4.7 header carries no extern "C" guard (it is a C-only component and
//    older ESP-IDF did not bother). If this translation unit picks it up, the
//    references come out mangled - _Z16essl_send_packetP10essl_dev_tPKvjj - and
//    the linker cannot find them in the C archive. The body below is C names
//    only, and the wrapper is legal even where the header has a guard of its own.
extern "C" {
#include "../../vendor/essl/include/esp_serial_slave_link/essl.h"
#include "../../vendor/essl/include/esp_serial_slave_link/essl_sdio.h"
}

#include "EventBus.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "CaptureLog.h"

// The wire half of the C5 link.
//
// The interesting design choice here is the split: this file only moves byte
// strings and pulses a pin, while every decision (when to probe, when to give
// up, how far to back off) lives in protocol/c5link_core.c where a PC test can
// drive it. That is not tidiness for its own sake - a handshake bug that only
// shows up when the C5 reboots mid-session is close to impossible to debug with
// a scope, and trivial to reproduce with a fake clock.
//
// SDMMC host, not SPI: the C5's SDIO slave is fixed at 4-bit SD mode, and the
// S3 has a real SDMMC host. Using SPI mode would mean repurposing the slave as
// an SPI peripheral just to make the host side easier, and the ESP-IDF ESSL
// layer would not apply.

namespace {

// The clock ladder, low to high. 40 MHz is the SDIO "high speed" ceiling and what
// the C5 slave advertises, but this board's link runs over dupont wires: at 40 MHz
// one round trip no longer fits inside a clock period and the card never leaves
// identification. So start at 1 MHz - which any two grounded pins will do - and
// climb until a rung fails, keeping the last one that worked.
//
// The first rung also runs 1-bit: if the link cannot manage 1 MHz on a single data
// line, the fault is wiring or reset order, not speed or width, and the log says
// that instead of blaming the clock.
// 400 kHz is the host driver's floor and the right first rung for two bare dev
// boards joined by dupont wires: nothing rings at 400 kHz, and the slave samples
// on a slow edge, so a link that cannot answer here has a wiring fault, not a
// timing one. 1 MHz is where the benchmark used to start.
// Each rung is a clock and a bus width. 1 MHz first is the operator's rule (dupont
// wires are not 40 MHz cable); 1-bit comes before 4-bit on that same clock because
// it is the only way to tell "the command line is bad" apart from "the data lines
// are bad" - if 1-bit fails on a clock where 4-bit passed card init, the fault is
// in D1..D3, not in the clock.
static const struct { int khz; int width; } kSdioLadder[] = {
    {1000, 1}, {1000, 4}, {4000, 4}, {10000, 4}, {20000, 4}, {40000, 4},
};
constexpr size_t kSdioLadderCount = sizeof(kSdioLadder) / sizeof(kSdioLadder[0]);
// 32 reads in a row that time out: at a 20 ms poll and one 120 ms driver timeout
// each, that is about four seconds of a link that is up and saying nothing.
constexpr uint16_t kRecvFailLimit = 32;
// Time the C5 needs from reset release to its first SDIO transaction. Its
// bootloader runs before app_main, so this is boot time, not link time.
constexpr uint32_t kResetHoldMs = 20;
// 2200 ms, not 1200: at 1200 the very first rung came back ESP_ERR_INVALID_RESPONSE
// (the C5 was still in its bootloader), the link only came up on the second rung,
// and that made the first failure look like a wiring fault instead of a timing one.
constexpr uint32_t kBootWaitMs = 2200;
// Three ticks is enough to catch a C5 that was slow to boot; more than that is
// just poking a bus that is not connected.
constexpr uint8_t kLadderTries = 3;

// Off by default, and that is a measured decision rather than caution: on this bench
// every rung times out, and a timed-out rung starves IDLE0 long enough for the task
// watchdog to reboot the board. /api/c5/probe still runs the whole ladder on demand.
constexpr bool kAutoProbe = false;

// essl_send_packet() splits anything larger than the slave's receive buffer
// into several packets itself, so sends just need a bounded wait.
constexpr uint32_t kSendWaitMs = 100;
constexpr uint32_t kRecvWaitMs = 0;  // polled: never block the link task

// CCCR 里 function 1 的那一位（FN_ENABLE / FN_READY 都用 bit1）。
// 和 ESSL 自己的定义一致：vendor/essl/essl_sdio.c:40 FUNC1_EN_MASK (BIT(1))。
constexpr uint8_t kCccrFn1Bit = 1u << 1;
// FN_READY 的等待上限。C5 在 sdio_slave_start() 里就把这一位拉起来了
// （esp-idf/components/esp_driver_sdio/src/sdio_slave.c:438 ->
// hal/esp32c5/include/hal/sdio_slave_ll.h:192 sdio_ioready1 = 1），所以正常
// 情况第一次读就是 1；50 x 10 ms 只是给"从机比主机慢半拍"留余量，不是常态。
constexpr int kFnReadyTries = 50;
constexpr uint32_t kFnReadyStepMs = 10;
// function 1 的块大小。ESSL 取包/发包时按 512 字节切块（vendor/essl/essl_sdio.c:295
// 和 :340 都写死 512），这里跟它对齐，读回值只记日志。
constexpr uint16_t kFn1BlockSize = 512;

}  // namespace

// --- bridge callbacks ------------------------------------------------------

int c5linkBridgeSend(void* ctx, const uint8_t* frame, size_t len) {
    return static_cast<C5Link*>(ctx)->rawSend(frame, len);
}
void c5linkBridgeReset(void* ctx) { static_cast<C5Link*>(ctx)->rawReset(); }
void c5linkBridgeState(void*, c5link_state_t from, c5link_state_t to) {
    // The link is the one thing on this board whose state changes without any
    // request causing it, so it is what the event bus is really for: the page
    // learns about a dropped uplink the moment it happens instead of up to five
    // seconds later when its timer fires.
    char payload[64];
    snprintf(payload, sizeof(payload), "{\"from\":\"%s\",\"to\":\"%s\"}",
             c5link_state_name(from), c5link_state_name(to));
    EventBus::publish(EVENT_TOPIC_LINK, payload, strlen(payload));
}
void c5linkBridgeEvent(void* ctx, const c5link_event_t* ev) {
    static_cast<C5Link*>(ctx)->handleEvent(ev);
}

C5Link& C5Link::instance() {
    static C5Link link;
    return link;
}

uint32_t C5Link::nowMs() { return static_cast<uint32_t>(millis()); }

void C5Link::logLine(const char* fmt, ...) {
    if (log_ == nullptr) return;
    char buf[160];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    log_->add(CAP_HTTP, String("c5link"), String("sdio"), 0, String(buf), 0);
}

// --- lifecycle -------------------------------------------------------------

void C5Link::begin(CaptureLog* log) {
    log_ = log;
    if (started_) {
        last_result_ = kAlreadyStarted;
        return;
    }

    // The C5 is held in reset until the S3 is ready for it: releasing it before
    // the SDMMC host exists would let it start announcing itself into a bus
    // nobody is sampling.
    if (PIN_C5_RESET >= 0) {
        pinMode(PIN_C5_RESET, OUTPUT);
        digitalWrite(PIN_C5_RESET, LOW);
    }

    last_result_ = tryStart();
    if (last_result_ == kOk) {
        started_ = true;
        c5link_ops_t ops{};
        ops.send = c5linkBridgeSend;
        ops.reset = c5linkBridgeReset;
        ops.on_state = c5linkBridgeState;
        ops.on_event = c5linkBridgeEvent;
        ops.ctx = this;
        c5link_init(&core_, &ops, nowMs());
        logLine("sdio host up, waiting for the C5");
    } else {
        // No C5 (or no wiring): the retry timer lets a board that was powered up
        // without the coprocessor recover once the part is fitted, without needing a
        // reflash. The interval doubles because a bus that timed out once will time
        // out again a second later, and after kLadderTries the timer stops: an absent
        // coprocessor is a wiring question, and a person who has just changed the
        // wiring runs /api/c5/probe anyway.
        ++ladder_fails_;
        next_retry_ms_ = nowMs() + retry_ms_;
        if (retry_ms_ < 600000) {
            retry_ms_ *= 2;
            if (retry_ms_ > 600000) retry_ms_ = 600000;
        }
        if (ladder_fails_ >= kLadderTries) {
            next_retry_ms_ = nowMs() + 0x7FFFFFFFu;  // stop; a reboot or a probe resumes
            logLine("sdio: %u ladders failed, giving up until reboot or /api/c5/probe",
                    static_cast<unsigned>(ladder_fails_));
        }
        // Log the first failure and any change of result code, not every retry:
        // an unwired bench retries forever, and 6 s of "tool result" noise buries
        // the agent lines the capture is being taken for. The counters in
        // /api/status still show it is still trying.
        if (last_result_ != logged_result_) {
            logged_result_ = last_result_;
            logLine("sdio host failed (%u), retry in %u s", static_cast<unsigned>(last_result_),
                    static_cast<unsigned>(retry_ms_ / 1000));
        } else {
            ++quiet_retries_;
        }
    }
}

// Read the six link lines as inputs and report them. With a pull-UP, a line that
// reads 0 is being held low by the other end (a slave holding CMD, or a wire shorted
// to ground). With a pull-DOWN, a line that still reads 1 has a pull-up behind it -
// i.e. the coprocessor's SDIO block is alive and pulling its own side up. That second
// reading is the one that tells "no wire" from "coprocessor not running", which no
// amount of speeding up or slowing down the clock can answer.
String C5Link::senseBus(const char* mode) {
    static const int pins[] = {PIN_SDIO_CLK, PIN_SDIO_CMD, PIN_SDIO_D0,
                               PIN_SDIO_D1,  PIN_SDIO_D2,  PIN_SDIO_D3};
    const bool down = (mode != nullptr) && (strcmp(mode, "down") == 0);
    char levels[8];
    for (size_t i = 0; i < sizeof(pins) / sizeof(pins[0]); ++i) {
        pinMode(static_cast<uint8_t>(pins[i]), down ? INPUT_PULLDOWN : INPUT_PULLUP);
        levels[i] = digitalRead(static_cast<uint8_t>(pins[i])) ? '1' : '0';
    }
    levels[sizeof(pins) / sizeof(pins[0])] = '\0';
    logLine("bus sense (%s) CLK CMD D0 D1 D2 D3 = %s", down ? "pull-down" : "pull-up",
            levels);
    Serial.printf("[c5] bus sense (%s) CLK=%c CMD=%c D0=%c D1=%c D2=%c D3=%c\n",
                  down ? "down" : "up", levels[0], levels[1], levels[2], levels[3],
                  levels[4], levels[5]);
    // Leave the lines undriven afterwards: the sense is diagnostic, and a pull-down
    // left behind on CMD makes the next card init answer garbage instead of nothing.
    for (size_t i = 0; i < sizeof(pins) / sizeof(pins[0]); ++i) {
        pinMode(static_cast<uint8_t>(pins[i]), INPUT);
    }
    return String(levels);
}

// --- SDIO function 1 ------------------------------------------------------
//
// 枚举通过只证明 function 0 能通：sdmmc_card_init() 的流程是 CMD5 / CMD3 / CMD7
// 加 CCCR 上的 CMD52，最后一次总线动作是切 4-bit 那条 CMD52
// （esp-idf/components/sdmmc/sdmmc_init.c:151 sdmmc_init_io_bus_width），
// 一条 CMD53 都没有发过。
//
// 数据面走的是 function 1，而 function 1 必须由主机自己到 CCCR 里打开。ESP-IDF
// 把这几步放在 essl_init() -> essl_sdio_init() 里（vendor/essl/essl_sdio.c:146），
// 官方文档也把它列成从机初始化的第 8 步
// （docs/en/api-reference/protocols/esp_sdio_slave_protocol.rst：
// "Enable func1: CMD52 (Write 0x02 = 0x02)"）。这一步在本工程里从来没有被调用过，
// 于是 CCCR FN_ENABLE 的 bit1 一直是 0，FBR 里 function 1 的块大小也没人设，
// 表现就是第一条 CMD53 读 PKT_LEN（vendor/essl/essl_sdio.c:404）回来 0x107。
//
// 为什么不直接调 essl_init()：它在等 FN_READY 的地方是一个没有超时的 while
// （vendor/essl/essl_sdio.c:175-181），并且设块大小那几步用 ESP_ERROR_CHECK 包着
// （:220-245）。从机没准备好，前者把调用它的网络任务永久挂死，后者直接 abort
// 整块板子。这里把同样的几步重写一遍：有超时、有日志、失败只返回 false。
bool C5Link::openFunction1(void* card_ptr) {
    sdmmc_card_t* card = static_cast<sdmmc_card_t*>(card_ptr);

    uint8_t fn_enable = 0;
    esp_err_t err = sdmmc_io_read_byte(card, 0, SD_IO_CCCR_FN_ENABLE, &fn_enable);
    if (err != ESP_OK) {
        logLine("sdio fn1: read CCCR 0x02: %s", esp_err_to_name(err));
        return false;
    }
    uint8_t fn_ready = 0;
    err = sdmmc_io_read_byte(card, 0, SD_IO_CCCR_FN_READY, &fn_ready);
    if (err != ESP_OK) {
        logLine("sdio fn1: read CCCR 0x03: %s", esp_err_to_name(err));
        return false;
    }

    // 打开 function 1。就是这一条 CMD52 一直是缺的。
    err = sdmmc_io_write_byte(card, 0, SD_IO_CCCR_FN_ENABLE,
                              static_cast<uint8_t>(fn_enable | kCccrFn1Bit), &fn_enable);
    if (err != ESP_OK) {
        logLine("sdio fn1: write CCCR 0x02: %s", esp_err_to_name(err));
        return false;
    }

    // 等从机把 FN_READY 的 bit1 拉起来（有上限，理由见上面的注释）。
    for (int i = 0; i < kFnReadyTries && (fn_ready & kCccrFn1Bit) == 0; ++i) {
        vTaskDelay(pdMS_TO_TICKS(kFnReadyStepMs));
        err = sdmmc_io_read_byte(card, 0, SD_IO_CCCR_FN_READY, &fn_ready);
        if (err != ESP_OK) {
            logLine("sdio fn1: read CCCR 0x03: %s", esp_err_to_name(err));
            return false;
        }
    }
    if ((fn_ready & kCccrFn1Bit) == 0) {
        // 从机没举旗：后面每条 CMD53 都会 0x107，与其等 poll() 攒够 32 次失败，
        // 不如在这里就把原因写清楚。
        logLine("sdio fn1: FN_READY stayed 0x%02x", fn_ready);
        return false;
    }

    // function 1 的块大小。写失败不算致命：从机那边的 128 字节缓冲跟块大小无关，
    // 只影响主机这边的切块方式，所以这里只看读回值，不改流程。
    const uint32_t fbr_l = SD_IO_FBR_START * 1 + SD_IO_CCCR_BLKSIZEL;
    const uint32_t fbr_h = SD_IO_FBR_START * 1 + SD_IO_CCCR_BLKSIZEH;
    sdmmc_io_write_byte(card, 0, fbr_l, static_cast<uint8_t>(kFn1BlockSize & 0xFF), nullptr);
    sdmmc_io_write_byte(card, 0, fbr_h, static_cast<uint8_t>(kFn1BlockSize >> 8), nullptr);
    uint8_t bs_l = 0;
    uint8_t bs_h = 0;
    sdmmc_io_read_byte(card, 0, fbr_l, &bs_l);
    sdmmc_io_read_byte(card, 0, fbr_h, &bs_h);

    logLine("sdio fn1: CCCR 0x02=0x%02x 0x03=0x%02x block=%u", fn_enable, fn_ready,
            static_cast<unsigned>(bs_l | (static_cast<unsigned>(bs_h) << 8)));
    return true;
}

C5Link::BeginResult C5Link::tryStart() {
    // One reset for the whole ladder: the C5's bootloader has to finish before the
    // first command, and it does not care how many host attempts follow.
    bool released = false;

    for (size_t rung = 0; rung < kSdioLadderCount; ++rung) {
        const int khz = kSdioLadder[rung].khz;
        const int width = kSdioLadder[rung].width;

        sdmmc_host_t host = SDMMC_HOST_DEFAULT();
        host.flags = (width == 1) ? SDMMC_HOST_FLAG_1BIT : SDMMC_HOST_FLAG_4BIT;
        host.max_freq_khz = khz;
        host.slot = SDMMC_HOST_SLOT_1;

        sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
        slot.clk = static_cast<gpio_num_t>(PIN_SDIO_CLK);
        slot.cmd = static_cast<gpio_num_t>(PIN_SDIO_CMD);
        slot.d0 = static_cast<gpio_num_t>(PIN_SDIO_D0);
        slot.d1 = static_cast<gpio_num_t>(PIN_SDIO_D1);
        slot.d2 = static_cast<gpio_num_t>(PIN_SDIO_D2);
        slot.d3 = static_cast<gpio_num_t>(PIN_SDIO_D3);
        slot.width = width;
        // Pull-ups ON. SDIO expects CMD and DAT to idle high, and this link runs over
        // dupont wires with no external resistors: with the host's weak internal
        // pull-ups disabled (what this used to do) nothing holds the bus high and the
        // slave's answer has nothing to pull against. 45 kOhm in parallel with any
        // pull-ups the slave has is not a conflict, it is margin.
        slot.flags = SDMMC_SLOT_FLAG_INTERNAL_PULLUP;

        esp_err_t err = host.init();
        if (err != ESP_OK) {
            // sdmmc_host_init_slot() cannot succeed before the host controller
            // exists, and IDF deliberately does not call host.init() for you: the
            // driver struct carries the function pointer so the caller sequences
            // the two calls. Skipping it made every attempt answer
            // ESP_ERR_INVALID_STATE and the link never opened at all.
            logLine("sdmmc_host_init: %s", esp_err_to_name(err));
            return kHostInitFailed;
        }

        err = sdmmc_host_init_slot(host.slot, &slot);
        if (err != ESP_OK) {
            logLine("sdmmc_host_init_slot @%d kHz: %s", khz, esp_err_to_name(err));
            host.deinit();
            return kHostInitFailed;
        }

        if (!released) {
            released = true;
            if (PIN_C5_RESET >= 0) {
                delay(kResetHoldMs);
                digitalWrite(PIN_C5_RESET, HIGH);
                delay(kBootWaitMs);
            }
            // One sense per ladder, with pull-ups: the pull-down reading belongs to
            // the probe, where it can be compared with the C5 held in reset.
            senseBus("up");
        }

        sdmmc_card_t* card = static_cast<sdmmc_card_t*>(calloc(1, sizeof(sdmmc_card_t)));
        if (card == nullptr) {
            host.deinit();
            return kCardInitFailed;
        }
        err = sdmmc_card_init(&host, card);
        if (err != ESP_OK) {
            // A failed rung is information, not a verdict: log the clock, the width
            // and the IDF sentence, then try the next speed up.
            logLine("sdmmc_card_init @%d kHz %d-bit: %s", khz, width, esp_err_to_name(err));
            Serial.printf("[c5] sdmmc_card_init @%d kHz %d-bit: %s\n", khz, width,
                          esp_err_to_name(err));
            free(card);
            host.deinit();
            continue;
        }

        essl_sdio_config_t cfg{};
        cfg.card = card;
        cfg.recv_buffer_size = C5_SDIO_RECV_BUF;
        essl_handle_t handle = nullptr;
        err = essl_sdio_init_dev(&handle, &cfg);
        if (err != ESP_OK) {
            logLine("essl_sdio_init_dev @%d kHz: %s", khz, esp_err_to_name(err));
            free(card);
            host.deinit();
            return kEsslInitFailed;
        }
        essl_ = handle;
        card_ = card;
        sdio_khz_ = khz;
        sdio_width_ = width;

        // 枚举只是 function 0 的事。数据面在 function 1，不打开它，poll() 里
        // 每一条 essl_get_packet() 都会在 sdmmc_io_rw_extended 上回 0x107。
        if (!openFunction1(card)) {
            logLine("sdio fn1 open failed @%d kHz %d-bit", khz, width);
            Serial.printf("[c5] sdio function 1 open failed @%d kHz %d-bit\n", khz, width);
            essl_sdio_deinit_dev(handle);
            free(card);
            host.deinit();
            essl_ = nullptr;
            card_ = nullptr;
            return kEsslInitFailed;
        }

        // 功能 1 打开后先探一条 CMD53：这正是 poll() 里第一条会失败的读
        // （vendor/essl/essl_sdio.c:404 读 0x60 PKT_LEN）。它 OK 就说明数据面
        // 通了，pkt_len 是从机当前排队的字节数；它还是 0x107 就说明问题不在
        // CCCR，得往下查时序/接线。
        uint32_t pkt_len = 0;
        esp_err_t probe_err = essl_get_rx_data_size(handle, &pkt_len, 0);
        logLine("sdio fn1: first CMD53 -> %s, pkt_len=%u", esp_err_to_name(probe_err),
                static_cast<unsigned>(pkt_len));

        logLine("sdio link up: %d kHz, %d-bit", khz, width);
        Serial.printf("[c5] sdio link up: %d kHz %d-bit\n", khz, width);
        return kOk;
    }

    // Every rung failed. The host is already deinitialised by the loop, so all
    // that is left is the code the retry timer keys on.
    return kCardInitFailed;
}

String C5Link::probe(const String& mode, uint32_t holdMs, uint32_t waitMs) {
    const uint32_t hold = holdMs == 0 ? kResetHoldMs : holdMs;
    const uint32_t wait = waitMs == 0 ? kBootWaitMs : waitMs;
    String out;
    out.reserve(160);
    out += "{\"mode\":\"";
    out += mode;
    out += "\",";

    // The retry loop starts a fresh ladder every few seconds; two ladders on one
    // host controller is how the first version of this probe answered
    // ESP_ERR_INVALID_STATE instead of a measurement.
    probing_ = true;

    // trace：把 C5 的 D3 当成一根慢速信号看几秒。D3 是从机自己拉起来的（SD 模式
    // 靠它宣布自己是 SD 不是 SPI），所以这条线的形状能分开两种坏法：一直低 = 从机
    // 应用没走到 sdio_slave_start()；先高后低 = 走到了，然后死了（panic 重启）。
    if (mode == "trace") {
    const int ms = static_cast<int>(waitMs == 0 ? 8000 : waitMs);
    const int step = 100;
    if (PIN_C5_RESET >= 0) {
    pinMode(PIN_C5_RESET, OUTPUT);
    digitalWrite(PIN_C5_RESET, LOW);
    delay(holdMs == 0 ? kResetHoldMs : holdMs);
    digitalWrite(PIN_C5_RESET, HIGH);
    }
    pinMode(PIN_SDIO_D3, INPUT_PULLDOWN);
    String shape;
    shape.reserve(ms / step + 2);
    int first_high = -1;
    int last_high = -1;
    for (int t = 0; t < ms; t += step) {
    const bool high = digitalRead(PIN_SDIO_D3) != 0;
    shape += high ? '1' : '0';
    if (high) {
    if (first_high < 0) first_high = t;
    last_high = t;
    }
    delay(step);
    }
    out += F("\"shape\":\"");
    out += shape;
    out += F("\",\"firstHighMs\":");
    out += String(first_high);
    out += F(",\"lastHighMs\":");
    out += String(last_high);
    out += F(",\"verdict\":\"");
    if (first_high < 0) {
    out += F("D3 全程没有拉高：C5 的应用没走到 sdio_slave_start（没启动、卡在 bootloader，或者一直复位）");
    } else if (last_high >= ms - step) {
    out += F("D3 起来之后一直高：C5 的 SDIO 从机在跑，数据面可以单独查");
    } else {
    out += F("D3 起来过又掉了：C5 跑起来之后死了一次（panic 或者复位）");
    }
    out += F("\",\"ok\":true}");
    probing_ = false;
    return out;
    }


    if (PIN_C5_RESET >= 0) {
        if (mode == "high") {
            pinMode(PIN_C5_RESET, OUTPUT);
            digitalWrite(PIN_C5_RESET, HIGH);
        } else if (mode == "low") {
            pinMode(PIN_C5_RESET, OUTPUT);
            digitalWrite(PIN_C5_RESET, LOW);
        } else if (mode == "float") {
            // High-Z: let the carrier board's own pull resistor decide. If the C5
            // starts talking in this mode, the S3 was the thing holding it down.
            pinMode(PIN_C5_RESET, INPUT);
        } else if (mode == "pulse") {
            pinMode(PIN_C5_RESET, OUTPUT);
            digitalWrite(PIN_C5_RESET, LOW);
            delay(hold);
            digitalWrite(PIN_C5_RESET, HIGH);
        } else {
            out += "\"error\":\"mode 只能是 high、low、float、pulse 或 trace\"}";
            probing_ = false;
            probing_ = false;
        return out;
        }
        delay(wait);
    }

    
    // Both pull directions, in the answer rather than on a serial cable: a line that
    // reads high with the S3 pulling down has a pull-up behind it, and whether that
    // pull-up belongs to the coprocessor is decided by running this probe twice - once
    // with the C5 held in reset (mode=low) and once with it running (mode=high).
    const String up = senseBus("up");
    const String down = senseBus("down");
    out += "\"up\":\"";
    out += up;
    out += "\",\"down\":\"";
    out += down;
    out += "\",";
    // What these six characters can and cannot say. The slave pulls D3 up while it
    // sits in SD mode - that is how a card announces SD rather than SPI - so D3 high
    // proves the C5 is alive AND that this one wire reaches it. CMD and D0-D2 carry
    // no pull-up on the slave side (the SD spec puts those on the host), so reading
    // them low proves nothing about their wires: they read low on a perfect bench
    // too. CLK is a pure input on the slave and can never be sensed this way. The
    // only wiring verdict that means anything is whether sdmmc_card_init answers.
    out += "\"wired\":\"";
    for (int i = 1; i < 6; ++i) {
        out += (i < static_cast<int>(down.length()) && down[i] == '1') ? '1' : '0';
    }
    const bool d3_high = down.length() > 5 && down[5] == '1';
    out += "\",\"c5\":\"";
    out += d3_high ? "alive" : "silent";
    out += "\",\"verdict\":\"";
    if (!d3_high) {
        out += F("D3 都没有上拉：C5 没跑起来，或者复位线没松开，或者 D3 这根没接到 C5 的 GPIO13");
    } else {
        out += F("C5 活着，D3 这根通（SD 模式下从机会把 D3 拉高）。CMD 和 D0-D2 在从机侧没有上拉，"
                 "读低不能说明没接；CLK 是纯输入，探不到。接线对不对只能看下面的 init");
    }
    out += "\",";
    // One rung only, at the driver floor and on a single data line: CLK, CMD and D0
    // plus a shared ground is the smallest link that can work, and 400 kHz the
    // slowest clock it can be asked for. A longer ladder would print one sentence
    // six times.
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.flags = SDMMC_HOST_FLAG_1BIT;
    host.max_freq_khz = 400;
    host.slot = SDMMC_HOST_SLOT_1;

    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.clk = static_cast<gpio_num_t>(PIN_SDIO_CLK);
    slot.cmd = static_cast<gpio_num_t>(PIN_SDIO_CMD);
    slot.d0 = static_cast<gpio_num_t>(PIN_SDIO_D0);
    slot.width = 1;
    slot.flags = SDMMC_SLOT_FLAG_INTERNAL_PULLUP;

    esp_err_t err = host.init();
    if (err != ESP_OK) {
        out += "\"host\":\"";
        out += esp_err_to_name(err);
        out += "\"}";
        probing_ = false;
        return out;
    }
    err = sdmmc_host_init_slot(host.slot, &slot);
    if (err != ESP_OK) {
        host.deinit();
        out += "\"slot\":\"";
        out += esp_err_to_name(err);
        out += "\"}";
        probing_ = false;
        return out;
    }

    sdmmc_card_t* card = static_cast<sdmmc_card_t*>(calloc(1, sizeof(sdmmc_card_t)));
    if (card == nullptr) {
        host.deinit();
        out += "\"card\":\"no memory\"}";
        probing_ = false;
        return out;
    }
    err = sdmmc_card_init(&host, card);
    free(card);
    host.deinit();

    out += "\"init\":\"";
    out += esp_err_to_name(err);
    out += "\",\"ok\":";
    out += (err == ESP_OK) ? "true" : "false";
    out += "}";
    Serial.printf("[c5] probe %s -> %s\n", mode.c_str(), esp_err_to_name(err));
    return out;
}

void C5Link::end() {
    if (!started_) return;
    started_ = false;
    if (essl_ != nullptr) {
        essl_sdio_deinit_dev(static_cast<essl_handle_t>(essl_));
        essl_ = nullptr;
    }
    if (card_ != nullptr) {
        free(card_);
        card_ = nullptr;
    }
    // SDMMC_HOST_DEFAULT().deinit is this same function; it is called by name
    // here because the driver struct is a local of tryStart().
    sdmmc_host_deinit();
}

// --- pump ------------------------------------------------------------------

void C5Link::poll() {
    const uint32_t now = nowMs();

    if (!started_) {
        // A probe owns the host controller while it runs; starting a ladder in the
        // middle of one is how two callers ended up fighting over sdmmc_host_init.
                   // Never start a ladder while a turn is running: the attempt holds the SDMMC
           // controller for seconds at a time, and a broken bus that retries by itself
           // must not be able to make the assistant slower or unreachable.
           if (!probing_ && kAutoProbe && (int32_t)(now - next_retry_ms_) >= 0 && !AiClient::runBusy()) {
               begin(log_);
           }
        return;
    }

    // Drain everything the C5 queued, then let the core decide what it means.
    // Draining first matters: a heartbeat ack sitting in the queue is what
    // keeps the link out of DEGRADED, so the order is not arbitrary.
    // Static, not stack: this poll runs on the 6 KB "net" task, and a 2 KB
    // receive buffer plus the driver's own frames is how that task overflowed
    // its stack in the first minutes of the link being up. Only this task
    // reaches this line, so one buffer is enough.
    static uint8_t buf[PROTO_MAX_FRAME * 2];
    for (int i = 0; i < 16; ++i) {
        size_t got = 0;
        const esp_err_t err = essl_get_packet(static_cast<essl_handle_t>(essl_), buf, sizeof(buf),
                                              &got, kRecvWaitMs);
        if (err == ESP_ERR_NOT_FOUND || err == ESP_ERR_TIMEOUT) break;  // nothing queued
        if (err != ESP_OK) {
            // A broken bus: let the core count it and decide about the reset.
            c5link_on_packet(&core_, nullptr, 0, now);
            if (++recv_fails_ >= kRecvFailLimit) {
                // Up, but not answering: stop paying 120 ms per poll for it.
                logLine("sdio: %u reads in a row failed - link dropped, probe to retry",
                        (unsigned)recv_fails_);
                Serial.printf("[c5] up but %u reads failed - link dropped\n",
                              (unsigned)recv_fails_);
                started_ = false;
                sdio_khz_ = 0;
                sdio_width_ = 0;
                recv_fails_ = 0;
            }
            break;
        }
        recv_fails_ = 0;
        if (got == 0) break;
        c5link_on_packet(&core_, buf, got, now);
    }

    c5link_tick(&core_, now);
}

int C5Link::rawSend(const uint8_t* frame, size_t len) {
    if (!started_ || essl_ == nullptr) return -1;
    const esp_err_t err =
        essl_send_packet(static_cast<essl_handle_t>(essl_), frame, len, kSendWaitMs);
    return err == ESP_OK ? 0 : static_cast<int>(err);
}

void C5Link::rawReset() {
    ++resets_;
    if (PIN_C5_RESET < 0) {
        logLine("link reset #%u (no reset pin configured)", static_cast<unsigned>(resets_));
        return;
    }
    // Pull the line low long enough for the C5's reset supervisor to see it,
    // then let the bootloader run. The core will probe again on its own timer.
    digitalWrite(PIN_C5_RESET, LOW);
    delay(kResetHoldMs);
    digitalWrite(PIN_C5_RESET, HIGH);
    delay(kBootWaitMs);
    logLine("link reset #%u", static_cast<unsigned>(resets_));
}

// --- inbound events --------------------------------------------------------

void C5Link::handleEvent(const c5link_event_t* ev) {
    switch (ev->type) {
        case C5LINK_EV_STA_STATE:
            if (ev->payload_len >= sizeof(proto_sta_state_t)) {
                memcpy(&sta_state_, ev->payload, sizeof(sta_state_));
                sta_state_seen_ = true;
            }
            break;
        case C5LINK_EV_IPINFO:
            if (ev->payload_len >= sizeof(proto_ipinfo_t)) {
                memcpy(&ipinfo_, ev->payload, sizeof(ipinfo_));
                ipinfo_seen_ = true;
            }
            break;
        case C5LINK_EV_STATS:
            if (ev->payload_len >= sizeof(proto_link_stats_t)) {
                memcpy(&remote_stats_, ev->payload, sizeof(remote_stats_));
                stats_seen_ = true;
            }
            break;
        case C5LINK_EV_LOG:
            // The coprocessor's own log lines: forwarded verbatim, they are
            // UTF-8 without a terminator by contract, so they get copied.
            if (log_ != nullptr && ev->payload_len > 0) {
                char line[128];
                const size_t n = ev->payload_len < sizeof(line) - 1 ? ev->payload_len
                                                                   : sizeof(line) - 1;
                memcpy(line, ev->payload, n);
                line[n] = '\0';
                log_->add(CAP_HTTP, String("c5"), String("sdio"), 0, String(line), 0);
            }
            break;
        case C5LINK_EV_RESET_NOTICE:
            logLine("C5 rebooted, renegotiating");
            break;
        case C5LINK_EV_DATA:
            if (ip_sink_ != nullptr && ev->payload_len > 0) {
                if (!ip_sink_(ev->payload, ev->payload_len)) {
                    ++downlink_dropped_;
                }
            }
            break;
        default:
            break;
    }
}

// --- commands --------------------------------------------------------------

bool C5Link::scan() { return started_ && c5link_send_cmd(&core_, PROTO_MSG_CMD_SCAN, nowMs()); }

bool C5Link::connect(const char* ssid, size_t ssid_len, const char* pass, size_t pass_len) {
    return started_ && c5link_send_connect(&core_, ssid, ssid_len, pass, pass_len, nowMs());
}

bool C5Link::disconnect() {
    return started_ && c5link_send_cmd(&core_, PROTO_MSG_CMD_DISCONNECT, nowMs());
}
bool C5Link::requestState() {
    return started_ && c5link_send_cmd(&core_, PROTO_MSG_CMD_STATE, nowMs());
}
bool C5Link::requestIpInfo() {
    return started_ && c5link_send_cmd(&core_, PROTO_MSG_CMD_IPINFO, nowMs());
}
bool C5Link::requestStats() {
    return started_ && c5link_send_cmd(&core_, PROTO_MSG_CMD_STATS, nowMs());
}

bool C5Link::sendData(const uint8_t* payload, size_t len) {
    if (!started_ || !ready() || payload == nullptr || len == 0) return false;
    // One frame's worth, header included. The caller (C5Netif) owns the
    // fragmenting, so a size mismatch here is a programming error rather than a
    // reason to split: refuse it and let the counter show it.
    if (len > PROTO_MAX_PAYLOAD) return false;
    return rawSendEncoded(PROTO_MSG_DATA, payload, len);
}

bool C5Link::rawSendEncoded(uint8_t type, const void* payload, size_t payload_len) {
    uint8_t frame[PROTO_MAX_FRAME];
    const size_t n = proto_encode(frame, sizeof(frame), type, 0, payload, payload_len);
    if (n == 0) return false;
    return rawSend(frame, n) == 0;
}

// --- snapshots -------------------------------------------------------------

bool C5Link::staState(proto_sta_state_t* out) const {
    if (!sta_state_seen_ || out == nullptr) return false;
    *out = sta_state_;
    return true;
}
bool C5Link::ipInfo(proto_ipinfo_t* out) const {
    if (!ipinfo_seen_ || out == nullptr) return false;
    *out = ipinfo_;
    return true;
}
bool C5Link::remoteStats(proto_link_stats_t* out) const {
    if (!stats_seen_ || out == nullptr) return false;
    *out = remote_stats_;
    return true;
}
