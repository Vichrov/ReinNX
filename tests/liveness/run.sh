#!/usr/bin/env bash
# Optional host regression using a locally provided Global 3.7.1 libil2cpp.so.
# Requires devkitA64, Python unicorn and pyelftools. No game files are stored.
set -euo pipefail
(( $# > 0 )) || { echo "usage: bash tests/liveness/run.sh /path/to/libil2cpp.so [...]" >&2; exit 2; }
tests=$(cd "$(dirname "$0")" && pwd)
inputs=()
for lib in "$@"; do inputs+=("$(realpath "$lib")"); done
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cd "$tmp"
aarch64-none-elf-g++ -O2 -I"$tests/../../native" -std=c++17 -fno-exceptions -fno-rtti -fno-builtin -mno-outline-atomics -nostdlib -Wl,-Ttext=0x20000000,-e,apply "$tests/fixture.cpp" -o test.elf
python3 "$tests/run.py" "${inputs[@]}"
