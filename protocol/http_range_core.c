#include "http_range_core.h"
#include <stdint.h>
#include <string.h>
static int number(const char** p, size_t* n) {
    const char* start = *p; *n = 0;
    while (**p >= '0' && **p <= '9') {
        unsigned d = (unsigned)(*(*p)++ - '0');
        if (*n > (SIZE_MAX - d) / 10) return 0;
        *n = *n * 10 + d;
    }
    return *p != start;
}
int http_range_parse(const char* h, size_t total, size_t* first, size_t* last) {
    *first = 0; *last = total ? total - 1 : 0;
    if (!h || !*h) return 0;
    if (!total || strncmp(h, "bytes=", 6)) return -1;
    h += 6;
    if (*h == '-') {
        size_t suffix; ++h;
        if (!number(&h, &suffix) || !suffix || *h) return -1;
        *first = suffix >= total ? 0 : total - suffix;
    } else {
        if (!number(&h, first) || *h++ != '-' || *first >= total) return -1;
        if (*h && (!number(&h, last) || *h || *last < *first)) return -1;
        if (*last >= total) *last = total - 1;
    }
    return 1;
}
