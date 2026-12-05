/* gw_router.h - path/method routing table. */
#ifndef GW_ROUTER_H
#define GW_ROUTER_H

#include "gw_types.h"

typedef struct gw_router {
    gw_rwlock lock;
    gw_route **routes;
    size_t count;
} gw_router;

gw_router *gw_router_create(gw_config *cfg);
void gw_router_destroy(gw_router *r);
/* Returns the winning route or NULL. */
gw_route *gw_router_match(gw_router *r, const char *method, const char *path);
/* Atomically replaces the route table (ownership stays with the caller). */
int gw_router_swap(gw_router *r, gw_route **routes, size_t count);

#endif /* GW_ROUTER_H */
