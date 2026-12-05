/* proxy.c - forwards a request to an upstream and streams back the response. */

#include "gw_proxy.h"

#include "gw_lb.h"
#include "gw_upstream.h"
#include "gw_metrics.h"
#include "gw_log.h"

static void join_path(char *out, size_t n, const char *a, const char *b)
{
    size_t la = strlen(a);
    int a_slash = la > 0 && a[la - 1] == '/';
    int b_slash = b[0] == '/';

    if (la == 0) {
        snprintf(out, n, "%s", b);
    } else if (a_slash && b_slash) {
        snprintf(out, n, "%s%s", a, b + 1);
    } else if (!a_slash && !b_slash) {
        snprintf(out, n, "%s/%s", a, b);
    } else {
        snprintf(out, n, "%s%s", a, b);
    }
}

static int build_upstream_path(gw_exchange *ex, char *out, size_t n)
{
    gw_route *r = ex->route;
    const char *path = ex->req->path;
    char tmp[2048];

    if (r->rewrite[0] != '\0') {
        const char *rest = path;
        size_t pl = strlen(r->prefix);
        if (pl > 0 && strncmp(rest, r->prefix, pl) == 0) {
            rest += pl;
        }
        join_path(tmp, sizeof(tmp), r->rewrite, rest);
    } else if (r->strip_prefix[0] != '\0') {
        size_t sl = strlen(r->strip_prefix);
        if (strncmp(path, r->strip_prefix, sl) == 0) {
            path += sl;
        }
        if (*path != '/') {
            snprintf(tmp, sizeof(tmp), "/%s", path);
        } else {
            snprintf(tmp, sizeof(tmp), "%s", path);
        }
    } else {
        snprintf(tmp, sizeof(tmp), "%s", path);
    }

    if (ex->req->query != NULL && ex->req->query[0] != '\0') {
        snprintf(out, n, "%s?%s", tmp, ex->req->query);
    } else {
        snprintf(out, n, "%s", tmp);
    }
    return 0;
}

static void hash_key_for(gw_exchange *ex, gw_upstream *up, char *out, size_t n)
{
    const char *cfg = up->hash_on;

    out[0] = '\0';
    if (cfg == NULL || cfg[0] == '\0' || gw_str_ieq(cfg, "client_ip")) {
        snprintf(out, n, "%s", ex->client_ip);
    } else if (gw_str_prefix(cfg, "header:")) {
        const char *v = gw_req_header_value(ex->req, cfg + 7);
        snprintf(out, n, "%s", v != NULL ? v : ex->client_ip);
    } else if (gw_str_prefix(cfg, "cookie:")) {
        const char *cookie = gw_req_header_value(ex->req, "Cookie");
        const char *want = cfg + 7;
        if (cookie != NULL) {
            char buf[1024];
            char *cursor;
            const char *tok;
            snprintf(buf, sizeof(buf), "%s", cookie);
            cursor = buf;
            while ((tok = gw_next_token(&cursor, ';')) != NULL) {
                if (gw_str_prefix(tok, want) && tok[strlen(want)] == '=') {
                    snprintf(out, n, "%s", tok + strlen(want) + 1);
                    return;
                }
            }
        }
        snprintf(out, n, "%s", ex->client_ip);
    } else if (gw_str_prefix(cfg, "query:")) {
        const char *v = ex->req->query;
        const char *want = cfg + 6;
        if (v != NULL) {
            char buf[1024];
            char *cursor;
            const char *tok;
            snprintf(buf, sizeof(buf), "%s", v);
            cursor = buf;
            while ((tok = gw_next_token(&cursor, '&')) != NULL) {
                if (gw_str_prefix(tok, want) && tok[strlen(want)] == '=') {
                    snprintf(out, n, "%s", tok + strlen(want) + 1);
                    return;
                }
            }
        }
        snprintf(out, n, "%s", ex->client_ip);
    } else {
        snprintf(out, n, "%s", cfg);
    }
}

