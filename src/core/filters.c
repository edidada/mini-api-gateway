/* filters.c - built in filter chain: acl, auth, limits, breaker, proxy. */

#include "gw_filters.h"

#include "gw_auth.h"
#include "gw_breaker.h"
#include "gw_metrics.h"
#include "gw_plugin.h"
#include "gw_proxy.h"
#include "gw_static.h"
#include "gw_upstream.h"

typedef int (*gw_filter_fn)(gw_exchange *ex);

typedef struct gw_filter_def {
    const char *name;
    gw_filter_fn fn;
} gw_filter_def;

static int respond(gw_exchange *ex, int status, const char *message)
{
    gw_buf body;
    char msg[512];

    snprintf(msg, sizeof(msg), "%s", message != NULL ? message : "");
    gw_buf_init(&body, 128);
    gw_buf_printf(&body, "{\"error\":\"%s\",\"status\":%d,\"request_id\":\"%s\"}",
                  gw_http_status_text(status), status, ex->trace.request_id);
    ex->resp->status = status;
    gw_resp_set_header(ex->resp, "Content-Type", "application/json");
    gw_resp_set_body(ex->resp, body.data, body.len);
    gw_buf_free(&body);
    ex->status = status;
    return GW_FILTER_STOP;
}

static double rand01(void)
{
    return (double)(gw_rand64() % 100000u) / 100000.0;
}

static int f_request_id(gw_exchange *ex)
{
    (void)ex;
    return GW_FILTER_CONTINUE;
}

static int f_tracing(gw_exchange *ex)
{
    (void)ex;
    return GW_FILTER_CONTINUE;
}

static int f_ip_acl(gw_exchange *ex)
{
    char err[128];

    err[0] = '\0';
    if (gw_acl_check(ex->route, &ex->req->peer, err, sizeof(err)) != 0) {
        return respond(ex, 403, err);
    }
    return GW_FILTER_CONTINUE;
}

static int f_auth_jwt(gw_exchange *ex)
{
    const char *token = gw_bearer_token(ex->req);
    gw_jwt_claims claims;
    char err[160];

    err[0] = '\0';
    if (token == NULL) {
        gw_resp_set_header(ex->resp, "WWW-Authenticate", "Bearer");
        return respond(ex, 401, "missing bearer token");
    }
    if (gw_jwt_verify(token, ex->route, &claims, err, sizeof(err)) != 0) {
        gw_resp_set_header(ex->resp, "WWW-Authenticate", "Bearer error=\"invalid_token\"");
        return respond(ex, 401, err);
    }
    if (claims.subject[0] != '\0') {
        gw_req_header_set(ex->req, "X-JWT-Subject", claims.subject);
    }
    if (claims.scope[0] != '\0') {
        gw_req_header_set(ex->req, "X-JWT-Scope", claims.scope);
    }
    return GW_FILTER_CONTINUE;
}

static int f_auth(gw_exchange *ex)
{
    gw_route *r = ex->route;

    if (r->auth == GW_AUTH_NONE) {
        return GW_FILTER_CONTINUE;
    }
    if (r->auth == GW_AUTH_JWT) {
        return f_auth_jwt(ex);
    }
    if (r->auth == GW_AUTH_API_KEY) {
        char buf[256];
        const char *key = gw_apikey_from_request(ex->req, buf, sizeof(buf));
        if (key == NULL) {
            gw_resp_set_header(ex->resp, "WWW-Authenticate", "X-API-Key");
            return respond(ex, 401, "missing api key");
        }
        if (!gw_api_key_valid(r, key)) {
            return respond(ex, 401, "invalid api key");
        }
        return GW_FILTER_CONTINUE;
    }
    /* ANY */
    {
        char buf[256];
        const char *key = gw_apikey_from_request(ex->req, buf, sizeof(buf));
        if (key != NULL && gw_api_key_valid(r, key)) {
            return GW_FILTER_CONTINUE;
        }
        if (gw_bearer_token(ex->req) != NULL) {
            return f_auth_jwt(ex);
        }
        gw_resp_set_header(ex->resp, "WWW-Authenticate", "X-API-Key, Bearer");
        return respond(ex, 401, "authentication required");
    }
}

static void rate_limit_key(gw_exchange *ex, char *out, size_t n)
{
    gw_rl_conf *conf = &ex->route->rl;

    if (gw_str_prefix(conf->key, "header:")) {
        const char *v = gw_req_header_value(ex->req, conf->key + 7);
        snprintf(out, n, "%s%s", ex->route->name, v != NULL ? v : ex->client_ip);
        return;
    }
    snprintf(out, n, "%s|%s", ex->route->name, ex->client_ip);
}

static int f_rate_limit(gw_exchange *ex)
{
    gw_limiter *limiter = ex->route->limiter;
    char key[128];
    int remaining = 0;
    int retry_after = 0;
    char val[32];

    if (limiter == NULL) {
        return GW_FILTER_CONTINUE;
    }
    rate_limit_key(ex, key, sizeof(key));
    if (gw_limiter_allow(limiter, key, gw_now_ms(), &remaining, &retry_after)) {
        snprintf(val, sizeof(val), "%d", remaining);
        gw_resp_set_header(ex->resp, "X-RateLimit-Remaining", val);
        return GW_FILTER_CONTINUE;
    }
    ex->rate_limited = 1;
    snprintf(val, sizeof(val), "%d", (int)limiter->conf.burst);
    gw_resp_set_header(ex->resp, "X-RateLimit-Limit", val);
    gw_resp_set_header(ex->resp, "X-RateLimit-Remaining", "0");
    snprintf(val, sizeof(val), "%d", retry_after > 0 ? (retry_after + 999) / 1000 : 1);
    gw_resp_set_header(ex->resp, "Retry-After", val);
    return respond(ex, 429, "rate limit exceeded");
}

