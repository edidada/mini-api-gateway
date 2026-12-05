/* ini.c - INI parser with repeated keys and quoted section arguments. */

#include "gw_ini.h"

static gw_ini_section *ini_add_section(gw_ini *ini, const char *name, const char *arg, int line)
{
    gw_ini_section *p;

    if (ini->count == ini->cap) {
        size_t ncap = ini->cap == 0 ? 8 : ini->cap * 2;
        p = (gw_ini_section *)realloc(ini->sections, ncap * sizeof(gw_ini_section));
        if (p == NULL) {
            return NULL;
        }
        ini->sections = p;
        ini->cap = ncap;
    }
    p = &ini->sections[ini->count];
    memset(p, 0, sizeof(*p));
    p->name = gw_str_dup(name);
    p->arg = arg != NULL && arg[0] != '\0' ? gw_str_dup(arg) : NULL;
    p->line = line;
    ini->count++;
    return p;
}

static int ini_add_item(gw_ini_section *sec, const char *key, const char *value, int line)
{
    gw_ini_item *p;

    if (sec->nitems == sec->cap) {
        size_t ncap = sec->cap == 0 ? 8 : sec->cap * 2;
        p = (gw_ini_item *)realloc(sec->items, ncap * sizeof(gw_ini_item));
        if (p == NULL) {
            return -1;
        }
        sec->items = p;
        sec->cap = ncap;
    }
    sec->items[sec->nitems].key = gw_str_dup(key);
    sec->items[sec->nitems].value = gw_str_dup(value);
    sec->items[sec->nitems].line = line;
    if (sec->items[sec->nitems].key == NULL || sec->items[sec->nitems].value == NULL) {
        free(sec->items[sec->nitems].key);
        free(sec->items[sec->nitems].value);
        return -1;
    }
    sec->nitems++;
    return 0;
}

/* Removes comments (outside quotes) in place and returns the trimmed line. */
static char *ini_strip_comment(char *line)
{
    char quote = 0;
    size_t i;

    for (i = 0; line[i] != '\0'; i++) {
        char c = line[i];
        if (quote != 0) {
            if (c == quote) {
                quote = 0;
            }
            continue;
        }
        if (c == '"' || c == '\'') {
            quote = c;
            continue;
        }
        if (c == '#' || c == ';') {
            if (i == 0 || line[i - 1] == ' ' || line[i - 1] == '\t') {
                line[i] = '\0';
                break;
            }
        }
    }
    return gw_str_trim(line);
}

static void ini_unquote(char *value)
{
    size_t len = strlen(value);

    if (len < 2) {
        return;
    }
    if ((value[0] == '"' && value[len - 1] == '"') || (value[0] == '\'' && value[len - 1] == '\'')) {
        memmove(value, value + 1, len - 2);
        value[len - 2] = '\0';
    }
}

int gw_ini_parse(const char *text, gw_ini *out, char *err, size_t errlen)
{
    char *copy;
    char *line_start;
    gw_ini_section *current = NULL;
    int line_no = 0;

    memset(out, 0, sizeof(*out));
    if (text == NULL) {
        return 0;
    }
    copy = gw_str_dup(text);
    if (copy == NULL) {
        return -1;
    }

    line_start = copy;
    while (line_start != NULL && *line_start != '\0') {
        char *nl = strchr(line_start, '\n');
        char *line;
        size_t len;

        if (nl != NULL) {
            *nl = '\0';
        }
        line_no++;
        len = strlen(line_start);
        if (len > 0 && line_start[len - 1] == '\r') {
            line_start[len - 1] = '\0';
        }
        line = ini_strip_comment(line_start);

        if (*line != '\0') {
            if (*line == '[') {
                char *close = strrchr(line, ']');
                char *content;
                char *sp;
                char *name;
                char *arg = NULL;

                if (close == NULL) {
                    if (err != NULL && errlen > 0) {
                        snprintf(err, errlen, "line %d: unterminated section header", line_no);
                    }
                    free(copy);
                    gw_ini_free(out);
                    return -1;
                }
                *close = '\0';
                content = gw_str_trim(line + 1);
                sp = content;
                while (*sp != '\0' && *sp != ' ' && *sp != '\t') {
                    sp++;
                }
                if (*sp != '\0') {
                    *sp = '\0';
                    arg = gw_str_trim(sp + 1);
                    ini_unquote(arg);
                }
                name = gw_str_trim(content);
                if (*name == '\0') {
                    if (err != NULL && errlen > 0) {
                        snprintf(err, errlen, "line %d: empty section name", line_no);
                    }
                    free(copy);
                    gw_ini_free(out);
                    return -1;
                }
                current = ini_add_section(out, name, arg, line_no);
                if (current == NULL) {
                    free(copy);
                    gw_ini_free(out);
                    return -1;
                }
            } else {
                char *eq = strchr(line, '=');
                if (eq == NULL) {
                    if (err != NULL && errlen > 0) {
                        snprintf(err, errlen, "line %d: expected 'key = value'", line_no);
                    }
                    free(copy);
                    gw_ini_free(out);
                    return -1;
                }
                *eq = '\0';
                {
                    char *key = gw_str_trim(line);
                    char *value = gw_str_trim(eq + 1);
                    ini_unquote(value);
                    if (*key == '\0') {
                        if (err != NULL && errlen > 0) {
                            snprintf(err, errlen, "line %d: empty key", line_no);
                        }
                        free(copy);
                        gw_ini_free(out);
                        return -1;
                    }
                    if (current == NULL) {
                        current = ini_add_section(out, "global", NULL, line_no);
                        if (current == NULL) {
                            free(copy);
                            gw_ini_free(out);
                            return -1;
                        }
                    }
                    if (ini_add_item(current, key, value, line_no) != 0) {
                        free(copy);
                        gw_ini_free(out);
                        return -1;
                    }
                }
            }
        }

        if (nl == NULL) {
            break;
        }
        line_start = nl + 1;
    }

    free(copy);
    return 0;
}

