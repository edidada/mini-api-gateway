#!/usr/bin/env python3
"""Build the Zig gateway and its example plugin.

`zig build` has to link its own build runner against the host libSystem. On
hosts whose macOS SDK is newer than the one shipped with the Zig release
(for example the macOS 26 runners in CI) that link fails with a pile of
undefined libc symbols, so the CI drives the compiler directly and pins a
macOS deployment target that Zig can resolve with its bundled libSystem.
"""

import os
import platform
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ZIG_DIR = os.path.join(ROOT, "zig")
OUT_DIR = os.path.join(ZIG_DIR, "zig-out", "bin")

NT = os.name == "nt"
DARWIN = sys.platform == "darwin"

EXE_NAME = "minigw" + (".exe" if NT else "")
LIB_NAME = "header_plugin" + (".dll" if NT else ".dylib" if DARWIN else ".so")

TARGET = []
if DARWIN:
    arch = "aarch64" if platform.machine() in ("arm64", "aarch64") else "x86_64"
    TARGET = ["-target", arch + "-macos.14.0"]


def run(args):
    print("+ " + " ".join(args), flush=True)
    subprocess.run(args, cwd=ZIG_DIR, check=True)


def main():
    os.makedirs(OUT_DIR, exist_ok=True)
    run(
        ["zig", "build-exe", "src/main.zig", "-O", "ReleaseSafe", "-lc",
         "--name", "minigw", "-femit-bin=" + os.path.join(OUT_DIR, EXE_NAME)]
        + TARGET
    )
    run(
        ["zig", "build-lib", "plugins/header_plugin.zig", "-dynamic",
         "-O", "ReleaseSafe", "-lc", "--name", "header_plugin",
         "-femit-bin=" + os.path.join(OUT_DIR, LIB_NAME)]
        + TARGET
    )
    print("built: " + ", ".join(sorted(os.listdir(OUT_DIR))), flush=True)


if __name__ == "__main__":
    main()
