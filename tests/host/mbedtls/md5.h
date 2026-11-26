#pragma once
// Host-side stub of the mbedtls MD5 API. It records the pre-image and prints
// it, so a host test can verify the JA3 string without pulling in mbedtls.
#include <stdio.h>
#include <string.h>

struct mbedtls_md5_context {
  char buf[1024];
  size_t len;
};

inline void mbedtls_md5_init(mbedtls_md5_context* ctx) {
  ctx->len = 0;
  ctx->buf[0] = '\0';
}

inline int mbedtls_md5_starts_ret(mbedtls_md5_context* ctx) {
  ctx->len = 0;
  ctx->buf[0] = '\0';
  return 0;
}

inline int mbedtls_md5_update_ret(mbedtls_md5_context* ctx, const unsigned char* input,
                                  size_t ilen) {
  if (ctx->len + ilen >= sizeof(ctx->buf)) ilen = sizeof(ctx->buf) - 1 - ctx->len;
  memcpy(ctx->buf + ctx->len, input, ilen);
  ctx->len += ilen;
  ctx->buf[ctx->len] = '\0';
  return 0;
}

inline int mbedtls_md5_finish_ret(mbedtls_md5_context* ctx, unsigned char output[16]) {
  printf("JA3_PREIMAGE:%s\n", ctx->buf);
  for (int i = 0; i < 16; ++i) output[i] = static_cast<unsigned char>(i);
  return 0;
}

inline void mbedtls_md5_free(mbedtls_md5_context* ctx) { (void)ctx; }
