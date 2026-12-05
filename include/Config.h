#pragma once

#include <Arduino.h>

// The `esp32-s3-napt` env builds lwIP from source through ESP-IDF, and its
// CONFIG_* switches (IP_FORWARD / IPV4_NAPT) live in sdkconfig.h. Pull it in
// first so the CAPTURE_NAPT probe below sees the real values.
#if __has_include("sdkconfig.h")
#include "sdkconfig.h"
#endif

// ===========================================================================
// IFLYTEK TRACE - ESP32-S3 DNS hijack capture console
//
// Hardware: ESP32-S3 N16R8 (16 MB flash / 8 MB OPI PSRAM)
//           Hongxun 28005 2.8" 240x320 SPI TFT, FT6336U capacitive touch
//           Programmed through the native USB D+/D- pair (GPIO19/GPIO20)
//
// The firmware runs a soft AP whose DHCP hands itself out as the DNS server.
// Every DNS lookup is answered with 192.168.4.1, plain HTTP is parsed and
// displayed, and HTTPS connections are fingerprinted from the TLS ClientHello
// (SNI / ALPN / cipher list) before a local TLS portal (self-signed CA) takes
// over and exposes the request line itself.
// ===========================================================================

// ------------------------------- TFT panel ---------------------------------
#define PANEL_ST7789 1
#define PANEL_ILI9341 2

#ifndef CAPTURE_PANEL
#define CAPTURE_PANEL PANEL_ST7789
#endif

#define SCREEN_W 320
#define SCREEN_H 240
#define SCREEN_ROTATION 1
#define TFT_SPI_HZ 40000000UL  // 80 MHz works on short wiring; 40 MHz is stable
#define TFT_INVERT 1  // this 28005 panel reports inverted colours out of reset
#define TFT_BRIGHTNESS 255

#define PIN_TFT_SCLK 12
#define PIN_TFT_MOSI 11
#define PIN_TFT_MISO 13
#define PIN_TFT_CS 10
#define PIN_TFT_DC 14
#define PIN_TFT_RST 15
#define PIN_TFT_BL 16

// ---------------------------- FT6336U touch --------------------------------
#define TOUCH_ENABLED 1
#define PIN_TOUCH_SDA 8
#define PIN_TOUCH_SCL 9
#define PIN_TOUCH_RST 17
#define PIN_TOUCH_INT 18
#define TOUCH_I2C_ADDR 0x38
#define TOUCH_I2C_HZ 400000UL
// Default mapping, identical to the Amap-for-ESP32 reference on this panel:
//   screen_x = 319 - raw_y      screen_y = raw_x     (landscape, rotation 1)
// These flags are only the fallback: once a 3 point calibration is stored in
// NVS it takes over and absorbs any rotation/mirror/offset error.
#define TOUCH_SWAP_XY 1
#define TOUCH_INVERT_X 1
#define TOUCH_INVERT_Y 0
#define TOUCH_THRESHOLD 40

// ------------------------------ soft AP ------------------------------------
#define AP_SSID "IFLYTEK-DEMO"
// Factory access-point name: the board appends the last two MAC bytes, so two
// boards in one room are two networks (IFLYTEK-DEMO-8470 / IFLYTEK-DEMO-01A8)
// instead of two radios fighting over one SSID. /setup can rename it; the
// override is kept in NVS and wins over this prefix from then on.
#define AP_SSID_PREFIX "IFLYTEK-DEMO-"
#define AP_PASSWORD "iflytek123"     // 8+ chars; set "" for an open AP
#define AP_CHANNEL 6                 // only the first boot: afterwards the MAC picks 1/6/11
#define AP_MAX_STA 4
#define AP_IP_A 192
#define AP_IP_B 168
#define AP_IP_C 4
#define AP_IP_D 1

// Upstream (STA) credentials are no longer compiled in: open www.iflytek.com
// (or /setup) on the demo AP and save them there - NetManager keeps them in NVS
// namespace "netcfg" and reconnects on boot. The radio runs AP+STA, so the board
// itself can reach NTP while the portal stays up.
#define NTP_SERVER_1 "ntp.aliyun.com"
#define NTP_SERVER_2 "cn.pool.ntp.org"
#define TIMEZONE_OFFSET_SEC (8 * 3600)

