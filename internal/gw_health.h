/* gw_health.h - active health checking. */
#ifndef GW_HEALTH_H
#define GW_HEALTH_H

#include "gw_types.h"

typedef struct gw_health gw_health;

gw_health *gw_health_start(gw_gateway *gw);
void gw_health_stop(gw_health *h);

#endif /* GW_HEALTH_H */
