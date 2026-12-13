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
//           Programmed through the native USB D+/D- pair (GPIO19/GPIO20)
//
// V2.0 removed the 2.8" SPI panel and its FT6336U touch controller: the board
// is headless now and every pixel is drawn by the client that joins the AP.
// The SDIO pins those parts had occupied are the ESP32-C5 link instead
// (see GOAL.md §3 and README.md).
//
// The firmware runs a soft AP whose DHCP hands itself out as the DNS server.
// Every DNS lookup is answered with 192.168.4.1, plain HTTP is parsed and
// displayed, and HTTPS connections are fingerprinted from the TLS ClientHello
// (SNI / ALPN / cipher list) before a local TLS portal (self-signed CA) takes
// over and exposes the request line itself.
// ===========================================================================

// ------------------------------ soft AP ------------------------------------
#define AP_SSID "IFLYTEK-DEMO"
// Factory access-point name: the board appends the last two MAC bytes, so two
// boards in one room are two networks (IFLYTEK-DEMO-8470 / IFLYTEK-DEMO-01A8)
// instead of two radios fighting over one SSID. /setup can rename it; the
// override is kept in NVS and wins over this prefix from then on.
#define AP_SSID_PREFIX "IFLYTEK-DEMO-"
#define AP_PASSWORD "iflytek123"     // 8+ chars; set "" for an open AP
#define AP_CHANNEL 6                 // only the first boot: afterwards the MAC picks 1/6/11
// Regulatory domain. CN allows 1-13 on 2.4 GHz and 36-64 / 149-165 on 5 GHz,
// which is what these boards are allowed to radiate here. Both chips apply it
// at bring-up; the C5 needs it before its first scan, otherwise the scan only
// reports the channels the default (world) domain knows about.
#define WIFI_COUNTRY_CODE "CN"
#define AP_MAX_STA 4
#define AP_IP_A 192
#define AP_IP_B 168
#define AP_IP_C 4
#define AP_IP_D 1

// LAN mode keeps the same AP but on 192.168.40.0/24: a board on a home router is
// very often inside 192.168.4.0/24 itself, and two identical subnets on one
// device is a routing problem with no good answer. The mode picks the octet
// (protocol/mode_core.h), the first two octets never change.
#define AP_IP_LAN_C 40

// BOOT button (GPIO0, active low, SoC strap pin - idle high after the ROM is
// done). One press switches the run mode, a long hold erases everything.
// Thresholds are on release for the short action and at the threshold for the
// long one, so a wipe happens while you are still holding the button.
#define BOOT_BTN_PIN 0
#define BOOT_SHORT_MS 1200
#define BOOT_LONG_MS 3000
#define BOOT_DEBOUNCE_MS 40

// 上行只走 C5：S3 不开 STA，只开 AP。C5 的 SDIO 网卡（10.7.0.2/30）成为 lwIP
// 的默认网卡，NAT 由 C5 那一侧做（firmware/c5 的 uplink_netif）。这样 S3 的
// 2.4 GHz 射频只服务自己的热点，不再和 C5 抢信道。
//
// 兜底：C5 迟迟不 ready（没插、固件没烧、链路坏了）时回落到 S3 自己的 STA，
// 否则一块 C5 掉线的板子会完全断网——而那正是最需要日志的时候。
// 2026-12-11：入站那条路已经通了（firmware/c5 的 port_forward.c，30 次连续连接、
// C5 也会从 NVS 自己重连），所以 192.168.1.63 这类"C5 的租约地址"已经能打开整站。
// 但**出站**还没通：S3 把包交给 C5 的私网网卡之后，C5 侧的 NAPT 没有把这些源地址
// 10.7.0.2 的报文改写成自己的租约地址，于是 DNS 7 秒超时、TCP 直接 errno 113。
// 那种状态下 agent、云、OTA 全部失效，所以这里仍然是 0：S3 用自己的 STA 上行，
// C5 只做"从 LAN 进来"的哑管道。等 C5 的 NAPT 验过再翻成 1。
#define UPLINK_VIA_C5 1

#ifndef C5_UPLINK_ONLY
#define C5_UPLINK_ONLY 0
#endif

