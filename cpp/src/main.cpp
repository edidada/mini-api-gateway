/* main.cpp - command line entry point for the C++ gateway. */
#include "gwx.hpp"

#include <cstdio>
#include <cstring>
#include <string>

#if !defined(_WIN32)
#include <csignal>
#endif

#if !defined(_WIN32)
static void on_sighup(int)
{
    gwx::g_reload_requested.store(true);
}
#endif

static void usage()
{
    std::printf("usage: minigw -c <config> [-t]\n"
                "  -c <path>  configuration file (INI)\n"
                "  -t         validate the configuration and exit\n"
                "  -h         show this help\n");
}

int main(int argc, char **argv)
{
    std::string conf = "conf/gateway.conf";
    bool check_only = false;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if ((arg == "-c" || arg == "--config") && i + 1 < argc) {
            conf = argv[++i];
        } else if (arg == "-t" || arg == "--test") {
            check_only = true;
        } else if (arg == "-h" || arg == "--help") {
            usage();
            return 0;
        } else {
            std::fprintf(stderr, "unknown argument: %s\n", arg.c_str());
            usage();
            return 2;
        }
    }

    std::string err;
    if (!gwx::net_init(err)) {
        std::fprintf(stderr, "network init failed: %s\n", err.c_str());
        return 1;
    }
#if !defined(_WIN32)
    std::signal(SIGPIPE, SIG_IGN);
    std::signal(SIGHUP, on_sighup);
#endif

    gwx::Config cfg;
    if (!gwx::Config::load(conf, cfg, err)) {
        std::fprintf(stderr, "config error: %s\n", err.c_str());
        gwx::net_cleanup();
        return 1;
    }
    if (check_only) {
        std::printf("configuration %s is valid (%d routes, %d upstreams)\n", conf.c_str(),
                    (int)cfg.routes.size(), (int)cfg.upstreams.size());
        gwx::net_cleanup();
        return 0;
    }

    gwx::Gateway gw(cfg, conf);
    if (!gw.start(err)) {
        std::fprintf(stderr, "startup failed: %s\n", err.c_str());
        gwx::net_cleanup();
        return 1;
    }
    gw.run();
    gw.stop();
    gwx::net_cleanup();
    return 0;
}
