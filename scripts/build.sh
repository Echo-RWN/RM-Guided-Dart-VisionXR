#!/usr/bin/env bash
set -euo pipefail

VISIONXR_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
TOOLCHAIN_USR="${VISIONXR_TOOLCHAIN_ROOT:-/home/echo-rwn/toolchains/riscv64-linux-gnu-gcc-15/usr}"

if [ ! -x "$TOOLCHAIN_USR/bin/riscv64-linux-gnu-g++-15" ]; then
  echo "[VisionXR] RISC-V GCC 15 not found at $TOOLCHAIN_USR" >&2
  exit 1
fi

export PATH="$TOOLCHAIN_USR/bin:$PATH"
export LD_LIBRARY_PATH="$TOOLCHAIN_USR/lib/x86_64-linux-gnu:${LD_LIBRARY_PATH:-}"

cmake --preset release -S "$VISIONXR_ROOT"
cmake --build "$VISIONXR_ROOT/build/release"

file "$VISIONXR_ROOT/build/release/vision_xr_app"
