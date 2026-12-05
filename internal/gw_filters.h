/* gw_filters.h - request/response filter chain. */
#ifndef GW_FILTERS_H
#define GW_FILTERS_H

#include "gw_types.h"

int gw_filters_run_request(gw_exchange *ex);
int gw_filters_run_response(gw_exchange *ex);

#endif /* GW_FILTERS_H */
