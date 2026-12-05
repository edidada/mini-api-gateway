/* pool.c - LIFO keep-alive connection pool with idle eviction. */

#include "gw_pool.h"

void gw_pool_init(gw_pool *p, int max_size, int idle_timeout_ms)
{
    memset(p, 0, sizeof(*p));
    gw_mutex_init(&p->lock);
    p->max_size = max_size > 0 ? max_size : 16;
    p->idle_timeout_ms = idle_timeout_ms > 0 ? idle_timeout_ms : 30000;
}

void gw_pool_destroy(gw_pool *p)
{
    gw_pool_close_all(p);
    free(p->items);
    p->items = NULL;
    p->cap = 0;
    gw_mutex_destroy(&p->lock);
}

void gw_pool_put(gw_pool *p, gw_socket_t fd, long long now_ms)
{
    if (!gw_socket_valid(fd)) {
        return;
    }
    gw_mutex_lock(&p->lock);
    if (p->count >= (size_t)p->max_size) {
        gw_mutex_unlock(&p->lock);
        gw_socket_close(fd);
        return;
    }
    if (p->count == p->cap) {
        size_t ncap = p->cap == 0 ? 8 : p->cap * 2;
        gw_pool_conn *np = (gw_pool_conn *)realloc(p->items, ncap * sizeof(gw_pool_conn));
        if (np == NULL) {
            gw_mutex_unlock(&p->lock);
            gw_socket_close(fd);
            return;
        }
        p->items = np;
        p->cap = ncap;
    }
    p->items[p->count].fd = fd;
    p->items[p->count].idle_since_ms = now_ms;
    p->count++;
    gw_mutex_unlock(&p->lock);
}

gw_socket_t gw_pool_get(gw_pool *p, long long now_ms)
{
    gw_socket_t fd = GW_INVALID_SOCKET;

    gw_mutex_lock(&p->lock);
    while (p->count > 0) {
        gw_pool_conn c = p->items[--p->count];
        if (p->idle_timeout_ms > 0 && now_ms - c.idle_since_ms > p->idle_timeout_ms) {
            gw_socket_close(c.fd);
            continue;
        }
        fd = c.fd;
        break;
    }
    gw_mutex_unlock(&p->lock);
    return fd;
}

size_t gw_pool_size(gw_pool *p)
{
    size_t n;
    gw_mutex_lock(&p->lock);
    n = p->count;
    gw_mutex_unlock(&p->lock);
    return n;
}

void gw_pool_close_all(gw_pool *p)
{
    size_t i;

    gw_mutex_lock(&p->lock);
    for (i = 0; i < p->count; i++) {
        gw_socket_close(p->items[i].fd);
    }
    p->count = 0;
    gw_mutex_unlock(&p->lock);
}
