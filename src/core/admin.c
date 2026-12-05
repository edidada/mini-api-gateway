/* admin.c - operational endpoints on the admin listener. */

#include "gw_server.h"

#include "gw_discovery.h"
#include "gw_gateway.h"
#include "gw_json.h"
#include "gw_lb.h"
#include "gw_metrics.h"
#include "gw_plugin.h"
#include "gw_upstream.h"

static void json_ok(gw_response *resp, gw_buf *body)
{
    resp->status = 200;
    gw_resp_set_header(resp, "Content-Type", "application/json");
    gw_resp_set_body(resp, body->data, body->len);
}

static void admin_healthz(gw_gateway *gw, gw_response *resp)
{
    gw_buf body;
    gw_buf_init(&body, 64);
    gw_buf_printf(&body, "{\"status\":\"ok\",\"uptime_s\":%lld}",
                  (gw_now_ms() - gw->started_ms) / 1000);
    json_ok(resp, &body);
    gw_buf_free(&body);
}

static void admin_readyz(gw_gateway *gw, gw_response *resp)
{
    gw_buf body;
    size_t i;
    int ready = 1;

    for (i = 0; i < gw->cfg->nupstreams; i++) {
        gw_upstream *up = &gw->cfg->upstreams[i];
        int j;
        int healthy = 0;
        for (j = 0; j < up->nservers; j++) {
            if (up->servers[j].healthy && !up->servers[j].removed) {
                healthy = 1;
                break;
            }
        }
        if (!healthy && up->nservers > 0) {
            ready = 0;
        }
    }
    gw_buf_init(&body, 64);
    gw_buf_printf(&body, "{\"ready\":%s}", ready ? "true" : "false");
    resp->status = ready ? 200 : 503;
    gw_resp_set_header(resp, "Content-Type", "application/json");
    gw_resp_set_body(resp, body.data, body.len);
    gw_buf_free(&body);
}

static void admin_metrics(gw_gateway *gw, gw_response *resp)
{
    gw_buf body;
    const char **route_names;
    const char **upstream_names;
    const char **health;
    size_t i;

    gw_buf_init(&body, 4096);
    route_names = (const char **)calloc(gw->cfg->nroutes + 1, sizeof(char *));
    upstream_names = (const char **)calloc(gw->cfg->nupstreams + 1, sizeof(char *));
    health = (const char **)calloc(gw->cfg->nupstreams + 1, sizeof(char *));
    if (route_names == NULL || upstream_names == NULL || health == NULL) {
        free(route_names);
        free(upstream_names);
        free(health);
        resp->status = 500;
        gw_buf_free(&body);
        return;
    }
    for (i = 0; i < gw->cfg->nroutes; i++) {
        route_names[i] = gw->cfg->routes[i].name;
    }
    for (i = 0; i < gw->cfg->nupstreams; i++) {
        gw_upstream *up = &gw->cfg->upstreams[i];
        char *h = (char *)malloc(1024);
        size_t off = 0;
        int j;
        upstream_names[i] = up->name;
        if (h == NULL) {
            continue;
        }
        h[0] = '\0';
        for (j = 0; j < up->nservers && off + 64 < 1024; j++) {
            off += (size_t)snprintf(h + off, 1024 - off, "%s%s=%d", j > 0 ? "," : "",
                                    up->servers[j].name, up->servers[j].healthy ? 1 : 0);
        }
        health[i] = h;
    }
    gw_metrics_render(gw->metrics, route_names, gw->cfg->nroutes, upstream_names,
                      gw->cfg->nupstreams, health, &body);
    resp->status = 200;
    gw_resp_set_header(resp, "Content-Type", "text/plain; version=0.0.4; charset=utf-8");
    gw_resp_set_body(resp, body.data, body.len);
    for (i = 0; i < gw->cfg->nupstreams; i++) {
        free((void *)health[i]);
    }
    free(route_names);
    free(upstream_names);
    free(health);
    gw_buf_free(&body);
}

