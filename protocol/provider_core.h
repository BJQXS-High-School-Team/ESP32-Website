#pragma once

// Provider Engine, policy half (GOAL.md 24 Phase 3.1). Pure C so the rules can
// be tested on a PC: what an HTTP status means, whether trying again could
// possibly help, how long to wait before it, which model a given job should use,
// and whether a base URL is usable.
//
// The split is deliberate and matches the rest of /protocol: this file decides,
// the Arduino adapter (src/AiClient.cpp, src/AiProvider.cpp) does the I/O. A
// classification rule that only exists inside a socket read is a rule nobody can
// regression-test, and "429 means wait" is exactly the kind of thing that gets
// quietly broken by a refactor.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// ------------------------------------------------------------------- errors
//
// The classes are chosen by what the caller should DO, not by what the provider
// said. Two providers returning 429 for different reasons still mean "wait",
// and two returning 400 for different reasons still mean "the request is wrong,
// resending it unchanged cannot help".

typedef enum {
  PROV_OK = 0,
  // No response at all: DNS, TCP, TLS, or the read timed out.
  PROV_ERR_NETWORK,
  // 401 / 403 with an auth-shaped body. The key is wrong or revoked.
  PROV_ERR_AUTH,
  // 402, or a body that says the account is out of credit.
  PROV_ERR_PAYMENT,
  // 429: the caller is going too fast. Retrying after a delay is the fix.
  PROV_ERR_RATE_LIMIT,
  // 429/403 whose body says quota rather than rate: the day's or month's
  // allowance is gone, and waiting a second will not bring it back.
  PROV_ERR_QUOTA,
  // 400/413 whose body mentions the context window. Retrying unchanged is
  // useless, but retrying with less history is not.
  PROV_ERR_CONTEXT,
  // 404 whose body names the model (or the route).
  PROV_ERR_MODEL,
  // Any other 4xx: our request is malformed.
  PROV_ERR_BAD_REQUEST,
  // 5xx and 529. The provider is having a bad time; retry later.
  PROV_ERR_SERVER,
  PROV_ERR_UNKNOWN
} provider_error_t;

// HTTP status plus whatever body we managed to read. `status` 0 means "no
// response was received at all". `body` may be NULL; only the first ~2 KB are
// examined, because the interesting words are always near the front and a
// streaming error can be arbitrarily long.
provider_error_t provider_error_classify(int status, const char* body, size_t len);

// Stable identifier for logs and the wire ("rate_limit", "auth", ...).
const char* provider_error_name(provider_error_t kind);

// One sentence a person can act on, in the UI's voice. Deliberately not the
// provider's own wording: "insufficient_quota" tells a user nothing about which
// screen to open.
const char* provider_error_text(provider_error_t kind);

// Whether the identical request could succeed later. AUTH, PAYMENT, QUOTA,
// BAD_REQUEST and MODEL are terminal; the rest are worth a retry. CONTEXT is
// terminal as-is but the caller may shrink the input, which is a different
// request, so it reports false here.
bool provider_error_retryable(provider_error_t kind);

// -------------------------------------------------------------------- delay
//
// Exponential with a per-class floor and a cap. RATE_LIMIT starts higher because
// the provider has already told us we are early; SERVER starts lower because
// the peer may come back in a second.

#define PROV_RETRY_BASE_MS 1000u
#define PROV_RETRY_MAX_MS 60000u
#define PROV_RETRY_ATTEMPTS 4

// `attempt` is 1 for the first retry. Returns 0 when the kind is not retryable,
// so a caller that ignores provider_error_retryable() still cannot sleep on a
// hopeless error.
uint32_t provider_backoff_ms(provider_error_t kind, int attempt);

// Honours a Retry-After value the provider sent, clamped to [0, PROV_RETRY_MAX_MS].
// Accepts delta-seconds ("120"). Returns false when the header is absent or not a
// number, so the caller falls back to provider_backoff_ms().
bool provider_retry_after_ms(const char* value, uint32_t* out_ms);

