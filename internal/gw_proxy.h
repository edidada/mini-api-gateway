/* gw_proxy.h - reverse proxy execution. */
#ifndef GW_PROXY_H
#define GW_PROXY_H

#include "gw_types.h"

/* Performs the upstream call, filling ex->resp. Returns 0 on success. */
int gw_proxy_forward(gw_exchange *ex, char *err, size_t errlen);

#endif /* GW_PROXY_H */
