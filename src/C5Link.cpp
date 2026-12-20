#include "c5_lease.h"
#include <sd_protocol_defs.h>
#include "C5Link.h"

#include <driver/gpio.h>
#include <mutex>
// sdmmc_defs.h 才有 CCCR 的寄存器号（SD_IO_CCCR_FN_ENABLE 等）；sdmmc_cmd.h
// 只带类型定义，见该头文件里唯一一行 #include "sd_protocol_types.h"。
#include <driver/sdmmc_host.h>
#include <esp_err.h>
#include <esp_memory_utils.h>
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
#include "esp_serial_slave_link/essl.h"
#include "esp_serial_slave_link/essl_sdio.h"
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
// Two orders, one ladder of the same five steps.
//
// kSdioClimb ascends: this is the measurement order the operator asked for ("从 1M
// 开始，逐步上调"), and probe?mode=climb reports each rung so the fastest one that
// works is a number, not a guess.
//
// kSdioLadder descends from the fastest rung that is likely to hold. On the dev
// board that was 20 MHz: 40 MHz enumerated every time then died on the next
// re-enumeration (0x107), measured on the *wrong pin map*, so the finished PCB
// retakes the measurement with 40 MHz in the table (C5_SDIO_PCB block below).
// The 1-bit rungs are the fallback order and carry the same numbers.
//
// kSdioLadder descends: the boot path wants the best link it can get, so it starts at
// the fastest rung measured good and falls back. Both lists are 4-bit only: on the
// 2026-12-07 dev-board pair 1 MHz 1-bit failed (`sdmmc_init_ocr: send_op_cond (1)
// returned 0x107`) while 1 MHz 4-bit enumerated and climbed all the way to 40 MHz,
// so a 1-bit rung in the boot path would only cost a second and lie about the cause.
struct Rung {
    int khz;
    int width;
};
static const Rung kSdioClimb[] = {
    // 1-bit, not 4: in 4-bit mode every host->C5 write came back
    // ESP_ERR_INVALID_CRC / ESP_ERR_TIMEOUT while reads on the same bus were
    // flawless (2026-12-07, 400 kHz to 20 MHz). The boards are on dupont wires,
    // so this is the wiring-aware choice until the PCB arrives.
    {1000, 1}, {4000, 1}, {10000, 1}, {20000, 1}, {40000, 1},
};
constexpr size_t kSdioClimbCount = sizeof(kSdioClimb) / sizeof(kSdioClimb[0]);
// 4-bit 的第二张表，只给 probe?mode=climb4 用。存在的理由是一个还没答完的问题：
// 2026-12-07 在 1 MHz 与 10 MHz 的 4-bit 上都试过，读全对、写一律
// ESP_ERR_INVALID_CRC / ESP_ERR_TIMEOUT。如果 400 kHz 的 4-bit 也写不通，那就是
// 位宽本身的问题（D1..D3 的某根线或从机的 4-bit 时序），跟速度无关；如果低到
// 400 kHz 就能写，那就只是杜邦线的边沿余量，等 PCB 短走线自然解决。
static const Rung kSdioClimb4[] = {
    {400, 4}, {1000, 4}, {4000, 4}, {10000, 4}, {20000, 4}, {40000, 4},
};
constexpr size_t kSdioClimb4Count = sizeof(kSdioClimb4) / sizeof(kSdioClimb4[0]);
// vendor/essl/essl_sdio.c:33 的同一个数（它没有导出这个宏）：发送窗口的结束地址，
// 主机从 0x1f800 - len 开始写。写探针写窗口顶部 12 字节，不碰从机的 send_write_len，
// 从机只按 PKT_LEN 声明的长度取包，所以这 12 个 0 对它不可见。
constexpr uint32_t kTxWindowEnd = 0x1f800;
// vendor/essl/essl_sdio.c:35 的 TX_BUFFER_MAX：发送环形缓冲的跨度，第一包的地址是
// 窗口尾部往回一整个环。
constexpr uint32_t kTxRingSize = 0x1000;
// vendor/essl/essl_sdio.c:22 与 :25 的两个功能 1 寄存器：令牌计数（发送前必读）与
// 已排队的字节数（接收前必读）。
constexpr uint32_t kTxTokenAddr = 0x44;
constexpr uint32_t kTxPktLenAddr = 0x60;
static const Rung kSdioLadder[] = {
#if defined(C5_SDIO_PCB) && C5_SDIO_PCB
    // This PCB enumerates at 40 MHz but lost the link under actual HTTP
    // traffic after 25 s. Boot at 20 MHz instead of resetting the C5 mid-page.
#if defined(C5_SDIO_TRY_40MHZ) && C5_SDIO_TRY_40MHZ
    {40000, 4},
#endif
    {20000, 4}, {10000, 4}, {4000, 4}, {1000, 4},
#endif
    // 1-bit only, and that is a measurement rather than caution. probe?mode=climb4
    // (2026-12-08) separates the two directions on the same bus:
    //   - CMD53 reads work at every clock and both widths (0x60 PKT_LEN always answers);
    //   - CMD53 writes to the top of the send window answer at 1/4/10/20 MHz 4-bit;
    //   - writes into the ring (the address essl_sdio_send_packet() actually uses) and
    //     the read of 0x44 (the tx token counter it must do before every send,
    //     vendor/essl/essl_sdio.c:278, :380) are intermittent: OK on some inits,
    //     ESP_ERR_TIMEOUT on others, worst at 10 MHz and no better at 20.
    // Intermittent on the address the protocol needs is the same as broken, so the
    // boot path stays 1-bit until the boards are on a PCB with real pull-ups - the
    // 45 kOhm internal ones are what the 4-bit margin is missing (TODO(PCB) above).
    // Best first: the boot path stops at the first rung that works, and the first rung
    // after a reset almost always fails (send_op_cond -> 0x107), so the fastest entry
    // is listed twice. 40 MHz is absent because it never survived a re-enumeration.
    {20000, 1}, {20000, 1}, {10000, 1}, {4000, 1}, {1000, 1}, {400, 1},
};
constexpr size_t kSdioLadderCount = sizeof(kSdioLadder) / sizeof(kSdioLadder[0]);
// 32 reads in a row that time out: at a 20 ms poll and one 120 ms driver timeout
// each, that is about four seconds of a link that is up and saying nothing.
constexpr uint16_t kRecvFailLimit = 32;
constexpr uint32_t kScanDeadlineMs = 20000;
// Time the C5 needs from reset release to its first SDIO transaction. Its
// bootloader runs before app_main, so this is boot time, not link time.
constexpr uint32_t kResetHoldMs = 20;
// 2200 ms, not 1200: at 1200 the very first rung came back ESP_ERR_INVALID_RESPONSE
// (the C5 was still in its bootloader), the link only came up on the second rung,
// and that made the first failure look like a wiring fault instead of a timing one.
//
// 5000 ms on the finished PCB (2026-12-12): the C5's console shows its 5 GHz join at
// +5.4 s after a reset, and its SDIO slave does not answer CMD5 until the app has
// reached sdio_link_init(). At 2200 ms every rung of the boot ladder ran before the
// slave existed, which read as "0x107 on all nine rungs" instead of "too early".
constexpr uint32_t kBootWaitMs = 5000;
// Three ticks is enough to catch a C5 that was slow to boot; more than that is
// just poking a bus that is not connected.
constexpr uint8_t kLadderTries = 3;
// The window after boot in which a failed ladder is retried densely instead of
// parking the probe for ten minutes. The C5 arms its SDIO slave a few seconds after
// its reset pulse, and the ladder starts 2.2 s after one (see the failure path in
// begin()), so a board powered up in one go always needs at least a second look.
constexpr uint32_t kBootWindowMs = 120000;

