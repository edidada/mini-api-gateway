/* test_jwt.c - HS256 verification using the canonical jwt.io token. */

#include "gw_test.h"

#include "gw_auth.h"

static const char *TOKEN =
    "eyJhbGciOiJIUzI1NiIsInR5cCI6IkpXVCJ9."
    "eyJzdWIiOiIxMjM0NTY3ODkwIiwibmFtZSI6IkpvaG4gRG9lIiwiaWF0IjoxNTE2MjM5MDIyfQ."
    "SflKxwRJSMeKKF2QT4fwpMeJf36POk6yJV_adQssw5c";

int main(void)
{
    TEST_BEGIN();
    gw_route route;
    gw_jwt_claims claims;
    char err[256];
    char tampered[512];

    memset(&route, 0, sizeof(route));
    snprintf(route.jwt_secret, sizeof(route.jwt_secret), "your-256-bit-secret");
    route.jwt_alg_bits = 256;
    route.jwt_leeway_s = 30;
    route.jwt_require_exp = 0;

    err[0] = '\0';
    CHECK_INT(gw_jwt_verify(TOKEN, &route, &claims, err, sizeof(err)), 0);
    CHECK_STR(claims.subject, "1234567890");

    snprintf(tampered, sizeof(tampered), "%s", TOKEN);
    tampered[strlen(tampered) - 1] = 'A';
    CHECK(gw_jwt_verify(tampered, &route, &claims, err, sizeof(err)) != 0);

    snprintf(route.jwt_secret, sizeof(route.jwt_secret), "wrong-secret");
    CHECK(gw_jwt_verify(TOKEN, &route, &claims, err, sizeof(err)) != 0);

    snprintf(route.jwt_secret, sizeof(route.jwt_secret), "your-256-bit-secret");
    route.jwt_audience[0] = '\0';
    route.jwt_require_exp = 1; /* token has no exp */
    CHECK(gw_jwt_verify(TOKEN, &route, &claims, err, sizeof(err)) != 0);

    TEST_REPORT();
}
