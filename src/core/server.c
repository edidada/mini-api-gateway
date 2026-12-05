/* server.c - accept loops, worker pool and per-connection HTTP handling. */

#include "gw_server.h"

#include "gw_filters.h"
#include "gw_log.h"
#include "gw_metrics.h"
#include "gw_plugin.h"
#include "gw_router.h"

typedef struct gw_task {
    gw_conn conn;
    gw_addr peer;
    int is_admin;
} gw_task;

typedef struct gw_taskq {
    gw_mutex lock;
    gw_cond cv;
    gw_task *items;
    size_t cap;
    size_t head;
    size_t count;
    int shutdown;
} gw_taskq;

struct gw_server {
    gw_gateway *gw;
    gw_listener listener;
    gw_listener admin;
    int has_admin;
    gw_thread accept_thread;
    gw_thread admin_thread;
    gw_thread *workers;
    int nworkers;
    gw_taskq queue;
    volatile int running;
    gw_mutex conn_lock;
    int active_conns;
    int max_connections;
};

/* ------------------------------------------------------------- task queue */

static int taskq_init(gw_taskq *q, size_t cap)
{
    memset(q, 0, sizeof(*q));
    q->items = (gw_task *)calloc(cap, sizeof(gw_task));
    if (q->items == NULL) {
        return -1;
    }
    q->cap = cap;
    gw_mutex_init(&q->lock);
    gw_cond_init(&q->cv);
    return 0;
}

static void taskq_destroy(gw_taskq *q)
{
    free(q->items);
    gw_cond_destroy(&q->cv);
    gw_mutex_destroy(&q->lock);
}

/* Returns 0 when queued, -1 when the queue is full or shutting down. */
static int taskq_push(gw_taskq *q, gw_task *t)
{
    int rc = -1;

    gw_mutex_lock(&q->lock);
    if (!q->shutdown && q->count < q->cap) {
        size_t tail = (q->head + q->count) % q->cap;
        q->items[tail] = *t;
        q->count++;
        rc = 0;
        gw_cond_signal(&q->cv);
    }
    gw_mutex_unlock(&q->lock);
    return rc;
}

static int taskq_pop(gw_taskq *q, gw_task *t)
{
    int rc = -1;

    gw_mutex_lock(&q->lock);
    while (q->count == 0 && !q->shutdown) {
        gw_cond_wait(&q->cv, &q->lock);
    }
    if (q->count > 0) {
        *t = q->items[q->head];
        q->head = (q->head + 1) % q->cap;
        q->count--;
        rc = 0;
    }
    gw_mutex_unlock(&q->lock);
    return rc;
}

/* --------------------------------------------------------------- helpers */

static void server_conn_inc(gw_server *s)
{
    gw_mutex_lock(&s->conn_lock);
    s->active_conns++;
    gw_mutex_unlock(&s->conn_lock);
    gw_metrics_add_active(s->gw->metrics, 1);
}

static void server_conn_dec(gw_server *s)
{
    gw_mutex_lock(&s->conn_lock);
    if (s->active_conns > 0) {
        s->active_conns--;
    }
    gw_mutex_unlock(&s->conn_lock);
    gw_metrics_add_active(s->gw->metrics, -1);
}

static void write_access_log(gw_server *s, gw_exchange *ex, size_t resp_bytes)
{
    gw_buf line;
    const char *ua;
    long long latency;

    if (s->gw->access_log == NULL) {
        return;
    }
    latency = gw_now_ms() - ex->start_ms;
    ua = gw_req_header_value(ex->req, "User-Agent");
    gw_buf_init(&line, 256);
    gw_buf_printf(&line,
                  "{\"ts\":%lld,\"request_id\":\"%s\",\"trace_id\":\"%s\",\"client\":\"%s\","
                  "\"method\":\"%s\",\"path\":\"",
                  gw_wall_ms(), ex->trace.request_id, ex->trace.trace_id, ex->client_ip,
                  ex->req->method);
    {
        const char *p;
        for (p = ex->req->path; p != NULL && *p != '\0'; p++) {
            if (*p == '"' || *p == '\\') {
                gw_buf_putc(&line, '\\');
            }
            gw_buf_putc(&line, *p);
        }
    }
    gw_buf_printf(&line,
                  "\",\"status\":%d,\"route\":\"%s\",\"upstream\":\"%s\",\"upstream_status\":%d,"
                  "\"attempts\":%d,\"latency_ms\":%lld,\"bytes\":%zu,\"rate_limited\":%d,"
                  "\"breaker_rejected\":%d,\"user_agent\":\"%s\"}",
                  ex->status, ex->route != NULL ? ex->route->name : "-",
                  ex->upstream_name[0] != '\0' ? ex->upstream_name : "-", ex->upstream_status,
                  ex->attempts, latency, resp_bytes, ex->rate_limited, ex->breaker_rejected,
                  ua != NULL ? ua : "-");
    gw_log_line(s->gw->access_log, gw_buf_cstr(&line));
    gw_buf_free(&line);
}

