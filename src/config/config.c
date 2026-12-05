/* config.c - configuration model, INI mapping and validation. */

#include "gw_types.h"

#include <ctype.h>

static const char *DEFAULT_FILTERS =
    "request_id,tracing,ip_acl,auth,rate_limit,breaker,fault,plugin,static,proxy";

static void cfg_str(char *dst, size_t n, const char *src)
{
    if (src == NULL) {
        dst[0] = '\0';
        return;
    }
    snprintf(dst, n, "%s", src);
}

static void cfg_copy_key(char *dst, size_t n, const gw_ini_section *sec, const char *key,
                         const char *def)
{
    const char *v = gw_ini_get(sec, key, def);
    cfg_str(dst, n, v);
}

static const gw_ini_section *nth_section(const gw_ini *ini, const char *name, size_t want)
{
    size_t i;
    size_t n = 0;

    for (i = 0; i < ini->count; i++) {
        if (gw_str_ieq(ini->sections[i].name, name)) {
            if (n == want) {
                return &ini->sections[i];
            }
            n++;
        }
    }
    return NULL;
}

static void config_defaults(gw_config *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg_str(cfg->server.bind, sizeof(cfg->server.bind), "0.0.0.0");
    cfg->server.port = 8080;
    cfg->server.workers = 4;
    cfg->server.max_connections = 4096;
    cfg->server.backlog = 512;
    cfg->server.read_timeout_ms = 30000;
    cfg->server.write_timeout_ms = 30000;
    cfg->server.keepalive_timeout_ms = 60000;
    cfg->server.max_keepalive_requests = 1000;
    cfg->server.max_header_bytes = 32 * 1024;
    cfg->server.max_headers = 128;
    cfg->server.max_body_bytes = 16 * 1024 * 1024;
    cfg_str(cfg->server.log_file, sizeof(cfg->server.log_file), "stderr");
    cfg->server.log_level = GW_LOG_INFO;
    cfg->discovery.poll_interval_ms = 5000;
    snprintf(cfg->trace_file, sizeof(cfg->trace_file), "logs/trace.log");
}

static int parse_listen(const char *value, gw_server_conf *server, char *err, size_t errlen)
{
    const char *colon;
    char host[64];
    int port;

    if (value == NULL) {
        return 0;
    }
    if (strchr(value, ':') == NULL) {
        /* "8080" */
        char *end = NULL;
        long p = strtol(value, &end, 10);
        if (end == value || p <= 0 || p > 65535) {
            snprintf(err, errlen, "invalid listen port '%s'", value);
            return -1;
        }
        server->port = (int)p;
        cfg_str(server->bind, sizeof(server->bind), "0.0.0.0");
        return 0;
    }
    colon = strrchr(value, ':');
    if ((size_t)(colon - value) >= sizeof(host)) {
        snprintf(err, errlen, "listen address too long");
        return -1;
    }
    memcpy(host, value, (size_t)(colon - value));
    host[colon - value] = '\0';
    port = atoi(colon + 1);
    if (port <= 0 || port > 65535) {
        snprintf(err, errlen, "invalid listen port in '%s'", value);
        return -1;
    }
    server->port = port;
    cfg_str(server->bind, sizeof(server->bind), host[0] == '\0' ? "0.0.0.0" : host);
    return 0;
}

