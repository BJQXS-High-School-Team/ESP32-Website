// Pulling the host out of a URL, without the rest of a URL parser.
//
// This exists because of a real bug: `egress=auto` handed the whole URL to the
// rule table (`choose("http://192.168.1.50:8099/x")`), the suffix never matched,
// and rules silently never applied to real requests. A five line helper in the
// route handler fixed the behaviour; putting it here lets a host test pin it.
//
// Scope is deliberately narrow: the fetch route only accepts `http://<IPv4>…`,
// so there is no userinfo, no IPv6 literal and no scheme guessing. Anything that
// does not look like `scheme://host…` is treated as a bare host.

#ifndef PROTOCOL_URL_CORE_H
#define PROTOCOL_URL_CORE_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// Copies the host part of `url` into `out` (always NUL terminated when cap > 0)
// and returns its length, or 0 when there is nothing to copy.
//
//   "http://192.168.1.50:8099/x" -> "192.168.1.50"
//   "https://api.deepseek.com/v1" -> "api.deepseek.com"
//   "deepseek.com"               -> "deepseek.com"
//   "http://1.1.1.1"             -> "1.1.1.1"
//   ""                           -> ""
size_t url_host(const char* url, char* out, size_t cap);

#ifdef __cplusplus
}
#endif

#endif  // PROTOCOL_URL_CORE_H
