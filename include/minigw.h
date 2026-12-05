/*
 * minigw.h - public plugin ABI for mini-api-gateway.
 *
 * A plugin is a shared library exporting:
 *
 *   const gw_plugin_desc *gw_plugin_entry(void);
 *
 * The gateway dlopen()s the library, validates abi_version and calls init().
 * on_request() runs inside the route filter chain and may short-circuit the
 * request by writing a response with gw_reply(). on_response() runs after the
 * upstream response has been produced and before it is written to the client.
 *
 * Build against the same libminigw shared library as the gateway so that the
 * accessor symbols resolve on every platform.
 */
#ifndef MINIGW_H
#define MINIGW_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GW_PLUGIN_ABI_VERSION 1

/* Mark the plugin entry point as exported on every supported platform. */
#ifndef GW_EXPORT
#if defined(_WIN32)
#define GW_EXPORT __declspec(dllexport)
#elif defined(__GNUC__) || defined(__clang__)
#define GW_EXPORT __attribute__((visibility("default")))
#else
#define GW_EXPORT
#endif
#endif

#define GW_FILTER_CONTINUE 0
#define GW_FILTER_STOP 1
#define GW_FILTER_ERROR (-1)

typedef struct gw_request gw_request;
typedef struct gw_response gw_response;
typedef struct gw_plugin gw_plugin;
typedef struct gw_plugin_desc gw_plugin_desc;

struct gw_plugin {
    const gw_plugin_desc *desc;
    void *handle;   /* dlopen handle owned by the gateway */
    void *user;     /* plugin private state */
    const char *config;
    void *gateway;  /* opaque back pointer */
};

struct gw_plugin_desc {
    uint32_t abi_version;
    const char *name;
    const char *version;
    int (*init)(gw_plugin *self, const char *config, char *err, size_t errlen);
    void (*shutdown)(gw_plugin *self);
    int (*on_request)(gw_plugin *self, gw_request *req, gw_response *resp);
    int (*on_response)(gw_plugin *self, gw_request *req, gw_response *resp);
};

typedef const gw_plugin_desc *(*gw_plugin_entry_fn)(void);

/* ------------------------------------------------- request accessors */

const char *gw_req_method(const gw_request *req);
const char *gw_req_path(const gw_request *req);
const char *gw_req_query(const gw_request *req);
const char *gw_req_header(const gw_request *req, const char *name);
const char *gw_req_body(const gw_request *req, size_t *len);
const char *gw_req_client_ip(const gw_request *req, char *buf, size_t buflen);
const char *gw_req_id(const gw_request *req);
int gw_req_set_header(gw_request *req, const char *name, const char *value);
void gw_req_remove_header(gw_request *req, const char *name);

/* ------------------------------------------------ response manipulation */

int gw_set_header(gw_response *resp, const char *name, const char *value);
void gw_remove_header(gw_response *resp, const char *name);
int gw_reply(gw_response *resp, int status, const char *content_type, const void *body, size_t len);

/* ------------------------------------------------------------- logging */

void gw_plugin_log(const char *fmt, ...);
const char *gw_gateway_version(void);

#ifdef __cplusplus
}
#endif

#endif /* MINIGW_H */
