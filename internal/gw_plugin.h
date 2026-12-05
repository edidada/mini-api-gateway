/* gw_plugin.h - dynamic plugin loading and the filter chain bridge. */
#ifndef GW_PLUGIN_H
#define GW_PLUGIN_H

#include "gw_types.h"

int gw_plugins_load(gw_plugins *ps, gw_config *cfg, gw_gateway *gw, char *err, size_t errlen);
void gw_plugins_close(gw_plugins *ps);
gw_plugin *gw_plugins_find(gw_plugins *ps, const char *name);
/* Resolves route->plugin_names into plugin pointers. */
void gw_plugins_bind_routes(gw_plugins *ps, gw_config *cfg);
int gw_plugins_run_request(gw_plugins *ps, gw_exchange *ex);
int gw_plugins_run_response(gw_plugins *ps, gw_exchange *ex);
size_t gw_plugins_count(gw_plugins *ps);
const char *gw_plugins_name(gw_plugins *ps, size_t index);

#endif /* GW_PLUGIN_H */
