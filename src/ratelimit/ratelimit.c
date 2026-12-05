/* ratelimit.c - three admission control algorithms behind one API. */

#include "gw_ratelimit.h"

#define GW_LIMITER_BUCKETS 1024

const char *gw_rl_algo_name(gw_rl_algo algo)
{
    switch (algo) {
    case GW_RL_TOKEN_BUCKET: return "token_bucket";
    case GW_RL_LEAKY_BUCKET: return "leaky_bucket";
    case GW_RL_SLIDING_WINDOW: return "sliding_window";
    default: return "none";
    }
}

int gw_rl_conf_parse(const char *text, gw_rl_conf *out)
{
    char buf[256];
    char *cursor;
    const char *tok;
    int idx = 0;

    memset(out, 0, sizeof(*out));
    if (text == NULL || *text == '\0') {
        return 0;
    }
    snprintf(buf, sizeof(buf), "%s", text);
    snprintf(out->key, sizeof(out->key), "client_ip");
    cursor = buf;
    while ((tok = gw_next_token(&cursor, ':')) != NULL) {
        if (idx == 0) {
            if (gw_str_ieq(tok, "token_bucket") || gw_str_ieq(tok, "token")) {
                out->algo = GW_RL_TOKEN_BUCKET;
            } else if (gw_str_ieq(tok, "leaky_bucket") || gw_str_ieq(tok, "leaky")) {
                out->algo = GW_RL_LEAKY_BUCKET;
            } else if (gw_str_ieq(tok, "sliding_window") || gw_str_ieq(tok, "window")) {
                out->algo = GW_RL_SLIDING_WINDOW;
            } else if (gw_str_ieq(tok, "off") || gw_str_ieq(tok, "none")) {
                out->algo = GW_RL_NONE;
            } else {
                /* Allow a bare number: "100r/s" */
                out->algo = GW_RL_TOKEN_BUCKET;
                out->rate = gw_parse_double(tok, 0);
                idx = 1;
                continue;
            }
        } else if (idx == 1) {
            out->rate = gw_parse_double(tok, 0);
        } else if (idx == 2) {
            out->burst = gw_parse_double(tok, 0);
        }
        idx++;
    }
    if (out->algo == GW_RL_SLIDING_WINDOW && out->window_ms <= 0) {
        out->window_ms = 1000;
    }
    if (out->burst <= 0) {
        out->burst = out->rate > 0 ? out->rate : 1;
    }
    return 0;
}

static gw_limiter_entry *limiter_bucket(gw_limiter *l, const char *key, long long now_ms,
                                        int create)
{
    unsigned int h = 2166136261u;
    const char *p;
    gw_limiter_entry *e;

    for (p = key; p != NULL && *p != '\0'; p++) {
        h ^= (unsigned int)(unsigned char)*p;
        h *= 16777619u;
    }
    h %= GW_LIMITER_BUCKETS;

    for (e = l->buckets[h]; e != NULL; e = e->next) {
        if (gw_str_eq(e->key, key)) {
            e->last_seen = now_ms;
            return e;
        }
    }
    if (!create) {
        return NULL;
    }
    e = (gw_limiter_entry *)calloc(1, sizeof(gw_limiter_entry));
    if (e == NULL) {
        return NULL;
    }
    snprintf(e->key, sizeof(e->key), "%s", key);
    e->last_seen = now_ms;
    /* A token bucket starts full, a leaky bucket starts empty. */
    e->tokens = l->conf.algo == GW_RL_LEAKY_BUCKET ? 0.0 : l->conf.burst;
    e->last_ms = now_ms;
    e->window_start = now_ms;
    e->next = l->buckets[h];
    l->buckets[h] = e;
    l->count++;
    return e;
}

static void limiter_gc(gw_limiter *l, long long now_ms)
{
    size_t i;

    if (l->last_gc_ms != 0 && now_ms - l->last_gc_ms < 60000) {
        return;
    }
    l->last_gc_ms = now_ms;
    for (i = 0; i < GW_LIMITER_BUCKETS; i++) {
        gw_limiter_entry **pp = &l->buckets[i];
        while (*pp != NULL) {
            gw_limiter_entry *e = *pp;
            if (now_ms - e->last_seen > 600000) {
                *pp = e->next;
                free(e);
                l->count--;
            } else {
                pp = &e->next;
            }
        }
    }
}

