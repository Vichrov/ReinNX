#!/usr/bin/env bash
set -eu
cd "$(dirname "$0")/.."
R="${1:?pass output directory}"
mkdir -p "$R/lx"
z="${ZIG:-zig}"
P=$DEVKITPRO/portlibs/switch
flags=(-target aarch64-linux-musl -O1 -Ivendor/nghttp2 -Ivendor/nghttp2/include -DHAVE_ARPA_INET_H=1 -DHAVE_NETINET_IN_H=1 -DHAVE_SYS_TIME_H=1 -DHAVE_UNISTD_H=1 -DHAVE_CLOCK_GETTIME=1)
for f in vendor/nghttp2/*.c; do "$z" cc "${flags[@]}" -c "$f" -o "$R/lx/$(basename "$f").o"; done
"$z" c++ "${flags[@]}" -std=c++17 -DREIN_APB_LINUX -isystem "$P/include" -static native/server.cpp tests/server_host.cpp tests/apb_linux.cpp native/apb_switch.S "$R"/lx/*.o "$P"/lib/libmbedcrypto.a "$P"/lib/liblz4.a -o "$R/apbserver"
