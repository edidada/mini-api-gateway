/* gw_upstream.h - upstream group helpers shared by discovery and health checks. */
#ifndef GW_UPSTREAM_H
#define GW_UPSTREAM_H

#include "gw_types.h"

gw_upstream_server *gw_upstream_find(gw_upstream *up, const char *name);
int gw_upstream_add_spec(gw_upstream *up, const char *spec, char *err, size_t errlen);
/* Reconciles the server list with etcd (adds new nodes, drains missing ones). */
int gw_upstream_sync(gw_upstream *up, char **specs, int count, char *err, size_t errlen);
void gw_upstream_mark(gw_upstream *up, gw_upstream_server *srv, int healthy);
void gw_upstream_record_failure(gw_upstream *up, gw_upstream_server *srv);
void gw_upstream_add_active(gw_upstream *up, gw_upstream_server *srv, int delta);

#endif /* GW_UPSTREAM_H */