// ------------------------------- services ----------------------------------
#define DNS_PORT 53
#define HTTP_PORT 80
#define TLS_PORT 443
#define DOT_PORT 853

// ---------------------------- demo site identity ----------------------------
// Every page the board serves navigates through this one origin, never through
// the AP address: the hijacked DNS answers www.iflytek.com with 192.168.4.1, so
// the address bar and every link keep showing the site the demo pretends to be.
// SITE_ORIGIN stays a bare literal so it can be spliced inside F("...").
#define SITE_HOST "www.iflytek.com"
#define SITE_ORIGIN "http://" SITE_HOST

// The board resolves everything it does not hijack itself, because a client on
// an AP that really routes (CAPTURE_NAPT) must get the real answer.
#define DNS_FORWARD_PORT 5533
#define DNS_FORWARD_TIMEOUT_MS 800

#define CAPTURE_TLS_PORTAL 1  // self-signed TLS portal on :443 (plaintext GET)
#define CAPTURE_DOT_SNIFF 1   // log DoT (TCP :853) SNI attempts
#define CAPTURE_JA3 1         // compute JA3 MD5 from the ClientHello
#define CAPTURE_QUIET_DNS 1   // hide captive-portal probe lookups from the log
#define CAPTURE_DEDUPE_MS 2500
#define CAPTURE_LOG_CAPACITY 64

// --------------------------- pass-through (relay) ---------------------------
// Only www.iflytek.com is answered locally; everything else is spliced to
// the real server through the STA uplink. A TCP relay, not NAT: the Arduino
// build ships lwIP without CONFIG_LWIP_IP_FORWARD, so AP clients can never be
// routed off-board - they can only be proxied a socket at a time.
#define CAPTURE_PASS_THROUGH 1
#define RELAY_MAX_SESSIONS 4        // concurrent relays (each one costs a task)
#define RELAY_TASK_STACK 6144       // bytes; the splice loop uses a 1 KB buffer
#define RELAY_PRELOAD_MAX 1024      // bytes of the request already read and replayed
#define RELAY_CONNECT_TIMEOUT_MS 8000
#define RELAY_IDLE_MS 20000         // close a session after this much silence
#define RELAY_MAX_MS 120000         // hard cap for one relayed connection
#define RELAY_MIN_FREE_HEAP 16000   // refuse a new relay below this

// --------------------------- browser caching -------------------------------
// The board is slow on purpose: a page is a few KB of flash string, but every
// request still costs a TCP handshake (and, on :443, a TLS one). Pages whose
// HTML does not carry live counters are marked cacheable so a repeat visit is
// answered from the browser's disk cache instead of the radio. Anything with
// live state (/dashboard, /api/*) stays no-store; the page-level JS still
// polls /api/status for fresh numbers.
//
// CACHE_PAGE_S is 30 days: the firmware only changes when you flash it, and the
// ETag (a hash of the body) plus If-None-Match makes a hard reload pick the new
// copy immediately after a flash.
#define CACHE_PAGE_S 2592000
// Agent-published pages are rewritten by the agent at any moment, so they get a
// minute instead of a month - long enough to make a reload feel instant, short
// enough that an edit shows up without a cache-busting URL.
#define CACHE_EPHEMERAL_S 60

// ------------------------------- NAPT mode ---------------------------------
// Real routing (AP clients borrow the STA uplink) is only possible when lwIP
// itself is compiled from source with CONFIG_LWIP_IP_FORWARD + IPV4_NAPT.
// PlatformIO's prebuilt Arduino SDK ships liblwip.a without them, so the normal
// Arduino env is 0 and this turns itself on for the `esp32-s3-napt` env
// (framework = arduino, espidf -> see sdkconfig.defaults).
// With NAPT on, DNS stops answering every name with the AP address: only the
// www.iflytek.com is hijacked, everything else (incl. other iflytek names) is
    // resolved upstream.
