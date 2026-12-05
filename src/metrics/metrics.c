/* metrics.c - in-process metrics with text exposition. */

#include "gw_metrics.h"

#include "gw_conn.h"

static const double g_bucket_bounds[GW_HIST_BUCKETS] = {1, 5, 10, 25, 50, 100, 250, 500, 1000, 5000};

void gw_metrics_init(gw_metrics *m, size_t nroutes, size_t nupstreams, long long started_ms)
{
    memset(m, 0, sizeof(*m));
    gw_mutex_init(&m->lock);
    m->started_ms = started_ms;
    m->nroutes = nroutes;
    m->nupstreams = nupstreams;
    if (nroutes > 0) {
        m->routes = (gw_route_stats *)calloc(nroutes, sizeof(gw_route_stats));
        m->nroutes = m->routes != NULL ? nroutes : 0;
    }
    if (nupstreams > 0) {
        m->upstreams = (gw_upstream_stats *)calloc(nupstreams, sizeof(gw_upstream_stats));
        m->nupstreams = m->upstreams != NULL ? nupstreams : 0;
    }
}

void gw_metrics_free(gw_metrics *m)
{
    free(m->routes);
    free(m->upstreams);
    gw_mutex_destroy(&m->lock);
    memset(m, 0, sizeof(*m));
}

void gw_metrics_observe_request(gw_metrics *m, int route_index, int status, double duration_ms,
                                int limited, int breaker_rejected, int retries)
{
    gw_route_stats *s;
    int i;

    if (m == NULL) {
        return;
    }
    gw_mutex_lock(&m->lock);
    m->total_requests++;
    if (route_index >= 0 && (size_t)route_index < m->nroutes) {
        s = &m->routes[route_index];
        s->requests++;
        if (status < 200) {
            s->status_1xx++;
        } else if (status < 300) {
            s->status_2xx++;
        } else if (status < 400) {
            s->status_3xx++;
        } else if (status < 500) {
            s->status_4xx++;
        } else {
            s->status_5xx++;
        }
        if (limited) {
            s->rate_limited++;
        }
        if (breaker_rejected) {
            s->breaker_rejected++;
        }
        if (retries > 0) {
            s->retries += (unsigned long long)retries;
        }
        if (status >= 500) {
            s->errors++;
        }
        s->duration_sum_ms += duration_ms;
        s->duration_count++;
        for (i = 0; i < GW_HIST_BUCKETS; i++) {
            if (duration_ms <= g_bucket_bounds[i]) {
                s->buckets[i]++;
            }
        }
    }
    gw_mutex_unlock(&m->lock);
}

void gw_metrics_observe_upstream(gw_metrics *m, int upstream_index, int status, double duration_ms,
                                 int failed)
{
    gw_upstream_stats *s;

    if (m == NULL) {
        return;
    }
    gw_mutex_lock(&m->lock);
    if (upstream_index >= 0 && (size_t)upstream_index < m->nupstreams) {
        s = &m->upstreams[upstream_index];
        s->requests++;
        if (failed) {
            s->failures++;
        }
        if (status < 300) {
            s->status_2xx++;
        } else if (status < 400) {
            s->status_3xx++;
        } else if (status < 500) {
            s->status_4xx++;
        } else {
            s->status_5xx++;
        }
        s->duration_sum_ms += duration_ms;
        s->duration_count++;
    }
    gw_mutex_unlock(&m->lock);
}

void gw_metrics_add_active(gw_metrics *m, long long delta)
{
    if (m == NULL) {
        return;
    }
    gw_mutex_lock(&m->lock);
    m->active_connections += delta;
    gw_mutex_unlock(&m->lock);
}

static void label_escape(gw_buf *out, const char *s)
{
    for (; s != NULL && *s != '\0'; s++) {
        if (*s == '"' || *s == '\\') {
            gw_buf_putc(out, '\\');
        }
        gw_buf_putc(out, *s);
    }
}

