# ADR 0003: core as a shared library, plugins as modules

**Status:** accepted

## Context

On Linux a plugin can be a shared object with unresolved symbols resolved
against the host executable at load time (`-rdynamic` / `RTLD_GLOBAL`). Windows
has no equivalent: a DLL must link against an import library at build time, and
macOS requires explicit `-undefined dynamic_lookup` tricks. All three approaches
differ and each one breaks in CI on a different platform.

## Decision

Build the gateway core as a shared library `minigw_core` (output name `minigw`)
and link:

- the executable `minigw`,
- every plugin (`MODULE` library, no `lib` prefix),
- the unit tests and the benchmark

against it. All artefacts land in `build/bin`, so `dlopen`/`LoadLibrary` finds
plugin dependencies through the ordinary loader search path next to the binary.

`GW_EXPORT` expands to `__declspec(dllexport)` on Windows and to default
visibility elsewhere, and the plugin entry point is the only symbol the loader
looks up.

## Consequences

- One build recipe works on all four platforms; no `-rdynamic`, no
  `WINDOWS_EXPORT_ALL_SYMBOLS` guesswork, no macOS linker flags.
- The core must be installed alongside the binary (or kept in the same
  directory), which the Docker image and install rules already do.
- The public ABI is what `include/minigw.h` declares; internal headers are not
  installed.
