#!/usr/bin/env bash
# Host-only ARM64 lab. Linux/QEMU and Zig are not part of the Switch binary.
set -euo pipefail
cd "$(dirname "$0")/.."
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
zig="${ZIG:-zig}"
qemu="${QEMU_AARCH64:-qemu-aarch64}"
"$zig" c++ -target aarch64-linux-musl -static -std=c++17 -O1 -g native/image.cpp tests/link_probe.cpp tests/map_linux.cpp -o "$tmp/probe"
guest=("$zig" ld.lld -m aarch64elf -shared -z max-page-size=4096 --hash-style=gnu)
for name in base plugin thread_local; do "$zig" cc -target aarch64-linux-gnu -fPIC -O2 -fno-stack-protector -c "tests/arm64/$name.c" -o "$tmp/$name.o"; done
"$qemu" "$tmp/probe" run romfs/probe/libprobe_plugin.so romfs/probe/libprobe_base.so
"$qemu" "$tmp/probe" tls romfs/probe/libprobe_tls.so
for pair in "deferred:deferred" "provider:provider" "guestmath:guest_math"; do
    lib="${pair%:*}"; src="${pair#*:}"
    "$zig" cc -target aarch64-linux-gnu -fPIC -O2 -fno-stack-protector -fno-builtin -c "tests/arm64/$src.c" -o "$tmp/$lib.o"
    "${guest[@]}" -soname "lib$lib.so" "$tmp/$lib.o" -o "$tmp/lib$lib.so"
done
"$qemu" "$tmp/probe" scoped romfs/probe/libprobe_plugin.so romfs/probe/libprobe_base.so romfs/probe/libprobe_tls.so "$tmp/libdeferred.so" "$tmp/libprovider.so" "$tmp/libguestmath.so"
for pack in android relr; do
    mkdir "$tmp/$pack"
    "${guest[@]}" --pack-dyn-relocs="$pack" -soname libprobe_base.so "$tmp/base.o" -o "$tmp/$pack/libprobe_base.so"
    "${guest[@]}" --pack-dyn-relocs="$pack" -soname libprobe_plugin.so "$tmp/plugin.o" -L"$tmp/$pack" -lprobe_base -o "$tmp/$pack/libprobe_plugin.so"
    PK="$pack" ELFFILE="$tmp/$pack/libprobe_plugin.so" python3 -c 'import os,struct; b=open(os.environ["ELFFILE"],"rb").read(); ph=[x for x in struct.iter_unpack("<IIQQQQQQ",b[64:64+56*int.from_bytes(b[56:58],"little")]) if x[0]==2][0]; tags=dict(struct.iter_unpack("<QQ",b[ph[2]:ph[2]+ph[5]])); assert (0x60000011 if os.environ["PK"]=="android" else 36) in tags,tags'
    python3 -c 'import sys; p=sys.argv[1]; b=bytearray(open(p,"rb").read()); b[40:48]=bytes(8); b[58:64]=bytes(6); open(p,"wb").write(b)' "$tmp/$pack/libprobe_plugin.so"
    "$qemu" "$tmp/probe" run "$tmp/$pack/libprobe_plugin.so" "$tmp/$pack/libprobe_base.so"
done
"${guest[@]}" "$tmp/thread_local.o" -o "$tmp/tls.so"
"$qemu" "$tmp/probe" tls "$tmp/tls.so"
if "$qemu" "$tmp/probe" link romfs/probe/libprobe_plugin.so >"$tmp/missing"; then exit 1; fi
cat "$tmp/missing"
grep -q 'UNRESOLVED probe_multiply' "$tmp/missing"
if "$qemu" "$tmp/probe" link tests/arm64/base.c; then exit 1; fi
