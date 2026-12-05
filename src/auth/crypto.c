/* crypto.c - SHA-256/SHA-384/SHA-512, HMAC and Base64. */

#include "gw_crypto.h"

/* --------------------------------------------------------------- SHA-256 */

static const uint32_t K256[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u,
    0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu,
    0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu,
    0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau, 0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu,
    0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
    0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u, 0x19a4c116u,
    0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u,
    0xc67178f2u};

#define ROTR32(x, n) (((x) >> (n)) | ((x) << (32 - (n))))
#define ROTR64(x, n) (((x) >> (n)) | ((x) << (64 - (n))))

static void gw_sha256_block(gw_sha256_ctx *c, const unsigned char *p)
{
    uint32_t w[64];
    uint32_t a, b, cc, d, e, f, g, h;
    int i;

    for (i = 0; i < 16; i++) {
        w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) |
               ((uint32_t)p[i * 4 + 2] << 8) | (uint32_t)p[i * 4 + 3];
    }
    for (i = 16; i < 64; i++) {
        uint32_t s0 = ROTR32(w[i - 15], 7) ^ ROTR32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ROTR32(w[i - 2], 17) ^ ROTR32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = c->h[0];
    b = c->h[1];
    cc = c->h[2];
    d = c->h[3];
    e = c->h[4];
    f = c->h[5];
    g = c->h[6];
    h = c->h[7];
    for (i = 0; i < 64; i++) {
        uint32_t S1 = ROTR32(e, 6) ^ ROTR32(e, 11) ^ ROTR32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t temp1 = h + S1 + ch + K256[i] + w[i];
        uint32_t S0 = ROTR32(a, 2) ^ ROTR32(a, 13) ^ ROTR32(a, 22);
        uint32_t maj = (a & b) ^ (a & cc) ^ (b & cc);
        uint32_t temp2 = S0 + maj;
        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = cc;
        cc = b;
        b = a;
        a = temp1 + temp2;
    }
    c->h[0] += a;
    c->h[1] += b;
    c->h[2] += cc;
    c->h[3] += d;
    c->h[4] += e;
    c->h[5] += f;
    c->h[6] += g;
    c->h[7] += h;
}

void gw_sha256_init(gw_sha256_ctx *c)
{
    c->h[0] = 0x6a09e667u;
    c->h[1] = 0xbb67ae85u;
    c->h[2] = 0x3c6ef372u;
    c->h[3] = 0xa54ff53au;
    c->h[4] = 0x510e527fu;
    c->h[5] = 0x9b05688cu;
    c->h[6] = 0x1f83d9abu;
    c->h[7] = 0x5be0cd19u;
    c->total = 0;
    c->buflen = 0;
}

void gw_sha256_update(gw_sha256_ctx *c, const void *data, size_t len)
{
    const unsigned char *p = (const unsigned char *)data;

    c->total += (uint64_t)len;
    while (len > 0) {
        size_t take = 64 - c->buflen;
        if (take > len) {
            take = len;
        }
        memcpy(c->buf + c->buflen, p, take);
        c->buflen += take;
        p += take;
        len -= take;
        if (c->buflen == 64) {
            gw_sha256_block(c, c->buf);
            c->buflen = 0;
        }
    }
}

void gw_sha256_final(gw_sha256_ctx *c, unsigned char out[32])
{
    uint64_t bits = c->total * 8;
    unsigned char pad[72];
    size_t padlen;
    int i;

    pad[0] = 0x80;
    padlen = (c->buflen < 56) ? (56 - c->buflen) : (120 - c->buflen);
    memset(pad + 1, 0, padlen - 1);
    for (i = 0; i < 8; i++) {
        pad[padlen + (size_t)i] = (unsigned char)(bits >> (56 - 8 * i));
    }
    gw_sha256_update(c, pad, padlen + 8);
    for (i = 0; i < 8; i++) {
        out[i * 4] = (unsigned char)(c->h[i] >> 24);
        out[i * 4 + 1] = (unsigned char)(c->h[i] >> 16);
        out[i * 4 + 2] = (unsigned char)(c->h[i] >> 8);
        out[i * 4 + 3] = (unsigned char)(c->h[i]);
    }
}

