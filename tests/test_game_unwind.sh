#!/usr/bin/env bash
set -euo pipefail
lib="$(realpath "$1")"
cd "$(dirname "$0")/.."
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
zig="${ZIG:-zig}"
"$zig" c++ -target aarch64-linux-gnu -fPIC -O1 -fexceptions -c tests/throw_probe.cpp -o "$tmp/probe.o"
"$zig" ld.lld -shared --eh-frame-hdr -z max-page-size=4096 -soname throw_probe.so "$tmp/probe.o" -o "$tmp/throw_probe.so"
"$zig" c++ -target aarch64-linux-musl -static -std=c++17 -O1 native/image.cpp tests/map_linux.cpp tests/il2cpp_unwind.cpp -o "$tmp/test"
"${QEMU_AARCH64:-qemu-aarch64}" "$tmp/test" "$lib" "$tmp/throw_probe.so"