static void append_forward_headers(gw_buf *head, gw_exchange *ex, const char *host)
{
    const char *xfwd = gw_req_header_value(ex->req, "X-Forwarded-For");
    char proto[16];
    char traceparent[96];

    if (xfwd != NULL && xfwd[0] != '\0') {
        gw_buf_printf(head, "X-Forwarded-For: %s, %s\r\n", xfwd, ex->client_ip);
    } else {
        gw_buf_printf(head, "X-Forwarded-For: %s\r\n", ex->client_ip);
    }
    snprintf(proto, sizeof(proto), "%s", ex->conn->tls_active ? "https" : "http");
    gw_buf_printf(head, "X-Forwarded-Proto: %s\r\n", proto);
    if (host != NULL && host[0] != '\0') {
        gw_buf_printf(head, "X-Forwarded-Host: %s\r\n", host);
    }
    gw_buf_printf(head, "X-Request-Id: %s\r\n", ex->trace.request_id);
    gw_trace_format_traceparent(&ex->trace, traceparent, sizeof(traceparent));
    gw_buf_printf(head, "traceparent: %s\r\n", traceparent);
    gw_buf_puts(head, "Via: 1.1 minigw\r\n");
}

static int build_upstream_request(gw_exchange *ex, gw_upstream_server *srv, gw_buf *head,
                                  char *err, size_t errlen)
{
    char path[2048];
    const char *host = gw_req_header_value(ex->req, "Host");
    size_t i;

    if (build_upstream_path(ex, path, sizeof(path)) != 0) {
        snprintf(err, errlen, "path too long");
        return -1;
    }
    gw_buf_printf(head, "%s %s HTTP/1.1\r\n", ex->req->method, path);
    if (host != NULL && host[0] != '\0') {
        gw_buf_printf(head, "Host: %s\r\n", host);
    } else {
        gw_buf_printf(head, "Host: %s\r\n", srv->name);
    }

    for (i = 0; i < ex->req->nheaders; i++) {
        const char *name = ex->req->headers[i].name;
        const char *value = ex->req->headers[i].value;
        if (gw_str_ieq(name, "Host") || gw_str_ieq(name, "Content-Length") ||
            gw_str_ieq(name, "X-Forwarded-For") || gw_str_ieq(name, "X-Forwarded-Proto") ||
            gw_str_ieq(name, "X-Forwarded-Host") || gw_str_ieq(name, "X-Request-Id") ||
            gw_str_ieq(name, "traceparent") || gw_str_ieq(name, "Via") ||
            gw_http_header_is_hop_by_hop(name)) {
            continue;
        }
        gw_buf_printf(head, "%s: %s\r\n", name, value);
    }
    append_forward_headers(head, ex, host);

    if (ex->req->body_len > 0 || ex->req->content_length > 0) {
        gw_buf_printf(head, "Content-Length: %zu\r\n", ex->req->body_len);
    }
    gw_buf_puts(head, "Connection: keep-alive\r\n\r\n");
    return 0;
}

static int status_in_retry_list(gw_upstream *up, int status)
{
    int i;
    for (i = 0; i < up->nretry_status; i++) {
        if (up->retry_status[i] == status) {
            return 1;
        }
    }
    return 0;
}

static int response_keepalive(gw_response *resp)
{
    const char *conn = gw_resp_header_value(resp, "Connection");
    if (conn != NULL && gw_str_ieq(conn, "close")) {
        return 0;
    }
    return 1;
}