#if defined(CONFIG_LWIP_IP_FORWARD) && CONFIG_LWIP_IP_FORWARD && defined(CONFIG_LWIP_IPV4_NAPT) && \
    CONFIG_LWIP_IPV4_NAPT
#define CAPTURE_NAPT 1
#else
#define CAPTURE_NAPT 0
#endif

// Power-on loopback self check: the board talks to its own portals so the
// parsers, TLS handshake and logging path can be verified without a client.
// Set to 0 for normal use (boots ~40 s faster and never touches the saved WiFi).
// While it is 1 the self test saves and then deletes a WiFi profile, so a demo
// needs the uplink filled in again afterwards.
#define CAPTURE_SELFTEST 0
// Optional: let the self test join an uplink of its own so the relay and the AI
// proxy can be exercised without a desktop. Leave commented for normal builds.
// #define SELFTEST_UPLINK_SSID "ESP32-LINK"
// #define SELFTEST_UPLINK_PASS "esp32link123"
// #define SELFTEST_KEEP_UPLINK 0

// ------------------------------ LAN chat room ------------------------------
// Messages live in RAM (a fixed ring; reboot clears them). Clients poll
// /api/chat?since=<id> every ~1.5 s, so a "chat room" needs no WebSocket.
#define CHAT_CAPACITY 48
#define CHAT_TEXT_MAX 240
#define CHAT_NAME_MAX 16

// ------------------------------- AI assistant ------------------------------
// /ai is proxied by the board: the browser never sees the key. Command Code's
// Provider API is OpenAI-compatible at <host>/provider/v1/chat/completions and
// speaks SSE, so the answer streams into the page token by token.
//
// The key is NEVER a source file: put it in include/Secrets.h (gitignored, see
// Secrets.example.h) for a fixed build-time default, or type it into the device
// config page (stored in NVS, overrides the compile-time value).
#define AI_API_HOST "api.commandcode.ai"
#define AI_API_PORT 443
#define AI_API_PATH "/provider/v1/chat/completions"
// Leave empty in the repository. To bake a key into the image without editing
// tracked files, either put it in include/Secrets.h (gitignored) or pass
//   build_flags = -DAI_API_KEY=\"user_...\"   (or ...=-DSECRET_AI_API_KEY=...)
// in platformio.ini / the environment; this #ifndef lets the flag win.
#ifndef AI_API_KEY
#define AI_API_KEY ""
#endif
#define AI_MODEL_DEFAULT "deepseek/deepseek-v4.1-flash"

// Second provider: DeepSeek official. Same OpenAI-compatible shape, different
// host and a much shorter model list (it only serves its own checkpoints).
// The key lives in include/Secrets.h as SECRET_DEEPSEEK_API_KEY (gitignored),
// or in NVS under namespace "aikey" field "keyds".
#define AI_OFFICIAL_HOST "api.deepseek.com"
#define AI_OFFICIAL_PORT 443
#define AI_OFFICIAL_PATH "/chat/completions"
#define AI_OFFICIAL_MODEL_DEFAULT "deepseek-chat"
// 0 = the two DeepSeek chat models are hidden from /ai and refused by /api/ai
// (the key is still used for web_search below). Flip to 1 to bring them back.
#define AI_OFFICIAL_CHAT 0

// Web search: DeepSeek's own search endpoint, same key as the chat models.
// POST {"query":"…","count":N,"need_content":false} -> {"results":[{title,url,
// snippet,summary,content,rerank_score,authority,date,site_name}]}. It answers
// with real results instead of us scraping a SERP, and it needs no HTML parsing.
#define SEARCH_HOST "api.deepseek.com"
#define SEARCH_PORT 443
#define SEARCH_PATH "/v1/tools/search"
#define SEARCH_COUNT_DEFAULT 5
#define SEARCH_COUNT_MAX 8
#define SEARCH_TIMEOUT_MS 20000
#define SEARCH_BODY_MAX (96 * 1024)

