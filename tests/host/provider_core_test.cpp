// Host test for the provider policy layer. The rules under test are the ones a
// refactor would quietly break: which HTTP status means "wait" and which means
// "stop", how long the wait is, and where a custom base URL ends and the
// endpoint path begins.

#include <cstdio>
#include <cstring>
#include <string>

#include "provider_core.h"

static int gChecks = 0;
static int gFails = 0;

#define CHECK(cond)                                                        \
  do {                                                                     \
    ++gChecks;                                                             \
    if (!(cond)) {                                                         \
      ++gFails;                                                            \
      std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);          \
    }                                                                      \
  } while (0)

#define CHECK_ENUM(got, want, what)                                        \
  do {                                                                     \
    ++gChecks;                                                             \
    if ((int)(got) != (int)(want)) {                                       \
      ++gFails;                                                            \
      std::printf("FAIL %s:%d  %s: got %d want %d\n", __FILE__, __LINE__,  \
                  what, (int)(got), (int)(want));                          \
    }                                                                      \
  } while (0)

#define CHECK_U32(got, want, what)                                         \
  do {                                                                     \
    ++gChecks;                                                             \
    if ((unsigned)(got) != (unsigned)(want)) {                             \
      ++gFails;                                                            \
      std::printf("FAIL %s:%d  %s: got %u want %u\n", __FILE__, __LINE__,  \
                  what, (unsigned)(got), (unsigned)(want));                \
    }                                                                      \
  } while (0)

static provider_error_t classify(int status, const char* body) {
  return provider_error_classify(status, body, body == nullptr ? 0u : std::strlen(body));
}

// ---------------------------------------------------------------- the statuses

static void test_statuses() {
  CHECK_ENUM(classify(0, nullptr), PROV_ERR_NETWORK, "no response");
  CHECK_ENUM(classify(200, nullptr), PROV_OK, "200");
  CHECK_ENUM(classify(201, ""), PROV_OK, "201");
  CHECK_ENUM(classify(204, ""), PROV_OK, "204");
  CHECK_ENUM(classify(302, ""), PROV_ERR_UNKNOWN, "redirect is not a class we know");

  CHECK_ENUM(classify(401, "{\"error\":{\"message\":\"Incorrect API key\"}}"), PROV_ERR_AUTH,
             "401");
  CHECK_ENUM(classify(403, "{\"error\":{\"message\":\"forbidden\"}}"), PROV_ERR_AUTH,
             "plain 403 is the key");

  // 402 is money, whatever the body says.
  CHECK_ENUM(classify(402, nullptr), PROV_ERR_PAYMENT, "402 with no body");
  CHECK_ENUM(classify(402, "{\"error\":\"Insufficient Balance\"}"), PROV_ERR_PAYMENT,
             "deepseek wording");

  // 403 for a billing block must not send the user to the key screen.
  CHECK_ENUM(classify(403, "{\"error\":{\"message\":\"Your account has insufficient_quota\"}}"),
             PROV_ERR_QUOTA, "403 quota");

  CHECK_ENUM(classify(500, ""), PROV_ERR_SERVER, "500");
  CHECK_ENUM(classify(502, ""), PROV_ERR_SERVER, "502");
  CHECK_ENUM(classify(503, "{\"error\":\"overloaded\"}"), PROV_ERR_SERVER, "503 overloaded");
  CHECK_ENUM(classify(529, ""), PROV_ERR_SERVER, "529");
  CHECK_ENUM(classify(418, ""), PROV_ERR_BAD_REQUEST, "other 4xx");
}

static void test_rate_vs_quota() {
  // Both arrive as 429. One is worth waiting for and one is not, and that is the
  // whole reason this layer exists.
  CHECK_ENUM(classify(429, "{\"error\":{\"message\":\"Rate limit reached\"}}"),
             PROV_ERR_RATE_LIMIT, "rate");
  CHECK_ENUM(classify(429, nullptr), PROV_ERR_RATE_LIMIT, "bare 429 defaults to rate");
  CHECK_ENUM(classify(429, "{\"error\":{\"code\":\"insufficient_quota\"}}"), PROV_ERR_QUOTA,
             "openai quota code");

  // Ordering matters: a body that says both must be read as quota, because the
  // rate phrase is the generic part.
  CHECK_ENUM(classify(429, "requests per minute limit: insufficient_quota"), PROV_ERR_QUOTA,
             "quota wins over rate wording");
  CHECK_ENUM(classify(429, "Rate limit exceeded for requests"), PROV_ERR_RATE_LIMIT,
             "rate wins when no quota word is present");
}