// 工具目录要不要把每个参数的描述也发给模型。36 个工具带描述是 13.5 KB，而这块板子在
// TLS 握手之后内部堆只剩 10 KB 左右：2026-12-10 的串口里，14,453 B 的请求体写到
// 5,120 B 就把 lwIP 的 pbuf 用光了，连接被判死、整个 portal 跟着沉默。置 1 只发
// 参数名和类型（工具自己的 summary 保留前 60 字节），目录降到约 6 KB。
#define AI_AGENT_CATALOG_COMPACT 3
// 写请求体之前至少要留这么多内部堆。低于它就不写：宁可失败并说清楚，也不要
// 让 lwIP 在半路把 pbuf 用完，那会把整块板子的网络一起带走（2026-12-10 实测）。
// 这块只是"连内存都没有就别写"的下限。真正卡住大正文的不是内存，而是
// WiFiClientSecure::write() 把 WANT_WRITE 当成致命错误（见 AgentLoop.cpp 的 writeAll）。
#define AI_AGENT_WRITE_MIN_HEAP 8192
#define UPLINK_VIA_C5_FALLBACK_MS 45000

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

// --------------------------- ESP32-C5 link (SDIO) ---------------------------
// The Wi-Fi radio is a separate chip now: an ESP32-C5 on the other end of a
// 4-bit SDIO bus. It owns its own station interface (it can see 5 GHz and 6 GHz
// channels the S3's 2.4 GHz-only radio cannot) and hands the S3 IP packets; the
// S3 keeps its own AP and its own portals exactly as before.
//
// This switch decides whether the link is brought up at all. It is separate from
// the pin map (include/C5Link.h) on purpose: a board without the coprocessor
// fitted still boots, logs why, and retries - it just never gets a C5 uplink.
#define C5LINK_ENABLED 1
// Host-side pull-ups on CMD/DAT. ON for the dev board: the link runs over dupont
// wires with no resistors, and with the host's weak internal pull-ups disabled
// nothing holds the bus high, so the slave's answer has nothing to pull against
// (measured 2026-12-07: `sdmmc_init_ocr: send_op_cond (1) returned 0x107`).
//
// TODO(PCB): set this to 0 on the finished board. It has 10k-47k pull-ups of its
// own, and 45k in parallel just loads the lines and eats the margin at high clock.
// The C5 end has the matching switch: C5_SDIO_INTERNAL_PULLUP in
// firmware/c5/main/sdio_link.c. Flip both together, nothing else changes.
#define SDIO_INTERNAL_PULLUP 1
// Autostart on: the data plane answers now (2026-12-07: 4-bit enumerated 1 MHz to
// 40 MHz, function 1 opened, link held at 20 MHz), so the board can bring its own
// uplink up at boot. It also degrades on its own - 32 failed reads in a row drop the
// link back to idle and the retry timer tries again, so a coprocessor that dies does
// not cost the drain loop 120 ms per poll forever.
#define C5LINK_AUTOSTART 1
// 链路没有自己的任务：C5Link::poll() 在 Arduino 的 loop 任务（核 1）里跑，所以这里
// 只有轮询周期。原来那三个 C5LINK_TASK_CORE/STACK/PRIO 是"开一个专用任务"设计留下来的，
// 那个任务从来没被创建过，2026-12-09 删掉（留着的宏会让人以为改了有用）。
#define C5LINK_POLL_MS 20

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
// Messages live in a RAM ring, and (Phase 2.1) are mirrored into LittleFS so a
// reboot no longer wipes the room. Clients poll /api/chat?since=<id> every
// ~1.5 s, so a "chat room" needs no WebSocket.
//
// The ring is what a reader sees; the file is only a replay source. That split
// matters: the file grows by one record per message and is compacted by byte
// budget, so it can throw away old turns, while the ring is a fixed window that
// never needs maintenance. On boot the newest CHAT_CAPACITY records are replayed
// back into the ring and the id counter resumes from the last one, which is what
// keeps a browser that was mid-poll from seeing ids jump backwards.
#define CHAT_CAPACITY 48
#define CHAT_TEXT_MAX 240
#define CHAT_NAME_MAX 16
// Stream name inside the log partition (files land at /log/<name>.log).
#define CHAT_LOG_STREAM "chat"
// Off = RAM only, which is what every build before 2.1 did. Kept as a switch so
// the persistence path can be bisected on hardware without rebuilding logic.
#define CHAT_PERSIST 1