void gw_metrics_render(gw_metrics *m, const char *const *route_names, size_t nroutes,
                       const char *const *upstream_names, size_t nupstreams,
                       const char *const *server_health, gw_buf *out)
{
    size_t i;
    long long uptime;

    gw_mutex_lock(&m->lock);
    uptime = (gw_now_ms() - m->started_ms) / 1000;

    gw_buf_puts(out, "# HELP minigw_requests_total Total HTTP requests handled.\n");
    gw_buf_puts(out, "# TYPE minigw_requests_total counter\n");
    for (i = 0; i < m->nroutes && i < nroutes; i++) {
        gw_route_stats *s = &m->routes[i];
        gw_buf_printf(out, "minigw_requests_total{route=\"");
        label_escape(out, route_names[i]);
        gw_buf_printf(out, "\",code=\"1xx\"} %llu\n", s->status_1xx);
        gw_buf_printf(out, "minigw_requests_total{route=\"");
        label_escape(out, route_names[i]);
        gw_buf_printf(out, "\",code=\"2xx\"} %llu\n", s->status_2xx);
        gw_buf_printf(out, "minigw_requests_total{route=\"");
        label_escape(out, route_names[i]);
        gw_buf_printf(out, "\",code=\"3xx\"} %llu\n", s->status_3xx);
        gw_buf_printf(out, "minigw_requests_total{route=\"");
        label_escape(out, route_names[i]);
        gw_buf_printf(out, "\",code=\"4xx\"} %llu\n", s->status_4xx);
        gw_buf_printf(out, "minigw_requests_total{route=\"");
        label_escape(out, route_names[i]);
        gw_buf_printf(out, "\",code=\"5xx\"} %llu\n", s->status_5xx);
    }

    gw_buf_puts(out, "# HELP minigw_request_duration_seconds Request duration histogram.\n");
    gw_buf_puts(out, "# TYPE minigw_request_duration_seconds histogram\n");
    for (i = 0; i < m->nroutes && i < nroutes; i++) {
        gw_route_stats *s = &m->routes[i];
        int b;
        for (b = 0; b < GW_HIST_BUCKETS; b++) {
            gw_buf_printf(out, "minigw_request_duration_seconds_bucket{route=\"");
            label_escape(out, route_names[i]);
            gw_buf_printf(out, "\",le=\"%g\"} %llu\n", g_bucket_bounds[b], s->buckets[b]);
        }
        gw_buf_printf(out, "minigw_request_duration_seconds_bucket{route=\"");
        label_escape(out, route_names[i]);
        gw_buf_printf(out, "\",le=\"+Inf\"} %llu\n", s->duration_count);
        gw_buf_printf(out, "minigw_request_duration_seconds_sum{route=\"");
        label_escape(out, route_names[i]);
        gw_buf_printf(out, "\"} %.3f\n", s->duration_sum_ms / 1000.0);
        gw_buf_printf(out, "minigw_request_duration_seconds_count{route=\"");
        label_escape(out, route_names[i]);
        gw_buf_printf(out, "\"} %llu\n", s->duration_count);
    }

    gw_buf_puts(out, "# HELP minigw_rate_limited_total Requests rejected by rate limiting.\n");
    gw_buf_puts(out, "# TYPE minigw_rate_limited_total counter\n");
    for (i = 0; i < m->nroutes && i < nroutes; i++) {
        gw_buf_printf(out, "minigw_rate_limited_total{route=\"");
        label_escape(out, route_names[i]);
        gw_buf_printf(out, "\"} %llu\n", m->routes[i].rate_limited);
    }

    gw_buf_puts(out, "# HELP minigw_breaker_rejected_total Requests rejected by circuit breaker.\n");
    gw_buf_puts(out, "# TYPE minigw_breaker_rejected_total counter\n");
    for (i = 0; i < m->nroutes && i < nroutes; i++) {
        gw_buf_printf(out, "minigw_breaker_rejected_total{route=\"");
        label_escape(out, route_names[i]);
        gw_buf_printf(out, "\"} %llu\n", m->routes[i].breaker_rejected);
    }

    gw_buf_puts(out, "# HELP minigw_upstream_requests_total Requests sent to upstream groups.\n");
    gw_buf_puts(out, "# TYPE minigw_upstream_requests_total counter\n");
    for (i = 0; i < m->nupstreams && i < nupstreams; i++) {
        gw_upstream_stats *s = &m->upstreams[i];
        gw_buf_printf(out, "minigw_upstream_requests_total{upstream=\"");
        label_escape(out, upstream_names[i]);
        gw_buf_printf(out, "\",code=\"2xx\"} %llu\n", s->status_2xx);
        gw_buf_printf(out, "minigw_upstream_requests_total{upstream=\"");
        label_escape(out, upstream_names[i]);
        gw_buf_printf(out, "\",code=\"3xx\"} %llu\n", s->status_3xx);
        gw_buf_printf(out, "minigw_upstream_requests_total{upstream=\"");
        label_escape(out, upstream_names[i]);
        gw_buf_printf(out, "\",code=\"4xx\"} %llu\n", s->status_4xx);
        gw_buf_printf(out, "minigw_upstream_requests_total{upstream=\"");
        label_escape(out, upstream_names[i]);
        gw_buf_printf(out, "\",code=\"5xx\"} %llu\n", s->status_5xx);
        gw_buf_printf(out, "minigw_upstream_requests_total{upstream=\"");
        label_escape(out, upstream_names[i]);
        gw_buf_printf(out, "\",code=\"failure\"} %llu\n", s->failures);
    }

    gw_buf_puts(out, "# HELP minigw_upstream_latency_seconds Average upstream latency.\n");
    gw_buf_puts(out, "# TYPE minigw_upstream_latency_seconds gauge\n");
    for (i = 0; i < m->nupstreams && i < nupstreams; i++) {
        gw_upstream_stats *s = &m->upstreams[i];
        double avg = s->duration_count > 0 ? s->duration_sum_ms / (double)s->duration_count : 0;
        gw_buf_printf(out, "minigw_upstream_latency_seconds{upstream=\"");
        label_escape(out, upstream_names[i]);
        gw_buf_printf(out, "\"} %.6f\n", avg / 1000.0);
    }

    gw_buf_puts(out, "# HELP minigw_upstream_server_healthy Health status of upstream servers.\n");
    gw_buf_puts(out, "# TYPE minigw_upstream_server_healthy gauge\n");
    for (i = 0; i < m->nupstreams && i < nupstreams; i++) {
        if (server_health != NULL && server_health[i] != NULL) {
            gw_buf_printf(out, "minigw_upstream_server_healthy{upstream=\"");
            label_escape(out, upstream_names[i]);
            gw_buf_printf(out, "\",servers=\"%s\"} 1\n", server_health[i]);
        }
    }

    gw_buf_printf(out, "minigw_active_connections %lld\n", m->active_connections);
    gw_buf_printf(out, "minigw_requests_all_total %llu\n", m->total_requests);
    gw_buf_printf(out, "minigw_uptime_seconds %lld\n", uptime);
    gw_buf_puts(out, "minigw_build_info{version=\"1.0.0\",tls=\"");
    label_escape(out, gw_tls_is_enabled() ? "on" : "off");
    gw_buf_puts(out, "\"} 1\n");
    gw_mutex_unlock(&m->lock);
}
