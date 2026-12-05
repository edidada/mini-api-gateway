/* health.c - periodic HTTP probes against upstream servers. */

#include "gw_health.h"

#include "gw_log.h"
#include "gw_upstream.h"
#include "gw_metrics.h"

struct gw_health {
    gw_gateway *gw;
    gw_thread thread;
    volatile int running;
    long long *next_run;
};

static int probe_server(gw_upstream *up, gw_upstream_server *srv, long long timeout_ms)
{
    char req[512];
    gw_socket_t fd;
    gw_conn conn;
    gw_reader reader;
    gw_response resp;
    char err[128];
    int n;
    int ok = 0;

    fd = gw_tcp_connect(&srv->addr, (int)timeout_ms, err, sizeof(err));
    if (!gw_socket_valid(fd)) {
        return 0;
    }
    gw_conn_init(&conn, fd, (int)timeout_ms);
    n = snprintf(req, sizeof(req),
                 "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: minigw-health\r\n"
                 "Connection: close\r\n\r\n",
                 up->health_path[0] != '\0' ? up->health_path : "/", srv->name);
    if (gw_conn_write_all(&conn, req, (size_t)n) == 0) {
        gw_reader_init(&conn, &reader);
        gw_response_init(&resp);
        if (gw_http_read_response(&reader, &resp, 64 * 1024, 0, NULL, 0) == 0) {
            ok = resp.status >= 200 && resp.status < 400;
        }
        gw_response_free(&resp);
    }
    gw_conn_close(&conn);
    return ok;
}

static GW_THREAD_RET GW_THREAD_CALL health_main(GW_THREAD_ARG arg)
{
    gw_health *h = (gw_health *)arg;
    gw_config *cfg = h->gw->cfg;

    while (h->running && !h->gw->stopping) {
        size_t i;
        long long now = gw_now_ms();
        long long sleep_ms = 1000;

        for (i = 0; i < cfg->nupstreams; i++) {
            gw_upstream *up = &cfg->upstreams[i];
            int j;

            if (up->health_path[0] == '\0' || up->nservers == 0) {
                continue;
            }
            if (h->next_run[i] > now) {
                long long wait = h->next_run[i] - now;
                if (wait < sleep_ms) {
                    sleep_ms = wait;
                }
                continue;
            }
            h->next_run[i] = now + (up->health_interval_ms > 200 ? up->health_interval_ms : 2000);
            for (j = 0; j < up->nservers; j++) {
                gw_upstream_server *srv = &up->servers[j];
                int ok;
                if (srv->removed) {
                    continue;
                }
                ok = probe_server(up, srv, 1000);
                if (ok != srv->healthy) {
                    gw_upstream_mark(up, srv, ok);
                } else if (ok) {
                    srv->consecutive_failures = 0;
                }
            }
        }
        if (sleep_ms < 100) {
            sleep_ms = 100;
        }
        gw_sleep_ms((int)sleep_ms);
    }
    return 0;
}

gw_health *gw_health_start(gw_gateway *gw)
{
    gw_health *h = (gw_health *)calloc(1, sizeof(gw_health));
    size_t n = gw->cfg->nupstreams;

    if (h == NULL) {
        return NULL;
    }
    h->gw = gw;
    h->next_run = n > 0 ? (long long *)calloc(n, sizeof(long long)) : NULL;
    h->running = 1;
    if (gw_thread_start(&h->thread, health_main, h) != 0) {
        free(h->next_run);
        free(h);
        return NULL;
    }
    return h;
}

void gw_health_stop(gw_health *h)
{
    if (h == NULL) {
        return;
    }
    h->running = 0;
    if (h->thread.started) {
        gw_thread_join(&h->thread);
    }
    free(h->next_run);
    free(h);
}
