/* gateway.c - wiring of all subsystems and process lifecycle. */

#include "gw_gateway.h"

#include "gw_discovery.h"
#include "gw_health.h"
#include "gw_log.h"
#include "gw_metrics.h"
#include "gw_plugin.h"
#include "gw_router.h"
#include "gw_server.h"

static void base_dir_of(const char *path, char *out, size_t n)
{
    const char *slash = NULL;
    const char *p;

    for (p = path; p != NULL && *p != '\0'; p++) {
        if (*p == '/' || *p == '\\') {
            slash = p;
        }
    }
    if (slash == NULL) {
        snprintf(out, n, ".");
        return;
    }
    {
        size_t len = (size_t)(slash - path);
        if (len == 0) {
            len = 1;
        }
        if (len >= n) {
            len = n - 1;
        }
        memcpy(out, path, len);
        out[len] = '\0';
    }
}

static void prepare_route_runtime(gw_route *r)
{
    if (r->rl.algo != GW_RL_NONE && r->rl.rate > 0) {
        r->limiter = (gw_limiter *)calloc(1, sizeof(gw_limiter));
        if (r->limiter != NULL) {
            gw_limiter_init(r->limiter, &r->rl);
        }
    }
    if (r->breaker_conf.failures > 0) {
        r->breaker = (gw_breaker *)calloc(1, sizeof(gw_breaker));
        if (r->breaker != NULL) {
            gw_breaker_init(r->breaker, &r->breaker_conf);
        }
    }
}

static void prepare_config_runtime(gw_config *cfg)
{
    size_t i;

    for (i = 0; i < cfg->nroutes; i++) {
        prepare_route_runtime(&cfg->routes[i]);
    }
}

static gw_route **build_route_array(gw_config *cfg)
{
    gw_route **arr;
    size_t i;

    if (cfg->nroutes == 0) {
        return NULL;
    }
    arr = (gw_route **)calloc(cfg->nroutes, sizeof(gw_route *));
    if (arr == NULL) {
        return NULL;
    }
    for (i = 0; i < cfg->nroutes; i++) {
        arr[i] = &cfg->routes[i];
    }
    return arr;
}

static void log_banner(gw_gateway *gw)
{
    GW_LOGI("mini-api-gateway 1.0.0 starting");
    GW_LOGI("listen=%s:%d workers=%d max_connections=%d tls=%s", gw->cfg->server.bind,
            gw->cfg->server.port, gw->cfg->server.workers, gw->cfg->server.max_connections,
            gw->cfg->server.tls.enabled ? "on" : "off");
    GW_LOGI("routes=%zu upstreams=%zu plugins=%zu", gw->cfg->nroutes, gw->cfg->nupstreams,
            gw_plugins_count(&gw->plugins));
    if (gw->cfg->server.admin_enabled) {
        GW_LOGI("admin listener on %s", gw->cfg->server.admin_listen);
    }
}

gw_gateway *gw_gateway_start(const char *config_path, char *err, size_t errlen)
{
    gw_gateway *gw = (gw_gateway *)calloc(1, sizeof(gw_gateway));
    gw_config *cfg = NULL;
    char logerr[256];

    if (gw == NULL) {
        return NULL;
    }
    gw->started_ms = gw_now_ms();
    gw_mutex_init(&gw->reload_lock);
    snprintf(gw->config_path, sizeof(gw->config_path), "%s", config_path);
    base_dir_of(config_path, gw->base_dir, sizeof(gw->base_dir));

    if (gw_config_load(config_path, &cfg, err, errlen) != 0) {
        free(gw);
        return NULL;
    }
    gw->cfg = cfg;

    logerr[0] = '\0';
    gw->log = gw_log_create(cfg->server.log_file, cfg->server.log_level, cfg->server.log_json,
                            logerr, sizeof(logerr));
    if (gw->log == NULL) {
        snprintf(err, errlen, "%s", logerr);
        gw_config_free(cfg);
        free(gw);
        return NULL;
    }
    gw_log_global = gw->log;

    if (cfg->server.access_log_file[0] != '\0') {
        gw->access_log = gw_log_create(cfg->server.access_log_file, GW_LOG_INFO, 0, logerr,
                                       sizeof(logerr));
        if (gw->access_log == NULL) {
            GW_LOGW("cannot open access log '%s': %s", cfg->server.access_log_file, logerr);
        }
    }
    if (cfg->tracing_enabled) {
        gw->trace_log = gw_log_create(cfg->trace_file, GW_LOG_INFO, 1, logerr, sizeof(logerr));
        if (gw->trace_log == NULL) {
            GW_LOGW("cannot open trace log '%s': %s", cfg->trace_file, logerr);
        }
    }

    if (cfg->server.tls.enabled) {
        if (gw_tls_global_init(cfg->server.tls.cert, cfg->server.tls.key, err, errlen) != 0) {
            GW_LOGE("tls init failed: %s", err);
            gw_gateway_stop(gw);
            return NULL;
        }
        GW_LOGI("TLS enabled (%s)", gw_tls_backend());
    }

    gw->router = gw_router_create(cfg);
    if (gw->router == NULL) {
        snprintf(err, errlen, "cannot create router");
        gw_gateway_stop(gw);
        return NULL;
    }

    if (cfg->nplugin_paths > 0) {
        if (gw_plugins_load(&gw->plugins, cfg, gw, err, errlen) != 0) {
            GW_LOGE("plugin load failed: %s", err);
            gw_gateway_stop(gw);
            return NULL;
        }
        gw_plugins_bind_routes(&gw->plugins, cfg);
    }

    prepare_config_runtime(cfg);
    gw->metrics = (gw_metrics *)calloc(1, sizeof(gw_metrics));
    if (gw->metrics == NULL) {
        snprintf(err, errlen, "out of memory");
        gw_gateway_stop(gw);
        return NULL;
    }
    gw_metrics_init(gw->metrics, cfg->nroutes, cfg->nupstreams, gw->started_ms);

    log_banner(gw);

    gw->health = gw_health_start(gw);
    if (gw->health == NULL) {
        GW_LOGW("health checker not started");
    }
    gw->discovery = gw_discovery_start(gw);

    gw->server = gw_server_start(gw, err, errlen);
    if (gw->server == NULL) {
        GW_LOGE("cannot start server: %s", err);
        gw_gateway_stop(gw);
        return NULL;
    }
    GW_LOGI("gateway ready");
    return gw;
}

