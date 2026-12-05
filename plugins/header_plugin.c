/*
 * header_plugin - example request/response plugin.
 *
 * Config (INI section [plugin "header_plugin"]):
 *   response_header = X-Powered-By
 *   response_value  = mini-api-gateway
 *   deny_header     = X-Deny            # optional
 *   deny_value      = 1                 # optional
 */
#include "minigw.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char header[64];
    char value[128];
    char deny_header[64];
    char deny_value[64];
} header_plugin_state;

static void copy_cfg(char *dst, size_t n, const char *src)
{
    if (src == NULL) {
        return;
    }
    while (*src == ' ' || *src == '\t') {
        src++;
    }
    snprintf(dst, n, "%s", src);
}

static void parse_config(const char *config, header_plugin_state *st)
{
    char buf[1024];
    char *line;

    snprintf(buf, sizeof(buf), "%s", config != NULL ? config : "");
    line = buf;
    while (line != NULL && *line != '\0') {
        char *nl = strchr(line, '\n');
        char *eq;
        if (nl != NULL) {
            *nl = '\0';
        }
        eq = strchr(line, '=');
        if (eq != NULL) {
            *eq = '\0';
            if (strcmp(line, "response_header") == 0) {
                copy_cfg(st->header, sizeof(st->header), eq + 1);
            } else if (strcmp(line, "response_value") == 0) {
                copy_cfg(st->value, sizeof(st->value), eq + 1);
            } else if (strcmp(line, "deny_header") == 0) {
                copy_cfg(st->deny_header, sizeof(st->deny_header), eq + 1);
            } else if (strcmp(line, "deny_value") == 0) {
                copy_cfg(st->deny_value, sizeof(st->deny_value), eq + 1);
            }
        }
        line = nl != NULL ? nl + 1 : NULL;
    }
}

static int hp_init(gw_plugin *self, const char *config, char *err, size_t errlen)
{
    header_plugin_state *st = (header_plugin_state *)calloc(1, sizeof(header_plugin_state));
    (void)err;
    (void)errlen;
    if (st == NULL) {
        return -1;
    }
    snprintf(st->header, sizeof(st->header), "X-Plugin");
    snprintf(st->value, sizeof(st->value), "header_plugin");
    parse_config(config, st);
    self->user = st;
    return 0;
}

static void hp_shutdown(gw_plugin *self)
{
    free(self->user);
    self->user = NULL;
}

static int hp_request(gw_plugin *self, gw_request *req, gw_response *resp)
{
    header_plugin_state *st = (header_plugin_state *)self->user;
    const char *v;

    if (st->deny_header[0] != '\0') {
        v = gw_req_header(req, st->deny_header);
        if (v != NULL && strcmp(v, st->deny_value) == 0) {
            return gw_reply(resp, 403, "application/json", "{\"error\":\"blocked by plugin\"}",
                            strlen("{\"error\":\"blocked by plugin\"}"));
        }
    }
    return GW_FILTER_CONTINUE;
}

static int hp_response(gw_plugin *self, gw_request *req, gw_response *resp)
{
    header_plugin_state *st = (header_plugin_state *)self->user;
    (void)req;
    if (st->header[0] != '\0') {
        gw_set_header(resp, st->header, st->value);
    }
    return GW_FILTER_CONTINUE;
}

static const gw_plugin_desc hp_desc = {GW_PLUGIN_ABI_VERSION, "header_plugin", "1.0.0",
                                       hp_init, hp_shutdown, hp_request, hp_response};

GW_EXPORT const gw_plugin_desc *gw_plugin_entry(void)
{
    return &hp_desc;
}