// 2026-12-08：这里原来硬写 `false`，注释说"每一级都超时，超时会饿死 IDLE0 让看门狗
// 重启板子"。那句话在旧板上是真的，但病根后来分别是发送等待 100 ms（已改 5 ms）和
// 备份/同步抢 flash（已用 LinkQuiet 让开），而它同时让 `C5LINK_AUTOSTART 1` 变成一句
// 空话：链路只在开机那一次 `begin()` 里建起来，之后再掉（C5 自己重启、探针拆过总线）
// 就永远回不来——Phase 1.7 第一次跑就卡在这里，`state` 停在 idle 直到下一次刷机。
// 现在让它跟着配置走：配置是唯一的开关，代码不再自作主张。
constexpr bool kAutoProbe = C5LINK_AUTOSTART != 0;

// essl_send_packet() splits anything larger than the slave's receive buffer
// into several packets itself, so sends just need a bounded wait.
// 一次发送最多等这么久。C5 的 rx 令牌耗尽时 essl_send_packet 会一直等到超时，
// 而这段时间 SDMMC 传输入里是关缓存跑的：2026-12-08 实测 100 ms 的等待让 IDLE0
// 连续拿不到时间片，任务看门狗在 http 任务里 abort 整块板子（export 一跑到
// 第 4 秒就重启）。丢一帧让 TCP 重传，比整机重启便宜得多。
constexpr uint32_t kSendWaitMs = 5;
constexpr uint32_t kRecvWaitMs = 0;  // polled: never block the link task

