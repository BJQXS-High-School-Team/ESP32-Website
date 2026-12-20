#pragma once
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Incremental HTTP/1.1 chunk decoder. No allocation and no transport calls.
 * DATA points into input and remains valid until the caller reuses it. */
typedef struct {
    size_t left;
    size_t size;
    uint32_t line;
    uint32_t trailers;
    uint8_t state;
    uint8_t digits;
    uint8_t extension;
} http_chunk_t;
void http_chunk_init(http_chunk_t* s);
/* -1 invalid; 0 needs more bytes; 1 data; 2 complete. Always sets used. */
int http_chunk_read(http_chunk_t* s, const uint8_t* input, size_t length,
                    size_t* used, const uint8_t** data, size_t* count);
#ifdef __cplusplus
}
#endif
