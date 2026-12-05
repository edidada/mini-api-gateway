/*
 * gwx_plugin.h - plugin ABI for the C++/Rust/Zig ports of mini-api-gateway.
 *
 * The ABI is plain C so every port can load plugins written in any of the
 * three languages (or in C). A plugin is a shared library exporting:
 *
 *   const gwx_plugin *gwx_plugin_entry(void);
 *
 * The host calls init() once with the raw text of its `[plugin "<name>"]`
 * section, then on_request() before proxying (return GWX_STOP to short
 * circuit) and on_response() after the response has been produced. Header and
 * reply manipulation goes through the gwx_resp vtable handed in by the host,
 * so a plugin never links against the gateway binary.
 */
#ifndef GWX_PLUGIN_H
#define GWX_PLUGIN_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GWX_PLUGIN_ABI_VERSION 1u

#define GWX_CONTINUE 0
#define GWX_STOP 1
#define GWX_PLUGIN_ERROR (-1)

#ifndef GWX_EXPORT
#if defined(_WIN32)
#define GWX_EXPORT __declspec(dllexport)
#elif defined(__GNUC__) || defined(__clang__)
#define GWX_EXPORT __attribute__((visibility("default")))
#else
#define GWX_EXPORT
#endif
#endif

/* Response handle: a vtable plus the host's opaque context pointer. */
typedef struct gwx_resp {
    void *ctx;
    void (*set_header)(void *ctx, const char *name, const char *value);
    void (*remove_header)(void *ctx, const char *name);
    const char *(*get_header)(void *ctx, const char *name);
    int (*reply)(void *ctx, int status, const char *content_type, const char *body, size_t len);
} gwx_resp;

typedef struct gwx_plugin {
    uint32_t abi_version;
    const char *name;
    int (*init)(void **user, const char *conf, char *err, size_t errlen);
    void (*shutdown)(void *user);
    int (*on_request)(void *user, const char *method, const char *path, const char *query,
                      const gwx_resp *resp);
    int (*on_response)(void *user, const gwx_resp *resp);
} gwx_plugin;

typedef const gwx_plugin *(*gwx_plugin_entry_fn)(void);

#ifdef __cplusplus
}
#endif

#endif /* GWX_PLUGIN_H */