static void test_context_length() {
  CHECK_ENUM(classify(400, "{\"error\":{\"code\":\"context_length_exceeded\"}}"),
             PROV_ERR_CONTEXT, "openai code");
  CHECK_ENUM(classify(400, "This model's maximum context length is 65536 tokens"),
             PROV_ERR_CONTEXT, "openai message");
  CHECK_ENUM(classify(400, "prompt is too long: 210000 tokens"), PROV_ERR_CONTEXT,
             "anthropic wording");
  CHECK_ENUM(classify(400, "Please reduce the length of the messages"), PROV_ERR_CONTEXT,
             "another wording");
  CHECK_ENUM(classify(413, ""), PROV_ERR_CONTEXT, "413 is a size problem");
  CHECK_ENUM(classify(422, "too many tokens"), PROV_ERR_CONTEXT, "422 with the phrase");
  CHECK_ENUM(classify(400, "{\"error\":{\"message\":\"bad json\"}}"), PROV_ERR_BAD_REQUEST,
             "a real 400 is ours");
}

static void test_model_and_path() {
  CHECK_ENUM(classify(404, "{\"error\":{\"message\":\"The model `gpt-9` does not exist\"}}"),
             PROV_ERR_MODEL, "404 naming a model");
  CHECK_ENUM(classify(404, "404 page not found"), PROV_ERR_BAD_REQUEST,
             "404 without the word model means the base URL");
  CHECK_ENUM(classify(400, "Model Not Exist"), PROV_ERR_BAD_REQUEST,
             "a 400 naming a model is still a bad request");
}

static void test_body_bounds() {
  // The caller's body is a fixed buffer, not a C string: length must be honoured.
  const char toy[] = "XXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXinsufficient_quota";
  CHECK_ENUM(provider_error_classify(429, toy, 40), PROV_ERR_RATE_LIMIT,
             "keyword past the declared length is invisible");
  CHECK_ENUM(provider_error_classify(429, toy, sizeof(toy) - 1), PROV_ERR_QUOTA,
             "keyword inside the declared length is found");

  // A body larger than the examined window is truncated, not read past.
  std::string big(4096, 'x');
  CHECK_ENUM(provider_error_classify(429, big.c_str(), big.size()), PROV_ERR_RATE_LIMIT,
             "huge body");

  // Non-NUL-terminated buffer with a keyword at the very end.
  char raw[24];
  std::memcpy(raw, "code:insufficient_quota", 23);
  CHECK_ENUM(provider_error_classify(429, raw, 23), PROV_ERR_QUOTA, "not NUL terminated");
}

static void test_names_and_text() {
  const provider_error_t all[] = {
      PROV_OK,          PROV_ERR_NETWORK, PROV_ERR_AUTH,       PROV_ERR_PAYMENT,
      PROV_ERR_RATE_LIMIT, PROV_ERR_QUOTA, PROV_ERR_CONTEXT,   PROV_ERR_MODEL,
      PROV_ERR_BAD_REQUEST, PROV_ERR_SERVER, PROV_ERR_UNKNOWN};

  for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); ++i) {
    const char* name = provider_error_name(all[i]);
    CHECK(name != nullptr && name[0] != '\0');
    const char* text = provider_error_text(all[i]);
    CHECK(text != nullptr && std::strlen(text) > 0);
    // A name nobody else uses: /api/status and the log are read by people
    // grepping, and two kinds sharing "unknown" would make that useless.
    for (size_t j = 0; j < i; ++j) {
      CHECK(std::strcmp(provider_error_name(all[j]), name) != 0);
    }
  }
  CHECK(std::strcmp(provider_error_name(PROV_ERR_RATE_LIMIT), "rate_limit") == 0);
  CHECK(std::strcmp(provider_error_name(PROV_ERR_AUTH), "auth") == 0);
}

static void test_retryable() {
  CHECK(provider_error_retryable(PROV_ERR_NETWORK));
  CHECK(provider_error_retryable(PROV_ERR_RATE_LIMIT));
  CHECK(provider_error_retryable(PROV_ERR_SERVER));

  // Everything a retry cannot fix. QUOTA is the interesting one: it arrives as
  // 429, the same status as the retryable rate limit.
  CHECK(!provider_error_retryable(PROV_OK));
  CHECK(!provider_error_retryable(PROV_ERR_AUTH));
  CHECK(!provider_error_retryable(PROV_ERR_PAYMENT));
  CHECK(!provider_error_retryable(PROV_ERR_QUOTA));
  CHECK(!provider_error_retryable(PROV_ERR_CONTEXT));
  CHECK(!provider_error_retryable(PROV_ERR_MODEL));
  CHECK(!provider_error_retryable(PROV_ERR_BAD_REQUEST));
  CHECK(!provider_error_retryable(PROV_ERR_UNKNOWN));
}