static void parse_server(gw_config *cfg, const gw_ini_section *sec)
{
    const char *listen;

    if (sec == NULL) {
        return;
    }
    listen = gw_ini_get(sec, "listen", NULL);
    if (listen != NULL) {
        char err[128];
        if (parse_listen(listen, &cfg->server, err, sizeof(err)) != 0) {
            GW_LOGW("config: %s", err);
        }
    }
    cfg->server.workers = gw_ini_get_int(sec, "workers", cfg->server.workers);
    cfg->server.max_connections = gw_ini_get_int(sec, "max_connections", cfg->server.max_connections);
    cfg->server.backlog = gw_ini_get_int(sec, "backlog", cfg->server.backlog);
    cfg->server.read_timeout_ms = gw_ini_get_int(sec, "read_timeout_ms", cfg->server.read_timeout_ms);
    cfg->server.read_timeout_ms =
        gw_ini_get_int(sec, "client_timeout_ms", cfg->server.read_timeout_ms);
    cfg->server.write_timeout_ms =
        gw_ini_get_int(sec, "write_timeout_ms", cfg->server.write_timeout_ms);
    cfg->server.keepalive_timeout_ms =
        gw_ini_get_int(sec, "keepalive_timeout_ms", cfg->server.keepalive_timeout_ms);
    cfg->server.max_keepalive_requests =
        gw_ini_get_int(sec, "max_keepalive_requests", cfg->server.max_keepalive_requests);
    cfg->server.max_header_bytes =
        gw_ini_get_int(sec, "max_header_bytes", cfg->server.max_header_bytes);
    cfg->server.max_headers = gw_ini_get_int(sec, "max_headers", cfg->server.max_headers);
    cfg->server.max_body_bytes =
        (size_t)gw_ini_get_ll(sec, "max_body_bytes", (long long)cfg->server.max_body_bytes);
    cfg_copy_key(cfg->server.admin_listen, sizeof(cfg->server.admin_listen), sec, "admin_listen",
                 "");
    cfg->server.admin_enabled = cfg->server.admin_listen[0] != '\0';
    cfg_copy_key(cfg->server.log_file, sizeof(cfg->server.log_file), sec, "log_file",
                 cfg->server.log_file);
    cfg->server.log_level = gw_log_level_from_name(gw_ini_get(sec, "log_level", NULL));
    cfg->server.log_json = gw_ini_get_bool(sec, "log_json", 0);
    cfg_copy_key(cfg->server.access_log_file, sizeof(cfg->server.access_log_file), sec,
                 "access_log", "");

    cfg->server.tls.enabled = gw_ini_get_bool(sec, "tls", 0);
    cfg_copy_key(cfg->server.tls.cert, sizeof(cfg->server.tls.cert), sec, "tls_cert", "");
    cfg_copy_key(cfg->server.tls.key, sizeof(cfg->server.tls.key), sec, "tls_key", "");

    if (cfg->server.workers < 1) {
        cfg->server.workers = 1;
    }
    if (cfg->server.workers > 256) {
        cfg->server.workers = 256;
    }
}

static void parse_tls_section(gw_config *cfg, const gw_ini_section *sec)
{
    if (sec == NULL) {
        return;
    }
    cfg->server.tls.enabled = gw_ini_get_bool(sec, "enabled", cfg->server.tls.enabled);
    cfg_copy_key(cfg->server.tls.cert, sizeof(cfg->server.tls.cert), sec, "cert",
                 cfg->server.tls.cert);
    cfg_copy_key(cfg->server.tls.key, sizeof(cfg->server.tls.key), sec, "key", cfg->server.tls.key);
}

static gw_lb_strategy parse_strategy(const char *s)
{
    if (s == NULL) {
        return GW_LB_ROUND_ROBIN;
    }
    if (gw_str_ieq(s, "round_robin") || gw_str_ieq(s, "rr")) return GW_LB_ROUND_ROBIN;
    if (gw_str_ieq(s, "weighted_round_robin") || gw_str_ieq(s, "wrr"))
        return GW_LB_WEIGHTED_ROUND_ROBIN;
    if (gw_str_ieq(s, "consistent_hash") || gw_str_ieq(s, "hash"))
        return GW_LB_CONSISTENT_HASH;
    if (gw_str_ieq(s, "least_conn") || gw_str_ieq(s, "least_connections"))
        return GW_LB_LEAST_CONN;
    if (gw_str_ieq(s, "random")) return GW_LB_RANDOM;
    return GW_LB_ROUND_ROBIN;
}