// CCCR 里 function 1 的那一位（FN_ENABLE / FN_READY 都用 bit1）。
// 和 ESSL 自己的定义一致：vendor/essl/essl_sdio.c:40 FUNC1_EN_MASK (BIT(1))。
constexpr uint8_t kCccrEcsiBit = 0x40;  // CCCR 0x07 bit 6: continuous interrupt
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
    printf("[c5] SDIO state %s -> %s\n", c5link_state_name(from), c5link_state_name(to));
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

    int firstRung = 0;
    if (fallback_to_1bit_) {
        while (kSdioLadder[firstRung].width == 4) ++firstRung;
    } else if (high_speed_vetoed_) {
        // 40 MHz died young twice: do not keep re-choosing it on every retry.
        while (firstRung < static_cast<int>(kSdioLadderCount) &&
               kSdioLadder[firstRung].khz >= 40000) {
            ++firstRung;
        }
    }
    printf("[c5] SDIO CLK=%d CMD=%d D0=%d D1=%d D2=%d D3=%d RESET=%d\n",
                  PIN_SDIO_CLK, PIN_SDIO_CMD, PIN_SDIO_D0, PIN_SDIO_D1,
                  PIN_SDIO_D2, PIN_SDIO_D3, PIN_C5_RESET);
    if (card_ || essl_) end();
    last_result_ = tryStart(firstRung);
    if (last_result_ == kOk) {
        started_ = true;
        // A link that worked once is not an absent part. retry_ms_ exists for the
        // bench with no coprocessor fitted, where doubling up to 10 minutes is the
        // right answer; after a *working* link drops (the C5 rebooted, or a probe
        // reset it) the next ladder should start in about a second. Without this
        // reset, a drop inherited whatever backoff the previous failures left
        // behind and Phase 1.7's "back to READY in 5 s" could never hold.
        retry_ms_ = 1000;
        ladder_fails_ = 0;
        // next_retry_ms_ too: when the ladder gave up it parked this at +25 days
        // ("until reboot or probe"), and a later successful start (from a probe)
        // left that value in place — so the first drop after a working link never
        // re-armed the automatic probe. Phase 1.7 showed it: state went idle and
        // stayed there.
        next_retry_ms_ = 0;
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
        // out again a second later.
        //
        // Allow a cold C5 to finish booting between SDIO-only attempts.
        ++ladder_fails_;
        const bool boot_window = nowMs() < kBootWindowMs;
        uint32_t backoff = retry_ms_;
        if (boot_window) backoff = 8000;
#if defined(C5_SDIO_PCB) && C5_SDIO_PCB
        if (ladder_fails_ == 1) backoff = 1200;
        else if (ladder_fails_ == 2) backoff = 4500;
#endif
        next_retry_ms_ = nowMs() + backoff;
        if (retry_ms_ < 600000) {
            retry_ms_ *= 2;
            if (retry_ms_ > 600000) retry_ms_ = 600000;
        }
        if (ladder_fails_ >= kLadderTries && !boot_window) {
            // Slow down, do not stop. A bench that has just been rewired looks
            // exactly like a board whose coprocessor was absent at boot, and the
            // coprocessor can also come back on its own (a browned-out C5 reboots
            // into its application after a while). Parking the timer at +25 days
            // meant the board never noticed: measured 2026-12-08, the C5 was back
            // and answering, and this board stayed "idle" until it was rebooted.
            next_retry_ms_ = nowMs() + 600000;
            ladder_fails_ = 0;
            logLine("sdio: %u ladders failed, now one attempt every 10 min",
                    static_cast<unsigned>(kLadderTries));
        } else if (ladder_fails_ >= kLadderTries) {
            // Boot window: keep cycling instead of parking.
            ladder_fails_ = 0;
        }
        // Log the first failure and any change of result code, not every retry:
        // an unwired bench retries forever, and 6 s of "tool result" noise buries
        // the agent lines the capture is being taken for. The counters in
        // /api/status still show it is still trying.
        if (last_result_ != logged_result_) {
            logged_result_ = last_result_;
            logLine("sdio host failed (%u), retry in %u s", static_cast<unsigned>(last_result_),
                    static_cast<unsigned>((next_retry_ms_ - nowMs()) / 1000));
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
        gpio_reset_pin(gpio_num_t(pins[i]));
        gpio_set_direction(gpio_num_t(pins[i]), GPIO_MODE_INPUT);
        gpio_set_pull_mode(gpio_num_t(pins[i]), down ? GPIO_PULLDOWN_ONLY : GPIO_PULLUP_ONLY);
        levels[i] = gpio_get_level(gpio_num_t(pins[i])) ? '1' : '0';
    }
    levels[sizeof(pins) / sizeof(pins[0])] = '\0';
    logLine("bus sense (%s) CLK CMD D0 D1 D2 D3 = %s", down ? "pull-down" : "pull-up",
            levels);
    printf("[c5] bus sense (%s) CLK=%c CMD=%c D0=%c D1=%c D2=%c D3=%c\n",
                  down ? "down" : "up", levels[0], levels[1], levels[2], levels[3],
                  levels[4], levels[5]);
    // Leave the lines undriven afterwards: the sense is diagnostic, and a pull-down
    // left behind on CMD makes the next card init answer garbage instead of nothing.
    for (size_t i = 0; i < sizeof(pins) / sizeof(pins[0]); ++i) {
        gpio_set_pull_mode(gpio_num_t(pins[i]), GPIO_FLOATING);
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

    // 剩下的三条寄存器不是可选的：vendor 的 essl_sdio_init() 在打开 function 1
    // 之后还要写 CCCR 0x04（interrupt enable）和 CCCR 0x07（bus width, ECSI），
    // 并把 function 0 与 function 1 的块大小都设成 512（vendor/essl/essl_sdio.c:183-250）。
    // 少写这几步时链路能读寄存器、能读第一条包，但对着接收缓冲的读写随后就停住，
    // 2026-12-07 实测 host 收到 3 帧之后 rx 再也不涨、状态一直是 dead。
    uint8_t int_en = 0;
    if (sdmmc_io_read_byte(card, 0, SD_IO_CCCR_INT_ENABLE, &int_en) == ESP_OK) {
        const uint8_t wanted = static_cast<uint8_t>(int_en | 0x01 | kCccrFn1Bit);
        sdmmc_io_write_byte(card, 0, SD_IO_CCCR_INT_ENABLE, wanted, &int_en);
    }
    uint8_t bus_width = 0;
    if (sdmmc_io_read_byte(card, 0, SD_IO_CCCR_BUS_WIDTH, &bus_width) == ESP_OK) {
        sdmmc_io_write_byte(card, 0, SD_IO_CCCR_BUS_WIDTH,
                            static_cast<uint8_t>(bus_width | kCccrEcsiBit), &bus_width);
    }
    sdmmc_io_write_byte(card, 0, SD_IO_CCCR_BLKSIZEL, static_cast<uint8_t>(kFn1BlockSize & 0xFF),
                        nullptr);
    sdmmc_io_write_byte(card, 0, SD_IO_CCCR_BLKSIZEH, static_cast<uint8_t>(kFn1BlockSize >> 8),
                        nullptr);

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
    printf("[c5] fn1 CCCR 0x02=0x%02x 0x03=0x%02x block=%u\n", fn_enable, fn_ready,
                  static_cast<unsigned>(bs_l | (static_cast<unsigned>(bs_h) << 8)));
    return true;
}

C5Link::BeginResult C5Link::tryStart(int firstRung, bool climb, bool leaveDown) {
    // Give the host back before taking it: an earlier probe that failed after
    // sdmmc_host_init() used to leave the controller initialised, and every
    // later attempt then died at host.init() with ESP_ERR_INVALID_STATE.
    if (host_inited_) {
        sdmmc_host_deinit();
        host_inited_ = false;
    }
    // On a running peer CMD52 resets the transport epoch without disrupting
    // Wi-Fi or DHCP. Keep a hardware fallback for an unresponsive peripheral.
#if defined(C5_SDIO_PCB) && C5_SDIO_PCB
    const bool warm = !climb && ladder_fails_ < 2;
#else
    const bool warm = false;
#endif
    if (PIN_C5_RESET >= 0 && !warm) {
        const auto resetPin = static_cast<gpio_num_t>(PIN_C5_RESET);
        gpio_set_level(resetPin, 0);
        gpio_set_direction(resetPin, GPIO_MODE_OUTPUT);
        delay(kResetHoldMs);
#if defined(C5_SDIO_PCB) && C5_SDIO_PCB
        // Sample while the slave is in reset so a high level with weak host
        // pull-down can be attributed to a board pull-up, not slave software.
        senseBus("down");
#endif
        gpio_set_level(resetPin, 1);
        delay(kBootWaitMs);
    }
    // senseBus uses pinMode(), which takes SDMMC pins back to input GPIO.
    // Sample before init_slot hands the clock and command lines to SDMMC.
    senseBus("up");
    int best_rung = -1;
    rung_count_ = 0;
    const bool four_bit = climb && climb_style_ == 1;
    const auto* ladder = climb ? (four_bit ? kSdioClimb4 : kSdioClimb) : kSdioLadder;
    const size_t rungs =
        climb ? (four_bit ? kSdioClimb4Count : kSdioClimbCount) : kSdioLadderCount;

    for (size_t rung = static_cast<size_t>(firstRung); rung < rungs; ++rung) {
        const int khz = ladder[rung].khz;
        const int width = ladder[rung].width;
        // Every ESSL context starts its monotonic credit counters at zero.
        // Reset the slave before a new rung too, including diagnostic climbs.
        if(rung!=static_cast<size_t>(firstRung) && PIN_C5_RESET>=0) {
            gpio_set_level(static_cast<gpio_num_t>(PIN_C5_RESET),0);
            delay(kResetHoldMs);
            gpio_set_level(static_cast<gpio_num_t>(PIN_C5_RESET),1);
            delay(kBootWaitMs);
        }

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
        //
        // TODO(PCB): on the finished board the external pull-ups exist, so this flag
        // comes off - 45k in parallel with a real 10k just loads the lines. The C5's
        // SDIO_SLAVE_FLAG_INTERNAL_PULLUP goes off in the same commit (firmware/c5).
        slot.flags = SDIO_INTERNAL_PULLUP ? SDMMC_SLOT_FLAG_INTERNAL_PULLUP : 0;

        esp_err_t err = host.init();
        if (err == ESP_OK) host_inited_ = true;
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
            host_inited_ = false;
            return kHostInitFailed;
        }

        sdmmc_card_t* card = static_cast<sdmmc_card_t*>(calloc(1, sizeof(sdmmc_card_t)));
        if (card == nullptr) {
            host.deinit();
            host_inited_ = false;
            return kCardInitFailed;
        }
        err = sdmmc_card_init(&host, card);
        if (err != ESP_OK) {
            // CMD5 runs at the identification clock, before width/speed
            // selection. A late peer must retry at the top of the ladder.
            const bool absent = !climb && rung == static_cast<size_t>(firstRung)
                             && err == ESP_ERR_TIMEOUT && !card->is_sdio;
            // A failed rung is information, not a verdict: log the clock, the width
            // and the IDF sentence, then try the next speed up.
            logLine("sdmmc_card_init @%d kHz %d-bit: %s", khz, width, esp_err_to_name(err));
            printf("[c5] sdmmc_card_init @%d kHz %d-bit: %s\n", khz, width,
                          esp_err_to_name(err));
            free(card);
            host.deinit();
            host_inited_ = false;
            if (rung_count_ < 8) {
                rung_khz_[rung_count_] = khz;
                rung_width_[rung_count_] = width;
                rung_err_[rung_count_] = static_cast<int>(err);
                rung_write_[rung_count_] = -1;  // 枚举没过，没有写可谈
                rung_rd44_[rung_count_] = -1;
                rung_rd60_[rung_count_] = -1;
                ++rung_count_;
            }
            if (absent) return kCardInitFailed;
            continue;
        }

        // 枚举只是 function 0 的事。数据面在 function 1，不打开它，poll() 里
        // 每一条 essl_get_packet() 都会在 sdmmc_io_rw_extended 上回 0x107。
        if (!openFunction1(card)) {
            logLine("sdio fn1 open failed @%d kHz %d-bit", khz, width);
            printf("[c5] sdio function 1 open failed @%d kHz %d-bit\n", khz, width);
            free(card);
            host.deinit();
            host_inited_ = false;
            essl_ = nullptr;
            card_ = nullptr;
            if (width == 4) continue;
            return kEsslInitFailed;
        }

        batch_limit_=0;
        peer_rx_buffer_=C5_SDIO_RECV_BUF;
        peer_stream_=false;
        receive_pending_=false;
        sdio_stream_reset(&rx_stream_);
        sdio_caps_t caps{};
        uint8_t capability[SDIO_CAPS_BYTES]{};
        bool capsRead=true;
        for(size_t i=0;i<sizeof capability;++i) {
            // Shared registers 0..7 are contiguous at function-1 0x6c.
            if(sdmmc_io_read_byte(card,1,0x6c+SDIO_CAPS_REG+i,&capability[i])!=ESP_OK) {
                capsRead=false; break;
            }
        }
        const bool validCaps=capsRead && sdio_caps_decode(capability,&caps);
        if(!capsRead || (!validCaps && (capability[0]=='S' || capability[1]=='D'))) {
            logLine("SDIO capability read invalid; refusing unsafe RX credit size");
            free(card); host.deinit(); host_inited_=false;
            continue;
        }
        if(validCaps) {
            // On boards where GPIO42 does not reset the C5, PKT_LEN is
            // cumulative across S3 reboots. Reading that as queued data stalls
            // CMD53. Wait for the slave to flush DMA and rebase both counters.
            if(caps.features & SDIO_FEATURE_RESYNC) {
                constexpr uint32_t reg=0x6c+SDIO_SYNC_REG;
                uint8_t reply=0;
                if(sdmmc_io_write_byte(card,1,reg,SDIO_SYNC_REQUEST,nullptr)==ESP_OK){
                    for(unsigned i=0;i<100 && reply!=SDIO_SYNC_ACK;++i){
                        delay(3);
                        if(sdmmc_io_read_byte(card,1,reg,&reply)!=ESP_OK) reply=0;
                    }
                }
                if(reply!=SDIO_SYNC_ACK){
                    printf("[c5] SDIO epoch sync failed\n");
                    free(card); host.deinit(); host_inited_=false; continue;
                }
                printf("[c5] SDIO epoch synchronized @%d kHz %d-bit\n",khz,width);
            }
            peer_rx_buffer_=caps.rx_buffer_size;
            peer_stream_=(caps.features&SDIO_FEATURE_STREAM)!=0;
            if(caps.features&SDIO_FEATURE_BATCH) {
                const size_t limit=sdio_batch_limit(&caps);
                if(limit>=SDIO_DATA_PACKET_MAX &&
                   sdmmc_io_write_byte(card,1,0x6c+SDIO_HOST_BATCH_REG,
                                      SDIO_HOST_BATCH_ENABLE,nullptr)==ESP_OK) batch_limit_=limit;
            }
        }
        logLine("transport rx=%u B batch=%u B tx=%s",peer_rx_buffer_,(unsigned)batch_limit_,peer_stream_?"stream":"packet");

        essl_sdio_config_t cfg{};
        cfg.card = card;
        cfg.recv_buffer_size = peer_rx_buffer_;
        essl_handle_t handle = nullptr;
        err = essl_sdio_init_dev(&handle, &cfg);
        if (err != ESP_OK) {
            logLine("essl_sdio_init_dev @%d kHz: %s", khz, esp_err_to_name(err));
            free(card);
            host.deinit();
            host_inited_ = false;
            return kEsslInitFailed;
        }
        essl_ = handle;
        card_ = card;
        sdio_khz_ = khz;
        sdio_width_ = width;

        // 功能 1 打开后先探一条 CMD53：这正是 poll() 里第一条会失败的读
        // （vendor/essl/essl_sdio.c:404 读 0x60 PKT_LEN）。它 OK 就说明数据面
        // 通了，pkt_len 是从机当前排队的字节数；它还是 0x107 就说明问题不在
        // CCCR，得往下查时序/接线。
        uint32_t pkt_len = 0;
        esp_err_t probe_err = essl_get_rx_data_size(handle, &pkt_len, 0);
        logLine("sdio fn1: first CMD53 -> %s, pkt_len=%u", esp_err_to_name(probe_err),
                static_cast<unsigned>(pkt_len));
        printf("[c5] fn1 first CMD53 -> %s, pkt_len=%u\n", esp_err_to_name(probe_err),
                      static_cast<unsigned>(pkt_len));

        // Probe through ESSL so its descriptor-credit counter includes this
        // write. Raw CMD53 diagnostic writes silently desynchronized credits.
        alignas(4) static const uint8_t write_probe[12]={0};
        const esp_err_t write_err=essl_send_packet(handle,write_probe,sizeof write_probe,5);
        const esp_err_t ring_err=write_err;
        // 4-bit 下真正坏掉的那一条：发送前 vendor 要读 fn1 0x44 的令牌计数器
        // （vendor/essl/essl_sdio.c:380 的 4 字节读），读不出来 send_packet 就直接返回。
        // 0x60 的 PKT_LEN 读在同一条总线上是好的，所以两个都要量。
        uint32_t token_reg = 0;
        const esp_err_t rd_token = sdmmc_io_read_bytes(card, 1, kTxTokenAddr, (uint8_t*)&token_reg,
                                                      sizeof(token_reg));
        uint32_t len_reg = 0;
        const esp_err_t rd_len = sdmmc_io_read_bytes(card, 1, kTxPktLenAddr, (uint8_t*)&len_reg,
                                                    sizeof(len_reg));
        last_rd44_ = static_cast<int>(rd_token);
        last_rd60_ = static_cast<int>(rd_len);
        logLine("sdio fn1: probe @%d kHz %d-bit -> wr top %s, wr ring %s, rd 0x44 %s, rd 0x60 %s",
                khz, width, esp_err_to_name(write_err), esp_err_to_name(ring_err),
                esp_err_to_name(rd_token), esp_err_to_name(rd_len));
        printf("[c5] fn1 probe @%d kHz %d-bit -> wr top %s, wr ring %s, rd 0x44 %s, rd 0x60 %s\n",
                      khz, width, esp_err_to_name(write_err), esp_err_to_name(ring_err),
                      esp_err_to_name(rd_token), esp_err_to_name(rd_len));

        if (rung_count_ < 8) {
            rung_khz_[rung_count_] = khz;
            rung_width_[rung_count_] = width;
            rung_err_[rung_count_] = 0;
            rung_write_[rung_count_] = static_cast<int>(write_err);
            rung_rd44_[rung_count_] = static_cast<int>(rd_token);
            rung_rd60_[rung_count_] = static_cast<int>(rd_len);
            ++rung_count_;
        }

        if (!climb) {
            if (width == 4 && (probe_err != ESP_OK || ring_err != ESP_OK ||
                               rd_token != ESP_OK || rd_len != ESP_OK)) {
                logLine("sdio %d kHz 4-bit rejected by Function 1 probe", khz);
                essl_sdio_deinit_dev(handle);
                free(card);
                host.deinit();
                host_inited_ = false;
                essl_ = nullptr;
                card_ = nullptr;
                continue;
            }
            logLine("sdio link up: %d kHz, %d-bit", khz, width);
            printf("[c5] sdio link up: %d kHz %d-bit\n", khz, width);
            link_up_ms_ = nowMs();
            return kOk;
        }

        // 爬梯模式：这一级通了不代表下一级也通，所以拆掉重来，把最高能通的那一级
        // 记住。拆的顺序和失败分支一致：函数 1 → 卡 → 主机控制器。
        best_rung = static_cast<int>(rung);
        logLine("rung ok: %d kHz, %d-bit - climbing", khz, width);
        printf("[c5] rung ok: %d kHz %d-bit - climbing\n", khz, width);
        essl_sdio_deinit_dev(handle);
        free(card);
        host.deinit();
        host_inited_ = false;
        essl_ = nullptr;
        card_ = nullptr;
        continue;
    }

    // 爬梯模式试完所有级：用最后成功的那一级再建一次链路并留在那里。注意不能把
    // best_rung 直接当成开机阶梯的下标——两张表顺序相反，下标 4 在爬梯表里是
    // 40 MHz，在开机表里是 1 MHz（实测日志写的就是 "climb -> down at 40000 kHz"
    // 却去试 1000 kHz）。
    if (climb && !leaveDown && best_rung >= 0) {
        const Rung* table = four_bit ? kSdioClimb4 : kSdioClimb;
        const int khz = table[best_rung].khz;
        const int width = table[best_rung].width;
        for (size_t i = 0; i < kSdioLadderCount; ++i) {
            if (kSdioLadder[i].khz == khz && kSdioLadder[i].width == width) {
                return tryStart(static_cast<int>(i), false);
            }
        }
        // 40 MHz 在爬梯里每次都通、在开机阶梯里故意没有（见 kSdioLadder 的注释：
        // 重新枚举它就回 0x107），所以"最后成功的那一级"可能压根不在开机表里。
        // 以前这里直接 return kCardInitFailed，实测 `probe?mode=climb` 报
        // rungs 全 OK、`up:false`、链路留在 idle，而且 retry 计时器要等 10 分钟。
        // 改成退到开机表里"不高于实测最好那级"的第一项。
        for (size_t i = 0; i < kSdioLadderCount; ++i) {
            if (kSdioLadder[i].width == width && kSdioLadder[i].khz <= khz) {
                logLine("climb: %d kHz is not in the boot ladder, staying at %d kHz", khz,
                        kSdioLadder[i].khz);
                return tryStart(static_cast<int>(i), false);
            }
        }
        return kCardInitFailed;
    }

    // Every rung failed. The host is already deinitialised by the loop, so all
    // that is left is the code the retry timer keys on.
    return kCardInitFailed;
}

