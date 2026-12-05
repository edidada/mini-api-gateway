/* json.c - recursive descent JSON parser (no external dependency). */

#include "gw_json.h"

#include <math.h>

typedef struct {
    const char *begin;
    const char *p;
    const char *end;
    char *err;
    size_t errlen;
    int depth;
} jparser;

static void jerr(jparser *jp, const char *msg)
{
    if (jp->err != NULL && jp->errlen > 0 && jp->err[0] == '\0') {
        snprintf(jp->err, jp->errlen, "%s near offset %ld", msg, (long)(jp->p - jp->begin));
    }
}

static void jskip(jparser *jp)
{
    while (jp->p < jp->end) {
        char c = *jp->p;
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            jp->p++;
        } else {
            break;
        }
    }
}

static gw_json *jnew(gw_json_type t)
{
    gw_json *v = (gw_json *)calloc(1, sizeof(gw_json));
    if (v != NULL) {
        v->type = t;
    }
    return v;
}

static int jhex4(jparser *jp, unsigned int *out)
{
    unsigned int v = 0;
    int i;

    if (jp->end - jp->p < 4) {
        return -1;
    }
    for (i = 0; i < 4; i++) {
        char c = jp->p[i];
        v <<= 4;
        if (c >= '0' && c <= '9') {
            v |= (unsigned int)(c - '0');
        } else if (c >= 'a' && c <= 'f') {
            v |= (unsigned int)(c - 'a' + 10);
        } else if (c >= 'A' && c <= 'F') {
            v |= (unsigned int)(c - 'A' + 10);
        } else {
            return -1;
        }
    }
    jp->p += 4;
    *out = v;
    return 0;
}

