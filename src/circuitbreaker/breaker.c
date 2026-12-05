/* breaker.c - closed / open / half-open state machine. */

#include "gw_breaker.h"

void gw_breaker_init(gw_breaker *b, const gw_breaker_conf *conf)
{
    memset(b, 0, sizeof(*b));
    gw_mutex_init(&b->lock);
    b->state = GW_BREAKER_CLOSED;
    b->fail_threshold = conf->failures > 0 ? conf->failures : 5;
    b->window_ms = conf->window_ms > 0 ? conf->window_ms : 10000;
    b->cooldown_ms = conf->cooldown_ms > 0 ? conf->cooldown_ms : 15000;
    b->half_open_max = conf->half_open_max > 0 ? conf->half_open_max : 1;
    b->window_start_ms = 0;
}

void gw_breaker_destroy(gw_breaker *b)
{
    gw_mutex_destroy(&b->lock);
}

int gw_breaker_allow(gw_breaker *b, long long now_ms)
{
    int allow = 0;

    gw_mutex_lock(&b->lock);
    if (b->state == GW_BREAKER_CLOSED) {
        allow = 1;
    } else if (b->state == GW_BREAKER_OPEN) {
        if (now_ms - b->opened_at_ms >= b->cooldown_ms) {
            b->state = GW_BREAKER_HALF_OPEN;
            b->half_open_inflight = 0;
            b->failures = 0;
            b->window_start_ms = now_ms;
            allow = 0;
        }
    }
    if (b->state == GW_BREAKER_HALF_OPEN && b->half_open_inflight < b->half_open_max) {
        b->half_open_inflight++;
        allow = 1;
    }
    gw_mutex_unlock(&b->lock);
    return allow;
}

void gw_breaker_report(gw_breaker *b, int success, long long now_ms)
{
    gw_mutex_lock(&b->lock);
    if (b->state == GW_BREAKER_HALF_OPEN) {
        if (b->half_open_inflight > 0) {
            b->half_open_inflight--;
        }
        if (success) {
            b->state = GW_BREAKER_CLOSED;
            b->failures = 0;
            b->window_start_ms = now_ms;
        } else {
            b->state = GW_BREAKER_OPEN;
            b->opened_at_ms = now_ms;
        }
        gw_mutex_unlock(&b->lock);
        return;
    }
    if (b->state == GW_BREAKER_OPEN) {
        gw_mutex_unlock(&b->lock);
        return;
    }
    if (b->window_start_ms == 0 || now_ms - b->window_start_ms > b->window_ms) {
        b->window_start_ms = now_ms;
        b->failures = 0;
    }
    if (success) {
        b->failures = 0;
    } else {
        b->failures++;
        if (b->failures >= b->fail_threshold) {
            b->state = GW_BREAKER_OPEN;
            b->opened_at_ms = now_ms;
        }
    }
    gw_mutex_unlock(&b->lock);
}

int gw_breaker_state(gw_breaker *b)
{
    int s;
    gw_mutex_lock(&b->lock);
    s = b->state;
    gw_mutex_unlock(&b->lock);
    return s;
}
