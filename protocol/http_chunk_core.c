#include "http_chunk_core.h"
#include <string.h>
enum { SIZE, SIZE_LF, DATA, DATA_CR, DATA_LF, TRAILER, TRAILER_LF, DONE, BAD };
void http_chunk_init(http_chunk_t* s) { memset(s, 0, sizeof(*s)); }
int http_chunk_read(http_chunk_t* s, const uint8_t* in, size_t len,
                    size_t* used, const uint8_t** data, size_t* count) {
    *used = 0; *data = NULL; *count = 0;
    if (s->state == BAD) return -1;
    if (s->state == DONE) return 2;
    while (*used < len) {
        if (s->state == DATA) {
            size_t n = len - *used;
            if (n > s->left) n = s->left;
            *data = in + *used; *count = n; *used += n; s->left -= n;
            if (!s->left) s->state = DATA_CR;
            return 1;
        }
        uint8_t c = in[(*used)++];
        switch (s->state) {
        case SIZE: {
            if (++s->line > 1024) goto bad;
            if (c == '\r') {
                if (!s->digits) goto bad;
                s->state = SIZE_LF; break;
            }
            if (s->extension) { if (c < 32 || c == 127) goto bad; break; }
            if (c == ';' && s->digits) { s->extension = 1; break; }
            unsigned digit = c >= '0' && c <= '9' ? c - '0' :
                c >= 'a' && c <= 'f' ? c - 'a' + 10 :
                c >= 'A' && c <= 'F' ? c - 'A' + 10 : 16;
            if (digit == 16 || s->size > (SIZE_MAX - digit) / 16) goto bad;
            s->size = s->size * 16 + digit; s->digits = 1; break;
        }
        case SIZE_LF:
            if (c != '\n') goto bad;
            s->left = s->size; s->line = 0;
            s->state = s->left ? DATA : TRAILER; break;
        case DATA_CR: if (c != '\r') goto bad; s->state = DATA_LF; break;
        case DATA_LF:
            if (c != '\n') goto bad;
            s->size = 0; s->digits = 0; s->extension = 0; s->line = 0;
            s->state = SIZE; break;
        case TRAILER:
            if (++s->trailers > 8192) goto bad;
            if (c == '\r') s->state = TRAILER_LF;
            else { if (c < 32 || c == 127 || ++s->line > 1024) goto bad; }
            break;
        case TRAILER_LF:
            if (c != '\n' || ++s->trailers > 8192) goto bad;
            if (!s->line) { s->state = DONE; return 2; }
            s->line = 0; s->state = TRAILER; break;
        default: goto bad;
        }
    }
    return 0;
bad:
    s->state = BAD; return -1;
}
