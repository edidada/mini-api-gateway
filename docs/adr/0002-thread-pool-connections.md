# ADR 0002: worker pool with one connection per worker

**Status:** accepted

## Context

Two straightforward models were considered:

1. thread-per-connection, blocking reads;
2. a fixed worker pool fed by a bounded queue of accepted sockets.

The gateway must handle keep-alive clients (many requests per connection), must
be stoppable within a few hundred milliseconds on every platform, and must not
spawn unbounded threads under load.

## Decision

Use an accept thread plus `workers` worker threads (default 4, max 256) and a
bounded queue sized `max(256, workers * 32)`. The listener is non-blocking and
polled every 5 ms so shutdown and reload never depend on a blocking `accept`.
Each worker serves one connection at a time and loops over its keep-alive
requests in order.

## Consequences

- Connection count is bounded by `max_connections`; excess clients get a 503
  from the accept path instead of exhausting memory.
- A slow client ties up one worker for at most `read_timeout_ms`, which is why
  the timeout is per socket and defaults to 30 s.
- Request pipelining on a single connection is serialised, matching HTTP/1.1
  ordering semantics without extra bookkeeping.
- Thread-per-connection was rejected because a thousand idle keep-alive clients
  would mean a thousand OS threads.
