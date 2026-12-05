/* gw_discovery.h - etcd v3 service discovery. */
#ifndef GW_DISCOVERY_H
#define GW_DISCOVERY_H

#include "gw_types.h"

typedef struct gw_discovery gw_discovery;

gw_discovery *gw_discovery_start(gw_gateway *gw);
void gw_discovery_stop(gw_discovery *d);
/* One reconciliation pass, exposed for tests and the admin API. */
int gw_discovery_sync_once(gw_gateway *gw, char *err, size_t errlen);

#endif /* GW_DISCOVERY_H */
