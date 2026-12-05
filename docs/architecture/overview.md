# Architecture overview

`mini-api-gateway` is a single-process, multi-threaded HTTP/1.1 reverse proxy
written in portable C11. It ships with zero third-party runtime dependencies:
the platform layer, INI parser, JSON reader, SHA-2/HMAC/Base64 and test macros
are all in-tree, so the same sources build on Linux, macOS, the BSDs and
Windows with nothing but a C compiler and CMake.

## Module map

| Layer | Files | Responsibility |
| --- | --- | --- |
| Platform | `src/network/platform.c` | threads, mutexes, rwlocks, condition variables, monotonic clock, `dlopen`/`LoadLibrary`, filesystem, WSA init |
| Network | `src/network/net.c`, `conn.c` | address parsing, listeners, connect timeouts, CIDR matching, plain/TLS connections, `sendfile`/`TransmitFile` |
| HTTP | `src/http/http.c` | request/response parsing (Content-Length and chunked), serialisation with `writev`, URL coding, hop-by-hop filtering |
| Core | `src/core/*.c` | buffers, JSON, arena, static files, filter chain, worker pool server, admin API, lifecycle |
| Config | `src/config/ini.c`, `config.c` | INI reader and the typed `gw_config` model |
| Traffic | `src/router`, `loadbalance`, `upstream`, `proxy`, `connection_pool`, `ratelimit`, `circuitbreaker` | routing, five balancing strategies, health checks, retries, pooling, limits |
| Security | `src/auth/crypto.c`, `jwt.c`, `acl/acl.c` | SHA-2/HMAC/Base64, HS256/384/512 JWT, IP/CIDR ACL, API keys |
| Extensibility | `src/plugin/plugin.c`, `include/minigw.h` | versioned plugin ABI, `dlopen` loader, per-route plugin chain |
| Ops | `src/metrics`, `tracing`, `healthcheck`, `discovery`, `logging` | Prometheus text format, trace log, probes, etcd v3 sync, structured logging |

## Threading model

```
main thread ── accept loop (non-blocking listener, 5 ms poll) ──┐
                                                               ▼
                                            bounded task queue (max(256, workers*32))
                                                               │
                     ┌───────────────┬───────────────┬─────────┴─────┐
                  worker 0        worker 1        worker 2       worker N
                (one connection at a time, keep-alive requests handled in sequence)
```

- `workers` defaults to 4 and is capped at 256.
- The accept loop polls with a 5 ms timeout so `SIGTERM`/`Ctrl-C` stops the
  process promptly on every platform.
- Each worker owns its connection until the client closes it, the keep-alive
  budget (`max_keepalive_requests`) is exhausted, or the idle timeout fires.
- Upstream connections are pooled per server (`pool_size`, `idle_timeout_ms`),
  so a keep-alive client reuses upstream sockets too.

## Request lifecycle

1. Accept, set read/write timeouts, load client certificate if TLS is compiled in.
2. `gw_http_read_request` parses the request line and headers into `gw_request`
   (bounded by `max_header_bytes` / `max_headers`), then reads the body
   (Content-Length or chunked, bounded by `max_body_bytes`).
3. `gw_router_match` finds the route: exact match first, then longest prefix.
4. `gw_filters_run_request` walks `route->filters` in order:
   `request_id → tracing → ip_acl → auth → rate_limit → breaker → fault →
   plugin → static → proxy`.
5. `gw_proxy_forward` picks a healthy server via the balancing strategy, takes a
   pooled connection, rewrites the target (with `strip_prefix`/`rewrite`), adds
   forwarding headers, and streams the response back.
6. `gw_filters_run_response` adds `X-Request-Id`/`X-Trace-Id` and runs plugin
   response hooks in reverse order.
7. Metrics and the access log are updated; the connection either loops for the
   next keep-alive request or closes.

## Failure handling

- Upstream connect/read failures are retried on idempotent methods up to
  `route->retries`; each failed server gets a strike, and three consecutive
  strikes mark it unhealthy until a health check succeeds.
- The circuit breaker is per route and uses a rolling time window; after
  `failures` errors inside `window_ms` it opens for `cooldown_ms`, then admits
  `half_open` probes.
- `reload` builds a new config, swaps the router table atomically and keeps up
  to four previous configs alive so in-flight requests never see freed memory.
  Metrics arrays are not rebuilt, so after a reload with a different route count
  the `route` label index may point at a different name; restart to reset.

## Portability matrix

| Feature | Linux | macOS | FreeBSD | Windows |
| --- | --- | --- | --- | --- |
| Threads | pthreads | pthreads | pthreads | Win32 threads |
| Sockets | BSD | BSD | BSD | Winsock2 |
| Scatter/gather write | `writev` | `writev` | `writev` | `WSASend` |
| Zero-copy file | `sendfile` | fallback copy | `sendfile` | `TransmitFile` |
| Plugin loading | `dlopen` | `dlopen` | `dlopen` | `LoadLibrary` |
| TLS | OpenSSL | OpenSSL | OpenSSL | OpenSSL |
| Monotonic clock | `clock_gettime` | `clock_gettime` | `clock_gettime` | `QueryPerformanceCounter` |

CI builds and tests all four families (see `.github/workflows/ci.yml`).
