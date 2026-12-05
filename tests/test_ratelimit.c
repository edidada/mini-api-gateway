/* test_ratelimit.c - token bucket, leaky bucket and sliding window. */

#include "gw_test.h"

#include "gw_ratelimit.h"

static void test_token_bucket(void)
{
    gw_rl_conf conf;
    gw_limiter l;
    int i;

    memset(&conf, 0, sizeof(conf));
    conf.algo = GW_RL_TOKEN_BUCKET;
    conf.rate = 10;
    conf.burst = 10;
    gw_limiter_init(&l, &conf);

    for (i = 0; i < 10; i++) {
        CHECK_INT(gw_limiter_allow(&l, "a", 1000, NULL, NULL), 1);
    }
    CHECK_INT(gw_limiter_allow(&l, "a", 1000, NULL, NULL), 0);
    /* 200ms at 10 rps refills two tokens. */
    CHECK_INT(gw_limiter_allow(&l, "a", 1200, NULL, NULL), 1);
    CHECK_INT(gw_limiter_allow(&l, "a", 1200, NULL, NULL), 1);
    CHECK_INT(gw_limiter_allow(&l, "a", 1200, NULL, NULL), 0);
    /* Different key has its own bucket. */
    CHECK_INT(gw_limiter_allow(&l, "b", 1200, NULL, NULL), 1);
    gw_limiter_destroy(&l);
}

static void test_leaky_bucket(void)
{
    gw_rl_conf conf;
    gw_limiter l;
    int i;
    int retry = 0;

    memset(&conf, 0, sizeof(conf));
    conf.algo = GW_RL_LEAKY_BUCKET;
    conf.rate = 5;
    conf.burst = 5;
    gw_limiter_init(&l, &conf);

    for (i = 0; i < 5; i++) {
        CHECK_INT(gw_limiter_allow(&l, "k", 5000, NULL, NULL), 1);
    }
    CHECK_INT(gw_limiter_allow(&l, "k", 5000, NULL, &retry), 0);
    CHECK(retry > 0);
    /* One second drains five permits worth of capacity. */
    CHECK_INT(gw_limiter_allow(&l, "k", 6000, NULL, NULL), 1);
    gw_limiter_destroy(&l);
}

static void test_sliding_window(void)
{
    gw_rl_conf conf;
    gw_limiter l;
    int i;
    int remaining = 0;

    memset(&conf, 0, sizeof(conf));
    conf.algo = GW_RL_SLIDING_WINDOW;
    conf.rate = 4;
    conf.burst = 4;
    conf.window_ms = 1000;
    gw_limiter_init(&l, &conf);

    for (i = 0; i < 4; i++) {
        CHECK_INT(gw_limiter_allow(&l, "w", 2000, &remaining, NULL), 1);
    }
    CHECK_INT(gw_limiter_allow(&l, "w", 2000, &remaining, NULL), 0);
    CHECK_INT(remaining, 0);
    /* Next window resets the budget. */
    CHECK_INT(gw_limiter_allow(&l, "w", 4000, NULL, NULL), 1);
    gw_limiter_destroy(&l);
}

static void test_parse(void)
{
    gw_rl_conf conf;

    CHECK_INT(gw_rl_conf_parse("token_bucket:100:200", &conf), 0);
    CHECK_INT(conf.algo, GW_RL_TOKEN_BUCKET);
    CHECK_INT((int)conf.rate, 100);
    CHECK_INT((int)conf.burst, 200);

    CHECK_INT(gw_rl_conf_parse("leaky:10:20", &conf), 0);
    CHECK_INT(conf.algo, GW_RL_LEAKY_BUCKET);

    CHECK_INT(gw_rl_conf_parse("sliding_window:5:5:1000", &conf), 0);
    CHECK_INT(conf.algo, GW_RL_SLIDING_WINDOW);
    CHECK_INT(conf.window_ms, 1000);
}

int main(void)
{
    TEST_BEGIN();
    test_token_bucket();
    test_leaky_bucket();
    test_sliding_window();
    test_parse();
    TEST_REPORT();
}
