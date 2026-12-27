#!/bin/sh
# Optional differential check with the user's own, unmodified player on Linux.
set -eu
player=${1:?"supply the path to the Global 3.7.1 libunity.so"}
expected=3bc0bb2434171854839f9e4da00504f4ff413e0237ecea80b8a1cbbf6c8d3c9f
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
cp -- "$player" "$d/player.so"
actual=$(sha256sum < "$d/player.so")
if [ "${actual%% *}" != "$expected" ]; then
    echo "Unexpected Unity build. No player code was run." >&2
    exit 1
fi
cd "$(dirname "$0")/.."
"${ZIG:-zig}" cc -target aarch64-linux-musl -O2 -UNDEBUG -fno-exceptions -fno-rtti \
    -x c++ -std=c++17 -Inative tests/test_material.cpp -o "$d/compare"
"${QEMU_AARCH64:-qemu-aarch64}" "$d/compare"
"${QEMU_AARCH64:-qemu-aarch64}" "$d/compare" "$d/player.so"
