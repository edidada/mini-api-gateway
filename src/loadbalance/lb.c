/* lb.c - round robin, smooth weighted RR, consistent hash, least conn, random. */

#include "gw_lb.h"

#define GW_RING_VNODES 128

static uint32_t lb_hash(const char *s)
{
    uint32_t h = 2166136261u;
    for (; s != NULL && *s != '\0'; s++) {
        h ^= (uint32_t)(unsigned char)*s;
        h *= 16777619u;
    }
    /* Final avalanche (Murmur3 style). */
    h ^= h >> 16;
    h *= 0x85ebca6bu;
    h ^= h >> 13;
    return h;
}

const char *gw_lb_name(gw_lb_strategy s)
{
    switch (s) {
    case GW_LB_WEIGHTED_ROUND_ROBIN: return "weighted_round_robin";
    case GW_LB_CONSISTENT_HASH: return "consistent_hash";
    case GW_LB_LEAST_CONN: return "least_conn";
    case GW_LB_RANDOM: return "random";
    default: return "round_robin";
    }
}

void gw_lb_invalidate(gw_upstream *up)
{
    gw_mutex_lock(&up->lock);
    up->version++;
    gw_mutex_unlock(&up->lock);
}

static int ring_cmp(const void *a, const void *b)
{
    const gw_ring_node *x = (const gw_ring_node *)a;
    const gw_ring_node *y = (const gw_ring_node *)b;
    if (x->hash < y->hash) return -1;
    if (x->hash > y->hash) return 1;
    return 0;
}

static void lb_build_ring(gw_upstream *up)
{
    size_t total = 0;
    int i;
    int v;
    size_t k = 0;

    for (i = 0; i < up->nservers; i++) {
        total += GW_RING_VNODES;
    }
    if (total == 0) {
        free(up->ring);
        up->ring = NULL;
        up->ring_size = 0;
        up->ring_version = up->version;
        return;
    }
    {
        gw_ring_node *ring = (gw_ring_node *)realloc(up->ring, total * sizeof(gw_ring_node));
        if (ring == NULL) {
            return;
        }
        up->ring = ring;
    }
    for (i = 0; i < up->nservers; i++) {
        for (v = 0; v < GW_RING_VNODES; v++) {
            char token[128];
            snprintf(token, sizeof(token), "%s#%d", up->servers[i].name, v);
            up->ring[k].hash = lb_hash(token);
            up->ring[k].server = i;
            k++;
        }
    }
    up->ring_size = total;
    up->ring_version = up->version;
    qsort(up->ring, up->ring_size, sizeof(gw_ring_node), ring_cmp);
}

int gw_lb_pick(gw_upstream *up, const char *hash_key, gw_upstream_server **out)
{
    int healthy[GW_MAX_UPSTREAM_SERVERS];
    int nhealthy = 0;
    int i;
    int pick = -1;

    if (up == NULL || out == NULL) {
        return 0;
    }
    *out = NULL;

    gw_mutex_lock(&up->lock);
    for (i = 0; i < up->nservers; i++) {
        if (up->servers[i].healthy) {
            healthy[nhealthy++] = i;
        }
    }
    if (nhealthy == 0) {
        /* Every server is marked down: fail fast instead of hammering them. */
        gw_mutex_unlock(&up->lock);
        return 0;
    }

    switch (up->strategy) {
    case GW_LB_WEIGHTED_ROUND_ROBIN: {
        int total = 0;
        int best = healthy[0];
        for (i = 0; i < up->nservers; i++) {
            up->current_weight[i] += up->servers[i].weight;
            total += up->servers[i].weight;
        }
        for (i = 1; i < nhealthy; i++) {
            if (up->current_weight[healthy[i]] > up->current_weight[best]) {
                best = healthy[i];
            }
        }
        up->current_weight[best] -= total;
        pick = best;
        break;
    }
    case GW_LB_CONSISTENT_HASH: {
        if (up->ring_version != up->version || up->ring_size == 0) {
            lb_build_ring(up);
        }
        if (up->ring_size > 0) {
            uint32_t h = lb_hash(hash_key != NULL ? hash_key : "");
            size_t lo = 0;
            size_t hi = up->ring_size;
            while (lo < hi) {
                size_t mid = (lo + hi) / 2;
                if (up->ring[mid].hash < h) {
                    lo = mid + 1;
                } else {
                    hi = mid;
                }
            }
            if (lo >= up->ring_size) {
                lo = 0;
            }
            {
                size_t start = lo;
                size_t probe = 0;
                while (probe < up->ring_size) {
                    int idx = up->ring[(start + probe) % up->ring_size].server;
                    if (up->servers[idx].healthy) {
                        pick = idx;
                        break;
                    }
                    probe++;
                }
            }
        }
        if (pick < 0) {
            pick = healthy[(size_t)(up->rr_counter++) % (size_t)nhealthy];
        }
        break;
    }
    case GW_LB_LEAST_CONN: {
        pick = healthy[0];
        for (i = 1; i < nhealthy; i++) {
            if (up->servers[healthy[i]].active_conns < up->servers[pick].active_conns) {
                pick = healthy[i];
            }
        }
        break;
    }
    case GW_LB_RANDOM:
        pick = healthy[(size_t)(gw_rand64() % (uint64_t)nhealthy)];
        break;
    case GW_LB_ROUND_ROBIN:
    default:
        pick = healthy[(size_t)(up->rr_counter % (unsigned long long)nhealthy)];
        up->rr_counter++;
        break;
    }
    gw_mutex_unlock(&up->lock);

    if (pick < 0) {
        return 0;
    }
    *out = &up->servers[pick];
    return 1;
}
