#!/usr/bin/env bash
set -eu
cd "$(dirname "$0")/.."
mkdir -p romfs/probe
cc="${DEVKITA64:?}/bin/aarch64-none-elf-gcc"
common=(-fPIC -nostdlib -shared -Wl,-z,max-page-size=4096 -Wl,--hash-style=both -Wl,--version-script=tests/arm64/exports.map -O2)
"$cc" "${common[@]}" -Wl,-soname,libprobe_base.so tests/arm64/base.c -o romfs/probe/libprobe_base.so
"$cc" "${common[@]}" -Wl,-soname,libprobe_plugin.so tests/arm64/plugin.c -Lromfs/probe -lprobe_base -o romfs/probe/libprobe_plugin.so

"$cc" "${common[@]}" -Wl,-soname,libprobe_tls.so tests/arm64/thread_local.c -o romfs/probe/libprobe_tls.so
