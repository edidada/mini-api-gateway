/* gw_json.h - minimal JSON parser used by etcd discovery, JWT and the admin API. */
#ifndef GW_JSON_H
#define GW_JSON_H

#include "gw_common.h"

typedef enum gw_json_type {
    GW_JSON_NULL = 0,
    GW_JSON_BOOL,
    GW_JSON_NUMBER,
    GW_JSON_STRING,
    GW_JSON_ARRAY,
    GW_JSON_OBJECT
} gw_json_type;

typedef struct gw_json {
    gw_json_type type;
    int boolean;
    double number;
    char *str;
    size_t str_len;
    struct gw_json **items; /* array elements or object values */
    char **keys;            /* object keys */
    size_t count;
} gw_json;

gw_json *gw_json_parse(const char *text, size_t len, char *err, size_t errlen);
void gw_json_free(gw_json *v);

gw_json_type gw_json_type_of(const gw_json *v);
const gw_json *gw_json_obj_get(const gw_json *v, const char *key);
const gw_json *gw_json_at(const gw_json *v, size_t index);
size_t gw_json_len(const gw_json *v);
const char *gw_json_str(const gw_json *v, const char *def);
double gw_json_number(const gw_json *v, double def);
int gw_json_boolean(const gw_json *v, int def);

void gw_json_escape(gw_buf *out, const char *s);

#endif /* GW_JSON_H */
