# ADR 0001: zero third-party runtime dependencies

**Status:** accepted

## Context

The project targets Linux, macOS, FreeBSD and Windows and is compiled in CI on
each platform. The original plan listed libevent, Jansson, inih, spdlog and
cmocka. Every one of those adds a package that must exist in the same version on
four operating systems (and inside the FreeBSD VM job), and each one is another
ABI to keep in sync with the plugin boundary.

## Decision

Implement the small pieces in-tree:

| Concern | In-tree implementation |
| --- | --- |
| buffered I/O, string helpers | `src/core/common.c` |
| JSON reading | `src/core/json.c` |
| INI parsing | `src/config/ini.c` |
| SHA-2, HMAC, Base64 | `src/auth/crypto.c` |
| test macros | `tests/gw_test.h` |

Only OpenSSL remains optional, behind `-DMINIGW_WITH_TLS`; it is the one
dependency with no reasonable in-tree substitute, and CI enables it on Linux
only.

## Consequences

- `cmake && cmake --build` works on a bare machine with a compiler and CMake.
- The plugin ABI stays self-contained: no third-party structs cross the boundary.
- We own the parsers, so we own their bugs; `tests/` covers the parsers with
  known-answer vectors (RFC 4231 HMAC, FIPS SHA-2, jwt.io token).