static int upstream_add_server(gw_upstream *up, const char *spec, char *err, size_t errlen)
{
    char buf[256];
    char *cursor;
    const char *addr_text;
    gw_upstream_server *srv;
    int weight = 1;

    if (up->nservers >= GW_MAX_UPSTREAM_SERVERS) {
        snprintf(err, errlen, "upstream '%s': too many servers", up->name);
        return -1;
    }
    snprintf(buf, sizeof(buf), "%s", spec);
    cursor = buf;
    addr_text = gw_next_token(&cursor, ' ');
    if (addr_text == NULL) {
        return 0;
    }
    if (up->nservers == up->cap_servers) {
        /* Allocate the full capacity once so server pointers stay stable while
         * service discovery adds or removes nodes at runtime. */
        if (up->servers == NULL) {
            up->servers = (gw_upstream_server *)calloc(GW_MAX_UPSTREAM_SERVERS,
                                                        sizeof(gw_upstream_server));
            if (up->servers == NULL) {
                return -1;
            }
            up->cap_servers = GW_MAX_UPSTREAM_SERVERS;
        } else {
            snprintf(err, errlen, "upstream '%s': too many servers", up->name);
            return -1;
        }
    }
    srv = &up->servers[up->nservers];
    memset(srv, 0, sizeof(*srv));
    if (gw_addr_parse(addr_text, 80, &srv->addr, err, errlen) != 0) {
        return -1;
    }
    snprintf(srv->name, sizeof(srv->name), "%s", addr_text);
    {
        const char *opt;
        while ((opt = gw_next_token(&cursor, ' ')) != NULL) {
            if (gw_str_prefix(opt, "weight=")) {
                weight = atoi(opt + 7);
            } else if (gw_str_prefix(opt, "name=")) {
                snprintf(srv->name, sizeof(srv->name), "%s", opt + 5);
            }
        }
    }
    if (weight < 1) {
        weight = 1;
    }
    if (weight > 1000) {
        weight = 1000;
    }
    srv->weight = weight;
    srv->healthy = 1;
    srv->index = up->nservers;
    gw_pool_init(&srv->pool, up->pool_size, up->idle_timeout_ms);
    up->nservers++;
    return 0;
}

static void parse_retry_status(gw_upstream *up, const char *value)
{
    char buf[128];
    char *cursor;
    const char *tok;

    up->nretry_status = 0;
    if (value == NULL || *value == '\0') {
        up->retry_status[0] = 502;
        up->retry_status[1] = 503;
        up->retry_status[2] = 504;
        up->nretry_status = 3;
        return;
    }
    snprintf(buf, sizeof(buf), "%s", value);
    cursor = buf;
    while ((tok = gw_next_token(&cursor, ',')) != NULL && up->nretry_status < GW_MAX_RETRY_STATUS) {
        int code = atoi(tok);
        if (code >= 100 && code <= 599) {
            up->retry_status[up->nretry_status++] = code;
        }
    }
}

static int parse_upstreams(gw_config *cfg, const gw_ini *ini, char *err, size_t errlen)
{
    size_t total = gw_ini_count_sections(ini, "upstream");
    size_t i;

    if (total == 0) {
        return 0;
    }
    cfg->upstreams = (gw_upstream *)calloc(total, sizeof(gw_upstream));
    if (cfg->upstreams == NULL) {
        return -1;
    }
    cfg->nupstreams = total;

    for (i = 0; i < total; i++) {
        const gw_ini_section *sec = nth_section(ini, "upstream", i);
        gw_upstream *up = &cfg->upstreams[i];
        size_t k;

        memset(up, 0, sizeof(*up));
        if (sec->arg == NULL || sec->arg[0] == '\0') {
            snprintf(err, errlen, "line %d: [upstream] requires a name", sec->line);
            return -1;
        }
        cfg_str(up->name, sizeof(up->name), sec->arg);
        up->index = (int)i;
        up->strategy = parse_strategy(gw_ini_get(sec, "strategy", NULL));
        up->connect_timeout_ms = gw_ini_get_int(sec, "connect_timeout_ms", 1000);
        up->read_timeout_ms = gw_ini_get_int(sec, "read_timeout_ms", 5000);
        up->idle_timeout_ms = gw_ini_get_int(sec, "idle_timeout_ms", 30000);
        up->pool_size = gw_ini_get_int(sec, "pool_size", 16);
        up->max_retries = gw_ini_get_int(sec, "max_retries", 2);
        cfg_copy_key(up->health_path, sizeof(up->health_path), sec, "health_check_path", "");
        up->health_interval_ms = gw_ini_get_int(sec, "health_check_interval_ms", 5000);
        cfg_copy_key(up->hash_on, sizeof(up->hash_on), sec, "hash_on", "client_ip");
        cfg_copy_key(up->discovery_prefix, sizeof(up->discovery_prefix), sec, "discovery_prefix",
                     "");
        up->discovery_enabled = up->discovery_prefix[0] != '\0';
        parse_retry_status(up, gw_ini_get(sec, "retry_on", NULL));
        gw_mutex_init(&up->lock);

        for (k = 0; k < sec->nitems; k++) {
            const char *key = sec->items[k].key;
            if (gw_str_ieq(key, "server")) {
                if (upstream_add_server(up, sec->items[k].value, err, errlen) != 0) {
                    return -1;
                }
            } else if (gw_str_ieq(key, "servers")) {
                char buf[512];
                char *cursor;
                const char *tok;
                snprintf(buf, sizeof(buf), "%s", sec->items[k].value);
                cursor = buf;
                while ((tok = gw_next_token(&cursor, ',')) != NULL) {
                    if (upstream_add_server(up, tok, err, errlen) != 0) {
                        return -1;
                    }
                }
            }
        }
        if (up->nservers == 0 && !up->discovery_enabled) {
            snprintf(err, errlen, "upstream '%s' has no servers", up->name);
            return -1;
        }
    }
    return 0;
}