void C5Link::end() {
    batch_limit_=0; receive_pending_=false; sdio_stream_reset(&rx_stream_);
    started_ = false;
    // Not gated on started_: a probe that failed after taking the host still has
    // to give it back, or the next probe cannot take it at all.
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
    if (host_inited_) {
        sdmmc_host_deinit();
        host_inited_ = false;
    }
    // Put the state machine back to IDLE as well. Without this the core keeps its
    // last state, and after a probe tore the bus down `/api/status` still said
    // `state:"ready", ready:true` with no host controller behind it — which made a
    // reset test look like it recovered in 200 ms when nothing had been reset at
    // all (2026-12-08, Phase 1.7's first run).
    c5link_restart(&core_, nowMs());
}

// --- pump ------------------------------------------------------------------

void C5Link::quiet(bool on) {
    quiet_depth_ += on ? 1 : -1;
    if (quiet_depth_ < 0) quiet_depth_ = 0;
}

void C5Link::poll() {
    const uint32_t now = nowMs();

    if (!ready() || (ipinfo_seen_ && now - lease_seen_ms_ >= 15000U)) ipinfo_seen_ = false;
    if (quiet_depth_ > 0) return;  // 备份/同步正在动 flash，这一拍不碰总线。
    if (!started_) {
        // A probe owns the host controller while it runs; starting a ladder in the
        // middle of one is how two callers ended up fighting over sdmmc_host_init.
                   // Never start a ladder while a turn is running: the attempt holds the SDMMC
           // controller for seconds at a time, and a broken bus that retries by itself
           // must not be able to make the assistant slower or unreachable.
           if (!probing_ && kAutoProbe && (int32_t)(now - next_retry_ms_) >= 0) {
               begin(log_);
           }
        return;
    }

    // Refresh the upstream lease in case a state notification was lost.
    if (ready() && (int32_t)(now - ipinfo_ms_) >= 5000) {
        ipinfo_ms_ = now;
        requestIpInfo();
        requestState();
    }

    // Drain everything the C5 queued, then let the core decide what it means.
    // Draining first matters: a heartbeat ack sitting in the queue is what
    // keeps the link out of DEGRADED, so the order is not arbitrary.
    // Static, not stack: this poll runs on the 6 KB "net" task, and a 2 KB
    // receive buffer plus the driver's own frames is how that task overflowed
    // its stack in the first minutes of the link being up. Only this task
    // reaches this line, so one buffer is enough.
    alignas(4) static uint8_t buf[SDIO_BATCH_MAX];
    const uint32_t rxStarted=micros();
    receive_pending_=false;
    for (int i = 0; i < 16; ++i) {
        size_t got = 0;
        const uint32_t ioStart=micros();
        const esp_err_t err = essl_get_packet(static_cast<essl_handle_t>(essl_), buf, sizeof(buf),
                                              &got, kRecvWaitMs);
        io_.rx_us+=uint32_t(micros()-ioStart);
        ++io_.rx_calls;
        if(err==ESP_ERR_NOT_FOUND) ++io_.rx_empty;
        else if(err==ESP_OK || err==ESP_ERR_NOT_FINISHED) io_.rx_bytes+=got;
        // Only NOT_FOUND means "nothing queued": essl_sdio_get_packet() returns it
        // when the declared length is smaller than the buffer (vendor/essl/essl_sdio.c:332).
        // ESP_ERR_TIMEOUT is a *bus* failure -- the CMD53 that reads the length came
        // back 0x107 (vendor/essl/essl_sdio.c:328-331) -- and treating it as "empty"
        // is how a card that vanished (C5 rebooted on its own) left this task
        // polling a dead bus forever with started_ still true and state "dead".
        if (err == ESP_ERR_NOT_FOUND) { receive_pending_=false; break; }
        if (err != ESP_OK && err != ESP_ERR_NOT_FINISHED) {
            sdio_stream_reset(&rx_stream_);
            // A broken bus: let the core count it and decide about the reset.
            c5link_on_packet(&core_, nullptr, 0, now);
            if (++recv_fails_ >= kRecvFailLimit) {
                // Up, but not answering: stop paying 120 ms per poll for it.
                logLine("sdio: %u reads in a row failed - link dropped, probe to retry",
                        (unsigned)recv_fails_);
                printf("[c5] up but %u reads failed - link dropped\n",
                              (unsigned)recv_fails_);
                // 40 MHz is on probation. A young death at that clock means the
                // rate does not hold, which says nothing about the 4 data lines:
                // drop the rung, keep the width, and let the ladder retry at
                // 20 MHz instead of giving up 4-bit entirely.
                const int died_khz = sdio_khz_;
                const uint32_t held = (died_khz >= 40000 && link_up_ms_ != 0)
                                          ? (now - link_up_ms_) : 0;
                started_ = false;
                if (died_khz >= 40000) {
                    high_speed_vetoed_ = true;
                    logLine("sdio: 40 MHz held %u ms - falling back to 20 MHz 4-bit",
                            static_cast<unsigned>(held));
                    printf("[c5] 40 MHz held %u ms - falling back to 20 MHz 4-bit\n",
                                  static_cast<unsigned>(held));
                } else if (sdio_width_ == 4) {
                    fallback_to_1bit_ = true;
                }
                sdio_khz_ = 0;
                sdio_width_ = 0;
                recv_fails_ = 0;
            }
            break;
        }
        recv_fails_ = 0;
        if (got == 0) break;
        sdio_stream_feed(&rx_stream_,buf,got,[](void* context,const uint8_t* frame,size_t len) {
            auto* self=static_cast<C5Link*>(context);
            return c5link_on_packet(&self->core_,frame,len,nowMs());
        },this);
        receive_pending_=true;
        // Alternate RX and TX often enough to return TCP ACKs under a download.
        if(micros()-rxStarted>=2000) break;
    }

    c5link_tick(&core_, now);

#if defined(C5_SDIO_PCB) && C5_SDIO_PCB
    static uint32_t reportAt = 0;
    if (now - reportAt >= 10000) {
        reportAt = now;
        proto_link_stats_t stats{};
        localStats(&stats);
        printf("[c5] SDIO %s %d kHz %d-bit tx=%lu rx=%lu tx_drop=%lu rx_drop=%lu errors=%lu\n",
                      stateName(), sdio_khz_, sdio_width_,
                      static_cast<unsigned long>(stats.tx_frames), static_cast<unsigned long>(stats.rx_frames),
                      static_cast<unsigned long>(stats.tx_dropped), static_cast<unsigned long>(stats.rx_dropped),
                      static_cast<unsigned long>(stats.link_errors));
    }
#endif
}

