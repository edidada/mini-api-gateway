/* test_lb.c - round robin, weighted, consistent hash and least conn. */

#include "gw_test.h"

#include "gw_lb.h"

static gw_upstream *make_upstream(gw_lb_strategy strategy, const int *weights, int n)
{
    gw_upstream *up = (gw_upstream *)calloc(1, sizeof(gw_upstream));
    int i;

    gw_mutex_init(&up->lock);
    up->strategy = strategy;
    up->servers = (gw_upstream_server *)calloc((size_t)n, sizeof(gw_upstream_server));
    up->nservers = n;
    up->cap_servers = n;
    for (i = 0; i < n; i++) {
        snprintf(up->servers[i].name, sizeof(up->servers[i].name), "srv%d", i);
        up->servers[i].weight = weights != NULL ? weights[i] : 1;
        up->servers[i].healthy = 1;
        up->servers[i].index = i;
    }
    return up;
}

static void free_upstream(gw_upstream *up)
{
    free(up->servers);
    free(up->ring);
    gw_mutex_destroy(&up->lock);
    free(up);
}

static void test_round_robin(void)
{
    int weights[3] = {1, 1, 1};
    gw_upstream *up = make_upstream(GW_LB_ROUND_ROBIN, weights, 3);
    int counts[3] = {0, 0, 0};
    int i;

    for (i = 0; i < 9; i++) {
        gw_upstream_server *s = NULL;
        CHECK(gw_lb_pick(up, NULL, &s));
        if (s != NULL) {
            counts[s->index]++;
        }
    }
    CHECK_INT(counts[0], 3);
    CHECK_INT(counts[1], 3);
    CHECK_INT(counts[2], 3);
    free_upstream(up);
}

static void test_weighted(void)
{
    int weights[2] = {3, 1};
    gw_upstream *up = make_upstream(GW_LB_WEIGHTED_ROUND_ROBIN, weights, 2);
    int counts[2] = {0, 0};
    int i;

    for (i = 0; i < 8; i++) {
        gw_upstream_server *s = NULL;
        CHECK(gw_lb_pick(up, NULL, &s));
        if (s != NULL) {
            counts[s->index]++;
        }
    }
    CHECK_INT(counts[0], 6);
    CHECK_INT(counts[1], 2);
    free_upstream(up);
}

static void test_consistent_hash(void)
{
    int weights[3] = {1, 1, 1};
    gw_upstream *up = make_upstream(GW_LB_CONSISTENT_HASH, weights, 3);
    gw_upstream_server *first = NULL;
    gw_upstream_server *again = NULL;
    int distinct = 0;
    int seen[3] = {0, 0, 0};
    int i;

    CHECK(gw_lb_pick(up, "10.0.0.7", &first));
    CHECK(gw_lb_pick(up, "10.0.0.7", &again));
    CHECK(first != NULL && first == again);

    for (i = 0; i < 60; i++) {
        char key[32];
        gw_upstream_server *s = NULL;
        snprintf(key, sizeof(key), "10.0.1.%d", i);
        CHECK(gw_lb_pick(up, key, &s));
        if (s != NULL && !seen[s->index]) {
            seen[s->index] = 1;
            distinct++;
        }
    }
    CHECK(distinct >= 2);
    free_upstream(up);
}

static void test_least_conn(void)
{
    int weights[3] = {1, 1, 1};
    gw_upstream *up = make_upstream(GW_LB_LEAST_CONN, weights, 3);
    gw_upstream_server *s = NULL;

    up->servers[0].active_conns = 5;
    up->servers[1].active_conns = 1;
    up->servers[2].active_conns = 3;
    CHECK(gw_lb_pick(up, NULL, &s));
    CHECK(s != NULL && s->index == 1);
    free_upstream(up);
}

static void test_health_aware(void)
{
    int weights[2] = {1, 1};
    gw_upstream *up = make_upstream(GW_LB_ROUND_ROBIN, weights, 2);
    gw_upstream_server *s = NULL;
    int i;

    up->servers[0].healthy = 0;
    for (i = 0; i < 4; i++) {
        CHECK(gw_lb_pick(up, NULL, &s));
        CHECK(s != NULL && s->index == 1);
    }
    up->servers[1].healthy = 0;
    CHECK_INT(gw_lb_pick(up, NULL, &s), 0);
    free_upstream(up);
}

int main(void)
{
    TEST_BEGIN();
    test_round_robin();
    test_weighted();
    test_consistent_hash();
    test_least_conn();
    test_health_aware();
    TEST_REPORT();
}
