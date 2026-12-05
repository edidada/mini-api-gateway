/* gw_pool.h - per upstream keep-alive connection pool. */
#ifndef GW_POOL_H
#define GW_POOL_H

#include "gw_net.h"

typedef struct gw_pool_conn {
    gw_socket_t fd;
    long long idle_since_ms;
} gw_pool_conn;

typedef struct gw_pool {
    gw_mutex lock;
    gw_pool_conn *items;
    size_t count;
    size_t cap;
    int max_size;
    int idle_timeout_ms;
} gw_pool;

void gw_pool_init(gw_pool *p, int max_size, int idle_timeout_ms);
void gw_pool_destroy(gw_pool *p);
void gw_pool_put(gw_pool *p, gw_socket_t fd, long long now_ms);
/* Returns a pooled socket or GW_INVALID_SOCKET. */
gw_socket_t gw_pool_get(gw_pool *p, long long now_ms);
size_t gw_pool_size(gw_pool *p);
void gw_pool_close_all(gw_pool *p);

#endif /* GW_POOL_H */