static void test_backoff() {
  CHECK_U32(provider_backoff_ms(PROV_ERR_RATE_LIMIT, 1), 2000, "rate starts at 2 s");
  CHECK_U32(provider_backoff_ms(PROV_ERR_RATE_LIMIT, 2), 4000, "doubles");
  CHECK_U32(provider_backoff_ms(PROV_ERR_RATE_LIMIT, 3), 8000, "doubles again");

  CHECK_U32(provider_backoff_ms(PROV_ERR_SERVER, 1), 1000, "server starts at 1 s");
  CHECK_U32(provider_backoff_ms(PROV_ERR_NETWORK, 1), 1000, "network starts at 1 s");

  // The cap, reached before the attempt counter runs away.
  CHECK_U32(provider_backoff_ms(PROV_ERR_RATE_LIMIT, 6), PROV_RETRY_MAX_MS, "capped");
  CHECK_U32(provider_backoff_ms(PROV_ERR_RATE_LIMIT, 40), PROV_RETRY_MAX_MS, "still capped");
  CHECK_U32(provider_backoff_ms(PROV_ERR_SERVER, 40), PROV_RETRY_MAX_MS, "capped too");

  // Attempt 0 and negatives behave like the first retry rather than returning 0
  // or shifting by a negative amount.
  CHECK_U32(provider_backoff_ms(PROV_ERR_SERVER, 0), 1000, "attempt 0");
  CHECK_U32(provider_backoff_ms(PROV_ERR_SERVER, -3), 1000, "negative attempt");

  // A caller that ignores provider_error_retryable() cannot sleep on a hopeless
  // error, which is the property that makes the two functions safe to use apart.
  CHECK_U32(provider_backoff_ms(PROV_ERR_AUTH, 1), 0, "auth never waits");
  CHECK_U32(provider_backoff_ms(PROV_ERR_QUOTA, 3), 0, "quota never waits");
  CHECK_U32(provider_backoff_ms(PROV_OK, 1), 0, "ok never waits");
}

static void test_retry_after() {
  uint32_t ms = 0;
  CHECK(provider_retry_after_ms("30", &ms));
  CHECK_U32(ms, 30000, "30 seconds");

  // A provider asking for two minutes gets one: the board may not park itself
  // longer than the same cap the exponential path uses.
  CHECK(provider_retry_after_ms("120", &ms));
  CHECK_U32(ms, PROV_RETRY_MAX_MS, "120 s clamped to the cap");

  CHECK(provider_retry_after_ms("  7 ", &ms));
  CHECK_U32(ms, 7000, "surrounding space");

  CHECK(provider_retry_after_ms("0", &ms));
  CHECK_U32(ms, 0, "zero is a legal answer");

  // Clamped, because a provider asking for an hour must not park the board.
  CHECK(provider_retry_after_ms("999999", &ms));
  CHECK_U32(ms, PROV_RETRY_MAX_MS, "clamped");

  CHECK(!provider_retry_after_ms("", &ms));
  CHECK(!provider_retry_after_ms("abc", &ms));
  CHECK(!provider_retry_after_ms("12x", &ms));
  CHECK(!provider_retry_after_ms(nullptr, &ms));
  CHECK(!provider_retry_after_ms("5", nullptr));

  // An HTTP-date is legal in the header but not useful here; refusing it lets
  // the caller fall back to the exponential path instead of guessing.
  CHECK(!provider_retry_after_ms("Wed, 21 Oct 2026 07:28:00 GMT", &ms));
}

