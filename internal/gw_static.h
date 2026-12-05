/* gw_static.h - static file route handling with zero copy send. */
#ifndef GW_STATIC_H
#define GW_STATIC_H

#include "gw_types.h"

/* Serves a file from root. Returns 0 when a response was produced. */
int gw_static_serve(gw_exchange *ex, const char *root, const char *url_path);

#endif /* GW_STATIC_H */
