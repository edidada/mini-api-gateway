/* main.c - command line entry point. */

#include "gw_gateway.h"
#include "gw_log.h"

#include <signal.h>

static volatile int g_stop = 0;
static volatile int g_reload = 0;
static gw_gateway *g_gw = NULL;

#if defined(GW_OS_WINDOWS)
static BOOL WINAPI console_handler(DWORD type)
{
    switch (type) {
    case CTRL_C_EVENT:
    case CTRL_BREAK_EVENT:
    case CTRL_CLOSE_EVENT:
    case CTRL_SHUTDOWN_EVENT:
        g_stop = 1;
        return TRUE;
    default:
        return FALSE;
    }
}
#else
static void signal_handler(int sig)
{
    if (sig == SIGHUP) {
        g_reload = 1;
    } else {
        g_stop = 1;
    }
}

static void install_signals(void)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = signal_handler;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);
}
#endif

static void usage(const char *prog)
{
    printf("mini-api-gateway 1.0.0\n");
    printf("usage: %s [-c config] [-t] [-v]\n", prog);
    printf("  -c, --config PATH   configuration file (default conf/gateway.conf)\n");
    printf("  -t, --test          validate the configuration and exit\n");
    printf("  -v, --version       print version and exit\n");
}

int main(int argc, char **argv)
{
    const char *config = "conf/gateway.conf";
    int test_only = 0;
    int i;
    char err[512];

    for (i = 1; i < argc; i++) {
        if ((gw_str_eq(argv[i], "-c") || gw_str_eq(argv[i], "--config")) && i + 1 < argc) {
            config = argv[++i];
        } else if (gw_str_eq(argv[i], "-t") || gw_str_eq(argv[i], "--test")) {
            test_only = 1;
        } else if (gw_str_eq(argv[i], "-v") || gw_str_eq(argv[i], "--version")) {
            printf("mini-api-gateway 1.0.0 (tls=%s)\n", gw_tls_is_enabled() ? "on" : "off");
            return 0;
        } else if (gw_str_eq(argv[i], "-h") || gw_str_eq(argv[i], "--help")) {
            usage(argv[0]);
            return 0;
        } else {
            fprintf(stderr, "unknown argument: %s\n", argv[i]);
            usage(argv[0]);
            return 2;
        }
    }

    if (gw_net_init() != 0) {
        fprintf(stderr, "network stack initialisation failed\n");
        return 1;
    }

    err[0] = '\0';
    if (test_only) {
        if (gw_gateway_check(config, err, sizeof(err)) != 0) {
            fprintf(stderr, "configuration invalid: %s\n", err);
            gw_net_cleanup();
            return 1;
        }
        printf("configuration OK: %s\n", config);
        gw_net_cleanup();
        return 0;
    }

    g_gw = gw_gateway_start(config, err, sizeof(err));
    if (g_gw == NULL) {
        fprintf(stderr, "gateway start failed: %s\n", err);
        gw_net_cleanup();
        return 1;
    }

#if defined(GW_OS_WINDOWS)
    SetConsoleCtrlHandler(console_handler, TRUE);
#else
    install_signals();
#endif

    while (!g_stop && !g_gw->stopping) {
        if (g_reload) {
            char rerr[512];
            g_reload = 0;
            rerr[0] = '\0';
            if (gw_gateway_reload(g_gw, rerr, sizeof(rerr)) != 0) {
                GW_LOGE("reload failed: %s", rerr);
            }
        }
        gw_sleep_ms(200);
    }

    gw_gateway_stop(g_gw);
    g_gw = NULL;
    gw_net_cleanup();
    return 0;
}