int C5Link::rawSend(const uint8_t* frame, size_t len) {
    if (!started_ || essl_ == nullptr || !frame || len < PROTO_HEADER_LEN) return -1;
    // Pad to a whole word before the driver sees it. essl_sdio_send_packet()
    // writes ceil(len/4)*4 bytes starting at ESSL_CMD53_END_ADDR - len
    // (vendor/essl/essl_sdio.c:301-309), so a 10-byte frame put two bytes past the
    // end of the window and came back ESP_ERR_INVALID_CRC / ESP_ERR_TIMEOUT.
    // Our frames are 8 + payload + 2 bytes, and 8 + 0 + 2 = 10 is exactly the
    // shape that broke: 2026-12-07, every HELLO failed while reads worked.
    // HTTP control messages and the net task share the staging buffer and
    // ESSL TX credit counter. Release both before waiting on the C5.
    static std::mutex sendLock;
    // Only individual protocol frames need staging. The batch producer
    // supplies an aligned DMA buffer, so a second 8 KiB copy wastes SRAM.
    alignas(4) static uint8_t padded[(PROTO_MAX_FRAME+3u)&~3u];
    if (len > SDIO_BATCH_MAX) return -1;
    const size_t whole = (len + 3u) & ~(size_t)3u;
    const bool control = frame[3] != PROTO_MSG_DATA;
    const int tries = control ? 8 : 1;
    esp_err_t err = ESP_FAIL;
    for (int attempt = 0; attempt < tries; ++attempt) {
        {
            std::lock_guard<std::mutex> lock(sendLock);
            if (!started_ || !essl_) return -1;
            // Packed DATA already lives in aligned internal DMA memory and
            // stays owned by this synchronous caller. Avoid copying the whole
            // batch into another staging buffer on every write. Keep staging
            // for unaligned, non-DMA or unpadded control/legacy callers.
            const uint8_t* transfer=frame;
            if (len!=whole || (reinterpret_cast<uintptr_t>(frame)&3u) || !esp_ptr_dma_capable(frame)) {
                if(whole>sizeof padded)return ESP_ERR_INVALID_ARG;
                memcpy(padded, frame, len);
                memset(padded+len, 0, whole-len);
                transfer=padded;
            }
            const uint32_t ioStart=micros();
            if (!control && batchEnabled())
                err = essl_sdio_send_packet_reserved(static_cast<essl_handle_t>(essl_), transfer, whole, 2);
            else
                err = essl_send_packet(static_cast<essl_handle_t>(essl_), transfer, whole, control ? kSendWaitMs : 0);
            io_.tx_us+=uint32_t(micros()-ioStart);
            ++io_.tx_calls;
            if(err==ESP_OK) io_.tx_bytes+=whole;
            else if(err==ESP_ERR_NOT_FOUND) ++io_.tx_busy;
        }
        if (err == ESP_OK) return 0;
        if (attempt + 1 < tries) delay(25);
    }
    if (err == ESP_ERR_NOT_FOUND && !control) return static_cast<int>(err);
    if (err != ESP_OK) {
        // Tell token starvation apart from a dead bus: ESP_ERR_NOT_FOUND is the
        // driver refusing before it touches the hardware, 0x107 is the hardware
        // itself timing out. They need opposite repairs.
        static uint32_t lastDataLog=0;
        const uint32_t now=millis();
        if(control || now-lastDataLog>=1000){
            if(!control)lastDataLog=now;
            printf("[c5] send type=%u len=%u -> %s\n", frame[3],
                   (unsigned)whole, esp_err_to_name(err));
        }
    }
    return static_cast<int>(err);
}

