/* gw_crypto.h - SHA-2, HMAC and Base64 (self contained, no OpenSSL needed). */
#ifndef GW_CRYPTO_H
#define GW_CRYPTO_H

#include "gw_common.h"

typedef struct gw_sha256_ctx {
    uint32_t h[8];
    uint64_t total;
    unsigned char buf[64];
    size_t buflen;
} gw_sha256_ctx;

void gw_sha256_init(gw_sha256_ctx *c);
void gw_sha256_update(gw_sha256_ctx *c, const void *data, size_t len);
void gw_sha256_final(gw_sha256_ctx *c, unsigned char out[32]);

typedef struct gw_sha512_ctx {
    uint64_t h[8];
    uint64_t total_lo;
    uint64_t total_hi;
    unsigned char buf[128];
    size_t buflen;
    size_t digest_len;
} gw_sha512_ctx;

/* bits is 384 or 512. */
void gw_sha512_init(gw_sha512_ctx *c, int bits);
void gw_sha512_update(gw_sha512_ctx *c, const void *data, size_t len);
void gw_sha512_final(gw_sha512_ctx *c, unsigned char *out);

/* alg: "HS256", "HS384", "HS512". Returns digest length or 0 when unsupported. */
int gw_hmac(const char *alg, const void *key, size_t key_len, const void *data, size_t data_len,
            unsigned char *out);

size_t gw_b64_encode(const void *data, size_t len, char *out, size_t out_len, int url_safe);
/* Returns decoded length or -1. */
int gw_b64_decode(const char *in, size_t in_len, unsigned char *out, size_t out_len, int url_safe);

/* Convenience helpers. */
void gw_sha256_hex(const void *data, size_t len, char out[65]);

#endif /* GW_CRYPTO_H */
