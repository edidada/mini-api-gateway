/* gw_lb.h - load balancing strategies. */
#ifndef GW_LB_H
#define GW_LB_H

#include "gw_types.h"

/* Picks a healthy server. hash_key is used by consistent hashing (may be NULL). */
int gw_lb_pick(gw_upstream *up, const char *hash_key, gw_upstream_server **out);
void gw_lb_invalidate(gw_upstream *up);
const char *gw_lb_name(gw_lb_strategy s);

#endif /* GW_LB_H */
