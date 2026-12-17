#!/usr/bin/env bash
# Test the shipped NRO's zlib import from an external ARM64 ELF.
set -euo pipefail
cd "$(dirname "$0")/.."
build="${1:-build}"
elf="$build/rein-nx.elf"
nro="$build/rein-nx.nro"
sdk="${DEVKITPRO:-/opt/devkitpro}"
tools="${DEVKITA64:-$sdk/devkitA64}/bin/aarch64-none-elf"
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT

# Give the Linux test loader the NRO payload with its matching ELF program
# headers. elf2nro places the NRO header in the first 128 bytes of .text.
python3 tests/nro_payload.py "$elf" "$nro" "$tmp/payload.elf"

# The target archive supplies the import library at link time. At runtime
# the fixture resolves through the symbol table inside the NRO.
cc="${tools}-gcc"
ldflags=(-nostdlib -shared -fPIC -Wl,-z,max-page-size=4096)
"$cc" "${ldflags[@]}" -Wl,-Bsymbolic,--gc-sections,-u,zlibVersion,-soname,libz.so \
    "$sdk/portlibs/switch/lib/libz.a" -o "$tmp/libz.so"
cat > "$tmp/guest.c" <<'C'
extern const char* zlibVersion(void);
const char* guest_version(void) { return zlibVersion(); }
C
zig="${ZIG:-zig}"
"$zig" cc -target aarch64-linux-gnu -O2 -fPIC -c "$tmp/guest.c" -o "$tmp/guest.o"
"$zig" ld.lld -m aarch64elf -shared -z max-page-size=4096 --hash-style=gnu \
    "$tmp/guest.o" -L"$tmp" -lz -o "$tmp/libguest.so"
resolve="$("${tools}-nm" "$elf" | awk '$2 == "T" && $3 == "_Z11shimResolvePKc" {print $1}')"
expected="$(awk '/^#define ZLIB_VERSION "/ {gsub(/"/,"",$3);print $3}' "$sdk/portlibs/switch/include/zlib.h")"
test -n "$resolve" && test -n "$expected"
"$zig" c++ -target aarch64-linux-musl -static -std=c++17 -O1 -g \
    native/image.cpp tests/map_linux.cpp tests/nro_zlib.cpp -o "$tmp/check"
"${QEMU_AARCH64:-qemu-aarch64}" "$tmp/check" "$tmp/payload.elf" "$resolve" "$tmp/libguest.so" "$expected"
