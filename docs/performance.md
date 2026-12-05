# Performance notes

The gateway is built for a single box in front of a handful of upstreams, not
for hyperscale. The numbers below are the range this design targets on a
4 vCPU cloud runner with loopback upstreams; they are a sanity check, not a
benchmark claim.

| Scenario | Target |
| --- | --- |
| Plain proxying, keep-alive, 4 workers | 20k–40k req/s |
| Proxying with auth + rate limit + breaker | 15k–30k req/s |
| Static file (`sendfile` path) | 40k+ req/s |
| p99 added latency, empty upstream | < 2 ms |

## Measuring

```sh
# start a trivial upstream
python3 -m http.server 9001 &

# start the gateway in front of it
./build/bin/minigw -c conf/gateway.conf &

# 8 connections, 5000 requests each, keep-alive
./build/bin/minigw-bench -c 8 -n 5000 -p 8080 -u /api/
```

`minigw-bench` reports RPS plus p50/p90/p99 latency and exits non-zero if any
request failed, which makes it usable as a smoke test in CI.

## What costs what

- **Header parsing** is zero-copy apart from the header array; `max_header_bytes`
  bounds the work per request.
- **Body handling** buffers up to `max_body_bytes`; streaming is per-request, so a
  slow client only occupies one worker.
- **Upstream pooling** removes the TCP handshake from the hot path. Set
  `pool_size` to roughly `workers × 2` if upstreams support keep-alive.
- **Static files** use `sendfile` on Linux/FreeBSD, `TransmitFile` on Windows and a
  64 KiB copy loop on macOS.
- **Metrics** are per-route counters plus a 11-bucket histogram, updated with a
  single mutex per route; cardinality grows with the number of routes, not with
  traffic.
- **Logging** is buffered per line; `log_level = warn` removes nearly all of it
  from the hot path.

## Tuning checklist

1. `workers` ≈ number of cores, no more than 2× that.
2. Raise `backlog` and `max_connections` together with the file descriptor limit
   (`ulimit -n`).
3. Keep `keepalive_timeout_ms` under the upstream/load-balancer idle timeout.
4. Prefer `weighted_round_robin` unless you need affinity; `consistent_hash`
   costs an extra hash per request.
5. Leave `fault` disabled in production; it injects sleeps.