void gw_limiter_init(gw_limiter *l, const gw_rl_conf *conf)
{
    memset(l, 0, sizeof(*l));
    l->conf = *conf;
    gw_mutex_init(&l->lock);
    if (l->conf.burst <= 0) {
        l->conf.burst = l->conf.rate > 0 ? l->conf.rate : 1;
    }
    if (l->conf.window_ms <= 0) {
        l->conf.window_ms = 1000;
    }
}

void gw_limiter_destroy(gw_limiter *l)
{
    size_t i;

    for (i = 0; i < GW_LIMITER_BUCKETS; i++) {
        gw_limiter_entry *e = l->buckets[i];
        while (e != NULL) {
            gw_limiter_entry *next = e->next;
            free(e);
            e = next;
        }
        l->buckets[i] = NULL;
    }
    gw_mutex_destroy(&l->lock);
}

int gw_limiter_allow(gw_limiter *l, const char *key, long long now_ms, int *remaining,
                     int *retry_after_ms)
{
    gw_limiter_entry *e;
    int allow = 0;
    double capacity = l->conf.burst > 0 ? l->conf.burst : 1;

    if (remaining != NULL) {
        *remaining = 0;
    }
    if (retry_after_ms != NULL) {
        *retry_after_ms = 0;
    }
    if (l->conf.algo == GW_RL_NONE || l->conf.rate <= 0) {
        if (remaining != NULL) {
            *remaining = 1;
        }
        return 1;
    }

    gw_mutex_lock(&l->lock);
    limiter_gc(l, now_ms);
    e = limiter_bucket(l, key, now_ms, 1);
    if (e == NULL) {
        gw_mutex_unlock(&l->lock);
        return 1; /* fail open when out of memory */
    }

    switch (l->conf.algo) {
    case GW_RL_TOKEN_BUCKET: {
        double elapsed = (double)(now_ms - e->last_ms) / 1000.0;
        e->tokens += elapsed * l->conf.rate;
        if (e->tokens > capacity) {
            e->tokens = capacity;
        }
        e->last_ms = now_ms;
        if (e->tokens >= 1.0) {
            e->tokens -= 1.0;
            allow = 1;
        } else if (retry_after_ms != NULL) {
            *retry_after_ms = (int)((1.0 - e->tokens) / l->conf.rate * 1000.0) + 1;
        }
        if (remaining != NULL) {
            *remaining = (int)e->tokens;
        }
        break;
    }
    case GW_RL_LEAKY_BUCKET: {
        double elapsed = (double)(now_ms - e->last_ms) / 1000.0;
        e->tokens -= elapsed * l->conf.rate;
        if (e->tokens < 0) {
            e->tokens = 0;
        }
        e->last_ms = now_ms;
        if (e->tokens + 1.0 <= capacity) {
            e->tokens += 1.0;
            allow = 1;
        } else if (retry_after_ms != NULL) {
            *retry_after_ms = (int)((1.0 / l->conf.rate) * 1000.0) + 1;
        }
        if (remaining != NULL) {
            *remaining = (int)(capacity - e->tokens);
        }
        break;
    }
    case GW_RL_SLIDING_WINDOW: {
        long long window = l->conf.window_ms;
        if (e->window_start == 0) {
            e->window_start = now_ms;
            e->window_count = 0;
            e->prev_count = 0;
        }
        if (now_ms - e->window_start >= window) {
            long long elapsed_windows = (now_ms - e->window_start) / window;
            if (elapsed_windows == 1) {
                e->prev_count = e->window_count;
            } else {
                e->prev_count = 0;
            }
            e->window_count = 0;
            e->window_start += elapsed_windows * window;
        }
        {
            double overlap = 1.0 - (double)(now_ms - e->window_start) / (double)window;
            double estimated = (double)e->prev_count * overlap + (double)e->window_count;
            if (estimated + 1.0 <= capacity) {
                e->window_count++;
                allow = 1;
            } else if (retry_after_ms != NULL) {
                *retry_after_ms = (int)((double)window - (double)(now_ms - e->window_start)) + 1;
            }
            if (remaining != NULL) {
                int rem = (int)(capacity - estimated);
                *remaining = rem > 0 ? rem : 0;
            }
        }
        break;
    }
    default:
        allow = 1;
        break;
    }
    gw_mutex_unlock(&l->lock);
    return allow;
}