// ------------------------------------------------------------------- models
//
// A job is not a model. A one-line title and an agent turn want different
// things from the same provider, and hard-coding one model id per provider is
// how a board ends up paying chat prices for summaries.

typedef enum {
  PROV_USE_CHAT = 0,   // the /ai conversation
  PROV_USE_AGENT,      // the tool-calling loop
  PROV_USE_SUMMARY,    // compressing history, checkpoint notes
  PROV_USE_TITLE,      // naming a session
  PROV_USE_VISION,     // pictures
  PROV_USE_COUNT
} provider_use_t;

const char* provider_use_name(provider_use_t use);

// Picks a model for a use from a per-use table that may contain holes: an empty
// or NULL entry falls back to `fallback`, and an empty fallback means "the
// caller has nothing to send and should say so". Keeping the fallback in the
// table's owner (the provider entry) rather than here is what lets one provider
// run a cheap model for titles and a good one for chat.
const char* provider_model_for(provider_use_t use, const char* const* table,
                               size_t table_len, const char* fallback);

// ---------------------------------------------------------------- base URLs
//
// The custom-base-URL case is what makes "OpenAI compatible" more than a
// marketing phrase: any host that speaks /chat/completions should work.

#define PROV_URL_MAX 192u

// http:// or https://, a non-empty host, no spaces or control characters, and
// short enough to fit the field. Trailing slashes are allowed here; joining
// handles them.
bool provider_base_url_ok(const char* base);

// Joins `base` with the completions path. A base that already ends with the path
// is returned unchanged, so a user pasting the full endpoint URL (which is what
// most docs show) does not get /chat/completions/chat/completions. Returns the
// written length, or 0 when the result would not fit or the base is invalid.
size_t provider_endpoint(const char* base, char* out, size_t cap);

// A base URL is not usable until it is split again: the client connects with a
// host and a port and sends a path, not a string. Splitting it here rather than
// in the adapter is what lets the setup page validate a URL before it is stored,
// so a typo is refused at the form instead of arriving later as a socket error.
#define PROV_HOST_MAX 64u
#define PROV_PATH_MAX 128u

typedef struct {
  char host[PROV_HOST_MAX];
  char path[PROV_PATH_MAX];
  uint16_t port;   // 80 / 443 when the URL does not say
  bool tls;        // https
  bool has_explicit_port;
} provider_endpoint_t;

// Splits an absolute URL. The path is everything after the host, always starting
// with '/'; a URL with no path gets "/". A URL carrying userinfo ("user:pass@")
// is refused: credentials belong in the key field, and a base URL that can hide
// one is a way to leak one into a log.
bool provider_parse_url(const char* url, provider_endpoint_t* out);

// ---- pricing ---------------------------------------------------------------
//
// What a run costs, in thousandths of a yuan. The token counts handed in here are
// estimates derived from character counts: usage_core.c parses the provider's own
// `usage` block for the monitor page, but the quota and this price table still run
// on characters, because retries, gateways and dropped streams may report nothing.
// That makes the number a budget guard rather than an invoice: good enough to stop
// a runaway loop, never to be shown to an accountant as the exact amount spent.
//
// Prices are DeepSeek's published list prices, per million tokens. They live in
// one table in provider_core.c because the money budget is useless if the price
// is spread across three files.

#define PROV_PRICE_IN_MILLI 2000u    // ¥2.00 / 1M input tokens
#define PROV_PRICE_OUT_MILLI 8000u   // ¥8.00 / 1M output tokens

// Cost of one run. Rounds UP: a run that spent a fraction of a token still spent
// something, and rounding to zero is how a budget of "free" gets discovered by
// accident. Input is charged for the prompt the model had to read (the whole
// re-sent history), output for what it wrote.
uint32_t provider_cost_milli(uint32_t in_tokens, uint32_t out_tokens);

#ifdef __cplusplus
}
#endif