static int jutf8(gw_buf *b, unsigned int cp)
{
    char tmp[4];
    size_t n;

    if (cp < 0x80) {
        tmp[0] = (char)cp;
        n = 1;
    } else if (cp < 0x800) {
        tmp[0] = (char)(0xC0 | (cp >> 6));
        tmp[1] = (char)(0x80 | (cp & 0x3F));
        n = 2;
    } else if (cp < 0x10000) {
        tmp[0] = (char)(0xE0 | (cp >> 12));
        tmp[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        tmp[2] = (char)(0x80 | (cp & 0x3F));
        n = 3;
    } else {
        tmp[0] = (char)(0xF0 | (cp >> 18));
        tmp[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        tmp[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
        tmp[3] = (char)(0x80 | (cp & 0x3F));
        n = 4;
    }
    return gw_buf_append(b, tmp, n);
}

static char *jparse_string_raw(jparser *jp, size_t *out_len)
{
    gw_buf b;

    if (jp->p >= jp->end || *jp->p != '"') {
        jerr(jp, "expected string");
        return NULL;
    }
    jp->p++;
    if (gw_buf_init(&b, 32) != 0) {
        return NULL;
    }
    while (jp->p < jp->end) {
        unsigned char c = (unsigned char)*jp->p;
        if (c == '"') {
            jp->p++;
            *out_len = b.len;
            return b.data;
        }
        if (c == '\\') {
            jp->p++;
            if (jp->p >= jp->end) {
                gw_buf_free(&b);
                return NULL;
            }
            switch (*jp->p) {
            case '"': gw_buf_putc(&b, '"'); jp->p++; break;
            case '\\': gw_buf_putc(&b, '\\'); jp->p++; break;
            case '/': gw_buf_putc(&b, '/'); jp->p++; break;
            case 'b': gw_buf_putc(&b, '\b'); jp->p++; break;
            case 'f': gw_buf_putc(&b, '\f'); jp->p++; break;
            case 'n': gw_buf_putc(&b, '\n'); jp->p++; break;
            case 'r': gw_buf_putc(&b, '\r'); jp->p++; break;
            case 't': gw_buf_putc(&b, '\t'); jp->p++; break;
            case 'u': {
                unsigned int cp;
                jp->p++;
                if (jhex4(jp, &cp) != 0) {
                    gw_buf_free(&b);
                    return NULL;
                }
                if (cp >= 0xD800 && cp <= 0xDBFF && jp->end - jp->p >= 6 && jp->p[0] == '\\' &&
                    jp->p[1] == 'u') {
                    unsigned int lo;
                    jp->p += 2;
                    if (jhex4(jp, &lo) != 0) {
                        gw_buf_free(&b);
                        return NULL;
                    }
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                }
                jutf8(&b, cp);
                break;
            }
            default:
                gw_buf_free(&b);
                return NULL;
            }
            continue;
        }
        if (c < 0x20) {
            gw_buf_free(&b);
            return NULL;
        }
        gw_buf_putc(&b, (char)c);
        jp->p++;
    }
    gw_buf_free(&b);
    return NULL;
}

static gw_json *jparse_value(jparser *jp);

static gw_json *jparse_array(jparser *jp)
{
    gw_json *v = jnew(GW_JSON_ARRAY);
    size_t cap = 0;

    if (v == NULL) {
        return NULL;
    }
    jp->p++; /* '[' */
    jskip(jp);
    if (jp->p < jp->end && *jp->p == ']') {
        jp->p++;
        return v;
    }
    for (;;) {
        gw_json *item = jparse_value(jp);
        if (item == NULL) {
            gw_json_free(v);
            return NULL;
        }
        if (v->count == cap) {
            size_t ncap = cap == 0 ? 4 : cap * 2;
            gw_json **np = (gw_json **)realloc(v->items, ncap * sizeof(gw_json *));
            if (np == NULL) {
                gw_json_free(item);
                gw_json_free(v);
                return NULL;
            }
            v->items = np;
            cap = ncap;
        }
        v->items[v->count++] = item;
        jskip(jp);
        if (jp->p < jp->end && *jp->p == ',') {
            jp->p++;
            jskip(jp);
            continue;
        }
        if (jp->p < jp->end && *jp->p == ']') {
            jp->p++;
            return v;
        }
        jerr(jp, "expected ',' or ']'");
        gw_json_free(v);
        return NULL;
    }
}

static gw_json *jparse_object(jparser *jp)
{
    gw_json *v = jnew(GW_JSON_OBJECT);
    size_t cap = 0;

    if (v == NULL) {
        return NULL;
    }
    jp->p++; /* '{' */
    jskip(jp);
    if (jp->p < jp->end && *jp->p == '}') {
        jp->p++;
        return v;
    }
    for (;;) {
        size_t klen = 0;
        char *key = jparse_string_raw(jp, &klen);
        gw_json *item;

        if (key == NULL) {
            gw_json_free(v);
            return NULL;
        }
        jskip(jp);
        if (jp->p >= jp->end || *jp->p != ':') {
            free(key);
            gw_json_free(v);
            jerr(jp, "expected ':'");
            return NULL;
        }
        jp->p++;
        item = jparse_value(jp);
        if (item == NULL) {
            free(key);
            gw_json_free(v);
            return NULL;
        }
        if (v->count == cap) {
            size_t ncap = cap == 0 ? 4 : cap * 2;
            gw_json **np = (gw_json **)realloc(v->items, ncap * sizeof(gw_json *));
            char **nk = (char **)realloc(v->keys, ncap * sizeof(char *));
            if (np == NULL || nk == NULL) {
                free(key);
                gw_json_free(item);
                gw_json_free(v);
                return NULL;
            }
            v->items = np;
            v->keys = nk;
            cap = ncap;
        }
        v->keys[v->count] = key;
        v->items[v->count] = item;
        v->count++;
        jskip(jp);
        if (jp->p < jp->end && *jp->p == ',') {
            jp->p++;
            jskip(jp);
            continue;
        }
        if (jp->p < jp->end && *jp->p == '}') {
            jp->p++;
            return v;
        }
        jerr(jp, "expected ',' or '}'");
        gw_json_free(v);
        return NULL;
    }
}

static gw_json *jparse_value(jparser *jp)
{
    gw_json *v;

    jskip(jp);
    if (jp->p >= jp->end) {
        jerr(jp, "unexpected end of input");
        return NULL;
    }
    if (jp->depth++ > 32) {
        jerr(jp, "nesting too deep");
        return NULL;
    }
    switch (*jp->p) {
    case '{':
        v = jparse_object(jp);
        break;
    case '[':
        v = jparse_array(jp);
        break;
    case '"': {
        size_t len = 0;
        char *s = jparse_string_raw(jp, &len);
        if (s == NULL) {
            jp->depth--;
            return NULL;
        }
        v = jnew(GW_JSON_STRING);
        if (v != NULL) {
            v->str = s;
            v->str_len = len;
        } else {
            free(s);
        }
        break;
    }
    case 't':
        if (jp->end - jp->p >= 4 && memcmp(jp->p, "true", 4) == 0) {
            jp->p += 4;
            v = jnew(GW_JSON_BOOL);
            if (v != NULL) {
                v->boolean = 1;
            }
        } else {
            jerr(jp, "invalid token");
            v = NULL;
        }
        break;
    case 'f':
        if (jp->end - jp->p >= 5 && memcmp(jp->p, "false", 5) == 0) {
            jp->p += 5;
            v = jnew(GW_JSON_BOOL);
        } else {
            jerr(jp, "invalid token");
            v = NULL;
        }
        break;
    case 'n':
        if (jp->end - jp->p >= 4 && memcmp(jp->p, "null", 4) == 0) {
            jp->p += 4;
            v = jnew(GW_JSON_NULL);
        } else {
            jerr(jp, "invalid token");
            v = NULL;
        }
        break;
    default: {
        char *end = NULL;
        double d;
        d = strtod(jp->p, &end);
        if (end == jp->p) {
            jerr(jp, "invalid value");
            v = NULL;
        } else {
            jp->p = end;
            v = jnew(GW_JSON_NUMBER);
            if (v != NULL) {
                v->number = d;
            }
        }
        break;
    }
    }
    jp->depth--;
    return v;
}

gw_json *gw_json_parse(const char *text, size_t len, char *err, size_t errlen)
{
    jparser jp;
    gw_json *v;

    if (err != NULL && errlen > 0) {
        err[0] = '\0';
    }
    memset(&jp, 0, sizeof(jp));
    jp.begin = text;
    jp.p = text;
    jp.end = text + len;
    jp.err = err;
    jp.errlen = errlen;

    v = jparse_value(&jp);
    if (v == NULL) {
        return NULL;
    }
    jskip(&jp);
    if (jp.p != jp.end) {
        jerr(&jp, "trailing characters");
        gw_json_free(v);
        return NULL;
    }
    return v;
}

void gw_json_free(gw_json *v)
{
    size_t i;

    if (v == NULL) {
        return;
    }
    for (i = 0; i < v->count; i++) {
        gw_json_free(v->items[i]);
        if (v->keys != NULL) {
            free(v->keys[i]);
        }
    }
    free(v->items);
    free(v->keys);
    free(v->str);
    free(v);
}

gw_json_type gw_json_type_of(const gw_json *v)
{
    return v != NULL ? v->type : GW_JSON_NULL;
}

const gw_json *gw_json_obj_get(const gw_json *v, const char *key)
{
    size_t i;

    if (v == NULL || v->type != GW_JSON_OBJECT) {
        return NULL;
    }
    for (i = 0; i < v->count; i++) {
        if (gw_str_eq(v->keys[i], key)) {
            return v->items[i];
        }
    }
    return NULL;
}

const gw_json *gw_json_at(const gw_json *v, size_t index)
{
    if (v == NULL || index >= v->count) {
        return NULL;
    }
    if (v->type != GW_JSON_ARRAY && v->type != GW_JSON_OBJECT) {
        return NULL;
    }
    return v->items[index];
}

size_t gw_json_len(const gw_json *v)
{
    if (v == NULL) {
        return 0;
    }
    if (v->type != GW_JSON_ARRAY && v->type != GW_JSON_OBJECT) {
        return 0;
    }
    return v->count;
}

const char *gw_json_str(const gw_json *v, const char *def)
{
    if (v == NULL || v->type != GW_JSON_STRING) {
        return def;
    }
    return v->str;
}

double gw_json_number(const gw_json *v, double def)
{
    if (v == NULL || v->type != GW_JSON_NUMBER) {
        return def;
    }
    return v->number;
}

int gw_json_boolean(const gw_json *v, int def)
{
    if (v == NULL || v->type != GW_JSON_BOOL) {
        return def;
    }
    return v->boolean;
}

void gw_json_escape(gw_buf *out, const char *s)
{
    gw_buf_putc(out, '"');
    for (; s != NULL && *s != '\0'; s++) {
        unsigned char c = (unsigned char)*s;
        switch (c) {
        case '"': gw_buf_puts(out, "\\\""); break;
        case '\\': gw_buf_puts(out, "\\\\"); break;
        case '\n': gw_buf_puts(out, "\\n"); break;
        case '\r': gw_buf_puts(out, "\\r"); break;
        case '\t': gw_buf_puts(out, "\\t"); break;
        default:
            if (c < 0x20) {
                gw_buf_printf(out, "\\u%04x", c);
            } else {
                gw_buf_putc(out, (char)c);
            }
            break;
        }
    }
    gw_buf_putc(out, '"');
}
