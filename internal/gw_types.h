/* gw_types.h - shared data model of the gateway. */
#ifndef GW_TYPES_H
#define GW_TYPES_H

#include "gw_common.h"
#include "gw_net.h"
#include "gw_http.h"
#include "gw_pool.h"
#include "gw_ratelimit.h"
#include "gw_breaker.h"
#include "gw_tracing.h"
#include "gw_ini.h"
#include "gw_arena.h"
#include "gw_log.h"

#include "minigw.h"

#define GW_MAX_UPSTREAM_SERVERS 128
#define GW_MAX_RETRY_STATUS 8
#define GW_MAX_PLUGINS 32
#define GW_MAX_PLUGIN_PATHS 8

/* ------------------------------------------------------------- enums */

typedef enum {
    GW_LB_ROUND_ROBIN = 0,
    GW_LB_WEIGHTED_ROUND_ROBIN,
    GW_LB_CONSISTENT_HASH,
    GW_LB_LEAST_CONN,
    GW_LB_RANDOM
} gw_lb_strategy;

typedef enum {
    GW_AUTH_NONE = 0,
    GW_AUTH_API_KEY,
    GW_AUTH_JWT,
    GW_AUTH_ANY /* api key or jwt */
} gw_auth_mode;

/* ------------------------------------------------------------ config */

typedef struct gw_tls_conf {
    int enabled;
    char cert[256];
    char key[256];
} gw_tls_conf;

typedef struct gw_server_conf {
    char bind[64];
    int port;
    int workers;
    int max_connections;
    int backlog;
    int read_timeout_ms;
    int write_timeout_ms;
    int keepalive_timeout_ms;
    int max_keepalive_requests;
    int max_header_bytes;
    int max_headers;
    size_t max_body_bytes;
    char admin_listen[128];
    int admin_enabled;
    char log_file[256];
    int log_level;
    int log_json;
    char access_log_file[256];
    gw_tls_conf tls;
} gw_server_conf;

typedef struct gw_discovery_conf {
    int enabled;
    char etcd_endpoints[256];
    char etcd_prefix[128];
    int poll_interval_ms;
} gw_discovery_conf;

typedef struct gw_fault_conf {
    int enabled;
    long long latency_ms;
    int error_status;
    double error_probability;
    double abort_probability;
} gw_fault_conf;

/* ----------------------------------------------------------- upstream */

typedef struct gw_upstream_server {
    char name[64];
    gw_addr addr;
    int weight;
    volatile int healthy;
    int consecutive_failures;
    int removed; /* set by service discovery when a node disappears */
    volatile long long active_conns;
    gw_pool pool;
    int index;
} gw_upstream_server;

typedef struct gw_ring_node {
    uint32_t hash;
    int server;
} gw_ring_node;

typedef struct gw_upstream {
    char name[64];
    int index;
    gw_lb_strategy strategy;
    gw_upstream_server *servers;
    int nservers;
    int cap_servers;
    int connect_timeout_ms;
    int read_timeout_ms;
    int idle_timeout_ms;
    int pool_size;
    int max_retries;
    int retry_status[GW_MAX_RETRY_STATUS];
    int nretry_status;
    char health_path[128];
    int health_interval_ms;
    char hash_on[64];
    char discovery_prefix[128];
    int discovery_enabled;

    gw_mutex lock;
    unsigned long long rr_counter;
    int current_weight[GW_MAX_UPSTREAM_SERVERS];
    unsigned int version;
    unsigned int ring_version;
    gw_ring_node *ring;
    size_t ring_size;
} gw_upstream;

/* -------------------------------------------------------------- route */

typedef struct gw_route {
    char name[64];
    char pattern[256];
    char prefix[256];
    int exact;
    unsigned int methods;
    gw_upstream *upstream;
    char upstream_name[64];
    char rewrite[256];
    char strip_prefix[128];
    int timeout_ms;
    int retries;
    gw_auth_mode auth;
    char **api_keys;
    int nkeys;
    char jwt_secret[256];
    int jwt_alg_bits; /* 256, 384 or 512 */
    char jwt_issuer[128];
    char jwt_audience[128];
    int jwt_leeway_s;
    int jwt_require_exp;
    gw_cidr *allow;
    int nallow;
    gw_cidr *deny;
    int ndeny;
    gw_rl_conf rl;
    gw_breaker_conf breaker_conf;
    gw_fault_conf fault;
    char static_root[256];
    char plugin_names[512];
    gw_plugin *plugins[GW_MAX_PLUGINS];
    int nplugins;
    char filters[512];
    gw_limiter *limiter;
    gw_breaker *breaker;
    int index;
} gw_route;

typedef struct gw_config {
    gw_server_conf server;
    gw_upstream *upstreams;
    size_t nupstreams;
    gw_route *routes;
    size_t nroutes;
    char plugin_paths[GW_MAX_PLUGIN_PATHS][256];
    int nplugin_paths;
    gw_discovery_conf discovery;
    int tracing_enabled;
    char trace_file[256];
    gw_ini *ini;
} gw_config;

int gw_config_load(const char *path, gw_config **out, char *err, size_t errlen);
void gw_config_free(gw_config *cfg);
gw_upstream *gw_config_find_upstream(gw_config *cfg, const char *name);
void gw_config_dump_json(gw_config *cfg, gw_buf *out);

/* ---------------------------------------------------------- plugin set */

typedef struct gw_plugin_instance {
    gw_lib lib;
    gw_plugin plugin;
    char path[256];
} gw_plugin_instance;

typedef struct gw_plugins {
    gw_plugin_instance items[GW_MAX_PLUGINS];
    size_t count;
} gw_plugins;

/* ------------------------------------------------------------ runtime */

typedef struct gw_gateway gw_gateway;

typedef struct gw_exchange {
    gw_gateway *gw;
    gw_conn *conn;
    gw_request *req;
    gw_response *resp;
    gw_route *route;
    gw_upstream_server *server;
    gw_arena arena;
    gw_trace trace;
    char client_ip[64];
    int client_port;
    long long start_ms;
    int status;
    int upstream_status;
    int attempts;
    int rate_limited;
    int breaker_rejected;
    int breaker_checked;
    int response_sent;
    int is_admin;
    char upstream_name[64];
} gw_exchange;

struct gw_gateway {
    gw_config *cfg;
    gw_log *log;
    gw_log *access_log;
    gw_log *trace_log;
    struct gw_router *router;
    gw_plugins plugins;
    struct gw_metrics *metrics;
    struct gw_health *health;
    struct gw_discovery *discovery;
    struct gw_server *server;
    volatile int stopping;
    long long started_ms;
    gw_mutex reload_lock;
    gw_config *retired[4];
    int nretired;
    char base_dir[512];
    char config_path[512];
};

#endif /* GW_TYPES_H */