static void admin_routes(gw_gateway *gw, gw_response *resp)
{
    gw_buf body;
    size_t i;

    gw_buf_init(&body, 1024);
    gw_buf_puts(&body, "{\"routes\":[");
    for (i = 0; i < gw->cfg->nroutes; i++) {
        gw_route *r = &gw->cfg->routes[i];
        if (i > 0) {
            gw_buf_putc(&body, ',');
        }
        gw_buf_printf(&body, "{\"name\":\"%s\",\"path\":\"", r->name);
        gw_json_escape(&body, r->pattern);
        gw_buf_puts(&body, ",\"upstream\":\"");
        gw_json_escape(&body, r->upstream_name);
        gw_buf_printf(&body,
                      "\",\"timeout_ms\":%d,\"retries\":%d,\"rate_limit\":\"%s\","
                      "\"breaker\":%s,\"auth\":\"%s\",\"filters\":\"",
                      r->timeout_ms, r->retries, gw_rl_algo_name(r->rl.algo),
                      r->breaker != NULL ? "true" : "false",
                      r->auth == GW_AUTH_NONE ? "none"
                      : r->auth == GW_AUTH_API_KEY ? "api_key"
                      : r->auth == GW_AUTH_JWT ? "jwt"
                                               : "any");
        gw_json_escape(&body, r->filters);
        gw_buf_puts(&body, "\"}");
    }
    gw_buf_puts(&body, "]}");
    json_ok(resp, &body);
    gw_buf_free(&body);
}

static void admin_upstreams(gw_gateway *gw, gw_response *resp)
{
    gw_buf body;
    size_t i;

    gw_buf_init(&body, 1024);
    gw_buf_puts(&body, "{\"upstreams\":[");
    for (i = 0; i < gw->cfg->nupstreams; i++) {
        gw_upstream *up = &gw->cfg->upstreams[i];
        int j;
        if (i > 0) {
            gw_buf_putc(&body, ',');
        }
        gw_buf_printf(&body, "{\"name\":\"%s\",\"strategy\":\"%s\",\"servers\":[", up->name,
                      gw_lb_name(up->strategy));
        for (j = 0; j < up->nservers; j++) {
            if (j > 0) {
                gw_buf_putc(&body, ',');
            }
            gw_buf_printf(&body,
                          "{\"name\":\"%s\",\"weight\":%d,\"healthy\":%s,\"active\":%lld,"
                          "\"pooled\":%zu}",
                          up->servers[j].name, up->servers[j].weight,
                          up->servers[j].healthy ? "true" : "false",
                          up->servers[j].active_conns,
                          gw_pool_size(&up->servers[j].pool));
        }
        gw_buf_puts(&body, "]}");
    }
    gw_buf_puts(&body, "]}");
    json_ok(resp, &body);
    gw_buf_free(&body);
}

static void admin_plugins(gw_gateway *gw, gw_response *resp)
{
    gw_buf body;
    size_t i;

    gw_buf_init(&body, 256);
    gw_buf_puts(&body, "{\"plugins\":[");
    for (i = 0; i < gw_plugins_count(&gw->plugins); i++) {
        if (i > 0) {
            gw_buf_putc(&body, ',');
        }
        gw_buf_puts(&body, "\"");
        gw_json_escape(&body, gw_plugins_name(&gw->plugins, i));
        gw_buf_puts(&body, "\"");
    }
    gw_buf_puts(&body, "]}");
    json_ok(resp, &body);
    gw_buf_free(&body);
}

