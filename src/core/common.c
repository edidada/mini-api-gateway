/* common.c - buffer, string and parsing helpers. */

#include "gw_common.h"

#include <ctype.h>
#include <time.h>

/* ------------------------------------------------------------- byte buffer */

int gw_buf_init(gw_buf *b, size_t cap)
{
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
    if (cap > 0) {
        b->data = (char *)malloc(cap);
        if (b->data == NULL) {
            return -1;
        }
        b->cap = cap;
        b->data[0] = '\0';
    }
    return 0;
}

void gw_buf_free(gw_buf *b)
{
    free(b->data);
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

int gw_buf_reserve(gw_buf *b, size_t extra)
{
    size_t need;
    size_t cap;
    char *p;

    if (extra > (size_t)-1 - b->len - 1) {
        return -1;
    }
    need = b->len + extra + 1;
    if (need <= b->cap) {
        return 0;
    }
    cap = b->cap != 0 ? b->cap : 64;
    while (cap < need) {
        if (cap > ((size_t)-1) / 2) {
            cap = need;
            break;
        }
        cap *= 2;
    }
    p = (char *)realloc(b->data, cap);
    if (p == NULL) {
        return -1;
    }
    b->data = p;
    b->cap = cap;
    if (b->len == 0) {
        b->data[0] = '\0';
    }
    return 0;
}

int gw_buf_append(gw_buf *b, const void *data, size_t len)
{
    if (gw_buf_reserve(b, len) != 0) {
        return -1;
    }
    if (len > 0 && data != NULL) {
        memcpy(b->data + b->len, data, len);
    }
    b->len += len;
    b->data[b->len] = '\0';
    return 0;
}

int gw_buf_puts(gw_buf *b, const char *s)
{
    return s != NULL ? gw_buf_append(b, s, strlen(s)) : 0;
}

int gw_buf_putc(gw_buf *b, char c)
{
    return gw_buf_append(b, &c, 1);
}

int gw_buf_printf(gw_buf *b, const char *fmt, ...)
{
    va_list ap;
    int need;

    va_start(ap, fmt);
    need = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (need < 0) {
        return -1;
    }
    if (gw_buf_reserve(b, (size_t)need + 1) != 0) {
        return -1;
    }
    va_start(ap, fmt);
    vsnprintf(b->data + b->len, (size_t)need + 1, fmt, ap);
    va_end(ap);
    b->len += (size_t)need;
    return 0;
}

void gw_buf_reset(gw_buf *b)
{
    b->len = 0;
    if (b->data != NULL) {
        b->data[0] = '\0';
    }
}

const char *gw_buf_cstr(gw_buf *b)
{
    if (b->data == NULL) {
        if (gw_buf_reserve(b, 0) != 0) {
            return "";
        }
        b->data[0] = '\0';
        return b->data;
    }
    b->data[b->len] = '\0';
    return b->data;
}

/* ------------------------------------------------------------ string utils */

char *gw_str_dup(const char *s)
{
    size_t len;
    char *p;

    if (s == NULL) {
        return NULL;
    }
    len = strlen(s);
    p = (char *)malloc(len + 1);
    if (p == NULL) {
        return NULL;
    }
    memcpy(p, s, len + 1);
    return p;
}

char *gw_str_ndup(const char *s, size_t n)
{
    size_t len;
    char *p;

    if (s == NULL) {
        return NULL;
    }
    len = 0;
    while (len < n && s[len] != '\0') {
        len++;
    }
    p = (char *)malloc(len + 1);
    if (p == NULL) {
        return NULL;
    }
    memcpy(p, s, len);
    p[len] = '\0';
    return p;
}

char *gw_str_trim(char *s)
{
    char *end;

    if (s == NULL) {
        return NULL;
    }
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n' || *s == '\v' || *s == '\f') {
        s++;
    }
    end = s + strlen(s);
    while (end > s) {
        char c = end[-1];
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n' && c != '\v' && c != '\f') {
            break;
        }
        end--;
    }
    *end = '\0';
    return s;
}

int gw_str_eq(const char *a, const char *b)
{
    if (a == NULL || b == NULL) {
        return a == b;
    }
    return strcmp(a, b) == 0;
}

