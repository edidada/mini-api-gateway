/* plugin.c - plugin ABI implementation plus dlopen based loader. */

#include "gw_plugin.h"

#include "gw_log.h"

#include <stdarg.h>

/* ---------------------------------------------------------- public API */

const char *gw_req_method(const gw_request *req)
{
    return req != NULL ? req->method : "";
}

const char *gw_req_path(const gw_request *req)
{
    return req != NULL ? req->path : "";
}

const char *gw_req_query(const gw_request *req)
{
    return req != NULL && req->query != NULL ? req->query : "";
}

const char *gw_req_header(const gw_request *req, const char *name)
{
    return req != NULL ? gw_req_header_value(req, name) : NULL;
}

const char *gw_req_body(const gw_request *req, size_t *len)
{
    if (len != NULL) {
        *len = req != NULL ? req->body_len : 0;
    }
    return req != NULL ? req->body : NULL;
}

const char *gw_req_client_ip(const gw_request *req, char *buf, size_t buflen)
{
    if (req == NULL) {
        return "";
    }
    if (buf != NULL && buflen > 0) {
        snprintf(buf, buflen, "%s", req->client_ip);
        return buf;
    }
    return req->client_ip;
}

const char *gw_req_id(const gw_request *req)
{
    return req != NULL ? req->request_id : "";
}

int gw_req_set_header(gw_request *req, const char *name, const char *value)
{
    return req != NULL ? gw_req_header_set(req, name, value) : -1;
}

void gw_req_remove_header(gw_request *req, const char *name)
{
    if (req != NULL) {
        gw_req_header_remove(req, name);
    }
}

int gw_set_header(gw_response *resp, const char *name, const char *value)
{
    return resp != NULL ? gw_resp_set_header(resp, name, value) : -1;
}

void gw_remove_header(gw_response *resp, const char *name)
{
    if (resp != NULL) {
        gw_resp_remove_header(resp, name);
    }
}

int gw_reply(gw_response *resp, int status, const char *content_type, const void *body, size_t len)
{
    if (resp == NULL) {
        return -1;
    }
    gw_resp_set_text(resp, status, content_type, body, len);
    return GW_FILTER_STOP;
}

void gw_plugin_log(const char *fmt, ...)
{
    char msg[1024];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    gw_log_msg(gw_log_global, GW_LOG_INFO, "[plugin] %s", msg);
}

const char *gw_gateway_version(void)
{
    return "1.0.0";
}

/* -------------------------------------------------------------- loader */

static void plugin_config_string(gw_config *cfg, const char *name, gw_buf *out)
{
    const gw_ini_section *sec;
    size_t i;

    sec = gw_ini_find(cfg->ini, "plugin", name);
    if (sec == NULL) {
        return;
    }
    for (i = 0; i < sec->nitems; i++) {
        gw_buf_printf(out, "%s=%s\n", sec->items[i].key, sec->items[i].value);
    }
}

int gw_plugins_load(gw_plugins *ps, gw_config *cfg, gw_gateway *gw, char *err, size_t errlen)
{
    int i;

    memset(ps, 0, sizeof(*ps));
    for (i = 0; i < cfg->nplugin_paths; i++) {
        const char *path = cfg->plugin_paths[i];
        gw_plugin_instance *inst;
        gw_plugin_entry_fn entry;
        const gw_plugin_desc *desc;
        gw_buf conf;

        if (ps->count >= GW_MAX_PLUGINS) {
            snprintf(err, errlen, "too many plugins");
            return -1;
        }
        inst = &ps->items[ps->count];
        memset(inst, 0, sizeof(*inst));
        snprintf(inst->path, sizeof(inst->path), "%s", path);
        inst->lib = gw_lib_open(path, err, errlen);
        if (inst->lib == NULL) {
            return -1;
        }
        entry = (gw_plugin_entry_fn)gw_lib_sym(inst->lib, "gw_plugin_entry");
        if (entry == NULL) {
            snprintf(err, errlen, "plugin '%s': missing gw_plugin_entry", path);
            gw_lib_close(inst->lib);
            return -1;
        }
        desc = entry();
        if (desc == NULL || desc->abi_version != GW_PLUGIN_ABI_VERSION) {
            snprintf(err, errlen, "plugin '%s': ABI mismatch", path);
            gw_lib_close(inst->lib);
            return -1;
        }
        inst->plugin.desc = desc;
        inst->plugin.handle = inst->lib;
        inst->plugin.gateway = gw;
        gw_buf_init(&conf, 128);
        if (conf.data == NULL) {
            snprintf(err, errlen, "out of memory");
            gw_lib_close(inst->lib);
            return -1;
        }
        plugin_config_string(cfg, desc->name, &conf);
        inst->plugin.config = conf.data;
        if (desc->init != NULL) {
            char perr[256];
            perr[0] = '\0';
            if (desc->init(&inst->plugin, inst->plugin.config, perr, sizeof(perr)) != 0) {
                snprintf(err, errlen, "plugin '%s' init failed: %s", desc->name, perr);
                gw_buf_free(&conf);
                gw_lib_close(inst->lib);
                return -1;
            }
        }
        ps->count++;
        GW_LOGI("plugin loaded: %s %s (%s)", desc->name,
                desc->version != NULL ? desc->version : "?", path);
    }
    return 0;
}