static int parse_cidr_list(const char *value, gw_cidr **out, int *count)
{
    char buf[1024];
    char *cursor;
    const char *tok;
    gw_cidr *list = NULL;
    int n = 0;
    int cap = 0;

    *out = NULL;
    *count = 0;
    if (value == NULL || *value == '\0') {
        return 0;
    }
    snprintf(buf, sizeof(buf), "%s", value);
    cursor = buf;
    while ((tok = gw_next_token(&cursor, ',')) != NULL) {
        gw_cidr c;
        if (gw_cidr_parse(tok, &c) != 0) {
            gw_ini_free_list(NULL, 0);
            free(list);
            return -1;
        }
        if (n == cap) {
            int ncap = cap == 0 ? 4 : cap * 2;
            gw_cidr *np = (gw_cidr *)realloc(list, (size_t)ncap * sizeof(gw_cidr));
            if (np == NULL) {
                free(list);
                return -1;
            }
            list = np;
            cap = ncap;
        }
        list[n++] = c;
    }
    *out = list;
    *count = n;
    return 0;
}

static void parse_breaker_conf(const char *value, gw_breaker_conf *conf)
{
    char buf[256];
    char *cursor;
    const char *tok;

    memset(conf, 0, sizeof(*conf));
    if (value == NULL || *value == '\0') {
        return;
    }
    conf->failures = 5;
    conf->window_ms = 10000;
    conf->cooldown_ms = 15000;
    conf->half_open_max = 1;
    snprintf(buf, sizeof(buf), "%s", value);
    cursor = buf;
    while ((tok = gw_next_token(&cursor, ',')) != NULL) {
        const char *eq = strchr(tok, '=');
        char key[32];
        const char *val;
        size_t klen;

        if (eq == NULL) {
            continue;
        }
        klen = (size_t)(eq - tok);
        if (klen >= sizeof(key)) {
            klen = sizeof(key) - 1;
        }
        memcpy(key, tok, klen);
        key[klen] = '\0';
        val = eq + 1;
        if (gw_str_ieq(key, "failures")) {
            conf->failures = atoi(val);
        } else if (gw_str_ieq(key, "window_ms")) {
            conf->window_ms = gw_parse_ll(val, conf->window_ms);
        } else if (gw_str_ieq(key, "cooldown_ms")) {
            conf->cooldown_ms = gw_parse_ll(val, conf->cooldown_ms);
        } else if (gw_str_ieq(key, "half_open")) {
            conf->half_open_max = atoi(val);
        }
    }
}

