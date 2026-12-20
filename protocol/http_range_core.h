#pragma once
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
/* One byte range only. 0 absent; 1 partial; -1 malformed/unsatisfiable. */
int http_range_parse(const char* header, size_t total, size_t* first, size_t* last);
#ifdef __cplusplus
}
#endif
