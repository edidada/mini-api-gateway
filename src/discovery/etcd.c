/* discovery.c - polls etcd v3 through its JSON gateway and syncs upstreams. */

#include "gw_discovery.h"

#include "gw_crypto.h"
#include "gw_json.h"
#include "gw_log.h"
#include "gw_upstream.h"

struct gw_discovery {
    gw_gateway *gw;
    gw_thread thread;
    volatile int running;
    long long next_run;
};

static void range_end_for(const char *prefix, char *out, size_t n)
{
    size_t len = strlen(prefix);
    size_t i;

    if (len + 1 >= n) {
        len = n - 2;
    }
    memcpy(out, prefix, len);
    out[len] = '\0';
    for (i = len; i > 0; i--) {
        unsigned char c = (unsigned char)out[i - 1];
        if (c < 0xFF) {
            out[i - 1] = (char)(c + 1);
            out[i] = '\0';
            return;
        }
    }
    out[len] = '\0';
}

static int etcd_call(gw_config *cfg, const char *body, gw_buf *out, char *err, size_t errlen)
{
    char endpoints[256];
    char *cursor;
    const char *ep;
    int ok = 0;

    snprintf(endpoints, sizeof(endpoints), "%s", cfg->discovery.etcd_endpoints);
    cursor = endpoints;
    while ((ep = gw_next_token(&cursor, ',')) != NULL && !ok) {
        gw_addr addr;
        gw_socket_t fd;
        gw_conn conn;
        gw_reader reader;
        gw_response resp;
        gw_buf head;
        char derr[128];

        if (gw_addr_parse(ep, 2379, &addr, derr, sizeof(derr)) != 0) {
            snprintf(err, errlen, "bad etcd endpoint '%s'", ep);
            continue;
        }
        fd = gw_tcp_connect(&addr, 1000, derr, sizeof(derr));
        if (!gw_socket_valid(fd)) {
            snprintf(err, errlen, "etcd connect failed: %s", derr);
            continue;
        }
        gw_conn_init(&conn, fd, 3000);
        gw_buf_init(&head, 256);
        gw_buf_printf(&head,
                      "POST /v3/kv/range HTTP/1.1\r\nHost: %s\r\nContent-Type: application/json\r\n"
                      "Content-Length: %zu\r\nConnection: close\r\n\r\n%s",
                      ep, strlen(body), body);
        if (gw_conn_write_all(&conn, head.data, head.len) == 0) {
            gw_reader_init(&conn, &reader);
            gw_response_init(&resp);
            if (gw_http_read_response(&reader, &resp, 4 * 1024 * 1024, 0, derr, sizeof(derr)) ==
                0) {
                if (resp.status == 200) {
                    gw_buf_append(out, resp.body.data, resp.body.len);
                    ok = 1;
                } else {
                    snprintf(err, errlen, "etcd returned %d", resp.status);
                }
            } else {
                snprintf(err, errlen, "etcd read failed: %s", derr);
            }
            gw_response_free(&resp);
        }
        gw_buf_free(&head);
        gw_conn_close(&conn);
    }
    if (!ok && err[0] == '\0') {
        snprintf(err, errlen, "no etcd endpoint reachable");
    }
    return ok ? 0 : -1;
}

