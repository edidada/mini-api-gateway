/* test_breaker.c - closed/open/half-open transitions. */

#include "gw_test.h"

#include "gw_breaker.h"

int main(void)
{
    TEST_BEGIN();
    gw_breaker_conf conf;
    gw_breaker b;

    memset(&conf, 0, sizeof(conf));
    conf.failures = 2;
    conf.window_ms = 10000;
    conf.cooldown_ms = 1000;
    conf.half_open_max = 1;
    gw_breaker_init(&b, &conf);

    CHECK_INT(gw_breaker_state(&b), GW_BREAKER_CLOSED);
    CHECK_INT(gw_breaker_allow(&b, 1000), 1);
    gw_breaker_report(&b, 0, 1000);
    CHECK_INT(gw_breaker_state(&b), GW_BREAKER_CLOSED);
    CHECK_INT(gw_breaker_allow(&b, 1100), 1);
    gw_breaker_report(&b, 0, 1100);
    CHECK_INT(gw_breaker_state(&b), GW_BREAKER_OPEN);

    CHECK_INT(gw_breaker_allow(&b, 1500), 0);
    /* Cooldown elapsed: a single probe is admitted. */
    CHECK_INT(gw_breaker_allow(&b, 2200), 1);
    CHECK_INT(gw_breaker_state(&b), GW_BREAKER_HALF_OPEN);
    CHECK_INT(gw_breaker_allow(&b, 2200), 0);
    gw_breaker_report(&b, 1, 2200);
    CHECK_INT(gw_breaker_state(&b), GW_BREAKER_CLOSED);
    CHECK_INT(gw_breaker_allow(&b, 2300), 1);

    gw_breaker_destroy(&b);
    TEST_REPORT();
}
