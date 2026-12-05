/* gw_test.h - tiny assertion helpers for the unit test binaries. */
#ifndef GW_TEST_H
#define GW_TEST_H

#include <stdio.h>
#include <string.h>

#include "gw_net.h"

static int g_checks = 0;
static int g_failures = 0;

/* Windows needs WSAStartup() before any name/address lookup; declare it as a
 * declaration so it may precede other declarations in a C89-style block. */
#define TEST_BEGIN() const int gw_test_net_rc = gw_net_init()

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        g_checks++;                                                                                \
        if (!(cond)) {                                                                             \
            g_failures++;                                                                          \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                 \
        }                                                                                          \
    } while (0)

#define CHECK_STR(a, b)                                                                            \
    do {                                                                                           \
        const char *va = (a);                                                                      \
        const char *vb = (b);                                                                      \
        g_checks++;                                                                                \
        if (va == NULL || vb == NULL || strcmp(va, vb) != 0) {                                     \
            g_failures++;                                                                          \
            printf("FAIL %s:%d: \"%s\" != \"%s\"\n", __FILE__, __LINE__, va ? va : "(null)",        \
                   vb ? vb : "(null)");                                                            \
        }                                                                                          \
    } while (0)

#define CHECK_INT(a, b)                                                                            \
    do {                                                                                           \
        long long va = (long long)(a);                                                             \
        long long vb = (long long)(b);                                                             \
        g_checks++;                                                                                \
        if (va != vb) {                                                                            \
            g_failures++;                                                                          \
            printf("FAIL %s:%d: %lld != %lld\n", __FILE__, __LINE__, va, vb);                      \
        }                                                                                          \
    } while (0)

#define TEST_REPORT()                                                                              \
    do {                                                                                           \
        (void)gw_test_net_rc;                                                                       \
        gw_net_cleanup();                                                                          \
        printf("%d checks, %d failures\n", g_checks, g_failures);                                  \
        return g_failures == 0 ? 0 : 1;                                                            \
    } while (0)

#endif /* GW_TEST_H */
