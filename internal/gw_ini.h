/* gw_ini.h - small INI reader (section/key model, repeats allowed). */
#ifndef GW_INI_H
#define GW_INI_H

#include "gw_common.h"

typedef struct gw_ini_item {
    char *key;
    char *value;
    int line;
} gw_ini_item;

typedef struct gw_ini_section {
    char *name;
    char *arg; /* optional quoted argument, e.g. [route "orders"] */
    gw_ini_item *items;
    size_t nitems;
    size_t cap;
    int line;
} gw_ini_section;

typedef struct gw_ini {
    gw_ini_section *sections;
    size_t count;
    size_t cap;
} gw_ini;

int gw_ini_parse(const char *text, gw_ini *out, char *err, size_t errlen);
int gw_ini_parse_file(const char *path, gw_ini *out, char *err, size_t errlen);
void gw_ini_free(gw_ini *ini);

const gw_ini_section *gw_ini_find(const gw_ini *ini, const char *name, const char *arg);
/* Returns the number of sections with the given name. */
size_t gw_ini_count_sections(const gw_ini *ini, const char *name);

const char *gw_ini_get(const gw_ini_section *sec, const char *key, const char *def);
int gw_ini_get_int(const gw_ini_section *sec, const char *key, int def);
long long gw_ini_get_ll(const gw_ini_section *sec, const char *key, long long def);
int gw_ini_get_bool(const gw_ini_section *sec, const char *key, int def);
double gw_ini_get_double(const gw_ini_section *sec, const char *key, double def);

/* Splits a comma separated value into newly allocated strings. */
int gw_ini_get_list(const gw_ini_section *sec, const char *key, char ***out);
void gw_ini_free_list(char **list, int n);

#endif /* GW_INI_H */