void gw_gateway_stop(gw_gateway *gw)
{
    int i;

    if (gw == NULL) {
        return;
    }
    gw->stopping = 1;
    if (gw->server != NULL) {
        gw_server_stop(gw->server);
        gw->server = NULL;
    }
    if (gw->health != NULL) {
        gw_health_stop(gw->health);
        gw->health = NULL;
    }
    if (gw->discovery != NULL) {
        gw_discovery_stop(gw->discovery);
        gw->discovery = NULL;
    }
    gw_plugins_close(&gw->plugins);
    gw_tls_global_cleanup();
    if (gw->router != NULL) {
        gw_router_destroy(gw->router);
        gw->router = NULL;
    }
    if (gw->metrics != NULL) {
        gw_metrics_free(gw->metrics);
        free(gw->metrics);
        gw->metrics = NULL;
    }
    if (gw->cfg != NULL) {
        gw_config_free(gw->cfg);
        gw->cfg = NULL;
    }
    for (i = 0; i < gw->nretired; i++) {
        gw_config_free(gw->retired[i]);
        gw->retired[i] = NULL;
    }
    gw->nretired = 0;
    if (gw->access_log != NULL) {
        gw_log_destroy(gw->access_log);
        gw->access_log = NULL;
    }
    if (gw->trace_log != NULL) {
        gw_log_destroy(gw->trace_log);
        gw->trace_log = NULL;
    }
    if (gw->log != NULL) {
        GW_LOGI("gateway stopped");
        gw_log_destroy(gw->log);
        gw->log = NULL;
        gw_log_global = NULL;
    }
    gw_mutex_destroy(&gw->reload_lock);
    free(gw);
}

int gw_gateway_reload(gw_gateway *gw, char *err, size_t errlen)
{
    gw_config *ncfg = NULL;
    gw_route **arr;
    char cfgpath[512];

    if (gw == NULL) {
        return -1;
    }
    gw_mutex_lock(&gw->reload_lock);
    snprintf(cfgpath, sizeof(cfgpath), "%s", gw->config_path);
    if (gw_config_load(cfgpath, &ncfg, err, errlen) != 0) {
        gw_mutex_unlock(&gw->reload_lock);
        return -1;
    }
    /* Plugin bindings and runtime state belong to the new configuration. */
    gw_plugins_bind_routes(&gw->plugins, ncfg);
    prepare_config_runtime(ncfg);

    arr = build_route_array(ncfg);
    if (ncfg->nroutes > 0 && arr == NULL) {
        snprintf(err, errlen, "out of memory");
        gw_config_free(ncfg);
        gw_mutex_unlock(&gw->reload_lock);
        return -1;
    }
    gw_router_swap(gw->router, arr, ncfg->nroutes);

    if (gw->nretired < 4) {
        gw->retired[gw->nretired++] = gw->cfg;
    } else {
        GW_LOGW("reload: retired configuration limit reached, keeping previous config alive");
    }
    gw->cfg = ncfg;
    gw_log_set_level(gw->log, ncfg->server.log_level);
    GW_LOGI("configuration reloaded: routes=%zu upstreams=%zu", ncfg->nroutes, ncfg->nupstreams);
    gw_mutex_unlock(&gw->reload_lock);
    return 0;
}

int gw_gateway_check(const char *config_path, char *err, size_t errlen)
{
    gw_config *cfg = NULL;
    int rc = gw_config_load(config_path, &cfg, err, errlen);

    if (rc == 0) {
        gw_config_free(cfg);
    }
    return rc;
}