// 0 = do not send the field at all and let the provider pick its own ceiling
// (deepseek-chat: 4096 by default, deepseek-reasoner: much higher). Any value
// above 0 is sent verbatim as "max_tokens". A per-request cap is not "one turn",
// it is one reply: the agent loop spends one of these on every step, which is
// exactly why a 6000-token cap used to leave the final answer empty whenever the
// model spent the budget on reasoning.
#define AI_MAX_TOKENS 0
#define AI_SYSTEM_PROMPT                                                       \
  "你是 IFLYTEK TRACE 的板载助手，跑在 ESP32-S3（240 MHz、8 MB PSRAM）上，答案会显示在" \
  "一块 320x240 的 SPI 屏和浏览器里。请用简体中文回答，简洁、具体，除非用户另有要求，"    \
  "不要超过 200 字。"

#define AI_READ_TIMEOUT_MS 12000   // per read from the provider (idle gap)
#define AI_TOTAL_TIMEOUT_MS 75000  // hard cap for the whole upstream call
// A TLS client needs a large contiguous block; refuse instead of crashing when
// the heap has been eaten by the portals.
// Several people can talk to the board: every run gets its own task, its own TLS
// client and its own session slot, and a visitor beyond AI_MAX_RUNS waits in the
// queue instead of being refused with a 503. Only one TLS conversation fits in
// the internal heap at a time (a handshake wants a ~38 KB block, and after a run
// the largest free block is about 45 KB), so the runs are serialized on purpose.
#define AI_MAX_RUNS 1
#define AI_QUEUE_WAIT_MS 180000
// One TLS conversation at a time, but every browser still keeps its own
// transcript slot, so switching devices keeps the thread of the conversation.
#define AI_SESSION_SLOTS 4
// Admit another run only when the internal heap can still feed a TLS handshake.
// Keep this well below one handshake's need: the queued request itself already
// owns a 12 KB task stack inside that same largest block, so a 40 KB floor would
// deadlock (the waiter's own stack keeps the door shut).
#define AI_RUN_MIN_HEAP 24576
#define AI_MIN_FREE_HEAP 52000

// --------------------- /ai with web access (tool calls) ---------------------
// When the page ticks 允许联网抓取 /api/ai runs the same tool loop the agent
// uses, restricted to fetch_url: the model asks for a page, the board downloads
// it, the model answers with the text in hand. Every round is bounded, because
// a chat turn must not hold the only portal socket for minutes.
#define AI_CHAT_TOOLS 1
#define AI_CHAT_TOOL_STEPS 3          // fetch rounds per question
#define AI_CHAT_TOOL_TOTAL_MS 90000   // whole question, all fetch rounds
#define AI_CHAT_TOOL_FETCH_MAX 6000   // chars of one fetched page handed back
// /ai keeps the whole conversation in PSRAM too: the browser sends its turns
// back with every question, and the board trims from the front when the trail
// gets longer than this.
#define AI_CHAT_CONTEXT_BYTES (64 * 1024)
#define AI_CHAT_HISTORY_TURNS 40     // turns the page may send back with one question
#define AI_CHAT_BODY_MAX (24 * 1024)  // request body we accept for one /api/ai turn (the
                                      // transcript still has to fit beside an mbedTLS session)
#define AI_CHAT_SYSTEM_PROMPT                                                  \
  "你是 IFLYTEK TRACE 的板载助手，跑在 ESP32-S3 上，答案会显示在浏览器的聊天页里。"    \
  "用户问的东西你拿不准、或者需要最新的网页内容时，调用 fetch_url 去抓一页（一个"        \
  "问题最多抓三次，每次 max_chars 用 6000 就够），拿到结果再回答。抓不到就说抓不到，"     \
  "不要编造链接和数字。回答用简体中文，先给结论，控制在 200 字内。"

