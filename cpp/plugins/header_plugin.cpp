/*
 * header_plugin - reference plugin for the C++ port.
 *
 * Adds a configurable response header on every response of the routes that
 * list this plugin. Configuration (the `[plugin "header_plugin"]` section of
 * the gateway config) is:
 *
 *   response_header = X-Powered-By
 *   response_value  = mini-api-gateway
 */
#include "../include/gwx_plugin.h"

#include <cstdlib>
#include <cstring>
#include <string>

namespace {

struct State {
    std::string header;
    std::string value;
};

void parse_conf(State *st, const char *conf)
{
    st->header = "X-Powered-By";
    st->value = "mini-api-gateway";
    if (conf == NULL) {
        return;
    }
    std::string text(conf);
    size_t start = 0;
    while (start <= text.size()) {
        size_t end = text.find('\n', start);
        std::string line = end == std::string::npos ? text.substr(start) : text.substr(start, end - start);
        size_t eq = line.find('=');
        if (eq != std::string::npos) {
            std::string key = line.substr(0, eq);
            std::string val = line.substr(eq + 1);
            while (!key.empty() && (key[key.size() - 1] == ' ' || key[key.size() - 1] == '\r' ||
                                    key[key.size() - 1] == '\t')) {
                key.erase(key.size() - 1);
            }
            while (!val.empty() && (val[0] == ' ' || val[0] == '\t')) {
                val.erase(0, 1);
            }
            while (!val.empty() && (val[val.size() - 1] == '\r' || val[val.size() - 1] == ' ')) {
                val.erase(val.size() - 1);
            }
            if (key == "response_header" && !val.empty()) {
                st->header = val;
            } else if (key == "response_value") {
                st->value = val;
            }
        }
        if (end == std::string::npos) {
            break;
        }
        start = end + 1;
    }
}

int plugin_init(void **user, const char *conf, char *err, size_t errlen)
{
    State *st = new State();
    parse_conf(st, conf);
    if (st->header.empty()) {
        if (err != NULL && errlen > 0) {
            std::snprintf(err, errlen, "response_header must not be empty");
        }
        delete st;
        return -1;
    }
    *user = st;
    return 0;
}

void plugin_shutdown(void *user)
{
    delete static_cast<State *>(user);
}

int plugin_on_request(void *user, const char *method, const char *path, const char *query,
                      const gwx_resp *resp)
{
    (void)user;
    (void)method;
    (void)path;
    (void)query;
    (void)resp;
    return GWX_CONTINUE;
}

int plugin_on_response(void *user, const gwx_resp *resp)
{
    State *st = static_cast<State *>(user);
    if (st == NULL || resp == NULL || resp->set_header == NULL) {
        return GWX_CONTINUE;
    }
    resp->set_header(resp->ctx, st->header.c_str(), st->value.c_str());
    return GWX_CONTINUE;
}

const gwx_plugin kPlugin = {
    GWX_PLUGIN_ABI_VERSION, "header_plugin", plugin_init, plugin_shutdown, plugin_on_request,
    plugin_on_response,
};

} /* namespace */

extern "C" GWX_EXPORT const gwx_plugin *gwx_plugin_entry(void)
{
    return &kPlugin;
}
