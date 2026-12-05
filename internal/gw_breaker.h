/* gw_breaker.h - circuit breaker (phase 3). */
#ifndef GW_BREAKER_H
#define GW_BREAKER_H

#include "gw_common.h"

typedef struct gw_breaker_conf {
    int failures;        /* consecutive failures that open the circuit */
    long long window_ms; /* failure counting window */
    long long cooldown_ms;
    int half_open_max;
} gw_breaker_conf;

enum { GW_BREAKER_CLOSED = 0, GW_BREAKER_OPEN = 1, GW_BREAKER_HALF_OPEN = 2 };

typedef struct gw_breaker {
    gw_mutex lock;
    int state;
    int failures;
    int half_open_inflight;
    int half_open_max;
    int fail_threshold;
    long long window_ms;
    long long cooldown_ms;
    long long opened_at_ms;
    long long window_start_ms;
} gw_breaker;

void gw_breaker_init(gw_breaker *b, const gw_breaker_conf *conf);
void gw_breaker_destroy(gw_breaker *b);
/* Returns 1 when the request may proceed. */
int gw_breaker_allow(gw_breaker *b, long long now_ms);
void gw_breaker_report(gw_breaker *b, int success, long long now_ms);
int gw_breaker_state(gw_breaker *b);

#endif /* GW_BREAKER_H */
