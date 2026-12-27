#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
# Compile exactly the vendored HTTP/2 library used by the NRO.
cflags=(-O2 -Ivendor/nghttp2 -Ivendor/nghttp2/include -DHAVE_ARPA_INET_H=1 -DHAVE_NETINET_IN_H=1 -DHAVE_SYS_TIME_H=1 -DHAVE_UNISTD_H=1 -DHAVE_CLOCK_GETTIME=1)
for src in vendor/nghttp2/*.c; do cc "${cflags[@]}" -c "$src" -o "$tmp/$(basename "${src%.c}").o"; done
c++ -std=c++17 -O2 -pthread -Ivendor/nghttp2/include native/server.cpp tests/server_host.cpp "$tmp"/*.o -lcrypto -l:liblz4.so.1 -o "$tmp/server"
c++ -std=c++17 -O2 -pthread -Ivendor/nghttp2/include native/server.cpp tests/octo_index_host.cpp "$tmp"/*.o -lcrypto -l:liblz4.so.1 -o "$tmp/index-test"
"$tmp/index-test" "$tmp"
if [[ "${REIN_SERVER_ONLY:-0}" == 1 ]]; then
    REIN_SERVER_HOST="$tmp/server" python3 tests/test_server.py
    REIN_SERVER_HOST="$tmp/server" python3 tests/test_seed.py
    exit 0
fi
c++ -std=c++17 -O2 -pthread native/vm_abi.cpp native/sparse_vm.cpp native/net_abi.cpp tests/abi_host.cpp -o "$tmp/abi"
"$tmp/abi"
c++ -std=c++17 -O2 native/net_abi.cpp tests/grpc_stream.cpp -o "$tmp/grpc_stream"
"$tmp/grpc_stream"
c++ -std=c++17 -O2 -pthread -Inative native/futex.cpp tests/sem_host.cpp -o "$tmp/sem"
"$tmp/sem"
c++ -std=c++17 -O2 -pthread native/guest_keys.cpp tests/guest_keys_host.cpp -o "$tmp/keys"
"$tmp/keys"
c++ -std=c++17 -O2 -pthread -Itests/diag_host native/gc_threads.cpp native/diagnostics.cpp native/guest_keys.cpp native/sparse_vm.cpp tests/diag_host/test.cpp -o "$tmp/diag"
python3 tests/test_diag.py "$tmp/diag"
if command -v sdl2-config >/dev/null && [[ "$(sdl2-config --cflags)" != *-mtp=soft* ]]; then
    cc -O2 $(sdl2-config --cflags) tests/audio_host.c $(sdl2-config --libs) -lm -o "$tmp/open-sl"
    SDL_AUDIODRIVER=dummy "$tmp/open-sl"
fi
python3 tests/test_tools.py
REIN_SERVER_HOST="$tmp/server" python3 tests/test_server.py
REIN_SERVER_HOST="$tmp/server" python3 tests/test_seed.py
# Optional, needs the same two free ports as the game.
if [[ "${REIN_STRESS:-0}" == 1 ]]; then python3 tests/test_title_repeat.py "$tmp/server"; fi
