#!/usr/bin/env bash
# Optional preflight, with the original Global 3.7.1 library supplied by the user.
set -euo pipefail
lib="$(realpath "${1:?supply your Global 3.7.1 ARM64 libil2cpp.so}")"
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
cd "$(dirname "$0")/.."
"${ZIG:-zig}" c++ -target aarch64-linux-musl -D__SWITCH__ -DRNX_COMBINED_UI \
  -std=c++17 -O2 -UNDEBUG -fno-exceptions -fno-rtti \
  tests/test_ui_sites.cpp native/title_trace.cpp -o "$tmp/ui"
"${QEMU_AARCH64:-qemu-aarch64}" "$tmp/ui" "$lib"
