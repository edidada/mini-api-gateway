/* test_misc.c - ACL, arena and connection pool. */

#include "gw_test.h"

#include "gw_auth.h"
#include "gw_arena.h"
#include "gw_pool.h"

static void test_acl(void)
{
    gw_route route;
    gw_addr addr;
    gw_cidr cidr;
    gw_cidr host_cidr;
    char err[128];

    memset(&route, 0, sizeof(route));
    CHECK_INT(gw_cidr_parse("10.0.0.0/8", &cidr), 0);
    CHECK_INT(gw_cidr_parse("127.0.0.1", &host_cidr), 0);
    CHECK_INT(host_cidr.bits, 32);

    CHECK_INT(gw_addr_parse("10.1.2.3:1234", 80, &addr, err, sizeof(err)), 0);
    CHECK_INT(gw_cidr_match(&cidr, &addr), 1);
    CHECK_INT(gw_addr_parse("11.1.2.3:1234", 80, &addr, err, sizeof(err)), 0);
    CHECK_INT(gw_cidr_match(&cidr, &addr), 0);

    route.allow = &cidr;
    route.nallow = 1;
    CHECK_INT(gw_acl_check(&route, &addr, err, sizeof(err)), -1);

    CHECK_INT(gw_addr_parse("10.9.9.9:1", 80, &addr, err, sizeof(err)), 0);
    CHECK_INT(gw_acl_check(&route, &addr, err, sizeof(err)), 0);

    {
        gw_cidr deny;
        gw_cidr allow;
        gw_route r2;
        memset(&r2, 0, sizeof(r2));
        CHECK_INT(gw_cidr_parse("10.9.0.0/16", &deny), 0);
        CHECK_INT(gw_cidr_parse("10.0.0.0/8", &allow), 0);
        r2.deny = &deny;
        r2.ndeny = 1;
        r2.allow = &allow;
        r2.nallow = 1;
        CHECK_INT(gw_acl_check(&r2, &addr, err, sizeof(err)), -1);
    }
}

static void test_arena(void)
{
    gw_arena a;
    char *s;
    int i;

    gw_arena_init(&a, 1024);
    s = gw_arena_strdup(&a, "hello arena");
    CHECK_STR(s, "hello arena");
    for (i = 0; i < 100; i++) {
        void *p = gw_arena_alloc(&a, 100);
        CHECK(p != NULL);
        CHECK_INT(((uintptr_t)p) % 16, 0);
    }
    CHECK(a.total > 0);
    gw_arena_reset(&a);
    CHECK_INT((int)a.total, 0);
    s = gw_arena_strdup(&a, "after reset");
    CHECK_STR(s, "after reset");
    gw_arena_destroy(&a);
}

static void test_pool(void)
{
    gw_pool p;

    gw_pool_init(&p, 2, 1000);
    CHECK_INT((int)gw_pool_size(&p), 0);
    /* Invalid sockets must not be stored. */
    gw_pool_put(&p, GW_INVALID_SOCKET, 0);
    CHECK_INT((int)gw_pool_size(&p), 0);
    gw_pool_destroy(&p);
}

int main(void)
{
    TEST_BEGIN();
    test_acl();
    test_arena();
    test_pool();
    TEST_REPORT();
}