static void test_models() {
  const char* table[PROV_USE_COUNT] = {nullptr, "deepseek-reasoner", "", "deepseek-chat",
                                       nullptr};
  // Chat has no entry: the fallback answers.
  CHECK(std::strcmp(provider_model_for(PROV_USE_CHAT, table, PROV_USE_COUNT, "deepseek-chat"),
                    "deepseek-chat") == 0);
  // Agent has one and it wins.
  CHECK(std::strcmp(provider_model_for(PROV_USE_AGENT, table, PROV_USE_COUNT, "deepseek-chat"),
                    "deepseek-reasoner") == 0);
  // An empty string is a hole, not a model named "".
  CHECK(std::strcmp(provider_model_for(PROV_USE_SUMMARY, table, PROV_USE_COUNT, "cheap"),
                    "cheap") == 0);
  CHECK(std::strcmp(provider_model_for(PROV_USE_TITLE, table, PROV_USE_COUNT, "cheap"),
                    "deepseek-chat") == 0);
  // A NULL table is legal: one-model providers need no table at all.
  CHECK(std::strcmp(provider_model_for(PROV_USE_CHAT, nullptr, 0, "only"), "only") == 0);
  // An out-of-range use cannot index past the table.
  CHECK(std::strcmp(provider_model_for((provider_use_t)99, table, PROV_USE_COUNT, "fb"),
                    "fb") == 0);
  // No table and no fallback: the caller gets NULL and must say so itself.
  CHECK(provider_model_for(PROV_USE_CHAT, nullptr, 0, nullptr) == nullptr);
  CHECK(provider_model_for(PROV_USE_CHAT, nullptr, 0, "") == nullptr ||
        provider_model_for(PROV_USE_CHAT, nullptr, 0, "")[0] == '\0');

  CHECK(std::strcmp(provider_use_name(PROV_USE_CHAT), "chat") == 0);
  CHECK(std::strcmp(provider_use_name(PROV_USE_VISION), "vision") == 0);
  CHECK(std::strcmp(provider_use_name(PROV_USE_COUNT), "chat") == 0);
}

static void test_base_url() {
  CHECK(provider_base_url_ok("https://api.deepseek.com"));
  CHECK(provider_base_url_ok("http://192.168.1.9:8080"));
  CHECK(provider_base_url_ok("https://api.deepseek.com/"));

  CHECK(!provider_base_url_ok(nullptr));
  CHECK(!provider_base_url_ok(""));
  // A bare host is the mistake a user actually makes: the field says URL.
  CHECK(!provider_base_url_ok("api.deepseek.com"));
  CHECK(!provider_base_url_ok("ftp://api.deepseek.com"));
  CHECK(!provider_base_url_ok("https://"));
  CHECK(!provider_base_url_ok("https:///v1"));
  CHECK(!provider_base_url_ok("https://api.deepseek.com/a b"));
  CHECK(!provider_base_url_ok("https://api.deepseek.com\n/evil"));

  std::string tooLong = "https://";
  tooLong.append(PROV_URL_MAX, 'a');
  CHECK(!provider_base_url_ok(tooLong.c_str()));
}

static void test_endpoint() {
  char out[PROV_URL_MAX + 32];

  CHECK_U32(provider_endpoint("https://api.deepseek.com", out, sizeof(out)),
            41u, "bare host length");
  CHECK(std::string(out) == "https://api.deepseek.com/chat/completions");

  CHECK(provider_endpoint("https://api.deepseek.com///", out, sizeof(out)) > 0);
  CHECK(std::string(out) == "https://api.deepseek.com/chat/completions");

  CHECK(provider_endpoint("https://api.deepseek.com/v1", out, sizeof(out)) > 0);
  CHECK(std::string(out) == "https://api.deepseek.com/v1/chat/completions");

  // The docs print the full endpoint; pasting it must not double the path.
  CHECK(provider_endpoint("https://api.deepseek.com/v1/chat/completions", out, sizeof(out)) > 0);
  CHECK(std::string(out) == "https://api.deepseek.com/v1/chat/completions");

  CHECK(provider_endpoint("https://h/v1/chat/completions/", out, sizeof(out)) > 0);
  CHECK(std::string(out) == "https://h/v1/chat/completions");

  // Refusals.
  CHECK_U32(provider_endpoint("https://api.deepseek.com", out, 8), 0u, "cap too small");
  CHECK_U32(provider_endpoint("api.deepseek.com", out, sizeof(out)), 0u, "invalid base");
  CHECK_U32(provider_endpoint(nullptr, out, sizeof(out)), 0u, "null base");
  CHECK_U32(provider_endpoint("https://h", nullptr, 10), 0u, "null out");
  CHECK_U32(provider_endpoint("https://h", out, 0), 0u, "zero cap");

  // Exactly-fitting buffer: the terminator must still land.
  const size_t need = std::strlen("https://h/chat/completions");
  CHECK_U32(provider_endpoint("https://h", out, need + 1), need, "exact fit");
  CHECK(out[need] == '\0');
  CHECK_U32(provider_endpoint("https://h", out, need), 0u, "one byte short");
}