static void handle_connection(gw_server *s, gw_task *t)
{
    gw_conn *conn = &t->conn;
    int served = 0;
    int max_requests = s->gw->cfg->server.max_keepalive_requests;
    gw_reader reader;

    /* One reader for the whole connection so bytes read ahead of the next
     * pipelined request are not thrown away. */
    gw_reader_init(conn, &reader);
    server_conn_inc(s);
    for (;;) {
        gw_request req;
        gw_response resp;
        gw_exchange ex;
        gw_route *route;
        int rc;
        size_t resp_bytes = 0;

        if (s->gw->stopping || served >= max_requests) {
            break;
        }
        gw_request_init(&req);
        gw_response_init(&resp);
        req.peer = t->peer;

        {
            gw_http_limits lim;
            lim.max_header_bytes = s->gw->cfg->server.max_header_bytes;
            lim.max_headers = s->gw->cfg->server.max_headers;
            lim.max_body_bytes = s->gw->cfg->server.max_body_bytes;
            rc = gw_http_read_request(&reader, &req, &lim, NULL, 0);
        }
        if (rc != 0) {
            int status = rc == -2 ? 431 : 400;
            if (rc == 1) {
                status = 0; /* clean close */
            }
            if (status != 0) {
                gw_http_send_error(conn, status, NULL, "bad request", 0);
            }
            gw_request_free(&req);
            gw_response_free(&resp);
            break;
        }

        served++;
        memset(&ex, 0, sizeof(ex));
        ex.gw = s->gw;
        ex.conn = conn;
        ex.req = &req;
        ex.resp = &resp;
        ex.start_ms = gw_now_ms();
        ex.client_port = t->peer.port;
        snprintf(ex.client_ip, sizeof(ex.client_ip), "%s", req.client_ip);
        gw_arena_init(&ex.arena, 4096);
        gw_trace_begin(&ex.trace, gw_req_header_value(&req, "X-Request-Id"),
                       gw_req_header_value(&req, "traceparent"));
        snprintf(req.request_id, sizeof(req.request_id), "%s", ex.trace.request_id);

        route = gw_router_match(s->gw->router, req.method, req.path);
        if (route == NULL) {
            ex.status = 404;
            gw_http_send_error(conn, 404, ex.trace.request_id, "no route matched", req.keep_alive);
            ex.route = NULL;
            ex.response_sent = 1;
        } else {
            ex.route = route;
            (void)gw_filters_run_request(&ex);
            if (!ex.response_sent) {
                gw_filters_run_response(&ex);
                if (ex.status == 0) {
                    ex.status = resp.status > 0 ? resp.status : 200;
                }
                resp.status = ex.status;
                gw_http_write_response(conn, &resp, req.keep_alive,
                                       gw_str_eq(req.method, "HEAD"), NULL, 0);
                ex.response_sent = 1;
            }
        }

        resp_bytes = resp.body.len;
        gw_metrics_observe_request(s->gw->metrics, route != NULL ? route->index : -1, ex.status,
                                   (double)(gw_now_ms() - ex.start_ms), ex.rate_limited,
                                   ex.breaker_rejected, ex.attempts > 1 ? ex.attempts - 1 : 0);
        write_access_log(s, &ex, resp_bytes);

        {
            int keep = req.keep_alive && !s->gw->stopping;
            gw_request_free(&req);
            gw_response_free(&resp);
            gw_arena_destroy(&ex.arena);
            if (!keep) {
                break;
            }
        }
    }
    gw_conn_close(conn);
    server_conn_dec(s);
}