int gw_stricmp(const char *a, const char *b)
{
    unsigned char ca;
    unsigned char cb;

    if (a == NULL || b == NULL) {
        return a == b ? 0 : (a == NULL ? -1 : 1);
    }
    while (*a != '\0' && *b != '\0') {
        ca = (unsigned char)tolower((unsigned char)*a);
        cb = (unsigned char)tolower((unsigned char)*b);
        if (ca != cb) {
            return (int)ca - (int)cb;
        }
        a++;
        b++;
    }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

int gw_strnicmp(const char *a, const char *b, size_t n)
{
    size_t i;

    for (i = 0; i < n; i++) {
        unsigned char ca = (unsigned char)tolower((unsigned char)a[i]);
        unsigned char cb = (unsigned char)tolower((unsigned char)b[i]);
        if (ca != cb) {
            return (int)ca - (int)cb;
        }
        if (a[i] == '\0') {
            return 0;
        }
    }
    return 0;
}

int gw_str_ieq(const char *a, const char *b)
{
    return gw_stricmp(a, b) == 0;
}

int gw_str_prefix(const char *s, const char *prefix)
{
    size_t n;

    if (s == NULL || prefix == NULL) {
        return 0;
    }
    n = strlen(prefix);
    return strncmp(s, prefix, n) == 0;
}

int gw_str_suffix(const char *s, const char *suffix)
{
    size_t ls;
    size_t lp;

    if (s == NULL || suffix == NULL) {
        return 0;
    }
    ls = strlen(s);
    lp = strlen(suffix);
    if (lp > ls) {
        return 0;
    }
    return strcmp(s + ls - lp, suffix) == 0;
}

const char *gw_next_token(char **cursor, char sep)
{
    char *s;
    char *start;
    char *end;

    if (cursor == NULL || *cursor == NULL) {
        return NULL;
    }
    s = *cursor;
    while (*s == sep || *s == ' ' || *s == '\t') {
        s++;
    }
    if (*s == '\0') {
        *cursor = NULL;
        return NULL;
    }
    start = s;
    while (*s != '\0' && *s != sep) {
        s++;
    }
    if (*s == sep) {
        *s = '\0';
        s++;
    }
    *cursor = s;

    end = start + strlen(start);
    while (end > start) {
        char c = end[-1];
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') {
            break;
        }
        end--;
    }
    *end = '\0';
    return start;
}

/* --------------------------------------------------------------- parsers */

int gw_parse_int(const char *s, int def)
{
    long long v;
    if (s == NULL || *s == '\0') {
        return def;
    }
    v = gw_parse_ll(s, (long long)def);
    return (int)v;
}

long long gw_parse_ll(const char *s, long long def)
{
    char *end = NULL;
    long long v;

    if (s == NULL) {
        return def;
    }
    while (*s == ' ' || *s == '\t') {
        s++;
    }
    if (*s == '\0') {
        return def;
    }
    v = strtoll(s, &end, 10);
    if (end == s) {
        return def;
    }
    while (end != NULL && (*end == ' ' || *end == '\t')) {
        end++;
    }
    if (end != NULL && *end != '\0') {
        return gw_parse_size(s, def);
    }
    return v;
}

double gw_parse_double(const char *s, double def)
{
    char *end = NULL;
    double v;

    if (s == NULL || *s == '\0') {
        return def;
    }
    v = strtod(s, &end);
    if (end == s) {
        return def;
    }
    return v;
}

int gw_parse_bool(const char *s, int def)
{
    if (s == NULL || *s == '\0') {
        return def;
    }
    if (gw_str_ieq(s, "true") || gw_str_ieq(s, "yes") || gw_str_ieq(s, "on") ||
        gw_str_ieq(s, "1") || gw_str_ieq(s, "enabled")) {
        return 1;
    }
    if (gw_str_ieq(s, "false") || gw_str_ieq(s, "no") || gw_str_ieq(s, "off") ||
        gw_str_ieq(s, "0") || gw_str_ieq(s, "disabled")) {
        return 0;
    }
    return def;
}

