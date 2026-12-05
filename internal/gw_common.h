/* gw_common.h - buffers, string helpers and small parsers shared by modules. */
#ifndef GW_COMMON_H
#define GW_COMMON_H

#include "gw_platform.h"

#include <stdarg.h>

/* ------------------------------------------------------------- byte buffer */

typedef struct gw_buf {
    char *data;
    size_t len;
    size_t cap;
} gw_buf;

int gw_buf_init(gw_buf *b, size_t cap);
void gw_buf_free(gw_buf *b);
int gw_buf_reserve(gw_buf *b, size_t extra);
int gw_buf_append(gw_buf *b, const void *data, size_t len);
int gw_buf_puts(gw_buf *b, const char *s);
int gw_buf_putc(gw_buf *b, char c);
int gw_buf_printf(gw_buf *b, const char *fmt, ...);
void gw_buf_reset(gw_buf *b);
/* Ensures NUL termination and returns the C string (never NULL once data exists). */
const char *gw_buf_cstr(gw_buf *b);

/* ------------------------------------------------------------ string utils */

char *gw_str_dup(const char *s);
char *gw_str_ndup(const char *s, size_t n);
/* Trims leading/trailing whitespace in place, returns the new start. */
char *gw_str_trim(char *s);
int gw_str_eq(const char *a, const char *b);
int gw_stricmp(const char *a, const char *b);
int gw_strnicmp(const char *a, const char *b, size_t n);
int gw_str_ieq(const char *a, const char *b);
int gw_str_prefix(const char *s, const char *prefix);
int gw_str_suffix(const char *s, const char *suffix);
/* Splits a mutable string in place. Returns the next token or NULL. */
const char *gw_next_token(char **cursor, char sep);

/* --------------------------------------------------------------- parsers */

int gw_parse_int(const char *s, int def);
long long gw_parse_ll(const char *s, long long def);
double gw_parse_double(const char *s, double def);
int gw_parse_bool(const char *s, int def);
/* Accepts plain numbers plus ms/s/m/h (time) and K/M/G (bytes). */
long long gw_parse_size(const char *s, long long def);

/* ----------------------------------------------------------------- misc */

uint64_t gw_rand64(void);
void gw_random_hex(char *out, size_t nbytes);
void gw_hex_encode(const unsigned char *in, size_t n, char *out);
int gw_time_iso8601(long long epoch_ms, char *buf, size_t n);
int gw_constant_time_eq(const void *a, const void *b, size_t n);

#endif /* GW_COMMON_H */