/* --------------------------------------------------------------- SHA-512 */

static const uint64_t K512[80] = {
    0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL,
    0x3956c25bf348b538ULL, 0x59f111f1b605d019ULL, 0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL,
    0xd807aa98a3030242ULL, 0x12835b0145706fbeULL, 0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL,
    0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL, 0xc19bf174cf692694ULL,
    0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL, 0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL,
    0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL,
    0x983e5152ee66dfabULL, 0xa831c66d2db43210ULL, 0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL,
    0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL, 0x06ca6351e003826fULL, 0x142929670a0e6e70ULL,
    0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL, 0x53380d139d95b3dfULL,
    0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL, 0x92722c851482353bULL,
    0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL, 0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL,
    0xd192e819d6ef5218ULL, 0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL,
    0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL, 0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL,
    0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL, 0x5b9cca4f7763e373ULL, 0x682e6ff3d6b2b8a3ULL,
    0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
    0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL,
    0xca273eceea26619cULL, 0xd186b8c721c0c207ULL, 0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL,
    0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL, 0x113f9804bef90daeULL, 0x1b710b35131c471bULL,
    0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL, 0x431d67c49c100d4cULL,
    0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL, 0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL};

static void gw_sha512_block(gw_sha512_ctx *c, const unsigned char *p)
{
    uint64_t w[80];
    uint64_t a, b, cc, d, e, f, g, h;
    int i;

    for (i = 0; i < 16; i++) {
        w[i] = 0;
        for (int j = 0; j < 8; j++) {
            w[i] = (w[i] << 8) | (uint64_t)p[i * 8 + j];
        }
    }
    for (i = 16; i < 80; i++) {
        uint64_t s0 = ROTR64(w[i - 15], 1) ^ ROTR64(w[i - 15], 8) ^ (w[i - 15] >> 7);
        uint64_t s1 = ROTR64(w[i - 2], 19) ^ ROTR64(w[i - 2], 61) ^ (w[i - 2] >> 6);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = c->h[0];
    b = c->h[1];
    cc = c->h[2];
    d = c->h[3];
    e = c->h[4];
    f = c->h[5];
    g = c->h[6];
    h = c->h[7];
    for (i = 0; i < 80; i++) {
        uint64_t S1 = ROTR64(e, 14) ^ ROTR64(e, 18) ^ ROTR64(e, 41);
        uint64_t ch = (e & f) ^ ((~e) & g);
        uint64_t temp1 = h + S1 + ch + K512[i] + w[i];
        uint64_t S0 = ROTR64(a, 28) ^ ROTR64(a, 34) ^ ROTR64(a, 39);
        uint64_t maj = (a & b) ^ (a & cc) ^ (b & cc);
        uint64_t temp2 = S0 + maj;
        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = cc;
        cc = b;
        b = a;
        a = temp1 + temp2;
    }
    c->h[0] += a;
    c->h[1] += b;
    c->h[2] += cc;
    c->h[3] += d;
    c->h[4] += e;
    c->h[5] += f;
    c->h[6] += g;
    c->h[7] += h;
}

void gw_sha512_init(gw_sha512_ctx *c, int bits)
{
    static const uint64_t iv512[8] = {0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL,
                                      0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL,
                                      0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL,
                                      0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL};
    static const uint64_t iv384[8] = {0xcbbb9d5dc1059ed8ULL, 0x629a292a367cd507ULL,
                                      0x9159015a3070dd17ULL, 0x152fecd8f70e5939ULL,
                                      0x67332667ffc00b31ULL, 0x8eb44a8768581511ULL,
                                      0xdb0c2e0d64f98fa7ULL, 0x47b5481dbefa4fa4ULL};
    memcpy(c->h, bits == 384 ? iv384 : iv512, sizeof(c->h));
    c->total_lo = 0;
    c->total_hi = 0;
    c->buflen = 0;
    c->digest_len = (size_t)(bits / 8);
}

void gw_sha512_update(gw_sha512_ctx *c, const void *data, size_t len)
{
    const unsigned char *p = (const unsigned char *)data;

    c->total_lo += (uint64_t)len;
    if (c->total_lo < (uint64_t)len) {
        c->total_hi++;
    }
    while (len > 0) {
        size_t take = 128 - c->buflen;
        if (take > len) {
            take = len;
        }
        memcpy(c->buf + c->buflen, p, take);
        c->buflen += take;
        p += take;
        len -= take;
        if (c->buflen == 128) {
            gw_sha512_block(c, c->buf);
            c->buflen = 0;
        }
    }
}

void gw_sha512_final(gw_sha512_ctx *c, unsigned char *out)
{
    uint64_t hi = c->total_hi;
    uint64_t lo = c->total_lo;
    unsigned char pad[256];
    size_t padlen;
    size_t i;

    /* Convert byte count into a 128 bit bit-count. */
    hi = (hi << 3) | (lo >> 61);
    lo = lo << 3;

    pad[0] = 0x80;
    padlen = (c->buflen < 112) ? (112 - c->buflen) : (240 - c->buflen);
    memset(pad + 1, 0, padlen - 1);
    for (i = 0; i < 8; i++) {
        pad[padlen + i] = (unsigned char)(hi >> (56 - 8 * i));
        pad[padlen + 8 + i] = (unsigned char)(lo >> (56 - 8 * i));
    }
    gw_sha512_update(c, pad, padlen + 16);

    for (i = 0; i < 8; i++) {
        int j;
        for (j = 0; j < 8; j++) {
            out[i * 8 + (size_t)j] = (unsigned char)(c->h[i] >> (56 - 8 * j));
        }
    }
}

/* ------------------------------------------------------------------ HMAC */

int gw_hmac(const char *alg, const void *key, size_t key_len, const void *data, size_t data_len,
            unsigned char *out)
{
    int is512 = 0;
    size_t block = 64;
    size_t digest = 32;
    int bits = 512;
    unsigned char k[128];
    unsigned char pad[128];
    unsigned char inner[64];
    size_t i;

    if (alg == NULL) {
        return 0;
    }
    if (gw_str_ieq(alg, "HS256")) {
        is512 = 0;
        block = 64;
        digest = 32;
    } else if (gw_str_ieq(alg, "HS384")) {
        is512 = 1;
        block = 128;
        digest = 48;
        bits = 384;
    } else if (gw_str_ieq(alg, "HS512")) {
        is512 = 1;
        block = 128;
        digest = 64;
        bits = 512;
    } else {
        return 0;
    }

    memset(k, 0, sizeof(k));
    if (key_len > block) {
        if (is512) {
            gw_sha512_ctx h;
            gw_sha512_init(&h, bits);
            gw_sha512_update(&h, key, key_len);
            gw_sha512_final(&h, k);
        } else {
            gw_sha256_ctx h;
            gw_sha256_init(&h);
            gw_sha256_update(&h, key, key_len);
            gw_sha256_final(&h, k);
        }
    } else {
        memcpy(k, key, key_len);
    }

    if (is512) {
        gw_sha512_ctx inner_ctx;
        gw_sha512_ctx outer_ctx;

        for (i = 0; i < block; i++) {
            pad[i] = (unsigned char)(k[i] ^ 0x36);
        }
        gw_sha512_init(&inner_ctx, bits);
        gw_sha512_update(&inner_ctx, pad, block);
        gw_sha512_update(&inner_ctx, data, data_len);
        gw_sha512_final(&inner_ctx, inner);

        for (i = 0; i < block; i++) {
            pad[i] = (unsigned char)(k[i] ^ 0x5c);
        }
        gw_sha512_init(&outer_ctx, bits);
        gw_sha512_update(&outer_ctx, pad, block);
        gw_sha512_update(&outer_ctx, inner, digest);
        gw_sha512_final(&outer_ctx, out);
        return (int)digest;
    }

    {
        gw_sha256_ctx inner_ctx;
        gw_sha256_ctx outer_ctx;

        for (i = 0; i < block; i++) {
            pad[i] = (unsigned char)(k[i] ^ 0x36);
        }
        gw_sha256_init(&inner_ctx);
        gw_sha256_update(&inner_ctx, pad, block);
        gw_sha256_update(&inner_ctx, data, data_len);
        gw_sha256_final(&inner_ctx, inner);

        for (i = 0; i < block; i++) {
            pad[i] = (unsigned char)(k[i] ^ 0x5c);
        }
        gw_sha256_init(&outer_ctx);
        gw_sha256_update(&outer_ctx, pad, block);
        gw_sha256_update(&outer_ctx, inner, 32);
        gw_sha256_final(&outer_ctx, out);
        return 32;
    }
}

/* ---------------------------------------------------------------- Base64 */

static const char B64_STD[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static const char B64_URL[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

size_t gw_b64_encode(const void *data, size_t len, char *out, size_t out_len, int url_safe)
{
    const unsigned char *p = (const unsigned char *)data;
    const char *tbl = url_safe ? B64_URL : B64_STD;
    size_t need = 4 * ((len + 2) / 3);
    size_t i;
    size_t oi = 0;

    if (out_len < need + 1) {
        return 0;
    }
    for (i = 0; i + 2 < len; i += 3) {
        uint32_t v = ((uint32_t)p[i] << 16) | ((uint32_t)p[i + 1] << 8) | p[i + 2];
        out[oi++] = tbl[(v >> 18) & 63];
        out[oi++] = tbl[(v >> 12) & 63];
        out[oi++] = tbl[(v >> 6) & 63];
        out[oi++] = tbl[v & 63];
    }
    if (i < len) {
        uint32_t v = (uint32_t)p[i] << 16;
        int rest = (int)(len - i);
        if (rest == 2) {
            v |= (uint32_t)p[i + 1] << 8;
        }
        out[oi++] = tbl[(v >> 18) & 63];
        out[oi++] = tbl[(v >> 12) & 63];
        if (rest == 2) {
            out[oi++] = tbl[(v >> 6) & 63];
            if (!url_safe) {
                out[oi++] = '=';
            }
        } else {
            if (!url_safe) {
                out[oi++] = '=';
                out[oi++] = '=';
            }
        }
    }
    out[oi] = '\0';
    return oi;
}

static int b64_val(char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+' || c == '-') return 62;
    if (c == '/' || c == '_') return 63;
    return -1;
}

int gw_b64_decode(const char *in, size_t in_len, unsigned char *out, size_t out_len, int url_safe)
{
    size_t i;
    size_t oi = 0;
    int quad[4];
    int qn = 0;

    (void)url_safe;
    for (i = 0; i < in_len; i++) {
        char c = in[i];
        int v;

        if (c == '=' || c == '\r' || c == '\n' || c == ' ' || c == '\t') {
            continue;
        }
        v = b64_val(c);
        if (v < 0) {
            return -1;
        }
        quad[qn++] = v;
        if (qn == 4) {
            if (oi >= out_len) {
                return -1;
            }
            out[oi++] = (unsigned char)((quad[0] << 2) | (quad[1] >> 4));
            if (oi < out_len) {
                out[oi++] = (unsigned char)(((quad[1] & 15) << 4) | (quad[2] >> 2));
            }
            if (oi < out_len) {
                out[oi++] = (unsigned char)(((quad[2] & 3) << 6) | quad[3]);
            }
            qn = 0;
        }
    }
    if (qn == 2) {
        if (oi >= out_len) {
            return -1;
        }
        out[oi++] = (unsigned char)((quad[0] << 2) | (quad[1] >> 4));
    } else if (qn == 3) {
        if (oi + 1 >= out_len) {
            return -1;
        }
        out[oi++] = (unsigned char)((quad[0] << 2) | (quad[1] >> 4));
        out[oi++] = (unsigned char)(((quad[1] & 15) << 4) | (quad[2] >> 2));
    } else if (qn == 1) {
        return -1;
    }
    return (int)oi;
}

void gw_sha256_hex(const void *data, size_t len, char out[65])
{
    gw_sha256_ctx c;
    unsigned char digest[32];

    gw_sha256_init(&c);
    gw_sha256_update(&c, data, len);
    gw_sha256_final(&c, digest);
    gw_hex_encode(digest, sizeof(digest), out);
}