// ---------------------------- in-board agent loop ---------------------------
// The model decides, the board acts: every round trip carries the tool catalog
// and the whole transcript so far. The transcript, the request body and the
// answer all live in PSRAM (PsramString), so the ceiling is no longer "does the
// internal heap survive a second TLS session": a step may carry ~100 KB of
// tool output and the board still has its handshake buffers.
#define AI_AGENT_ENABLED 1
// 0 = no cap. The loop then runs until the model stops asking for tools, the
// heap guard trips, or the browser goes away. A cap only exists to protect the
// wait, not to protect the board: every step's buffers live in PSRAM, and the
// transcript grows by one assistant/tool pair per step.
#define AI_AGENT_MAX_STEPS 0
#define AI_AGENT_STEP_TIMEOUT_MS 60000    // one upstream request (a 4 K-token answer)
#define AI_AGENT_TOTAL_TIMEOUT_MS 0       // 0 = no wall-clock cap on the whole loop
#define AI_AGENT_WRITE_TIMEOUT_MS 20000  // whole request body, retried on short writes
#define AI_AGENT_READ_TIMEOUT_MS 90000  // idle gap between streamed deltas
#define AI_AGENT_FETCH_MAX 24000   // chars returned by fetch_url
#define AI_AGENT_FETCH_MS 12000   // one page, whole response
#define AI_AGENT_STEP_FLOOR_MS 9000   // only used when AI_AGENT_TOTAL_TIMEOUT_MS > 0
#define AI_AGENT_TOOL_MAX (16 * 1024)     // one tool result handed back to the model
#define AI_AGENT_RESP_MAX (96 * 1024)     // one JSON response body
// 0 would mean unlimited; with PSRAM behind every buffer we let one run carry
// half a megabyte of transcript before the loop politely wraps up.
#define AI_AGENT_CONTEXT_BYTES (512 * 1024)
// Earlier turns the page may hand back (the /agent transcript). Kept small: the
// model only needs enough to resolve "它 / 那个 / 继续", and every byte here is
// re-sent on every step of the loop.
#define AI_AGENT_HISTORY_TURNS 24
#define AI_AGENT_HISTORY_BYTES (56 * 1024)  // 0 = no transcript cap (PSRAM is 8 MB)
#define AI_AGENT_MIN_FREE_HEAP 45000      // internal heap mbedTLS needs; the rest is PSRAM
#define AI_AGENT_SYSTEM_PROMPT                                                  \
  "你是 IFLYTEK TRACE 的板载 agent，跑在 ESP32-S3 上，可以调用工具：读状态、读抓包、" \
  "在 320x240 屏上显示文字、搜索和抓取网页、创建或修改网页（/p/<名字>，每次写入都会"     \
  "自动同步到服务器，断电不丢）。先用工具看真实数据，再回答。"                          \
  "用户让你做页面时：要改已有页面先用 page_read 读回来再整篇重写，新建直接用 page_write；" \
  "写完把 /p/<名字> 告诉用户。写操作只有在用户明确要求时才做；同一个工具不要用相同参数"     \
  "重复调用。用简体中文，结论控制在 120 字内。"

// --- relay host -------------------------------------------------------------
// Pages are mirrored on esp32.zuoqirun.top (EdgeOne + Cloudflare DNS, the box at
// home is IPv6-only). The board is the editor: pull a page into PSRAM, serve it
// from /p/<name>, push it back after a change.
#define CLOUD_HOST "esp32.zuoqirun.top"
#define CLOUD_PORT 443
#define CLOUD_PAGES_PATH "/api/pages"
#define CLOUD_TIMEOUT_MS 15000
#define CLOUD_MAX_BYTES (96 * 1024)
#define CLOUD_LIST_MAX 24
#define CLOUD_NAME_MAX 24
// ----------------------------- agent page store -----------------------------
// Pages the agent publishes live in PSRAM and are served at /p/<name>. Each page
// may now be a real document (48 KB); the pool cap keeps a misbehaving loop from
// eating the PSRAM the proxy cache and the prefetch queue also want.
#define PAGE_SLOTS 8
#define PAGE_NAME_MAX 24
#define PAGE_MAX_BYTES (48 * 1024)
#define PAGE_POOL_BYTES (512 * 1024)

