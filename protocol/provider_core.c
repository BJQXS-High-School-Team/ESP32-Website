// Provider Engine policy. Built by three toolchains (xtensa C, riscv C, host
// g++), so C99 and NULL, never nullptr. No Arduino, no IDF: the rules below are
// the part that must not change when the transport does.

#include "provider_core.h"

#include <string.h>

// ------------------------------------------------------------------- helpers

static bool has_prefix(const char* s, const char* prefix) {
  const size_t n = strlen(prefix);
  return strncmp(s, prefix, n) == 0;
}

static char lower_ascii(char c) {
  return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

// Case-insensitive substring search over a length-bounded buffer. The body is
// not NUL-terminated by contract (the caller may have filled a fixed buffer), so
// this cannot use strstr.
static bool contains_ci(const char* hay, size_t len, const char* needle) {
  if (hay == NULL || needle == NULL) return false;
  const size_t n = strlen(needle);
  if (n == 0 || len < n) return false;
  for (size_t i = 0; i + n <= len; ++i) {
    size_t k = 0;
    while (k < n && lower_ascii(hay[i + k]) == lower_ascii(needle[k])) ++k;
    if (k == n) return true;
  }
  return false;
}

static bool contains_any(const char* body, size_t len, const char* const* needles,
                         size_t count) {
  for (size_t i = 0; i < count; ++i) {
    if (contains_ci(body, len, needles[i])) return true;
  }
  return false;
}

// -------------------------------------------------------------------- errors

provider_error_t provider_error_classify(int status, const char* body, size_t len) {
  // Nothing came back at all: DNS, TCP, TLS or a read timeout. This is the one
  // case where the status is absent rather than informational, and it is
  // retryable for the same reason a 503 is.
  if (status == 0) return PROV_ERR_NETWORK;
  if (status >= 200 && status < 300) return PROV_OK;
  if (status < 0) return PROV_ERR_UNKNOWN;

  if (body == NULL) {
    len = 0;
  } else if (len > 2048u) {
    // The interesting words are always near the front, and a streaming error
    // body can be arbitrarily long.
    len = 2048u;
  }

  if (status == 401) return PROV_ERR_AUTH;

  if (status == 402 || status == 403) {
    // 402 is "pay us"; 403 is usually the key, but OpenAI returns it for a
    // billing block too, and telling the user to check their key when the
    // account has no credit sends them to the wrong screen.
    static const char* const kMoney[] = {"insufficient balance", "balance", "credit",
                                         "\xe4\xbd\x99\xe9\xa2\x9d"};
    if (contains_any(body, len, kMoney, sizeof(kMoney) / sizeof(kMoney[0]))) {
      return PROV_ERR_PAYMENT;
    }
    static const char* const kQuota[] = {"insufficient_quota", "quota", "billing"};
    if (contains_any(body, len, kQuota, sizeof(kQuota) / sizeof(kQuota[0]))) {
      return PROV_ERR_QUOTA;
    }
    return status == 402 ? PROV_ERR_PAYMENT : PROV_ERR_AUTH;
  }

  if (status == 429) {
    // `insufficient_quota` is the OpenAI code for "your plan is used up" and it
    // arrives as 429, indistinguishable from a rate limit by status alone.
    // Waiting a second does not refill a monthly allowance, so it must not land
    // in the retry bucket.
    static const char* const kQuota[] = {"insufficient_quota", "\xe9\xa2\x9d\xe5\xba\xa6"};
    if (contains_any(body, len, kQuota, sizeof(kQuota) / sizeof(kQuota[0]))) {
      return PROV_ERR_QUOTA;
    }
    return PROV_ERR_RATE_LIMIT;
  }

  if (status == 404) {
    static const char* const kModel[] = {"model", "\xe6\xa8\xa1\xe5\x9e\x8b"};
    if (contains_any(body, len, kModel, sizeof(kModel) / sizeof(kModel[0]))) {
      return PROV_ERR_MODEL;
    }
    // A 404 without the word "model" is a wrong path: the base URL points at
    // something that is not a completions endpoint.
    return PROV_ERR_BAD_REQUEST;
  }

  if (status == 413) return PROV_ERR_CONTEXT;

  if (status >= 400 && status < 500) {
    // Providers disagree on the wording, so several spellings are checked. Any
    // one of them means the input was too long, which is actionable: send less
    // history rather than repeat the same request.
    static const char* const kContext[] = {"context_length_exceeded",
                                           "maximum context length",
                                           "context window",
                                           "too many tokens",
                                           "prompt is too long",
                                           "reduce the length",
                                           "\xe4\xb8\x8a\xe4\xb8\x8b\xe6\x96\x87"};
    if (contains_any(body, len, kContext, sizeof(kContext) / sizeof(kContext[0]))) {
      return PROV_ERR_CONTEXT;
    }
    return PROV_ERR_BAD_REQUEST;
  }

  if (status >= 500 && status < 600) return PROV_ERR_SERVER;

  return PROV_ERR_UNKNOWN;
}

const char* provider_error_name(provider_error_t kind) {
  switch (kind) {
    case PROV_OK: return "ok";
    case PROV_ERR_NETWORK: return "network";
    case PROV_ERR_AUTH: return "auth";
    case PROV_ERR_PAYMENT: return "payment";
    case PROV_ERR_RATE_LIMIT: return "rate_limit";
    case PROV_ERR_QUOTA: return "quota";
    case PROV_ERR_CONTEXT: return "context";
    case PROV_ERR_MODEL: return "model";
    case PROV_ERR_BAD_REQUEST: return "bad_request";
    case PROV_ERR_SERVER: return "server";
    case PROV_ERR_UNKNOWN: return "unknown";
  }
  return "unknown";
}

const char* provider_error_text(provider_error_t kind) {
  switch (kind) {
    case PROV_OK:
      return "正常";
    case PROV_ERR_NETWORK:
      return "连不上模型服务：检查上游 WiFi 与 base URL";
    case PROV_ERR_AUTH:
      return "API key 不对或已被吊销：到 /setup 重新粘一个";
    case PROV_ERR_PAYMENT:
      return "账户余额不足：充值后再试";
    case PROV_ERR_RATE_LIMIT:
      return "请求太快，模型服务要求降速：稍后自动重试";
    case PROV_ERR_QUOTA:
      return "今天的额度用完了：等额度恢复，或换一个 key";
    case PROV_ERR_CONTEXT:
      return "上下文超过模型上限：开新会话或减少历史";
    case PROV_ERR_MODEL:
      return "这个模型名服务端不认：换一个模型";
    case PROV_ERR_BAD_REQUEST:
      return "请求本身有问题：检查 base URL 与模型名";
    case PROV_ERR_SERVER:
      return "模型服务端出错：不是这台板子的问题，稍后自动重试";
    case PROV_ERR_UNKNOWN:
      break;
  }
  return "模型服务返回了一个没见过的错误";
}

bool provider_error_retryable(provider_error_t kind) {
  switch (kind) {
    case PROV_ERR_NETWORK:
    case PROV_ERR_RATE_LIMIT:
    case PROV_ERR_SERVER:
      return true;
    case PROV_OK:
    case PROV_ERR_AUTH:
    case PROV_ERR_PAYMENT:
    case PROV_ERR_QUOTA:
    case PROV_ERR_CONTEXT:
    case PROV_ERR_MODEL:
    case PROV_ERR_BAD_REQUEST:
    case PROV_ERR_UNKNOWN:
      return false;
  }
  return false;
}

// --------------------------------------------------------------------- delay

uint32_t provider_backoff_ms(provider_error_t kind, int attempt) {
  if (!provider_error_retryable(kind)) return 0;
  if (attempt < 1) attempt = 1;

  uint32_t base = PROV_RETRY_BASE_MS;
  // A rate limit has already told us we are early, so waiting one second would
  // be a wasted round trip. A server error may clear in a second, so the same
  // caution would only delay recovery.
  if (kind == PROV_ERR_RATE_LIMIT) base = PROV_RETRY_BASE_MS * 2u;

  uint32_t delay = base;
  for (int i = 1; i < attempt && delay < PROV_RETRY_MAX_MS; ++i) {
    delay *= 2u;
  }
  if (delay > PROV_RETRY_MAX_MS) delay = PROV_RETRY_MAX_MS;
  return delay;
}

bool provider_retry_after_ms(const char* value, uint32_t* out_ms) {
  if (value == NULL || out_ms == NULL) return false;
  while (*value == ' ' || *value == '\t') ++value;

  // Only delta-seconds is accepted. The HTTP-date form is legal but no
  // inference provider sends it, and parsing dates off a board with no reliable
  // wall clock would be guesswork dressed as arithmetic.
  uint32_t seconds = 0;
  size_t digits = 0;
  while (*value >= '0' && *value <= '9') {
    if (digits < 9) {
      seconds = seconds * 10u + (uint32_t)(*value - '0');
      ++digits;
    }
    ++value;
  }
  if (digits == 0) return false;
  while (*value == ' ' || *value == '\t') ++value;
  if (*value != '\0') return false;  // trailing junk: not a number we understand

  uint64_t ms = (uint64_t)seconds * 1000u;
  if (ms > PROV_RETRY_MAX_MS) ms = PROV_RETRY_MAX_MS;
  *out_ms = (uint32_t)ms;
  return true;
}

// -------------------------------------------------------------------- models

const char* provider_use_name(provider_use_t use) {
  switch (use) {
    case PROV_USE_CHAT: return "chat";
    case PROV_USE_AGENT: return "agent";
    case PROV_USE_SUMMARY: return "summary";
    case PROV_USE_TITLE: return "title";
    case PROV_USE_VISION: return "vision";
    case PROV_USE_COUNT: break;
  }
  return "chat";
}

const char* provider_model_for(provider_use_t use, const char* const* table,
                               size_t table_len, const char* fallback) {
  if (table != NULL && (size_t)use < table_len) {
    const char* picked = table[use];
    if (picked != NULL && picked[0] != '\0') return picked;
  }
  return fallback;
}

// ----------------------------------------------------------------- base URLs

bool provider_base_url_ok(const char* base) {
  if (base == NULL) return false;

  const size_t n = strlen(base);
  if (n == 0 || n >= PROV_URL_MAX) return false;

  size_t host_at = 0;
  if (has_prefix(base, "https://")) {
    host_at = 8;
  } else if (has_prefix(base, "http://")) {
    host_at = 7;
  } else {
    return false;
  }

  // At least one host character, and nothing that would break a request line.
  if (base[host_at] == '\0' || base[host_at] == '/') return false;
  for (size_t i = 0; i < n; ++i) {
    const unsigned char c = (unsigned char)base[i];
    if (c <= ' ' || c == 0x7f) return false;
  }
  return true;
}

size_t provider_endpoint(const char* base, char* out, size_t cap) {
  if (!provider_base_url_ok(base) || out == NULL || cap == 0) return 0;

  static const char kPath[] = "/chat/completions";
  const size_t path_len = sizeof(kPath) - 1u;

  size_t n = strlen(base);
  while (n > 0 && base[n - 1] == '/') --n;

  // Most provider docs print the full endpoint. Pasting it must not produce
  // /chat/completions/chat/completions - that is a 404 the user cannot explain.
  const bool already = (n >= path_len) && (strncmp(base + n - path_len, kPath, path_len) == 0);

  const size_t need = n + (already ? 0u : path_len);
  if (need + 1u > cap) return 0;

  memcpy(out, base, n);
  if (!already) memcpy(out + n, kPath, path_len);
  out[need] = '\0';
  return need;
}

bool provider_parse_url(const char* url, provider_endpoint_t* out) {
  if (url == NULL || out == NULL) return false;
  if (!provider_base_url_ok(url)) return false;

  memset(out, 0, sizeof(*out));

  const char* rest = NULL;
  if (strncmp(url, "https://", 8) == 0) {
    out->tls = true;
    rest = url + 8;
  } else if (strncmp(url, "http://", 7) == 0) {
    out->tls = false;
    rest = url + 7;
  } else {
    return false;
  }

  // The authority ends at the first '/' or at the end of the string.
  size_t auth_len = 0;
  while (rest[auth_len] != '\0' && rest[auth_len] != '/') ++auth_len;
  if (auth_len == 0) return false;

  // Refuse userinfo. A base URL that can carry a credential is a base URL that
  // can end up in a log line or a /api/status response with one in it.
  for (size_t i = 0; i < auth_len; ++i) {
    if (rest[i] == '@') return false;
  }
  // Bracketed IPv6 literals are not something a user pastes into this field, and
  // accepting them here would mean the host compare below has to understand them.
  if (rest[0] == '[') return false;

  size_t host_len = auth_len;
  const char* port_at = NULL;
  for (size_t i = 0; i < auth_len; ++i) {
    if (rest[i] == ':') {
      port_at = rest + i;
      host_len = i;
      break;
    }
  }
  if (host_len == 0 || host_len >= PROV_HOST_MAX) return false;

  if (port_at != NULL) {
    const size_t port_len = auth_len - host_len - 1u;
    if (port_len == 0 || port_len > 5) return false;
    uint32_t value = 0;
    for (size_t i = 0; i < port_len; ++i) {
      if (port_at[1 + i] < '0' || port_at[1 + i] > '9') return false;
      value = value * 10u + (uint32_t)(port_at[1 + i] - '0');
    }
    if (value == 0 || value > 65535u) return false;
    out->port = (uint16_t)value;
    out->has_explicit_port = true;
  } else {
    out->port = out->tls ? 443u : 80u;
    out->has_explicit_port = false;
  }

  memcpy(out->host, rest, host_len);
  out->host[host_len] = '\0';

  const char* path = rest + auth_len;
  if (*path == '\0') {
    out->path[0] = '/';
    out->path[1] = '\0';
    return true;
  }
  const size_t path_len = strlen(path);
  if (path_len + 1u > PROV_PATH_MAX) return false;
  memcpy(out->path, path, path_len + 1u);
  return true;
}


// ---------------------------------------------------------------------------
// pricing
// ---------------------------------------------------------------------------

uint32_t provider_cost_milli(uint32_t in_tokens, uint32_t out_tokens) {
  // Sixty-four-bit arithmetic then a saturating clamp: a table entry of 8 yuan
  // per million tokens times a two-million-token day overflows 32 bits when it
  // is multiplied out naively, and a wrapped cost would look like a discount.
  uint64_t total = (uint64_t)in_tokens * PROV_PRICE_IN_MILLI +
                   (uint64_t)out_tokens * PROV_PRICE_OUT_MILLI;
  const uint64_t divisor = 1000000u;
  // Round up: see the header. A call that cost a tenth of a thousandth still
  // cost something, and a free-looking call is how runaway loops hide.
  total = (total + divisor - 1u) / divisor;
  if (total == 0) return 0;
  if (total > 0xFFFFFFFFu) return 0xFFFFFFFFu;
  return (uint32_t)total;
}