int gw_ini_parse_file(const char *path, gw_ini *out, char *err, size_t errlen)
{
    char *text = NULL;
    size_t len = 0;

    if (gw_file_read_all(path, &text, &len) != 0) {
        if (err != NULL && errlen > 0) {
            snprintf(err, errlen, "cannot read '%s'", path);
        }
        return -1;
    }
    if (gw_ini_parse(text, out, err, errlen) != 0) {
        free(text);
        return -1;
    }
    free(text);
    return 0;
}

void gw_ini_free(gw_ini *ini)
{
    size_t i;
    size_t j;

    for (i = 0; i < ini->count; i++) {
        gw_ini_section *sec = &ini->sections[i];
        free(sec->name);
        free(sec->arg);
        for (j = 0; j < sec->nitems; j++) {
            free(sec->items[j].key);
            free(sec->items[j].value);
        }
        free(sec->items);
    }
    free(ini->sections);
    memset(ini, 0, sizeof(*ini));
}

const gw_ini_section *gw_ini_find(const gw_ini *ini, const char *name, const char *arg)
{
    size_t i;

    for (i = 0; i < ini->count; i++) {
        const gw_ini_section *sec = &ini->sections[i];
        if (!gw_str_ieq(sec->name, name)) {
            continue;
        }
        if (arg == NULL && sec->arg == NULL) {
            return sec;
        }
        if (arg != NULL && sec->arg != NULL && gw_str_eq(sec->arg, arg)) {
            return sec;
        }
    }
    return NULL;
}

size_t gw_ini_count_sections(const gw_ini *ini, const char *name)
{
    size_t i;
    size_t n = 0;

    for (i = 0; i < ini->count; i++) {
        if (gw_str_ieq(ini->sections[i].name, name)) {
            n++;
        }
    }
    return n;
}

const char *gw_ini_get(const gw_ini_section *sec, const char *key, const char *def)
{
    size_t i;

    if (sec == NULL) {
        return def;
    }
    for (i = 0; i < sec->nitems; i++) {
        if (gw_str_ieq(sec->items[i].key, key)) {
            return sec->items[i].value;
        }
    }
    return def;
}

int gw_ini_get_int(const gw_ini_section *sec, const char *key, int def)
{
    const char *v = gw_ini_get(sec, key, NULL);
    return v != NULL ? gw_parse_int(v, def) : def;
}

long long gw_ini_get_ll(const gw_ini_section *sec, const char *key, long long def)
{
    const char *v = gw_ini_get(sec, key, NULL);
    return v != NULL ? gw_parse_ll(v, def) : def;
}

int gw_ini_get_bool(const gw_ini_section *sec, const char *key, int def)
{
    const char *v = gw_ini_get(sec, key, NULL);
    return v != NULL ? gw_parse_bool(v, def) : def;
}

double gw_ini_get_double(const gw_ini_section *sec, const char *key, double def)
{
    const char *v = gw_ini_get(sec, key, NULL);
    return v != NULL ? gw_parse_double(v, def) : def;
}

int gw_ini_get_list(const gw_ini_section *sec, const char *key, char ***out)
{
    const char *v = gw_ini_get(sec, key, NULL);
    char *copy;
    char *cursor;
    const char *tok;
    char **list = NULL;
    int n = 0;
    int cap = 0;

    *out = NULL;
    if (v == NULL || *v == '\0') {
        return 0;
    }
    copy = gw_str_dup(v);
    if (copy == NULL) {
        return -1;
    }
    cursor = copy;
    while ((tok = gw_next_token(&cursor, ',')) != NULL) {
        if (n == cap) {
            int ncap = cap == 0 ? 4 : cap * 2;
            char **np = (char **)realloc(list, (size_t)ncap * sizeof(char *));
            if (np == NULL) {
                gw_ini_free_list(list, n);
                free(copy);
                return -1;
            }
            list = np;
            cap = ncap;
        }
        list[n] = gw_str_dup(tok);
        if (list[n] == NULL) {
            gw_ini_free_list(list, n);
            free(copy);
            return -1;
        }
        n++;
    }
    free(copy);
    *out = list;
    return n;
}

void gw_ini_free_list(char **list, int n)
{
    int i;

    for (i = 0; i < n; i++) {
        free(list[i]);
    }
    free(list);
}