static GW_THREAD_RET GW_THREAD_CALL worker_main(GW_THREAD_ARG arg)
{
    gw_server *s = (gw_server *)arg;
    gw_task task;

    for (;;) {
        if (taskq_pop(&s->queue, &task) != 0) {
            break;
        }
        handle_connection(s, &task);
    }
    return 0;
}

static GW_THREAD_RET GW_THREAD_CALL accept_main(GW_THREAD_ARG arg)
{
    gw_server *s = (gw_server *)arg;

    while (s->running && !s->gw->stopping) {
        gw_addr peer;
        int would_block = 0;
        gw_socket_t fd = gw_listener_accept(&s->listener, &peer, &would_block);
        gw_task task;

        if (!gw_socket_valid(fd)) {
            if (would_block) {
                gw_sleep_ms(5);
            } else {
                gw_sleep_ms(20);
            }
            continue;
        }
        {
            int active;
            gw_mutex_lock(&s->conn_lock);
            active = s->active_conns;
            gw_mutex_unlock(&s->conn_lock);
            if (active >= s->max_connections) {
                static const char busy[] = "HTTP/1.1 503 Service Unavailable\r\n"
                                           "Content-Length: 0\r\nConnection: close\r\n\r\n";
                send(fd, (const char *)busy, (int)(sizeof(busy) - 1), 0);
                gw_socket_close(fd);
                continue;
            }
        }
        gw_socket_set_nodelay(fd);
        /* BSD and Windows inherit O_NONBLOCK from the listening socket, Linux
         * does not; workers use blocking reads, so clear it explicitly. */
        gw_socket_set_nonblock(fd, 0);
        gw_socket_set_timeouts(fd, s->gw->cfg->server.read_timeout_ms,
                               s->gw->cfg->server.write_timeout_ms);
        memset(&task, 0, sizeof(task));
        gw_conn_init(&task.conn, fd, s->gw->cfg->server.read_timeout_ms);
        task.peer = peer;
        if (gw_tls_is_enabled() && s->gw->cfg->server.tls.enabled) {
            char terr[128];
            if (gw_conn_server_handshake(&task.conn, terr, sizeof(terr)) != 0) {
                GW_LOGW("tls handshake failed from %s: %s", peer.host, terr);
                gw_conn_close(&task.conn);
                continue;
            }
        }
        if (taskq_push(&s->queue, &task) != 0) {
            gw_conn_close(&task.conn);
        }
    }
    return 0;
}

static GW_THREAD_RET GW_THREAD_CALL admin_main(GW_THREAD_ARG arg)
{
    gw_server *s = (gw_server *)arg;

    while (s->running && !s->gw->stopping) {
        gw_addr peer;
        int would_block = 0;
        gw_socket_t fd = gw_listener_accept(&s->admin, &peer, &would_block);

        if (!gw_socket_valid(fd)) {
            gw_sleep_ms(would_block ? 20 : 50);
            continue;
        }
        gw_socket_set_nonblock(fd, 0);
        gw_socket_set_timeouts(fd, 10000, 10000);
        {
            gw_conn conn;
            gw_request req;
            gw_response resp;
            gw_reader reader;
            int rc;

            gw_conn_init(&conn, fd, 10000);
            gw_request_init(&req);
            gw_response_init(&resp);
            req.peer = peer;
            gw_reader_init(&conn, &reader);
            {
                gw_http_limits lim;
                lim.max_header_bytes = 16384;
                lim.max_headers = 64;
                lim.max_body_bytes = 1024 * 1024;
                rc = gw_http_read_request(&reader, &req, &lim, NULL, 0);
            }
            if (rc == 0) {
                gw_admin_handle(s->gw, &conn, &req, &resp);
                resp.status = resp.status > 0 ? resp.status : 200;
                gw_http_write_response(&conn, &resp, 0, 0, NULL, 0);
            }
            gw_request_free(&req);
            gw_response_free(&resp);
            gw_conn_close(&conn);
        }
    }
    return 0;
}

/* ---------------------------------------------------------------- start */

