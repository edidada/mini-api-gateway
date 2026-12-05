/* test_router.c - longest prefix matching and method masks. */

#include "gw_test.h"

#include "gw_router.h"

int main(void)
{
    TEST_BEGIN();
    gw_config cfg;
    gw_route routes[4];
    gw_router *router;
    gw_route *m;

    memset(&cfg, 0, sizeof(cfg));
    memset(routes, 0, sizeof(routes));

    snprintf(routes[0].name, sizeof(routes[0].name), "root");
    snprintf(routes[0].prefix, sizeof(routes[0].prefix), "/");
    routes[0].exact = 1;
    routes[0].methods = GW_METHOD_ANY;
    routes[0].index = 0;

    snprintf(routes[1].name, sizeof(routes[1].name), "api");
    snprintf(routes[1].prefix, sizeof(routes[1].prefix), "/api/");
    routes[1].exact = 0;
    routes[1].methods = GW_METHOD_ANY;
    routes[1].index = 1;

    snprintf(routes[2].name, sizeof(routes[2].name), "v1");
    snprintf(routes[2].prefix, sizeof(routes[2].prefix), "/api/v1/");
    routes[2].exact = 0;
    routes[2].methods = GW_METHOD_GET | GW_METHOD_HEAD;
    routes[2].index = 2;

    snprintf(routes[3].name, sizeof(routes[3].name), "health");
    snprintf(routes[3].prefix, sizeof(routes[3].prefix), "/health");
    routes[3].exact = 1;
    routes[3].methods = GW_METHOD_GET;
    routes[3].index = 3;

    cfg.routes = routes;
    cfg.nroutes = 4;

    router = gw_router_create(&cfg);
    CHECK(router != NULL);

    m = gw_router_match(router, "GET", "/api/v1/users");
    CHECK(m != NULL);
    CHECK_STR(m ? m->name : "", "v1");

    m = gw_router_match(router, "POST", "/api/v1/users");
    CHECK(m != NULL);
    CHECK_STR(m ? m->name : "", "api");

    m = gw_router_match(router, "GET", "/api/other");
    CHECK(m != NULL);
    CHECK_STR(m ? m->name : "", "api");

    m = gw_router_match(router, "GET", "/health");
    CHECK(m != NULL);
    CHECK_STR(m ? m->name : "", "health");

    m = gw_router_match(router, "POST", "/health");
    CHECK(m == NULL);

    m = gw_router_match(router, "GET", "/health/live");
    CHECK(m == NULL);

    gw_router_destroy(router);
    TEST_REPORT();
}