static void parse_fault_conf(const char *value, gw_fault_conf *conf)
{
    char buf[256];
    char *cursor;
    const char *tok;

    memset(conf, 0, sizeof(*conf));
    if (value == NULL || *value == '\0') {
        return;
    }
    conf->enabled = 1;
    snprintf(buf, sizeof(buf), "%s", value);
    cursor = buf;
    while ((tok = gw_next_token(&cursor, ',')) != NULL) {
        const char *eq = strchr(tok, '=');
        char key[32];
        const char *val;
        size_t klen;

        if (eq == NULL) {
            if (gw_str_ieq(tok, "on") || gw_str_ieq(tok, "true")) {
                conf->enabled = 1;
            }
            continue;
        }
        klen = (size_t)(eq - tok);
        if (klen >= sizeof(key)) {
            klen = sizeof(key) - 1;
        }
        memcpy(key, tok, klen);
        key[klen] = '\0';
        val = eq + 1;
        if (gw_str_ieq(key, "latency_ms")) {
            conf->latency_ms = gw_parse_ll(val, 0);
        } else if (gw_str_ieq(key, "error_status")) {
            conf->error_status = atoi(val);
        } else if (gw_str_ieq(key, "error_probability")) {
            conf->error_probability = gw_parse_double(val, 0);
        } else if (gw_str_ieq(key, "abort_probability")) {
            conf->abort_probability = gw_parse_double(val, 0);
        }
    }
}

static gw_auth_mode parse_auth_mode(const char *s)
{
    if (s == NULL || *s == '\0' || gw_str_ieq(s, "none") || gw_str_ieq(s, "off")) {
        return GW_AUTH_NONE;
    }
    if (gw_str_ieq(s, "api_key") || gw_str_ieq(s, "apikey") || gw_str_ieq(s, "key")) {
        return GW_AUTH_API_KEY;
    }
    if (gw_str_ieq(s, "jwt") || gw_str_ieq(s, "bearer")) {
        return GW_AUTH_JWT;
    }
    if (gw_str_ieq(s, "any") || gw_str_ieq(s, "api_key_or_jwt")) {
        return GW_AUTH_ANY;
    }
    return GW_AUTH_NONE;
}