static int f_breaker(gw_exchange *ex)
{
    gw_breaker *b = ex->route->breaker;

    if (b == NULL) {
        return GW_FILTER_CONTINUE;
    }
    if (!gw_breaker_allow(b, gw_now_ms())) {
        char val[64];
        ex->breaker_rejected = 1;
        snprintf(val, sizeof(val), "%lld", (long long)(ex->route->breaker_conf.cooldown_ms / 1000));
        gw_resp_set_header(ex->resp, "Retry-After", val);
        return respond(ex, 503, "circuit breaker open");
    }
    ex->breaker_checked = 1;
    return GW_FILTER_CONTINUE;
}

static int f_fault(gw_exchange *ex)
{
    gw_fault_conf *f = &ex->route->fault;

    if (!f->enabled) {
        return GW_FILTER_CONTINUE;
    }
    if (f->latency_ms > 0) {
        gw_sleep_ms((int)f->latency_ms);
    }
    if (f->abort_probability > 0 && rand01() < f->abort_probability) {
        /* Simulate a crashed upstream connection: close without a response. */
        ex->response_sent = 1;
        ex->status = 0;
        return GW_FILTER_STOP;
    }
    if (f->error_probability > 0 && rand01() < f->error_probability) {
        int status = f->error_status > 0 ? f->error_status : 500;
        return respond(ex, status, "injected fault");
    }
    return GW_FILTER_CONTINUE;
}

static int f_plugin(gw_exchange *ex)
{
    int rc;

    if (ex->route->nplugins == 0) {
        return GW_FILTER_CONTINUE;
    }
    rc = gw_plugins_run_request(NULL, ex);
    if (rc == GW_FILTER_STOP) {
        ex->status = ex->resp->status;
        return GW_FILTER_STOP;
    }
    if (rc == GW_FILTER_ERROR) {
        return respond(ex, 500, "plugin failed");
    }
    return GW_FILTER_CONTINUE;
}

static int f_static(gw_exchange *ex)
{
    const char *path = ex->req->path;

    if (ex->route->static_root[0] == '\0') {
        return GW_FILTER_CONTINUE;
    }
    if (ex->route->strip_prefix[0] != '\0') {
        size_t n = strlen(ex->route->strip_prefix);
        if (strncmp(path, ex->route->strip_prefix, n) == 0) {
            path += n;
            if (*path == '\0') {
                path = "/";
            }
        }
    }
    gw_static_serve(ex, ex->route->static_root, path);
    return GW_FILTER_STOP;
}

static int f_proxy(gw_exchange *ex)
{
    char err[256];

    err[0] = '\0';
    if (ex->route->upstream == NULL) {
        return respond(ex, 502, "no upstream configured");
    }
    if (gw_proxy_forward(ex, err, sizeof(err)) != 0) {
        int status = strstr(err, "timeout") != NULL ? 504 : 502;
        return respond(ex, status, err);
    }
    ex->status = ex->resp->status;
    gw_resp_set_header(ex->resp, "X-Upstream", ex->upstream_name);
    return GW_FILTER_CONTINUE;
}

static const gw_filter_def g_filters[] = {
    {"request_id", f_request_id}, {"tracing", f_tracing},   {"ip_acl", f_ip_acl},
    {"auth", f_auth},             {"rate_limit", f_rate_limit},
    {"breaker", f_breaker},       {"fault", f_fault},        {"plugin", f_plugin},
    {"static", f_static},         {"proxy", f_proxy},        {NULL, NULL}};

static gw_filter_fn find_filter(const char *name)
{
    int i;

    for (i = 0; g_filters[i].name != NULL; i++) {
        if (gw_str_ieq(g_filters[i].name, name)) {
            return g_filters[i].fn;
        }
    }
    return NULL;
}

int gw_filters_run_request(gw_exchange *ex)
{
    char buf[512];
    char *cursor;
    const char *tok;
    int final_rc = GW_FILTER_CONTINUE;

    snprintf(buf, sizeof(buf), "%s", ex->route->filters);
    cursor = buf;
    while ((tok = gw_next_token(&cursor, ',')) != NULL) {
        gw_filter_fn fn = find_filter(tok);
        int rc;

        if (fn == NULL) {
            GW_LOGW("route '%s': unknown filter '%s'", ex->route->name, tok);
            continue;
        }
        rc = fn(ex);
        if (rc == GW_FILTER_STOP) {
            final_rc = GW_FILTER_STOP;
            break;
        }
        if (rc != GW_FILTER_CONTINUE) {
            respond(ex, 500, "filter error");
            final_rc = GW_FILTER_STOP;
            break;
        }
        if (ex->response_sent) {
            final_rc = GW_FILTER_STOP;
            break;
        }
    }

    if (ex->route->breaker != NULL && ex->breaker_checked && !ex->breaker_rejected) {
        int ok = ex->status > 0 && ex->status < 500;
        gw_breaker_report(ex->route->breaker, ok, gw_now_ms());
        ex->breaker_checked = 0;
    }
    return final_rc;
}

int gw_filters_run_response(gw_exchange *ex)
{
    gw_resp_set_header(ex->resp, "X-Request-Id", ex->trace.request_id);
    gw_resp_set_header(ex->resp, "X-Trace-Id", ex->trace.trace_id);
    if (ex->route != NULL && ex->route->nplugins > 0) {
        gw_plugins_run_response(NULL, ex);
    }
    return GW_FILTER_CONTINUE;
}