// ------------------------------ AI 会话（3.2） ------------------------------
// One stored turn, in bytes. A turn is one side of a conversation: a question or
// an answer. 4 KB is four times the chat room's slot because a model answer is
// allowed to be a paragraph, and a truncated answer is worse than a shorter
// window of history.
#define SESS_TURN_BYTES (4 * 1024)
// The whole transcript of one session. When appending would exceed this, the
// OLDEST turns are dropped — the same bounded-window rule the chat ring uses,
// and the only alternative on a device with 7 MiB of flash shared with pages,
// images and settings. `truncated:true` in the API says so rather than the page
// silently showing a conversation that starts mid-sentence.
#define SESS_TRANSCRIPT_BYTES (48 * 1024)
// Turns handed back to the model as history. Bounded separately from bytes
// because forty tiny turns still cost prompt tokens on every request.
#define SESS_HISTORY_TURNS 20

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

// Web fetch: the Fetch half of the same API. POST {"url":"…"} -> {"title","content"}
// with the page already turned into Markdown, which is the whole reason to send it
// upstream: the board's own GET can only strip tags, and a JS-rendered page strips
// down to nothing at all (www.iflytek.com returns 126 B that way). Same key, same
// host; 25 QPS per account and billed per successful fetch.
#define FETCH_API_PATH "/v1/tools/fetch"
#define FETCH_API_TIMEOUT_MS 30000
#define FETCH_API_BODY_MAX (192 * 1024)

// 0 = do not send the field at all and let the provider pick its own ceiling
// (deepseek-chat: 4096 by default, deepseek-reasoner: much higher). Any value
// above 0 is sent verbatim as "max_tokens". A per-request cap is not "one turn",
// it is one reply: the agent loop spends one of these on every step, which is
// exactly why a 6000-token cap used to leave the final answer empty whenever the
// model spent the budget on reasoning.
#define AI_MAX_TOKENS 0
#define AI_INTERACTIVE_HINTS \
  "用户要求规划时用 ```plan 围栏逐行列出最多12步，格式 - [ ] 任务，完成项写 - [x]。" \
  "交互、绘图用 OpenUI Lang，直接输出程序或放入 ```openui 围栏。每行一个赋值，$变量另起一行，乘号 * 不转义，双引号，组件按位置传参，例：\n" \
  "root = Col([Slider($n,0,10,1,\"数量\"),Text(\"结果 \" + $n*2)])\n$n = 3\n" \
  "画图用 Svg([Line(0,10,90,10,\"#169b55\",2),SvgText(\"A\",45,30,12,\"ink\",\"middle\")],\"0 0 100 40\",\"示意图\")。" \
  "复杂自定义界面可用 CopilotKit ```open-generative-ui 围栏，内容为 JSON，html 是字符串数组，css、jsFunctions 为字符串，jsExpressions 为字符串数组。无外部脚本、无板端权限。"
#define AI_SYSTEM_PROMPT                                                       \
  AI_INTERACTIVE_HINTS \
  "你是 IFLYTEK TRACE 的板载助手，跑在 ESP32-S3（240 MHz、8 MB PSRAM）上，答案会显示在" \
  "浏览器里（板子本身没有屏幕）。请用简体中文回答，简洁、具体，除非用户另有要求，"       \
  "不要超过 200 字。公式用 $...$ 或 $$...$$。"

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
// Both the initial check and the scheduler include AI_RUN_RESERVE on top of
// this floor. The in-flight limit is separate because TLS already owns memory.
#define AI_RUN_MIN_HEAP 24576
// 12 KB -> 10 KB：握手要的是内部堆里的连续块，任务栈整块占着它。10 KB 是
// 实测能跑完 mbedTLS 握手与一整个 SSE 回合的下限（6 KB 会 stack overflow，
// 报的是 `A stack overflow in task aiagent has been detected`）。
#define AI_TASK_STACK 10240
#define AI_RUN_RESERVE (AI_TASK_STACK + 2048u)
#define AI_RUN_REQUIRED (AI_RUN_MIN_HEAP + AI_RUN_RESERVE)
// 52 KB 这条线是 mbedTLS 只用内部堆的时候定的（一次握手要 in 16 KB + out 4 KB
// 的连续块）。从 include/TlsMem.h 起记录缓冲改从 PSRAM 拿，这条线不再需要为
// TLS 预留；它现在只为请求正文（最多 AI_CHAT_BODY_MAX）和 lwIP 留位置。
// 2026-12-11 实测：空闲 51,332 B 时旧门槛把每一次 /api/ai 都挡成 503
// 「内存不足」，而同一时刻 /api/agent 能跑完 —— 门槛比真实需求高了一整块 TLS。
#define AI_MIN_FREE_HEAP 40000

