/* test_config.c - INI mapping, validation and JSON dump. */

#include "gw_test.h"

#include "gw_types.h"

static const char *CONFIG =
    "# test configuration\n"
    "[server]\n"
    "listen = 127.0.0.1:18080\n"
    "workers = 2\n"
    "admin_listen = 127.0.0.1:19090\n"
    "log_file = stderr\n"
    "\n"
    "[upstream \"api\"]\n"
    "strategy = weighted_round_robin\n"
    "server = 127.0.0.1:9001 weight=2\n"
    "server = 127.0.0.1:9002\n"
    "connect_timeout_ms = 500\n"
    "retry_on = 502,503\n"
    "health_check_path = /healthz\n"
    "\n"
    "[route \"orders\"]\n"
    "path = /api/orders/*\n"
    "methods = GET,POST\n"
    "upstream = api\n"
    "timeout_ms = 1500\n"
    "rate_limit = token_bucket:20:40\n"
    "ip_allow = 10.0.0.0/8,127.0.0.1\n"
    "\n"
    "[route \"assets\"]\n"
    "path = /static/*\n"
    "static_root = ./examples/web\n";

static int write_file(const char *path, const char *text)
{
    FILE *fp = fopen(path, "wb");
    if (fp == NULL) {
        return -1;
    }
    fwrite(text, 1, strlen(text), fp);
    fclose(fp);
    return 0;
}

static void test_load(void)
{
    gw_config *cfg = NULL;
    char err[512];

    write_file("test_config_tmp.conf", CONFIG);
    err[0] = '\0';
    CHECK_INT(gw_config_load("test_config_tmp.conf", &cfg, err, sizeof(err)), 0);
    if (cfg == NULL) {
        remove("test_config_tmp.conf");
        return;
    }
    CHECK_STR(cfg->server.bind, "127.0.0.1");
    CHECK_INT(cfg->server.port, 18080);
    CHECK_INT(cfg->server.workers, 2);
    CHECK_INT(cfg->server.admin_enabled, 1);
    CHECK_INT((int)cfg->nupstreams, 1);
    CHECK_STR(cfg->upstreams[0].name, "api");
    CHECK_INT(cfg->upstreams[0].strategy, GW_LB_WEIGHTED_ROUND_ROBIN);
    CHECK_INT(cfg->upstreams[0].nservers, 2);
    CHECK_INT(cfg->upstreams[0].servers[0].weight, 2);
    CHECK_INT(cfg->upstreams[0].nretry_status, 2);
    CHECK_INT(cfg->upstreams[0].retry_status[0], 502);
    CHECK_INT((int)cfg->nroutes, 2);
    CHECK_STR(cfg->routes[0].name, "orders");
    CHECK_INT(cfg->routes[0].exact, 0);
    CHECK_STR(cfg->routes[0].prefix, "/api/orders/");
    CHECK_INT(cfg->routes[0].methods, GW_METHOD_GET | GW_METHOD_POST);
    CHECK(cfg->routes[0].upstream == &cfg->upstreams[0]);
    CHECK_INT(cfg->routes[0].timeout_ms, 1500);
    CHECK_INT(cfg->routes[0].rl.algo, GW_RL_TOKEN_BUCKET);
    CHECK_INT((int)cfg->routes[0].rl.rate, 20);
    CHECK_INT(cfg->routes[0].nallow, 2);
    CHECK_STR(cfg->routes[1].static_root, "./examples/web");

    {
        gw_buf json;
        gw_buf_init(&json, 0);
        gw_config_dump_json(cfg, &json);
        CHECK(json.len > 0);
        CHECK(strstr(json.data, "\"orders\"") != NULL);
        gw_buf_free(&json);
    }

    gw_config_free(cfg);
    remove("test_config_tmp.conf");
}

static void test_invalid(void)
{
    const char *bad = "[route \"x\"]\npath = /x\nupstream = missing\n";
    gw_config *cfg = NULL;
    char err[512];

    write_file("test_config_bad.conf", bad);
    err[0] = '\0';
    CHECK(gw_config_load("test_config_bad.conf", &cfg, err, sizeof(err)) != 0);
    CHECK(err[0] != '\0');
    remove("test_config_bad.conf");
}

int main(void)
{
    TEST_BEGIN();
    test_load();
    test_invalid();
    TEST_REPORT();
}
