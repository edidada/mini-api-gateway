/* gw_ratelimit.h - token bucket / leaky bucket / sliding window limiters. */
#ifndef GW_RATELIMIT_H
#define GW_RATELIMIT_H

#include "gw_common.h"

typedef enum {
    GW_RL_NONE = 0,
    GW_RL_TOKEN_BUCKET,
    GW_RL_LEAKY_BUCKET,
    GW_RL_SLIDING_WINDOW
} gw_rl_algo;

typedef struct gw_rl_conf {
    gw_rl_algo algo;
    double rate;   /* permits per second */
    double burst;  /* bucket capacity, defaults to rate */
    long long window_ms;
    char key[64]; /* client_ip or header:<name> */
} gw_rl_conf;

typedef struct gw_limiter_entry {
    char key[96];
    double tokens;
    long long last_ms;
    long long window_start;
    int window_count;
    int prev_count;
    long long last_seen;
    struct gw_limiter_entry *next;
} gw_limiter_entry;

typedef struct gw_limiter {
    gw_rl_conf conf;
    gw_mutex lock;
    gw_limiter_entry *buckets[1024];
    size_t count;
    long long last_gc_ms;
} gw_limiter;

void gw_limiter_init(gw_limiter *l, const gw_rl_conf *conf);
void gw_limiter_destroy(gw_limiter *l);
/* Returns 1 when allowed. remaining/retry_after_ms may be NULL. */
int gw_limiter_allow(gw_limiter *l, const char *key, long long now_ms, int *remaining,
                     int *retry_after_ms);
/* Parses "token_bucket:100:200" style values. */
int gw_rl_conf_parse(const char *text, gw_rl_conf *out);
const char *gw_rl_algo_name(gw_rl_algo algo);

#endif /* GW_RATELIMIT_H */