static void admin_stats(gw_gateway *gw, gw_response *resp)
{
    gw_buf body;
    gw_buf_init(&body, 256);
    gw_buf_printf(&body,
                  "{\"active_connections\":%d,\"uptime_s\":%lld,\"routes\":%zu,"
                  "\"upstreams\":%zu,\"plugins\":%zu,\"tls\":%s}",
                  gw_server_active(gw->server), (gw_now_ms() - gw->started_ms) / 1000,
                  gw->cfg->nroutes, gw->cfg->nupstreams, gw_plugins_count(&gw->plugins),
                  gw_tls_is_enabled() ? "true" : "false");
    json_ok(resp, &body);
    gw_buf_free(&body);
}

int gw_admin_handle(gw_gateway *gw, gw_conn *conn, gw_request *req, gw_response *resp)
{
    const char *path = req->path;
    char err[256];

    (void)conn;
    if (gw_str_prefix(path, "/admin")) {
        path += 6;
    }
    if (path[0] == '\0') {
        path = "/";
    }

    if (gw_str_eq(req->method, "GET") && (gw_str_eq(path, "/healthz") || gw_str_eq(path, "/health"))) {
        admin_healthz(gw, resp);
    } else if (gw_str_eq(req->method, "GET") && gw_str_eq(path, "/readyz")) {
        admin_readyz(gw, resp);
    } else if (gw_str_eq(req->method, "GET") && gw_str_eq(path, "/metrics")) {
        admin_metrics(gw, resp);
    } else if (gw_str_eq(req->method, "GET") && gw_str_eq(path, "/routes")) {
        admin_routes(gw, resp);
    } else if (gw_str_eq(req->method, "GET") && gw_str_eq(path, "/upstreams")) {
        admin_upstreams(gw, resp);
    } else if (gw_str_eq(req->method, "GET") && gw_str_eq(path, "/plugins")) {
        admin_plugins(gw, resp);
    } else if (gw_str_eq(req->method, "GET") && gw_str_eq(path, "/stats")) {
        admin_stats(gw, resp);
    } else if (gw_str_eq(req->method, "GET") && gw_str_eq(path, "/config")) {
        gw_buf body;
        gw_buf_init(&body, 1024);
        gw_config_dump_json(gw->cfg, &body);
        json_ok(resp, &body);
        gw_buf_free(&body);
    } else if (gw_str_eq(req->method, "POST") && gw_str_eq(path, "/reload")) {
        err[0] = '\0';
        if (gw_gateway_reload(gw, err, sizeof(err)) == 0) {
            resp->status = 200;
            gw_resp_set_header(resp, "Content-Type", "application/json");
            gw_resp_set_body(resp, "{\"reloaded\":true}", 17);
        } else {
            resp->status = 500;
            gw_resp_set_header(resp, "Content-Type", "application/json");
            {
                gw_buf body;
                gw_buf_init(&body, 128);
                gw_buf_puts(&body, "{\"reloaded\":false,\"error\":\"");
                gw_json_escape(&body, err);
                gw_buf_puts(&body, "\"}");
                gw_resp_set_body(resp, body.data, body.len);
                gw_buf_free(&body);
            }
        }
    } else if (gw_str_eq(req->method, "POST") && gw_str_eq(path, "/discovery/sync")) {
        err[0] = '\0';
        if (gw_discovery_sync_once(gw, err, sizeof(err)) == 0) {
            resp->status = 200;
            gw_resp_set_header(resp, "Content-Type", "application/json");
            gw_resp_set_body(resp, "{\"synced\":true}", 15);
        } else {
            resp->status = 502;
            gw_resp_set_header(resp, "Content-Type", "application/json");
            {
                gw_buf body;
                gw_buf_init(&body, 128);
                gw_buf_puts(&body, "{\"synced\":false,\"error\":\"");
                gw_json_escape(&body, err);
                gw_buf_puts(&body, "\"}");
                gw_resp_set_body(resp, body.data, body.len);
                gw_buf_free(&body);
            }
        }
    } else {
        resp->status = 404;
        gw_resp_set_header(resp, "Content-Type", "application/json");
        gw_resp_set_body(resp, "{\"error\":\"not found\"}", 21);
    }
    return 0;
}