void C5Link::rawReset() {
    ++resets_;
    if (PIN_C5_RESET < 0) {
        logLine("link reset #%u (no reset pin configured)", static_cast<unsigned>(resets_));
        return;
    }
    if (sdio_khz_ >= 40000) {
      // The core asked for a reset after its protocol probe timed out at 40 MHz.
      // That rung is the suspect, not the width: retry the same 4-bit bus one
      // clock down instead of reopening in 1-bit (which would throw away three
      // of the four data lines over a clock problem).
      const uint32_t held = link_up_ms_ != 0 ? (nowMs() - link_up_ms_) : 0;
      high_speed_vetoed_ = true;
      started_ = false;
      sdio_khz_ = 0;
      sdio_width_ = 0;
      logLine("sdio: 40 MHz gave up after %u ms - reopening at 20 MHz 4-bit",
              static_cast<unsigned>(held));
      printf("[c5] 40 MHz gave up after %u ms - reopening at 20 MHz 4-bit\n",
                    static_cast<unsigned>(held));
      return;
  }
  if (sdio_width_ == 4) {
        // The core asks for reset after its protocol-level probe times out.
        // Reopen the host in 1-bit even when CMD53 itself still returns OK.
        fallback_to_1bit_ = true;
        started_ = false;
        sdio_khz_ = 0;
        sdio_width_ = 0;
        logLine("4-bit protocol timeout: falling back to 1-bit");
        return;
    }
    // A reset invalidates the slave credit counters and Function 1 state.
    started_ = false;
    next_retry_ms_ = nowMs() + C5LINK_BACKOFF_MIN_MS;
}