// ---------------------------------- images ----------------------------------
// One picture per AI turn: the page draws it into a canvas and posts a JPEG, so
// what we store is already small. 320 KB is a comfortable ceiling for a 768px
// JPEG; the PSRAM buffer itself is allocated to fit the upload.
#define IMAGE_MAX_BYTES (320 * 1024)
#define IMAGE_TIMEOUT_MS 15000

// ---------------------------------- ota -------------------------------------
// Firmware updates travel either as a browser upload to POST /api/ota or as a
// pull from the relay host (GET /api/fw/latest). The image is streamed into the
// idle 3 MB slot, so nothing here scales with its size.
#define OTA_TIMEOUT_MS 900000
// Reading the image happens at whatever the uplink gives us: through the relay
// and EdgeOne a 1.2 MB pull measured 6-10 KB/s, so the old 120 s cap killed it
// halfway. OTA_IDLE_MS is what actually catches a dead connection.
#define OTA_IDLE_MS 25000
#define OTA_FW_PATH "/api/fw/latest"
// The relay keeps one firmware per build flavour; the two envs must not
// overwrite each other, so the name is derived from the build.
#ifdef IFLYTEK_IDF_APP
#define OTA_FW_ENV "napt"
#else
#define OTA_FW_ENV "n16r8"
#endif

// -------------------------------- web proxy ---------------------------------
// 0 = the proxy is off: no nav entry, no card on /setup, and /web answers with a
// short "it is parked" page. The code is still linked (so the switch is one line
// away), which costs flash but no heap - nothing runs while it is off.
#define WEB_PROXY_ENABLED 0
// /web lets the board fetch a page for the client: the TLS handshake and the
// download happen on our uplink, and the markup comes back rewritten so every
// link, image and form still goes through /web/<scheme>://host/path. One page at
// a time; the body is capped so a fat page cannot eat the heap DNS/relay/AI need.
#define WEB_PROXY_MAX_BYTES 24576        // 24 KB of markup/CSS we hand back
#define WEB_PROXY_MAX_SOURCE_BYTES 327680  // 320 KB of raw markup we will read
#define WEB_PROXY_MAX_ASSET_BYTES 1048576  // 1 MB for images, fonts, media
#define WEB_PROXY_TIMEOUT_MS 9000        // per hop: connect + headers + body
#define WEB_PROXY_MAX_REDIRECTS 5        // 3xx hops followed before giving up
#define WEB_PROXY_MIN_FREE_HEAP 12000    // refuse before allocating, not after
#define WEB_PROXY_MIN_BLOCK 8192         // largest contiguous block required
// A page we hand back is a PSRAM budget, not a heap budget: assets are cached
// whole (gzip included) and served back without a second uplink.
#define WEB_PROXY_CACHE_BYTES (4 * 1024 * 1024)
#define WEB_PROXY_CACHE_ITEM (256 * 1024)
#define WEB_PROXY_CACHE_MAX_ENTRIES 96
#define WEB_PROXY_CACHE_MS 600000
#define WEB_PROXY_PREFETCH_MAX 12
#define WEB_PROXY_PREFETCH_PAUSE_MS 60
#define WEB_PROXY_MAX_IMAGES 8
#define WEB_PROXY_MAX_SCRIPTS 4
#define WEB_PROXY_MAX_INLINE 4096        // inline <script> bigger than this goes
#define WEB_PROXY_MAX_INLINE_STYLE 8192  // inline <style> bigger than this goes
#define WEB_PROXY_MAX_HEAD_KEEP 8192     // bigger <head> is replaced with a stub
#define WEB_PROXY_MAX_TAIL 65536         // body slice we start the rewrite from

// ------------------------------- UI geometry -------------------------------
#define UI_HEADER_H 24
#define UI_STATUS_H 18
#define UI_STATS_Y 44
#define UI_STATS_H 36
#define UI_TABLE_Y 92
#define UI_ROW_H 15
#define UI_ROWS 9
#define UI_FOOTER_Y 227