long long gw_parse_size(const char *s, long long def)
{
    char *end = NULL;
    double v;
    long long mult = 1;

    if (s == NULL) {
        return def;
    }
    while (*s == ' ' || *s == '\t') {
        s++;
    }
    if (*s == '\0') {
        return def;
    }
    v = strtod(s, &end);
    if (end == s) {
        return def;
    }
    while (*end == ' ' || *end == '\t') {
        end++;
    }
    if (*end != '\0') {
        if (gw_str_ieq(end, "ms")) {
            mult = 1;
        } else if (gw_str_ieq(end, "s") || gw_str_ieq(end, "sec")) {
            mult = 1000;
        } else if (gw_str_ieq(end, "m") || gw_str_ieq(end, "min")) {
            mult = 60 * 1000;
        } else if (gw_str_ieq(end, "h")) {
            mult = 60 * 60 * 1000;
        } else if (gw_str_ieq(end, "k") || gw_str_ieq(end, "kb")) {
            mult = 1024;
        } else if (gw_str_ieq(end, "mb")) {
            mult = 1024 * 1024;
        } else if (gw_str_ieq(end, "g") || gw_str_ieq(end, "gb")) {
            mult = 1024LL * 1024LL * 1024LL;
        } else if (gw_str_ieq(end, "b")) {
            mult = 1;
        } else {
            return def;
        }
    }
    return (long long)(v * (double)mult);
}

/* ----------------------------------------------------------------- misc */

static gw_mutex g_rand_lock;
static int g_rand_ready = 0;
static uint64_t g_rand_state = 0x9E3779B97F4A7C15ULL;

static void gw_rand_seed(void)
{
    if (!g_rand_ready) {
        gw_mutex_init(&g_rand_lock);
        g_rand_state ^= (uint64_t)gw_now_ms() * 0xBF58476D1CE4E5B9ULL;
        g_rand_state ^= (uint64_t)gw_getpid() * 0x94D049BB133111EBULL;
        g_rand_state ^= (uint64_t)(uintptr_t)&g_rand_state;
        g_rand_ready = 1;
    }
}

uint64_t gw_rand64(void)
{
    uint64_t x;

    gw_rand_seed();
    gw_mutex_lock(&g_rand_lock);
    x = g_rand_state;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    g_rand_state = x;
    gw_mutex_unlock(&g_rand_lock);
    return x * 2685821657736338717ULL;
}

void gw_hex_encode(const unsigned char *in, size_t n, char *out)
{
    static const char hex[] = "0123456789abcdef";
    size_t i;

    for (i = 0; i < n; i++) {
        out[i * 2] = hex[in[i] >> 4];
        out[i * 2 + 1] = hex[in[i] & 0x0F];
    }
    out[n * 2] = '\0';
}

void gw_random_hex(char *out, size_t nbytes)
{
    unsigned char tmp[64];
    size_t i;

    if (nbytes > sizeof(tmp)) {
        nbytes = sizeof(tmp);
    }
    for (i = 0; i < nbytes; i++) {
        tmp[i] = (unsigned char)(gw_rand64() & 0xFF);
    }
    gw_hex_encode(tmp, nbytes, out);
}

int gw_time_iso8601(long long epoch_ms, char *buf, size_t n)
{
    time_t secs = (time_t)(epoch_ms / 1000);
    int ms = (int)(epoch_ms % 1000);
    struct tm tmv;
    char base[32];

#if defined(GW_OS_WINDOWS)
    gmtime_s(&tmv, &secs);
#else
    gmtime_r(&secs, &tmv);
#endif
    strftime(base, sizeof(base), "%Y-%m-%dT%H:%M:%S", &tmv);
    return snprintf(buf, n, "%s.%03dZ", base, ms);
}

int gw_constant_time_eq(const void *a, const void *b, size_t n)
{
    const unsigned char *pa = (const unsigned char *)a;
    const unsigned char *pb = (const unsigned char *)b;
    unsigned char diff = 0;
    size_t i;

    for (i = 0; i < n; i++) {
        diff |= (unsigned char)(pa[i] ^ pb[i]);
    }
    return diff == 0;
}