// --- inbound events --------------------------------------------------------

void C5Link::handleEvent(const c5link_event_t* ev) {
    switch (ev->type) {
        case C5LINK_EV_STA_STATE:
            if (ev->payload_len >= sizeof(proto_sta_state_t)) {
                memcpy(&sta_state_, ev->payload, sizeof(sta_state_));
                sta_state_seen_ = true;
                if (sta_state_.state != PROTO_STA_PHASE_CONNECTED) ipinfo_seen_ = false;
                if (ev->payload_len >= sizeof(sta_state_) + PROTO_STA_HEAP_BYTES) {
                    memcpy(&remote_heap_bytes_, ev->payload + sizeof(sta_state_), sizeof(remote_heap_bytes_));
                    remote_heap_ms_ = nowMs();
                }
#if LOCAL_HTTP_DIAG
                printf("[c5] phase=%u ch=%u rssi=%d heap=%u largest=%u\n",
                              sta_state_.state, sta_state_.channel, sta_state_.rssi,
                              heap_caps_get_free_size(MALLOC_CAP_INTERNAL), heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
#endif
            }
            break;
        case C5LINK_EV_IPINFO:
            if (ev->payload_len >= sizeof(proto_ipinfo_t)) {
                memcpy(&ipinfo_, ev->payload, sizeof(ipinfo_));
                ipinfo_seen_ = ipinfo_.ip != 0;
                lease_seen_ms_ = nowMs();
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
#if LOCAL_HTTP_DIAG
                // Only the numeric disconnection cause, never the raw remote log.
                if (const char* cause = strstr(line, "disconnected, reason ")) {
                    printf("[c5] wifi disconnect reason=%d\n",
                                  atoi(cause + sizeof("disconnected, reason ") - 1));
                }
#endif
                log_->add(CAP_HTTP, String("c5"), String("sdio"), 0, String(line), 0);
            }
            break;
        case C5LINK_EV_RESET_NOTICE:
            logLine("C5 rebooted, renegotiating");
            break;
        case C5LINK_EV_SCAN_ENTRY:
            // Old C5 firmware tags events with zero. New firmware echoes the request ID.
            if (scan_state_ != kScanRunning || (ev->seq != 0 && ev->seq != scan_seq_)) break;
            if (ev->payload_len >= sizeof(proto_scan_entry_t)) {
                if (scan_count_ < kScanMax) {
                    memcpy(&scan_[scan_count_], ev->payload, sizeof(proto_scan_entry_t));
                    ++scan_count_;
                } else {
                    scan_partial_ = true;
                }
                scan_at_ms_ = nowMs();
            }
            break;
        case C5LINK_EV_ACK:
            if (scan_state_ == kScanRunning && ev->seq == scan_seq_ &&
                ev->payload_len >= sizeof(proto_ack_t)) {
                proto_ack_t ack{};
                memcpy(&ack, ev->payload, sizeof(ack));
                // The C5 acknowledges acceptance, then acknowledges again
                // after streaming the results. The final count can be zero.
                if (ack.status != PROTO_OK) {
                    scan_error_ = ack.status;
                    scan_state_ = kScanFailed;
                }
                else if (scan_ack_seen_ || ack.detail != 0) {
                    scan_partial_ = scan_partial_ || ack.detail != scan_count_;
                    scan_state_ = kScanDone;
                    printf("[c5] scan completed: peer reported %u, received %d\n",
                                  static_cast<unsigned>(ack.detail), scan_count_);
                }
                else scan_ack_seen_ = true;
            }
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

bool C5Link::scan() {
    if (scan_state_ == kScanRunning && nowMs() - scan_started_ms_ < kScanDeadlineMs) return true;
    // 新一次扫描从空清单开始：留着上一次的结果，界面会把它当这次的答案。
    clearScan();
    scan_at_ms_ = 0;
    scan_started_ms_ = nowMs();
    scan_ack_seen_ = false;
    scan_error_ = 0;
    scan_partial_ = false;
    scan_seq_ = 0;
    scan_state_ = kScanRunning;
    if (started_ && c5link_send_cmd_with_seq(&core_, PROTO_MSG_CMD_SCAN, scan_started_ms_, &scan_seq_)) {
        return true;
    }
    scan_state_ = kScanFailed;
    return false;
}

const char* C5Link::scanState() const {
    switch (scan_state_) {
        case kScanRunning: return nowMs() - scan_started_ms_ >= kScanDeadlineMs ? "timeout" : "running";
        case kScanDone: return "done";
        case kScanFailed: return "failed";
        default: return "idle";
    }
}

int C5Link::scanEntries(proto_scan_entry_t* out, int max) const {
    if (out == nullptr || max <= 0) return 0;
    const int n = scan_count_ < max ? scan_count_ : max;
    for (int i = 0; i < n; ++i) out[i] = scan_[i];
    return n;
}

bool C5Link::connect(const char* ssid, size_t ssid_len, const char* pass, size_t pass_len) {
    // 换一个 AP 就从"没有 IP"重新开始：上一张网拿到的地址留着，界面会把
    // "还在连"读成"已经拿到了"——实测正是它让 5 GHz 那一节读到了上一次的
    // 192.168.1.63，而这时 C5 还在 phase 1。
    ipinfo_seen_ = false;
    memset(&ipinfo_, 0, sizeof(ipinfo_));
    return started_ && c5link_send_connect(&core_, ssid, ssid_len, pass, pass_len, nowMs());
}

bool C5Link::reconnect() {
    // Same "no IP yet" reset as connect(): the address the previous network handed
    // out is not this network's answer.
    ipinfo_seen_ = false;
    memset(&ipinfo_, 0, sizeof(ipinfo_));
    return started_ && c5link_send_reconnect(&core_, nowMs());
}

bool C5Link::disconnect() {
    if (!started_ || !c5link_send_cmd(&core_, PROTO_MSG_CMD_DISCONNECT, nowMs())) return false;
    ipinfo_seen_ = false;
    return true;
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

bool C5Link::remoteHeap(uint32_t* bytes) const {
    if (!bytes || !ready() || !remote_heap_ms_ || millis() - remote_heap_ms_ > 15000) return false;
    *bytes = remote_heap_bytes_;
    return true;
}

bool C5Link::staState(proto_sta_state_t* out) const {
    if (!sta_state_seen_ || out == nullptr) return false;
    *out = sta_state_;
    return true;
}
bool C5Link::ipInfo(proto_ipinfo_t* out) const {
    // Three missed refreshes invalidate the lease even if heartbeats survive.
    if (!out || !c5_lease_valid(ready(), ipinfo_seen_, ipinfo_.ip, lease_seen_ms_, nowMs())) return false;
    *out = ipinfo_;
    return true;
}
bool C5Link::remoteStats(proto_link_stats_t* out) const {
    if (!stats_seen_ || out == nullptr) return false;
    *out = remote_stats_;
    return true;
}

C5Link::BatchResult C5Link::sendDataBatch(const uint8_t* data,size_t len) {
    if(!ready() || !batchEnabled() || !data || !len || len>batch_limit_) return BatchResult::Failed;
    const int result=rawSend(data,len);
    if(result==ESP_OK) return BatchResult::Sent;
    if(result==ESP_ERR_NOT_FOUND) return BatchResult::Busy;
    // A block write may have succeeded before a tail transaction failed. Its
    // consumed credits are unknown: stop sending until the C5 is reset.
    started_=false;
    receive_pending_=false;
    next_retry_ms_=nowMs()+C5LINK_BACKOFF_MIN_MS;
    return BatchResult::Failed;
}