static void test_parse_url() {
  provider_endpoint_t ep;

  CHECK(provider_parse_url("https://api.deepseek.com", &ep));
  CHECK(std::string(ep.host) == "api.deepseek.com");
  CHECK(std::string(ep.path) == "/");
  CHECK_U32(ep.port, 443u, "https default port");
  CHECK(ep.tls);
  CHECK(!ep.has_explicit_port);

  CHECK(provider_parse_url("http://192.168.1.53:8080/v1", &ep));
  CHECK(std::string(ep.host) == "192.168.1.53");
  CHECK(std::string(ep.path) == "/v1");
  CHECK_U32(ep.port, 8080u, "explicit port");
  CHECK(!ep.tls);
  CHECK(ep.has_explicit_port);

  CHECK(provider_parse_url("https://gw.local:8443/v1/chat/completions", &ep));
  CHECK_U32(ep.port, 8443u, "explicit tls port");
  CHECK(std::string(ep.path) == "/v1/chat/completions");

  // Trailing slash is a path, not an empty one.
  CHECK(provider_parse_url("https://h/", &ep));
  CHECK(std::string(ep.path) == "/");

  // Refusals: a base URL must not be able to carry a credential, and the host
  // and path have to fit the fixed buffers the adapter keeps.
  CHECK(!provider_parse_url("https://user:pass@h/v1", &ep));
  CHECK(!provider_parse_url("ftp://h/v1", &ep));
  CHECK(!provider_parse_url("https://", &ep));
  CHECK(!provider_parse_url("https://h:0/v1", &ep));
  CHECK(!provider_parse_url("https://h:70000/v1", &ep));
  CHECK(!provider_parse_url("https://h:/v1", &ep));
  CHECK(!provider_parse_url("https://[::1]/v1", &ep));
  CHECK(!provider_parse_url(nullptr, &ep));
  CHECK(!provider_parse_url("https://h", nullptr));

  // A 64-byte host is the last that fits; 65 is refused rather than truncated.
  char big[128];
  std::snprintf(big, sizeof(big), "https://%s", std::string(PROV_HOST_MAX - 1, 'a').c_str());
  CHECK(provider_parse_url(big, &ep));
  CHECK_U32(std::strlen(ep.host), PROV_HOST_MAX - 1, "longest usable host");

  std::snprintf(big, sizeof(big), "https://%s", std::string(PROV_HOST_MAX, 'a').c_str());
  CHECK(!provider_parse_url(big, &ep));
}

static void test_cost() {
  // Rounds up: 1 input token at ¥2.00/1M is 0.000002 yuan, and the smallest
  // unit here is a thousandth of a yuan, so it must not come out as free.
  CHECK_U32(provider_cost_milli(0, 0), 0u, "no tokens costs nothing");
  CHECK_U32(provider_cost_milli(1, 0), 1u, "one input token still costs something");
  CHECK_U32(provider_cost_milli(0, 1), 1u, "one output token still costs something");

  // Exact multiples must not round up by one on top of an exact result.
  CHECK_U32(provider_cost_milli(1000000u / PROV_PRICE_IN_MILLI, 0), 1u,
            "exact one thousandth");
  CHECK_U32(provider_cost_milli(1000000u, 0), PROV_PRICE_IN_MILLI, "one million input");
  CHECK_U32(provider_cost_milli(0, 1000000u), PROV_PRICE_OUT_MILLI, "one million output");

  // A realistic agent step: 20k input, 1k output.
  CHECK_U32(provider_cost_milli(20000, 1000),
            (20000u * PROV_PRICE_IN_MILLI + 1000u * PROV_PRICE_OUT_MILLI + 999999u) / 1000000u,
            "agent step");

  // Output is dearer than input, which is the whole reason a token count alone
  // is not a budget.
  CHECK(provider_cost_milli(0, 100000u) > provider_cost_milli(100000u, 0));

  // The largest inputs a uint32 token count can express still fit comfortably in
  // 64-bit arithmetic, so the clamp below is defence against a future caller
  // passing nonsense rather than a case a real run reaches.
  CHECK_U32(provider_cost_milli(0xFFFFFFFFu, 0xFFFFFFFFu), 42949673u, "huge but bounded");
}

int main() {
  std::setvbuf(stdout, nullptr, _IONBF, 0);

  test_statuses();
  test_rate_vs_quota();
  test_context_length();
  test_model_and_path();
  test_body_bounds();
  test_names_and_text();
  test_retryable();
  test_backoff();
  test_retry_after();
  test_models();
  test_base_url();
  test_endpoint();
  test_parse_url();
  test_cost();

  if (gFails == 0) {
    std::printf("PASS provider_core (%d checks)\n", gChecks);
    return 0;
  }
  std::printf("FAILED provider_core (%d of %d checks)\n", gFails, gChecks);
  return 1;
}
