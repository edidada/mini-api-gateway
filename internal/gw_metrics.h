/* gw_metrics.h - Prometheus style counters/histograms. */
#ifndef GW_METRICS_H
#define GW_METRICS_H

#include "gw_common.h"

#define GW_HIST_BUCKETS 10

typedef struct gw_route_stats {
    unsigned long long requests;
    unsigned long long status_1xx;
    unsigned long long status_2xx;
    unsigned long long status_3xx;
    unsigned long long status_4xx;
    unsigned long long status_5xx;
    unsigned long long rate_limited;
    unsigned long long breaker_rejected;
    unsigned long long retries;
    unsigned long long errors;
    double duration_sum_ms;
    unsigned long long duration_count;
    unsigned long long buckets[GW_HIST_BUCKETS];
} gw_route_stats;

typedef struct gw_upstream_stats {
    unsigned long long requests;
    unsigned long long failures;
    unsigned long long status_2xx;
    unsigned long long status_3xx;
    unsigned long long status_4xx;
    unsigned long long status_5xx;
    double duration_sum_ms;
    unsigned long long duration_count;
} gw_upstream_stats;

typedef struct gw_metrics {
    gw_mutex lock;
    gw_route_stats *routes;
    size_t nroutes;
    gw_upstream_stats *upstreams;
    size_t nupstreams;
    unsigned long long total_requests;
    long long active_connections;
    long long started_ms;
} gw_metrics;

void gw_metrics_init(gw_metrics *m, size_t nroutes, size_t nupstreams, long long started_ms);
void gw_metrics_free(gw_metrics *m);
void gw_metrics_observe_request(gw_metrics *m, int route_index, int status, double duration_ms,
                                int limited, int breaker_rejected, int retries);
void gw_metrics_observe_upstream(gw_metrics *m, int upstream_index, int status, double duration_ms,
                                 int failed);
void gw_metrics_add_active(gw_metrics *m, long long delta);
void gw_metrics_render(gw_metrics *m, const char *const *route_names, size_t nroutes,
                       const char *const *upstream_names, size_t nupstreams,
                       const char *const *server_health, gw_buf *out);

#endif /* GW_METRICS_H */
