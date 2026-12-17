#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
c++ -std=c++17 -O2 -Itests/boot_host tests/boot_host/test.cpp -lz -o "$tmp/boot"
(cd "$tmp" && ./boot)