int gw_proxy_forward(gw_exchange *ex, char *err, size_t errlen)
{
    gw_route *route = ex->route;
    gw_upstream *up = route->upstream;
    int max_attempts;
    int attempt;
    char hash_key[96];
    long long start_ms;
    int final_status = 0;
    int last_failure = 0;

    if (up == NULL) {
        snprintf(err, errlen, "route has no upstream");
        return -1;
    }
    if (ex->gw->stopping) {
        snprintf(err, errlen, "gateway shutting down");
        return -1;
    }

    max_attempts = 1;
    if (gw_http_is_idempotent(ex->req->method) && route->retries > 0) {
        max_attempts += route->retries;
    }
    hash_key_for(ex, up, hash_key, sizeof(hash_key));
    start_ms = gw_now_ms();

    for (attempt = 0; attempt < max_attempts; attempt++) {
        gw_upstream_server *srv = NULL;
        gw_socket_t fd;
        gw_conn conn;
        gw_reader reader;
        gw_buf head;
        int rc;
        int timed_out = 0;

        if (gw_buf_init(&head, 512) != 0) {
            gw_upstream_add_active(up, srv, -1);
            snprintf(err, errlen, "out of memory");
            return -1;
        }

        ex->attempts = attempt + 1;
        if (!gw_lb_pick(up, hash_key, &srv)) {
            snprintf(err, errlen, "no healthy upstream server");
            last_failure = 1;
            break;
        }
        ex->server = srv;
        snprintf(ex->upstream_name, sizeof(ex->upstream_name), "%s", up->name);
        gw_upstream_add_active(up, srv, 1);

        fd = gw_pool_get(&srv->pool, gw_now_ms());
        if (!gw_socket_valid(fd)) {
            fd = gw_tcp_connect(&srv->addr, up->connect_timeout_ms, err, errlen);
            if (!gw_socket_valid(fd)) {
                gw_upstream_add_active(up, srv, -1);
                last_failure = 1;
                gw_metrics_observe_upstream(ex->gw->metrics, up->index, 0,
                                            (double)(gw_now_ms() - start_ms), 1);
                if (strstr(err, "timeout") != NULL) {
                    timed_out = 1;
                }
                gw_upstream_record_failure(up, srv);
                if (attempt + 1 < max_attempts) {
                    continue;
                }
                break;
            }
        }
        gw_socket_set_timeouts(fd, route->timeout_ms, route->timeout_ms);

        if (build_upstream_request(ex, srv, &head, err, errlen) != 0) {
            gw_buf_free(&head);
            gw_conn_init(&conn, fd, route->timeout_ms);
            gw_conn_close(&conn);
            gw_upstream_add_active(up, srv, -1);
            last_failure = 1;
            break;
        }
        gw_conn_init(&conn, fd, route->timeout_ms);
        {
            gw_iovec v[2];
            v[0].base = head.data;
            v[0].len = head.len;
            v[1].base = ex->req->body;
            v[1].len = ex->req->body_len;
            rc = (int)gw_conn_writev(&conn, v, 2);
            if (rc < 0) {
                snprintf(err, errlen, "upstream write failed");
                gw_conn_close(&conn);
                gw_buf_free(&head);
                gw_upstream_add_active(up, srv, -1);
                last_failure = 1;
                gw_upstream_mark(up, srv, 0);
                continue;
            }
        }
        gw_buf_free(&head);

        gw_reader_init(&conn, &reader);
        gw_response_free(ex->resp);
        rc = gw_http_read_response(&reader, ex->resp, ex->gw->cfg->server.max_body_bytes,
                                   gw_str_eq(ex->req->method, "HEAD"), err, errlen);
        if (rc != 0) {
            gw_conn_close(&conn);
            gw_upstream_add_active(up, srv, -1);
            last_failure = 1;
            gw_upstream_record_failure(up, srv);
            GW_LOGW("upstream %s/%s failed: %s", up->name, srv->name, err);
            if (strstr(err, "too large") != NULL) {
                break; /* do not retry a body size problem */
            }
            if (attempt + 1 < max_attempts) {
                continue;
            }
            break;
        }

        final_status = ex->resp->status;
        ex->upstream_status = final_status;
        gw_upstream_mark(up, srv, 1);

        if (status_in_retry_list(up, final_status) && attempt + 1 < max_attempts &&
            gw_http_is_idempotent(ex->req->method)) {
            gw_conn_close(&conn);
            gw_upstream_add_active(up, srv, -1);
            continue;
        }

        if (response_keepalive(ex->resp) && reader.pos == reader.len && !reader.eof) {
            /* Detach the socket from the connection wrapper and keep it pooled. */
            conn.fd = GW_INVALID_SOCKET;
            gw_pool_put(&srv->pool, fd, gw_now_ms());
        } else {
            gw_conn_close(&conn);
        }
        gw_upstream_add_active(up, srv, -1);
        gw_metrics_observe_upstream(ex->gw->metrics, up->index, final_status,
                                    (double)(gw_now_ms() - start_ms), 0);
        return 0;
    }

    if (last_failure || final_status == 0) {
        gw_metrics_observe_upstream(ex->gw->metrics, up->index, 0,
                                    (double)(gw_now_ms() - start_ms), 1);
        if (err != NULL && err[0] == '\0') {
            snprintf(err, errlen, timed_out ? "upstream timeout" : "upstream unavailable");
        }
        return -1;
    }
    return 0;
}