static int sync_upstream(gw_gateway *gw, gw_upstream *up, char *err, size_t errlen)
{
    char range_end[256];
    char key_b64[512];
    char end_b64[512];
    gw_buf body;
    gw_buf resp;
    gw_json *doc = NULL;
    const gw_json *kvs;
    char **specs = NULL;
    int nspecs = 0;
    int cap = 0;
    int rc = -1;
    size_t i;

    range_end_for(up->discovery_prefix, range_end, sizeof(range_end));
    gw_b64_encode(up->discovery_prefix, strlen(up->discovery_prefix), key_b64, sizeof(key_b64), 0);
    gw_b64_encode(range_end, strlen(range_end), end_b64, sizeof(end_b64), 0);

    gw_buf_init(&body, 256);
    gw_buf_printf(&body, "{\"key\":\"%s\",\"range_end\":\"%s\"}", key_b64, end_b64);
    gw_buf_init(&resp, 1024);

    if (etcd_call(gw->cfg, gw_buf_cstr(&body), &resp, err, errlen) != 0) {
        gw_buf_free(&body);
        gw_buf_free(&resp);
        return -1;
    }
    {
        char jerr[128];
        doc = gw_json_parse(gw_buf_cstr(&resp), resp.len, jerr, sizeof(jerr));
        if (doc == NULL) {
            snprintf(err, errlen, "etcd response parse error: %s", jerr);
            goto done;
        }
    }
    kvs = gw_json_obj_get(doc, "kvs");
    for (i = 0; i < gw_json_len(kvs); i++) {
        const gw_json *kv = gw_json_at(kvs, i);
        const char *val = gw_json_str(gw_json_obj_get(kv, "value"), NULL);
        unsigned char raw[512];
        int n;

        if (val == NULL) {
            continue;
        }
        n = gw_b64_decode(val, strlen(val), raw, sizeof(raw) - 1, 0);
        if (n <= 0) {
            continue;
        }
        raw[n] = '\0';
        if (nspecs == cap) {
            int ncap = cap == 0 ? 8 : cap * 2;
            char **np = (char **)realloc(specs, (size_t)ncap * sizeof(char *));
            if (np == NULL) {
                break;
            }
            specs = np;
            cap = ncap;
        }
        specs[nspecs] = gw_str_dup((const char *)raw);
        if (specs[nspecs] == NULL) {
            break;
        }
        nspecs++;
    }
    if (gw_upstream_sync(up, specs, nspecs, err, errlen) == 0) {
        rc = 0;
    }

done:
    for (i = 0; i < (size_t)nspecs; i++) {
        free(specs[i]);
    }
    free(specs);
    gw_json_free(doc);
    gw_buf_free(&body);
    gw_buf_free(&resp);
    return rc;
}

int gw_discovery_sync_once(gw_gateway *gw, char *err, size_t errlen)
{
    size_t i;
    int failures = 0;

    for (i = 0; i < gw->cfg->nupstreams; i++) {
        gw_upstream *up = &gw->cfg->upstreams[i];
        char uerr[256];
        if (!up->discovery_enabled) {
            continue;
        }
        uerr[0] = '\0';
        if (sync_upstream(gw, up, uerr, sizeof(uerr)) != 0) {
            GW_LOGW("discovery: upstream '%s': %s", up->name, uerr);
            failures++;
        }
    }
    if (failures > 0 && err != NULL && errlen > 0) {
        snprintf(err, errlen, "%d upstream(s) failed to sync", failures);
    }
    return failures == 0 ? 0 : -1;
}

static GW_THREAD_RET GW_THREAD_CALL discovery_main(GW_THREAD_ARG arg)
{
    gw_discovery *d = (gw_discovery *)arg;

    while (d->running && !d->gw->stopping) {
        long long now = gw_now_ms();
        if (d->next_run <= now) {
            char err[256];
            err[0] = '\0';
            gw_discovery_sync_once(d->gw, err, sizeof(err));
            d->next_run = now + (d->gw->cfg->discovery.poll_interval_ms > 500
                                     ? d->gw->cfg->discovery.poll_interval_ms
                                     : 5000);
        }
        gw_sleep_ms(200);
    }
    return 0;
}

gw_discovery *gw_discovery_start(gw_gateway *gw)
{
    gw_discovery *d;

    if (!gw->cfg->discovery.enabled || gw->cfg->discovery.etcd_endpoints[0] == '\0') {
        return NULL;
    }
    d = (gw_discovery *)calloc(1, sizeof(gw_discovery));
    if (d == NULL) {
        return NULL;
    }
    d->gw = gw;
    d->running = 1;
    if (gw_thread_start(&d->thread, discovery_main, d) != 0) {
        free(d);
        return NULL;
    }
    return d;
}

void gw_discovery_stop(gw_discovery *d)
{
    if (d == NULL) {
        return;
    }
    d->running = 0;
    if (d->thread.started) {
        gw_thread_join(&d->thread);
    }
    free(d);
}