static int parse_routes(gw_config *cfg, const gw_ini *ini, char *err, size_t errlen)
{
    size_t total = gw_ini_count_sections(ini, "route");
    size_t i;
    const gw_ini_section *defaults = gw_ini_find(ini, "route_defaults", NULL);

    if (total == 0) {
        snprintf(err, errlen, "no [route] sections configured");
        return -1;
    }
    cfg->routes = (gw_route *)calloc(total, sizeof(gw_route));
    if (cfg->routes == NULL) {
        return -1;
    }
    cfg->nroutes = total;

    for (i = 0; i < total; i++) {
        const gw_ini_section *sec = nth_section(ini, "route", i);
        gw_route *r = &cfg->routes[i];
        const char *path;
        size_t len;

        memset(r, 0, sizeof(*r));
        r->index = (int)i;
        if (sec->arg == NULL || sec->arg[0] == '\0') {
            snprintf(err, errlen, "line %d: [route] requires a name", sec->line);
            return -1;
        }
        cfg_str(r->name, sizeof(r->name), sec->arg);

        path = gw_ini_get(sec, "path", "/");
        cfg_str(r->pattern, sizeof(r->pattern), path);
        len = strlen(r->pattern);
        if (len > 0 && r->pattern[len - 1] == '*') {
            r->exact = 0;
            r->pattern[len - 1] = '\0';
            len--;
            if (len > 0 && r->pattern[len - 1] == '/') {
                /* "/api/*" matched "/api/anything"; keep the slash */
            }
        } else {
            r->exact = 1;
        }
        cfg_str(r->prefix, sizeof(r->prefix), r->pattern);

        {
            char *methods = NULL;
            const char *mval = gw_ini_get(sec, "methods", NULL);
            if (mval == NULL && defaults != NULL) {
                mval = gw_ini_get(defaults, "methods", NULL);
            }
            r->methods = GW_METHOD_ANY;
            if (mval != NULL && *mval != '\0' && !gw_str_ieq(mval, "any") && !gw_str_ieq(mval, "*")) {
                char buf[256];
                char *cursor;
                const char *tok;
                unsigned int mask = 0;
                snprintf(buf, sizeof(buf), "%s", mval);
                cursor = buf;
                while ((tok = gw_next_token(&cursor, ',')) != NULL) {
                    unsigned int bit = gw_http_method_bit(tok);
                    if (bit == 0) {
                        snprintf(err, errlen, "route '%s': unknown method '%s'", r->name, tok);
                        free(methods);
                        return -1;
                    }
                    mask |= bit;
                }
                if (mask != 0) {
                    r->methods = mask;
                }
            }
            free(methods);
        }

        cfg_copy_key(r->upstream_name, sizeof(r->upstream_name), sec, "upstream", "");
        cfg_copy_key(r->rewrite, sizeof(r->rewrite), sec, "rewrite", "");
        cfg_copy_key(r->strip_prefix, sizeof(r->strip_prefix), sec, "strip_prefix", "");
        r->timeout_ms = gw_ini_get_int(
            sec, "timeout_ms",
            defaults != NULL ? gw_ini_get_int(defaults, "timeout_ms", 5000) : 5000);
        r->retries = gw_ini_get_int(
            sec, "retries", defaults != NULL ? gw_ini_get_int(defaults, "retries", -1) : -1);
        r->auth = parse_auth_mode(gw_ini_get(
            sec, "auth", defaults != NULL ? gw_ini_get(defaults, "auth", "none") : "none"));
        r->nkeys = gw_ini_get_list(sec, "api_keys", &r->api_keys);
        if (r->nkeys < 0) {
            r->nkeys = 0;
        }
        cfg_copy_key(r->jwt_secret, sizeof(r->jwt_secret), sec, "jwt_secret", "");
        {
            const char *alg = gw_ini_get(sec, "jwt_alg", "HS256");
            r->jwt_alg_bits = 256;
            if (alg != NULL) {
                if (gw_str_ieq(alg, "HS384")) {
                    r->jwt_alg_bits = 384;
                } else if (gw_str_ieq(alg, "HS512")) {
                    r->jwt_alg_bits = 512;
                }
            }
        }
        cfg_copy_key(r->jwt_issuer, sizeof(r->jwt_issuer), sec, "jwt_issuer", "");
        cfg_copy_key(r->jwt_audience, sizeof(r->jwt_audience), sec, "jwt_audience", "");
        r->jwt_leeway_s = gw_ini_get_int(sec, "jwt_leeway_s", 30);
        r->jwt_require_exp = gw_ini_get_bool(sec, "jwt_require_exp", 1);

        if (parse_cidr_list(gw_ini_get(sec, "ip_allow", NULL), &r->allow, &r->nallow) != 0) {
            snprintf(err, errlen, "route '%s': invalid ip_allow list", r->name);
            return -1;
        }
        if (parse_cidr_list(gw_ini_get(sec, "ip_deny", NULL), &r->deny, &r->ndeny) != 0) {
            snprintf(err, errlen, "route '%s': invalid ip_deny list", r->name);
            return -1;
        }

        gw_rl_conf_parse(gw_ini_get(sec, "rate_limit", NULL), &r->rl);
        {
            const char *key = gw_ini_get(sec, "rate_limit_key", "client_ip");
            cfg_str(r->rl.key, sizeof(r->rl.key), key);
        }
        parse_breaker_conf(gw_ini_get(sec, "circuit_breaker", NULL), &r->breaker_conf);
        parse_fault_conf(gw_ini_get(sec, "fault", NULL), &r->fault);
        cfg_copy_key(r->static_root, sizeof(r->static_root), sec, "static_root", "");
        cfg_copy_key(r->plugin_names, sizeof(r->plugin_names), sec, "plugins", "");
        cfg_copy_key(r->filters, sizeof(r->filters), sec, "filters", DEFAULT_FILTERS);
    }

    /* Resolve upstream references and detect duplicates. */
    for (i = 0; i < total; i++) {
        gw_route *r = &cfg->routes[i];
        size_t j;
        for (j = 0; j < i; j++) {
            if (gw_str_eq(cfg->routes[j].name, r->name)) {
                snprintf(err, errlen, "duplicate route name '%s'", r->name);
                return -1;
            }
        }
        if (r->upstream_name[0] != '\0') {
            r->upstream = gw_config_find_upstream(cfg, r->upstream_name);
            if (r->upstream == NULL) {
                snprintf(err, errlen, "route '%s': unknown upstream '%s'", r->name, r->upstream_name);
                return -1;
            }
        } else if (r->static_root[0] == '\0') {
            snprintf(err, errlen, "route '%s': needs upstream= or static_root=", r->name);
            return -1;
        }
        if (r->upstream != NULL && r->retries < 0) {
            r->retries = r->upstream->max_retries;
        }
        if (r->upstream != NULL && r->timeout_ms <= 0) {
            r->timeout_ms = r->upstream->read_timeout_ms;
        }
        if (r->auth != GW_AUTH_NONE && r->auth != GW_AUTH_JWT && r->nkeys == 0) {
            snprintf(err, errlen, "route '%s': api_keys required for auth=%s", r->name,
                     r->auth == GW_AUTH_API_KEY ? "api_key" : "any");
            return -1;
        }
        if ((r->auth == GW_AUTH_JWT || r->auth == GW_AUTH_ANY) && r->jwt_secret[0] == '\0') {
            snprintf(err, errlen, "route '%s': jwt_secret required", r->name);
            return -1;
        }
    }
    return 0;
}