// --------------------- /ai with web access (tool calls) ---------------------
// When the page ticks 允许联网抓取 /api/ai runs the same tool loop the agent
// uses, restricted to fetch_url: the model asks for a page, the board downloads
// it, the model answers with the text in hand. Every round is bounded, because
// a chat turn must not hold the only portal socket for minutes.
#define AI_CHAT_TOOLS 1
#define AI_CHAT_TOOL_STEPS 3          // fetch rounds per question
#define AI_CHAT_TOOL_TOTAL_MS 90000   // whole question, all fetch rounds
// /ai keeps the whole conversation in PSRAM too: the browser sends its turns
// back with every question, and the board trims from the front when the trail
// gets longer than this.
#define AI_CHAT_CONTEXT_BYTES (64 * 1024)
#define AI_CHAT_HISTORY_TURNS 40     // turns the page may send back with one question
#define AI_CHAT_BODY_MAX (48 * 1024)  // request body we accept for one /api/ai turn: the
                                      // transcript is PSRAM-backed, so a 40-turn echo plus
                                      // the prompt fits without squeezing the TLS heap
#define AI_CHAT_SYSTEM_PROMPT                                                  \
  AI_INTERACTIVE_HINTS \
  "你是 IFLYTEK TRACE 的板载助手，跑在 ESP32-S3 上，答案会显示在浏览器的聊天页里。"    \
  "用户问的东西你拿不准、或者需要最新的网页内容时，调用 fetch_url 去抓一页（一个"        \
  "问题最多抓三次，每次 max_chars 用 6000 就够），拿到结果再回答。抓不到就说抓不到，"     \
  "不要编造链接和数字。"                                                           \
  "纯解释用 Markdown。公式用 $...$ 或 $$...$$。回答用简体中文，先给结论。"
// /ai pins this skill to every chat turn: a person asking for a dashboard in words
// should not have to pick it first, and the picker listed skills nobody switches
// mid-conversation. /agent still picks per run from the whole catalogue.
#define AI_CHAT_PINNED_SKILL "intelligent-ui"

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
#define AI_AGENT_TOTAL_TIMEOUT_MS 0       // 0 = no wall-clock cap on the whole loop
#define AI_AGENT_WRITE_TIMEOUT_MS 20000  // whole request body (agent and /ai), retried on short writes
// 上游两次数据之间最多等多久。原来是 90 秒：上游一卡住，这一轮就把唯一的
// agent 名额占满一分半，页面点"停止"以外什么也做不了（2026-12-11 实测：
// 第一个请求卡住时后面两个直接 429）。45 秒对"模型在想"够用，又不至于
// 让一次卡顿变成一分钟的黑箱。
#define AI_AGENT_READ_TIMEOUT_MS 45000  // idle gap between streamed deltas
#define AI_AGENT_FETCH_MAX 24000   // chars returned by fetch_url
#define AI_AGENT_FETCH_MS 12000   // one page, whole response
#define AI_AGENT_STEP_FLOOR_MS 9000   // only used when AI_AGENT_TOTAL_TIMEOUT_MS > 0
#define AI_AGENT_TOOL_MAX (16 * 1024)     // one tool result handed back to the model
// Request body we accept for one /api/agent turn. The page used to post its
// whole transcript back (14 KB in the report that found this), and a body that
// big wedged the portal outright: no /api/agent, no /api/healthz, until reset.
// The agent keeps its own turns in PSRAM and can reload a session, so the client
// does not need to echo anything - 48 KB is room for a prompt, the last few
// messages, and a page that still sends its transcript the old way, and anything
// bigger gets a 413 that says what to do.
#define AI_AGENT_BODY_MAX (48 * 1024)
// Markdown fallback for a refused UI document (ui_render). Bounded by what a
// tool result can carry, not by what the document could contain: a fallback that
// silently outweighs the document it replaces is not a fallback, it is a second
// problem. When it does not fit, the tool says so and hands back no text.
#define AI_AGENT_UI_MARKDOWN_MAX (6 * 1024)

