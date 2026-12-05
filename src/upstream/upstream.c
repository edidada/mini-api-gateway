/* upstream.c - server list management and health bookkeeping. */

#include "gw_upstream.h"

gw_upstream_server *gw_upstream_find(gw_upstream *up, const char *name)
{
    int i;

    for (i = 0; i < up->nservers; i++) {
        if (gw_str_eq(up->servers[i].name, name)) {
            return &up->servers[i];
        }
    }
    return NULL;
}

int gw_upstream_add_spec(gw_upstream *up, const char *spec, char *err, size_t errlen)
{
    char buf[256];
    char *cursor;
    const char *addr_text;
    gw_upstream_server *srv;
    int weight = 1;

    if (up->servers == NULL) {
        up->servers =
            (gw_upstream_server *)calloc(GW_MAX_UPSTREAM_SERVERS, sizeof(gw_upstream_server));
        if (up->servers == NULL) {
            return -1;
        }
        up->cap_servers = GW_MAX_UPSTREAM_SERVERS;
    }
    if (up->nservers >= GW_MAX_UPSTREAM_SERVERS) {
        snprintf(err, errlen, "upstream '%s': too many servers", up->name);
        return -1;
    }
    snprintf(buf, sizeof(buf), "%s", spec);
    cursor = buf;
    addr_text = gw_next_token(&cursor, ' ');
    if (addr_text == NULL) {
        return -1;
    }
    srv = &up->servers[up->nservers];
    memset(srv, 0, sizeof(*srv));
    if (gw_addr_parse(addr_text, 80, &srv->addr, err, errlen) != 0) {
        return -1;
    }
    snprintf(srv->name, sizeof(srv->name), "%s", addr_text);
    {
        const char *opt;
        while ((opt = gw_next_token(&cursor, ' ')) != NULL) {
            if (gw_str_prefix(opt, "weight=")) {
                weight = atoi(opt + 7);
            }
        }
    }
    if (weight < 1) {
        weight = 1;
    }
    if (weight > 1000) {
        weight = 1000;
    }
    srv->weight = weight;
    srv->healthy = 1;
    srv->removed = 0;
    srv->index = up->nservers;
    gw_pool_init(&srv->pool, up->pool_size, up->idle_timeout_ms);
    up->nservers++;
    up->version++;
    return 0;
}

int gw_upstream_sync(gw_upstream *up, char **specs, int count, char *err, size_t errlen)
{
    int i;
    int changed = 0;

    gw_mutex_lock(&up->lock);
    for (i = 0; i < up->nservers; i++) {
        up->servers[i].removed = 1;
    }
    for (i = 0; i < count; i++) {
        char name[128];
        const char *sp;
        gw_upstream_server *srv;

        snprintf(name, sizeof(name), "%s", specs[i]);
        sp = strchr(name, ' ');
        if (sp != NULL) {
            name[sp - name] = '\0';
        }
        srv = gw_upstream_find(up, name);
        if (srv != NULL) {
            srv->removed = 0;
            if (!srv->healthy) {
                srv->healthy = 1;
                srv->consecutive_failures = 0;
                changed = 1;
            }
        } else if (gw_upstream_add_spec(up, specs[i], err, errlen) == 0) {
            changed = 1;
        }
    }
    for (i = 0; i < up->nservers; i++) {
        if (up->servers[i].removed && up->servers[i].healthy) {
            up->servers[i].healthy = 0;
            changed = 1;
            GW_LOGI("upstream '%s': node %s removed by discovery", up->name, up->servers[i].name);
        }
    }
    if (changed) {
        up->version++;
    }
    gw_mutex_unlock(&up->lock);
    return 0;
}

void gw_upstream_mark(gw_upstream *up, gw_upstream_server *srv, int healthy)
{
    if (srv == NULL) {
        return;
    }
    if (srv->healthy != healthy) {
        GW_LOGW("upstream '%s': node %s is now %s", up->name, srv->name,
                healthy ? "UP" : "DOWN");
    }
    srv->healthy = healthy ? 1 : 0;
    if (healthy) {
        srv->consecutive_failures = 0;
    }
}

void gw_upstream_record_failure(gw_upstream *up, gw_upstream_server *srv)
{
    if (srv == NULL) {
        return;
    }
    srv->consecutive_failures++;
    if (srv->consecutive_failures >= 3) {
        gw_upstream_mark(up, srv, 0);
    }
}

void gw_upstream_add_active(gw_upstream *up, gw_upstream_server *srv, int delta)
{
    if (srv == NULL) {
        return;
    }
    gw_mutex_lock(&up->lock);
    srv->active_conns += delta;
    if (srv->active_conns < 0) {
        srv->active_conns = 0;
    }
    gw_mutex_unlock(&up->lock);
}
