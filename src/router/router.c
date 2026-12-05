/* router.c - longest prefix match with per-route method masks. */

#include "gw_router.h"

#include <stdlib.h>

static int route_cmp(const void *a, const void *b)
{
    const gw_route *ra = *(const gw_route *const *)a;
    const gw_route *rb = *(const gw_route *const *)b;
    size_t la = strlen(ra->prefix);
    size_t lb = strlen(rb->prefix);

    if (la != lb) {
        return la > lb ? -1 : 1;
    }
    if (ra->exact != rb->exact) {
        return ra->exact ? -1 : 1;
    }
    /* Stable fallback so configuration order is preserved. */
    return ra->index - rb->index;
}

gw_router *gw_router_create(gw_config *cfg)
{
    gw_router *r = (gw_router *)calloc(1, sizeof(gw_router));
    size_t i;

    if (r == NULL) {
        return NULL;
    }
    gw_rwlock_init(&r->lock);
    if (cfg->nroutes == 0) {
        return r;
    }
    r->routes = (gw_route **)calloc(cfg->nroutes, sizeof(gw_route *));
    if (r->routes == NULL) {
        free(r);
        return NULL;
    }
    for (i = 0; i < cfg->nroutes; i++) {
        r->routes[i] = &cfg->routes[i];
    }
    r->count = cfg->nroutes;
    qsort(r->routes, r->count, sizeof(gw_route *), route_cmp);
    return r;
}

void gw_router_destroy(gw_router *r)
{
    if (r == NULL) {
        return;
    }
    gw_rwlock_destroy(&r->lock);
    free(r->routes);
    free(r);
}

gw_route *gw_router_match(gw_router *r, const char *method, const char *path)
{
    gw_route *found = NULL;
    unsigned int bit;
    size_t i;

    if (r == NULL || method == NULL || path == NULL) {
        return NULL;
    }
    bit = gw_http_method_bit(method);
    gw_rwlock_rdlock(&r->lock);
    for (i = 0; i < r->count; i++) {
        gw_route *route = r->routes[i];
        if ((route->methods & bit) == 0) {
            continue;
        }
        if (route->exact) {
            if (gw_str_eq(route->prefix, path)) {
                found = route;
                break;
            }
        } else {
            size_t plen = strlen(route->prefix);
            if (plen == 0) {
                found = route;
                break;
            }
            if (strncmp(path, route->prefix, plen) == 0) {
                found = route;
                break;
            }
        }
    }
    gw_rwlock_unlock(&r->lock);
    return found;
}

int gw_router_swap(gw_router *r, gw_route **routes, size_t count)
{
    gw_route **old;

    if (r == NULL) {
        return -1;
    }
    if (count > 0) {
        qsort(routes, count, sizeof(gw_route *), route_cmp);
    }
    gw_rwlock_wrlock(&r->lock);
    old = r->routes;
    r->routes = routes;
    r->count = count;
    gw_rwlock_unlock(&r->lock);
    free(old);
    return 0;
}
