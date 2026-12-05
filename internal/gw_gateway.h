/* gw_gateway.h - top level lifecycle. */
#ifndef GW_GATEWAY_H
#define GW_GATEWAY_H

#include "gw_types.h"

gw_gateway *gw_gateway_start(const char *config_path, char *err, size_t errlen);
void gw_gateway_stop(gw_gateway *gw);
int gw_gateway_reload(gw_gateway *gw, char *err, size_t errlen);
/* Validates a configuration file without starting anything. */
int gw_gateway_check(const char *config_path, char *err, size_t errlen);

#endif /* GW_GATEWAY_H */
