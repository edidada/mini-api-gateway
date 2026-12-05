/*
 * maintenance_plugin - short circuits requests while maintenance mode is on.
 *
 * Config (INI section [plugin "maintenance_plugin"]):
 *   enabled = true
 *   message = scheduled maintenance
 */
#include "minigw.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    int enabled;
    char message[256];
} maintenance_state;

static int mp_init(gw_plugin *self, const char *config, char *err, size_t errlen)
{
    maintenance_state *st = (maintenance_state *)calloc(1, sizeof(maintenance_state));
    char buf[1024];
    char *line;
    (void)err;
    (void)errlen;

    if (st == NULL) {
        return -1;
    }
    snprintf(st->message, sizeof(st->message), "maintenance in progress");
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
            if (strcmp(line, "enabled") == 0) {
                st->enabled = (strcmp(eq + 1, "true") == 0 || strcmp(eq + 1, "1") == 0);
            } else if (strcmp(line, "message") == 0) {
                snprintf(st->message, sizeof(st->message), "%s", eq + 1);
            }
        }
        line = nl != NULL ? nl + 1 : NULL;
    }
    self->user = st;
    gw_plugin_log("maintenance_plugin enabled=%d", st->enabled);
    return 0;
}

static void mp_shutdown(gw_plugin *self)
{
    free(self->user);
    self->user = NULL;
}

static int mp_request(gw_plugin *self, gw_request *req, gw_response *resp)
{
    maintenance_state *st = (maintenance_state *)self->user;
    char body[512];
    (void)req;

    if (!st->enabled) {
        return GW_FILTER_CONTINUE;
    }
    snprintf(body, sizeof(body), "{\"error\":\"service unavailable\",\"message\":\"%s\"}",
             st->message);
    gw_set_header(resp, "Retry-After", "30");
    return gw_reply(resp, 503, "application/json", body, strlen(body));
}

static const gw_plugin_desc mp_desc = {GW_PLUGIN_ABI_VERSION, "maintenance_plugin", "1.0.0",
                                       mp_init, mp_shutdown, mp_request, NULL};

GW_EXPORT const gw_plugin_desc *gw_plugin_entry(void)
{
    return &mp_desc;
}
