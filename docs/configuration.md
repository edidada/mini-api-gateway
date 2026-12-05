# Configuration reference

The gateway reads a single INI file (`-c path`). Sections named `[route "name"]`,
`[upstream "name"]` and `[plugin "name"]` are repeatable; a value may end with a
comment starting at `#` or `;`. Sizes accept `K/M/G` suffixes and times accept
`ms/s/m/h`.

Validate without starting: `minigw -t -c conf/gateway.conf`.

## `[server]`

| Key | Default | Meaning |
| --- | --- | --- |
| `listen` | `0.0.0.0:8080` | `host:port` or a bare port |
| `workers` | `4` | worker threads, clamped to 1..256 |
| `backlog` | `512` | listen backlog |
| `max_connections` | `4096` | accepted sockets before the pool pushes back |
| `read_timeout_ms` / `write_timeout_ms` | `30000` | socket timeouts |
| `client_timeout_ms` | `read_timeout_ms` | alias for the read timeout |
| `keepalive_timeout_ms` | `60000` | idle time before a kept-alive connection closes |
| `max_keepalive_requests` | `1000` | requests served per connection |
| `max_header_bytes` | `32768` | request line + headers cap |
| `max_headers` | `128` | header count cap |
| `max_body_bytes` | `16MB` | request body cap |
| `admin_listen` | empty | enables the admin API on this address |
| `log_level` | `info` | `trace|debug|info|warn|error` |
| `log_file` | `stderr` | `stderr`, `stdout` or a path |
| `log_json` | `false` | emit one JSON object per line |
| `access_log` | empty | access log path, empty disables it |
| `tls`, `tls_cert`, `tls_key` | off | shorthand for the `[tls]` section |

## `[tls]`

`enabled`, `cert`, `key`. Requires a build with `-DMINIGW_WITH_TLS=ON`.

## `[upstream "name"]`

| Key | Default | Meaning |
| --- | --- | --- |
| `strategy` | `round_robin` | `round_robin`, `weighted_round_robin`, `consistent_hash`, `least_conn`, `random` |
| `server` | – | repeatable: `host:port [weight=N] [name=...]`, up to 128 |
| `servers` | – | comma separated short form of the above |
| `connect_timeout_ms` | `1000` | TCP connect timeout |
| `read_timeout_ms` | `5000` | upstream response timeout |
| `idle_timeout_ms` | `30000` | pooled connection idle limit |
| `pool_size` | `16` | connections kept per server |
| `max_retries` | `2` | retry budget for idempotent requests |
| `retry_on` | `502,503,504` | status codes that trigger a retry |
| `health_check_path` | empty | active health check path (empty disables) |
| `health_check_interval_ms` | `5000` | probe interval |
| `hash_on` | `client_ip` | `client_ip`, `header:<Name>`, `path`, `query:<Name>` |
| `discovery_prefix` | empty | etcd prefix that manages this group |

## `[route "name"]`

| Key | Default | Meaning |
| --- | --- | --- |
| `path` | `/` | trailing `*` means prefix match, otherwise exact |
| `methods` | any | `GET,POST,...` |
| `upstream` | – | upstream group name |
| `strip_prefix` | empty | prefix removed before proxying / serving files |
| `rewrite` | empty | replacement prefix (takes precedence over `strip_prefix`) |
| `timeout_ms` | `5000` | whole-request budget |
| `retries` | upstream value | overrides `max_retries` |
| `auth` | `none` | `none`, `api_key`, `jwt`, `any` |
| `api_keys` | – | comma separated keys for `api_key`/`any` |
| `jwt_secret`, `jwt_alg` | – / `HS256` | HS256/384/512 secret and algorithm |
| `jwt_issuer`, `jwt_audience` | empty | optional claims |
| `jwt_leeway_s` | `30` | clock skew allowance |
| `jwt_require_exp` | `true` | reject tokens without `exp` |
| `ip_allow` / `ip_deny` | empty | CIDR or plain IP lists, deny wins |
| `rate_limit` | off | `token_bucket:rate:burst`, `leaky_bucket:rate:capacity`, `sliding_window:limit:window_s` |
| `rate_limit_key` | `client_ip` | or `header:<Name>` |
| `circuit_breaker` | off | `failures=5,window_ms=10000,cooldown_ms=15000,half_open=1` |
| `fault` | off | `latency_ms=`, `error_probability=`, `error_status=`, `abort_probability=` |
| `plugins` | empty | comma separated plugin names bound to this route |
| `static_root` | empty | serve files from this directory instead of proxying |
| `filters` | built-in chain | override the filter order |

`[route_defaults]` supplies `timeout_ms`, `retries`, `methods` and `auth` for
routes that do not set them.

## `[plugins]` and `[plugin "name"]`

```
[plugins]
load = build/bin/header_plugin.so, build/bin/maintenance_plugin.so

[plugin "header_plugin"]
response_header = X-Powered-By
response_value = mini-api-gateway
```

The section name must equal the `name` field of the plugin descriptor. The file
extension is platform specific: `.so` on Linux/BSD, `.dylib` on macOS, `.dll` on
Windows.

## `[discovery]` / `[etcd]`

`enabled`, `etcd` (comma separated endpoints), `prefix`, `poll_interval_ms`.
Keys under `<prefix>/<upstream>/` map to `<host:port>` values; etcd values may
carry an optional `weight=N` suffix. Additions and removals are applied on the
next poll without a restart.

## `[tracing]`

`enabled`, `file`. Each request appends one JSON line with method, path,
status, duration, request id and trace id.