int gw_config_load(const char *path, gw_config **out, char *err, size_t errlen)
{
    gw_config *cfg;
    gw_ini *ini;
    const gw_ini_section *sec;

    *out = NULL;
    if (err != NULL && errlen > 0) {
        err[0] = '\0';
    }
    ini = (gw_ini *)calloc(1, sizeof(gw_ini));
    if (ini == NULL) {
        return -1;
    }
    if (gw_ini_parse_file(path, ini, err, errlen) != 0) {
        free(ini);
        return -1;
    }
    cfg = (gw_config *)calloc(1, sizeof(gw_config));
    if (cfg == NULL) {
        gw_ini_free(ini);
        free(ini);
        return -1;
    }
    config_defaults(cfg);

    parse_server(cfg, gw_ini_find(ini, "server", NULL));
    parse_tls_section(cfg, gw_ini_find(ini, "tls", NULL));

    if (parse_upstreams(cfg, ini, err, errlen) != 0) {
        gw_config_free(cfg);
        gw_ini_free(ini);
        free(ini);
        return -1;
    }

    if (parse_routes(cfg, ini, err, errlen) != 0) {
        gw_config_free(cfg);
        gw_ini_free(ini);
        free(ini);
        return -1;
    }

    sec = gw_ini_find(ini, "plugins", NULL);
    if (sec != NULL) {
        char **list = NULL;
        int n = gw_ini_get_list(sec, "load", &list);
        int i;
        for (i = 0; i < n && cfg->nplugin_paths < GW_MAX_PLUGIN_PATHS; i++) {
            cfg_str(cfg->plugin_paths[cfg->nplugin_paths], sizeof(cfg->plugin_paths[0]), list[i]);
            cfg->nplugin_paths++;
        }
        gw_ini_free_list(list, n > 0 ? n : 0);
    }

    sec = gw_ini_find(ini, "discovery", NULL);
    if (sec == NULL) {
        sec = gw_ini_find(ini, "etcd", NULL);
    }
    if (sec != NULL) {
        cfg->discovery.enabled = gw_ini_get_bool(sec, "enabled", 0);
        cfg_copy_key(cfg->discovery.etcd_endpoints, sizeof(cfg->discovery.etcd_endpoints), sec,
                     "etcd", "");
        if (cfg->discovery.etcd_endpoints[0] == '\0') {
            cfg_copy_key(cfg->discovery.etcd_endpoints, sizeof(cfg->discovery.etcd_endpoints), sec,
                         "endpoints", "");
        }
        cfg_copy_key(cfg->discovery.etcd_prefix, sizeof(cfg->discovery.etcd_prefix), sec, "prefix",
                     "/services");
        cfg->discovery.poll_interval_ms =
            gw_ini_get_int(sec, "poll_interval_ms", cfg->discovery.poll_interval_ms);
    }

    sec = gw_ini_find(ini, "tracing", NULL);
    if (sec != NULL) {
        cfg->tracing_enabled = gw_ini_get_bool(sec, "enabled", 0);
        cfg_copy_key(cfg->trace_file, sizeof(cfg->trace_file), sec, "file", cfg->trace_file);
    }

    cfg->ini = ini;
    *out = cfg;
    return 0;
}

