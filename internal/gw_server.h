/* gw_server.h - listener, worker pool and connection lifecycle. */
#ifndef GW_SERVER_H
#define GW_SERVER_H

#include "gw_types.h"

typedef struct gw_server gw_server;

gw_server *gw_server_start(gw_gateway *gw, char *err, size_t errlen);
void gw_server_stop(gw_server *s);
int gw_server_active(gw_server *s);

/* Implemented in admin.c, used for the admin listener. */
int gw_admin_handle(gw_gateway *gw, gw_conn *conn, gw_request *req, gw_response *resp);

#endif /* GW_SERVER_H */