// 工作区写文件的 HTTP 体积上限。JSON 转义会把一个 32 KB 的 HTML（引号、换行）
// 撑大三成左右，所以这里留 48 KB：实际能写的单文件上限见 workspace_core 的
// kFileMax（32 KB），两个数字是同一条约束的两头。
#define WS_HTTP_BODY_MAX (48 * 1024)
// 知识库一次传一篇正文明智的上限。板子单篇最多 256 KB，但一个 256 KB 的
// HTTP 请求要一整块连续堆，所以这里取 64 KB：更大的文档在浏览器里切好再传。
#define KB_HTTP_BODY_MAX (64 * 1024)
// 同步包一次能收多大。包 = 状态头（每条记录一行，最多 32 行）+ "#BODIES" +
// 正文，而导出的正文预算见 SyncStore::kBundleBodyMax（16 KB）。这里留 40 KB：
// 够一份满额包，又不到一次 TLS 握手的量级。
#define SYNC_HTTP_BODY_MAX (40 * 1024)
// 一条工作流的提示词最多 2 KB（WF_PROMPT_MAX）。8 KB 留足 JSON 包装和
// 未来字段的空间，又不至于让一次 POST 把 HTTP 任务栈吃掉。
#define WF_HTTP_BODY_MAX (8 * 1024)

// 备份按 48 KB 一段往上送：包在 PSRAM 里拼，但每个请求的正文还是 String，
// 一次要一整块连续内部堆。96 KB 的包正好两段。
#define BACKUP_HTTP_BODY_MAX (48 * 1024)
// fetch_url reads pages through DeepSeek's Fetch endpoint (see SEARCH_HOST).
// That endpoint returns Markdown正文 directly, so the board no longer strips
// tags for the common case and no longer loses JS-rendered pages; its own GET
// stays as the fallback when the service cannot help.
// 0 would mean unlimited; with PSRAM behind every buffer we let one run carry
// half a megabyte of transcript before the loop politely wraps up.
#define AI_AGENT_CONTEXT_BYTES (512 * 1024)
// The provider window, not the PSRAM ceiling. Everything in `messages` is
// re-sent on every step, so a 512 KB transcript would be uploaded ten times and
// refused by the model long before the board ran out of memory. 96 KB of JSON is
// roughly 30 K Chinese characters - under the 64 K-token window of the providers
// we actually talk to, with room left for the answer. Crossing it does not stop
// the run: the tool result that would cross it is clipped instead
// (protocol/context_core.c), which is the only part of the request that can be
// shortened without changing what was asked.
#define AI_AGENT_CONTEXT_BUDGET (96 * 1024)
// Earlier turns the page may hand back (the /agent transcript). Kept small: the
// model only needs enough to resolve "它 / 那个 / 继续", and every byte here is
// re-sent on every step of the loop.
#define AI_AGENT_HISTORY_TURNS 24
#define AI_AGENT_HISTORY_BYTES (56 * 1024)  // 0 = no transcript cap (PSRAM is 8 MB)
// In-flight floor only. Before admission the scheduler also requires AI_RUN_RESERVE.
#define AI_AGENT_MIN_FREE_HEAP 24000
// 3.4 待确认操作：一个会删东西的调用在等屏幕前的人点头时，最多等这么久。
// 一分钟是取舍：页面每 2 秒拉一次状态，人手点一下通常不到 10 秒；再长下去，
// 一条打着但是没人在看的流会一直占着唯一的名额（AI_MAX_RUNS 是 1），
// 而等着的人只会看到一切都卡住了。
#define AI_AGENT_CONFIRM_WAIT_MS 60000
// A run that is already streaming holds ~38 KB of heap for its handshake, and a
// second request waiting in the queue still occupies its own task stack. Below
// this much free heap the second stream is refused with a sentence instead of
// parked: on 2026-12-06 parking it drove the board to 17.9 KB free and the http
// task died with a smashed return address.
#define AI_STREAM_MIN_FREE_HEAP 90000
#define AI_AGENT_SYSTEM_PROMPT                                                  \
  AI_INTERACTIVE_HINTS \
  "你是 IFLYTEK TRACE 的板载 agent，跑在 ESP32-S3 上，可以调用工具：读状态、读抓包、" \
  "往板载事件日志里留一行 note、搜索和抓取网页、创建或修改网页（/p/<名字>，每次写入都会" \
  "自动同步到服务器，断电不丢）。先用工具看真实数据，再回答。"                          \
  "用户让你做页面时：要改已有页面先用 page_read 读回来再整篇重写，新建直接用 page_write；" \
  "写完把 /p/<名字> 告诉用户。写操作只有在用户明确要求时才做；同一个工具不要用相同参数"     \
  "重复调用。公式用 $...$ 或 $$...$$。需要交互面板且目录中有 intelligent-ui 时加载该技能。用简体中文，先给结论。"