gw_server *gw_server_start(gw_gateway *gw, char *err, size_t errlen)
{
    gw_server *s = (gw_server *)calloc(1, sizeof(gw_server));
    int i;

    if (s == NULL) {
        return NULL;
    }
    s->gw = gw;
    s->max_connections = gw->cfg->server.max_connections;
    gw_mutex_init(&s->conn_lock);
    if (gw_listener_open(gw->cfg->server.bind, gw->cfg->server.port, gw->cfg->server.backlog,
                         &s->listener, err, errlen) != 0) {
        free(s);
        return NULL;
    }
    if (gw->cfg->server.admin_enabled) {
        char host[64];
        int port;
        const char *colon = strrchr(gw->cfg->server.admin_listen, ':');
        if (colon != NULL) {
            size_t hl = (size_t)(colon - gw->cfg->server.admin_listen);
            if (hl >= sizeof(host)) {
                hl = sizeof(host) - 1;
            }
            memcpy(host, gw->cfg->server.admin_listen, hl);
            host[hl] = '\0';
            port = atoi(colon + 1);
        } else {
            snprintf(host, sizeof(host), "127.0.0.1");
            port = atoi(gw->cfg->server.admin_listen);
        }
        if (gw_listener_open(host[0] != '\0' ? host : "127.0.0.1", port, 64, &s->admin, err,
                             errlen) != 0) {
            gw_listener_close(&s->listener);
            free(s);
            return NULL;
        }
        s->has_admin = 1;
    }

    s->nworkers = gw->cfg->server.workers;
    if (s->nworkers < 1) {
        s->nworkers = 1;
    }
    {
        size_t qcap = (size_t)s->nworkers * 32;
        if (qcap < 256) {
            qcap = 256;
        }
        if (taskq_init(&s->queue, qcap) != 0) {
            gw_listener_close(&s->listener);
            if (s->has_admin) {
                gw_listener_close(&s->admin);
            }
            free(s);
            return NULL;
        }
    }
    s->workers = (gw_thread *)calloc((size_t)s->nworkers, sizeof(gw_thread));
    if (s->workers == NULL) {
        taskq_destroy(&s->queue);
        gw_listener_close(&s->listener);
        if (s->has_admin) {
            gw_listener_close(&s->admin);
        }
        free(s);
        return NULL;
    }
    s->running = 1;
    for (i = 0; i < s->nworkers; i++) {
        if (gw_thread_start(&s->workers[i], worker_main, s) != 0) {
            snprintf(err, errlen, "cannot start worker %d", i);
            gw_server_stop(s);
            return NULL;
        }
    }
    if (gw_thread_start(&s->accept_thread, accept_main, s) != 0) {
        snprintf(err, errlen, "cannot start accept thread");
        gw_server_stop(s);
        return NULL;
    }
    if (s->has_admin && gw_thread_start(&s->admin_thread, admin_main, s) != 0) {
        snprintf(err, errlen, "cannot start admin thread");
        gw_server_stop(s);
        return NULL;
    }
    return s;
}

void gw_server_stop(gw_server *s)
{
    int i;

    if (s == NULL) {
        return;
    }
    s->running = 0;
    gw_listener_close(&s->listener);
    if (s->has_admin) {
        gw_listener_close(&s->admin);
    }
    gw_mutex_lock(&s->queue.lock);
    s->queue.shutdown = 1;
    gw_cond_broadcast(&s->queue.cv);
    gw_mutex_unlock(&s->queue.lock);

    if (s->accept_thread.started) {
        gw_thread_join(&s->accept_thread);
    }
    if (s->has_admin) {
        if (s->admin_thread.started) {
            gw_thread_join(&s->admin_thread);
        }
        gw_listener_close(&s->admin);
    }
    for (i = 0; i < s->nworkers; i++) {
        if (s->workers[i].started) {
            gw_thread_join(&s->workers[i]);
        }
    }
    gw_listener_close(&s->listener);
    taskq_destroy(&s->queue);
    free(s->workers);
    gw_mutex_destroy(&s->conn_lock);
    free(s);
}

int gw_server_active(gw_server *s)
{
    int n;
    if (s == NULL) {
        return 0;
    }
    gw_mutex_lock(&s->conn_lock);
    n = s->active_conns;
    gw_mutex_unlock(&s->conn_lock);
    return n;
}