void gw_plugins_close(gw_plugins *ps)
{
    size_t i;

    for (i = 0; i < ps->count; i++) {
        gw_plugin *p = &ps->items[i].plugin;
        if (p->desc != NULL && p->desc->shutdown != NULL) {
            p->desc->shutdown(p);
        }
        free((void *)p->config);
        if (ps->items[i].lib != NULL) {
            gw_lib_close(ps->items[i].lib);
            ps->items[i].lib = NULL;
        }
    }
    ps->count = 0;
}

gw_plugin *gw_plugins_find(gw_plugins *ps, const char *name)
{
    size_t i;

    for (i = 0; i < ps->count; i++) {
        if (gw_str_eq(ps->items[i].plugin.desc->name, name)) {
            return &ps->items[i].plugin;
        }
    }
    return NULL;
}

void gw_plugins_bind_routes(gw_plugins *ps, gw_config *cfg)
{
    size_t i;

    for (i = 0; i < cfg->nroutes; i++) {
        gw_route *r = &cfg->routes[i];
        char buf[512];
        char *cursor;
        const char *tok;

        r->nplugins = 0;
        if (r->plugin_names[0] == '\0') {
            continue;
        }
        snprintf(buf, sizeof(buf), "%s", r->plugin_names);
        cursor = buf;
        while ((tok = gw_next_token(&cursor, ',')) != NULL && r->nplugins < GW_MAX_PLUGINS) {
            gw_plugin *p = gw_plugins_find(ps, tok);
            if (p != NULL) {
                r->plugins[r->nplugins++] = p;
            } else {
                GW_LOGW("route '%s': plugin '%s' not loaded", r->name, tok);
            }
        }
    }
}

int gw_plugins_run_request(gw_plugins *ps, gw_exchange *ex)
{
    int i;
    (void)ps;

    for (i = 0; i < ex->route->nplugins; i++) {
        gw_plugin *p = ex->route->plugins[i];
        int rc;
        if (p->desc == NULL || p->desc->on_request == NULL) {
            continue;
        }
        rc = p->desc->on_request(p, ex->req, ex->resp);
        if (rc == GW_FILTER_STOP) {
            return GW_FILTER_STOP;
        }
        if (rc != GW_FILTER_CONTINUE) {
            GW_LOGW("plugin '%s' returned error", p->desc->name);
            return GW_FILTER_ERROR;
        }
    }
    return GW_FILTER_CONTINUE;
}

int gw_plugins_run_response(gw_plugins *ps, gw_exchange *ex)
{
    int i;
    (void)ps;

    for (i = ex->route->nplugins - 1; i >= 0; i--) {
        gw_plugin *p = ex->route->plugins[i];
        int rc;
        if (p->desc == NULL || p->desc->on_response == NULL) {
            continue;
        }
        rc = p->desc->on_response(p, ex->req, ex->resp);
        if (rc != GW_FILTER_CONTINUE) {
            return rc;
        }
    }
    return GW_FILTER_CONTINUE;
}

size_t gw_plugins_count(gw_plugins *ps)
{
    return ps->count;
}

const char *gw_plugins_name(gw_plugins *ps, size_t index)
{
    if (index >= ps->count) {
        return NULL;
    }
    return ps->items[index].plugin.desc->name;
}