void gw_config_free(gw_config *cfg)
{
    size_t i;

    if (cfg == NULL) {
        return;
    }
    for (i = 0; i < cfg->nupstreams; i++) {
        gw_upstream *up = &cfg->upstreams[i];
        int j;
        for (j = 0; j < up->nservers; j++) {
            gw_pool_destroy(&up->servers[j].pool);
        }
        free(up->servers);
        free(up->ring);
        gw_mutex_destroy(&up->lock);
    }
    free(cfg->upstreams);
    for (i = 0; i < cfg->nroutes; i++) {
        gw_route *r = &cfg->routes[i];
        gw_ini_free_list(r->api_keys, r->nkeys);
        free(r->allow);
        free(r->deny);
        if (r->limiter != NULL) {
            gw_limiter_destroy(r->limiter);
            free(r->limiter);
        }
        if (r->breaker != NULL) {
            gw_breaker_destroy(r->breaker);
            free(r->breaker);
        }
    }
    free(cfg->routes);
    if (cfg->ini != NULL) {
        gw_ini_free(cfg->ini);
        free(cfg->ini);
    }
    free(cfg);
}

gw_upstream *gw_config_find_upstream(gw_config *cfg, const char *name)
{
    size_t i;

    for (i = 0; i < cfg->nupstreams; i++) {
        if (gw_str_eq(cfg->upstreams[i].name, name)) {
            return &cfg->upstreams[i];
        }
    }
    return NULL;
}

void gw_config_dump_json(gw_config *cfg, gw_buf *out)
{
    size_t i;
    int j;

    gw_buf_printf(out, "{\"server\":{\"listen\":\"%s:%d\",\"workers\":%d,\"tls\":%s},",
                  cfg->server.bind, cfg->server.port, cfg->server.workers,
                  cfg->server.tls.enabled ? "true" : "false");
    gw_buf_puts(out, "\"upstreams\":[");
    for (i = 0; i < cfg->nupstreams; i++) {
        gw_upstream *up = &cfg->upstreams[i];
        if (i > 0) {
            gw_buf_putc(out, ',');
        }
        gw_buf_printf(out, "{\"name\":\"%s\",\"strategy\":\"%s\",\"servers\":[", up->name,
                      up->strategy == GW_LB_ROUND_ROBIN ? "round_robin"
                      : up->strategy == GW_LB_WEIGHTED_ROUND_ROBIN ? "weighted_round_robin"
                      : up->strategy == GW_LB_CONSISTENT_HASH ? "consistent_hash"
                      : up->strategy == GW_LB_LEAST_CONN ? "least_conn"
                                                          : "random");
        for (j = 0; j < up->nservers; j++) {
            if (j > 0) {
                gw_buf_putc(out, ',');
            }
            gw_buf_printf(out, "\"%s\"", up->servers[j].name);
        }
        gw_buf_puts(out, "]}");
    }
    gw_buf_puts(out, "],\"routes\":[");
    for (i = 0; i < cfg->nroutes; i++) {
        gw_route *r = &cfg->routes[i];
        if (i > 0) {
            gw_buf_putc(out, ',');
        }
        gw_buf_printf(out,
                      "{\"name\":\"%s\",\"path\":\"%s\",\"upstream\":\"%s\",\"timeout_ms\":%d,"
                      "\"retries\":%d,\"auth\":\"%s\"}",
                      r->name, r->pattern, r->upstream_name, r->timeout_ms, r->retries,
                      r->auth == GW_AUTH_NONE ? "none"
                      : r->auth == GW_AUTH_API_KEY ? "api_key"
                      : r->auth == GW_AUTH_JWT ? "jwt"
                                               : "any");
    }
    gw_buf_puts(out, "]}");
}
