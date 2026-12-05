# Plugin ABI

Plugins are shared objects that export exactly one symbol:

```c
#include "minigw.h"

static int my_request(gw_plugin *self, gw_request *req, gw_response *resp);
static int my_response(gw_plugin *self, gw_request *req, gw_response *resp);

static const gw_plugin_desc desc = {
    GW_PLUGIN_ABI_VERSION,   /* must match the host */
    "my_plugin",             /* config section: [plugin "my_plugin"] */
    "1.0.0",
    my_init, my_shutdown, my_request, my_response
};

GW_EXPORT const gw_plugin_desc *gw_plugin_entry(void)
{
    return &desc;
}
```

## Hooks

| Hook | When | Return |
| --- | --- | --- |
| `init(self, config, err, errlen)` | after `dlopen` | `0` ok, non-zero aborts startup |
| `on_request(self, req, resp)` | before proxying / static | `GW_FILTER_CONTINUE`, `GW_FILTER_STOP` (reply already set), `GW_FILTER_ERROR` |
| `on_response(self, req, resp)` | after upstream, reverse order | same values, `STOP` skips earlier plugins |
| `shutdown(self)` | on reload/exit | – |

`config` holds the `key=value` pairs of the plugin's INI section, one per line.

## Request API (`include/minigw.h`)

```c
const char *gw_req_method(const gw_request *req);
const char *gw_req_path(const gw_request *req);
const char *gw_req_query(const gw_request *req);
const char *gw_req_header(const gw_request *req, const char *name);
const char *gw_req_body(const gw_request *req, size_t *len);
const char *gw_req_client_ip(const gw_request *req, char *buf, size_t buflen);
const char *gw_req_id(const gw_request *req);
int  gw_req_set_header(gw_request *req, const char *name, const char *value);
void gw_req_remove_header(gw_request *req, const char *name);
```

Response and utility functions:

```c
int  gw_set_header(gw_response *resp, const char *name, const char *value);
void gw_remove_header(gw_response *resp, const char *name);
int  gw_reply(gw_response *resp, int status, const char *content_type,
              const void *body, size_t len);   /* returns GW_FILTER_STOP */
void gw_plugin_log(const char *fmt, ...);
const char *gw_gateway_version(void);
```

## Building

CMake builds plugins as `MODULE` libraries linked against `minigw_core`, with
no `lib` prefix, so the produced file is `header_plugin.so` / `header_plugin.dll`.
Add your own plugin with:

```cmake
add_library(my_plugin MODULE plugins/my_plugin.c)
target_link_libraries(my_plugin PRIVATE minigw_core)
set_target_properties(my_plugin PROPERTIES PREFIX "" OUTPUT_NAME my_plugin)
```

## Rules

- Never `free()` strings returned by the `gw_req_*` accessors; they belong to the
  request and are released after the response is written.
- Keep hooks fast: they run on the worker thread that owns the connection.
- A plugin must not call back into the gateway's internal headers; only
  `minigw.h` is a stable ABI. `GW_PLUGIN_ABI_VERSION` guards compatibility and
  the loader refuses plugins built against a different value.
