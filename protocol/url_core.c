#include "url_core.h"

#include <string.h>

size_t url_host(const char* url, char* out, size_t cap) {
  if (out != NULL && cap > 0) out[0] = '\0';
  if (url == NULL || out == NULL || cap == 0) return 0;

  const char* host = url;
  const char* scheme = strstr(url, "://");
  if (scheme != NULL) host = scheme + 3;

  // Authority ends at the first path/query/fragment separator.
  size_t len = strcspn(host, "/?#");

  // A colon after the host starts the port; it can only appear in the authority
  // (IPv6 brackets are out of scope, see the header).
  // Cast: this file is compiled as C by the ESP toolchain and as C++ by the
  // host test harness, and memchr() returns void* in one, const char* in the
  // other.
  const char* colon = (const char*)memchr(host, ':', len);
  if (colon != NULL) len = (size_t)(colon - host);

  if (len >= cap) len = cap - 1;
  memcpy(out, host, len);
  out[len] = '\0';
  return len;
}