// --- relay host -------------------------------------------------------------
// Pages are mirrored on esp32.zuoqirun.top (EdgeOne + Cloudflare DNS, the box at
// home is IPv6-only). The board is the editor: pull a page into PSRAM, serve it
// from /p/<name>, push it back after a change.
#define CLOUD_HOST "esp32.zuoqirun.top"
#define CLOUD_PORT 443
#define CLOUD_PAGES_PATH "/api/pages"
#define CLOUD_TIMEOUT_MS 15000
#define CLOUD_MAX_BYTES (96 * 1024)
// 云端的一条连接留着多久。服务器（cloud/service.py）一次握手 5 s 量级，所以
// "一次同步一个连接"和"一个对象一个连接"完全不是一个量级；10 s 的窗口足够把
// 一次同步、一次备份的连续请求串在同一条连接上，又不会留一条早就没人管的连接。
#define CLOUD_KEEPALIVE_S 10
#define CLOUD_LIST_MAX 24
// ----------------------------- agent page store -----------------------------
// Pages the agent publishes live in PSRAM and are served at /p/<name>. Each page
// may now be a real document (48 KB); the pool cap keeps a misbehaving loop from
// eating the PSRAM the proxy cache and the prefetch queue also want.
#define PAGE_SLOTS 8
#define PAGE_NAME_MAX 24
#define PAGE_MAX_BYTES (48 * 1024)
#define PAGE_POOL_BYTES (512 * 1024)

// ---------------------------------- images ----------------------------------
// Up to IMAGE_MAX_COUNT pictures per AI turn: the page draws each one into a
// canvas and posts a JPEG, so what we store is already small. 320 KB is a
// comfortable ceiling for a 768px JPEG; the PSRAM buffers are allocated to fit
// the upload. Four of those is at most 1.25 MB of an 8 MB part, and the real
// ceiling is the provider's patience (four base64 images are ~700 KB of JSON),
// not our memory.
#define IMAGE_MAX_BYTES (320 * 1024)
#define IMAGE_MAX_COUNT 4
#define IMAGE_TIMEOUT_MS 15000

// ---------------------------------- ota -------------------------------------
// Firmware updates travel either as a browser upload to POST /api/ota or as a
// pull from the relay host (GET /api/fw/latest). The image is streamed into the
// idle 4 MB slot, so nothing here scales with its size.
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
#define WEB_PROXY_PREFETCH_MAX 12
#define WEB_PROXY_PREFETCH_PAUSE_MS 60
#define WEB_PROXY_MAX_IMAGES 8
#define WEB_PROXY_MAX_SCRIPTS 4
#define WEB_PROXY_MAX_INLINE 4096        // inline <script> bigger than this goes
#define WEB_PROXY_MAX_INLINE_STYLE 8192  // inline <style> bigger than this goes
#define WEB_PROXY_MAX_HEAD_KEEP 8192     // bigger <head> is replaced with a stub
#define WEB_PROXY_MAX_TAIL 65536         // body slice we start the rewrite from

