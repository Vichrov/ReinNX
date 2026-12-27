# Embedded Bunker server

The 0.6.4-rc2 server merges Bunker 2.13.0 (8bc81415e47fbb34c0e51c0426d3068046604dfe) over the existing offline port. Lunar Tear is pinned at 9e88aebf39a9c0969582cc24043d7c0d004905a0. Keep the original profile, network bootstrap, bot ladder and Horizon runtime.

Run `python3 bunker/audit_current.py` to regenerate the current matrix. To refresh the references, append `--refresh path/to/rc1/bunker path/to/prepared-bunker/server path/to/lunar/server path/to/global-metadata.dat` with the rc1 commit in test/server-baseline.json and the Global 3.7.1 client. The prepared server is Lunar Tear plus Bunker overlays and patches. The cached reference contains hashes, interfaces and counts only. The older matrix is a historical comparison. Review scope labels by hand whenever semantics change. Body comparisons exclude helper functions.

ReinNX originally adapted [Bunker 2.0.1](https://github.com/veritr1x/bunker/tree/609215d41487af6095dab7cfb9e8509b25b0f371) by veritr1x and its pinned [Lunar Tear revision](https://github.com/Walter-Sparrow/lunar-tear/tree/63df7d70556a7180f04312abbafc56494cf70545) by Walter-Sparrow. Both are MIT licensed. The tree includes the patched service sources, schemas, selected mobile packages, server rules, English Bunker strings and generated protobuf bindings. The original bindings used protoc 31.1, protoc-gen-go 1.36.11 and protoc-gen-go-grpc 1.5.1. You do not need protoc for a regular build.

## Trace a request

1. [server.cpp](../native/server.cpp) handles loopback HTTP on port 8080 and gRPC over HTTP/2 on port 8003. [local_player.inc](../native/local_player.inc) owns bootstrap and local identity.
2. [apb_worker.inc](../native/apb_worker.inc) maps the bundled `romfs:/rnx.apb`. [apb_switch.S](../native/apb_switch.S) switches stacks. [apb_abi.h](../native/apb_abi.h) provides the required system operations for the ARM64 server inside the NRO.
3. [engine.go](cmd/nx/engine.go) dispatches through the generated protobuf descriptors and Bunker handlers in [internal/service](internal/service). Interceptors collect table diffs and response metadata. Check response trailers as well as payloads.
4. [store.go](cmd/nx/store.go) adapts storage to one local profile. The server reads catalogues from the user's `master.bin.e`. It uses the inventory limit for the original Global client.

The Go runtime overlay in [build.py](build.py) targets Go 1.25.8, a 40-bit address space, 4 MiB arenas and serialized execution. It does not modify the installed Go sources. [pack.py](pack.py) converts the resulting static PIE to the APB image. Dynamic server allocations have a 240 MiB limit. Image memory, guest libraries, graphics and general NRO allocations are separate.

## Save compatibility

The first boot reads `player.seed` and supported legacy changes from 0.4.18, including name, scene, deck, starter equipment and object sequences. Further changes use alternating `apb-player-*.bin` snapshots under `/rein-nx/save/`. The [writer](../native/apb_save.hpp) checks the owner, generation, length and checksum. It can recover the preceding generation if a write was interrupted. If no valid generation remains, writes are blocked. A failed write rolls back the in-memory operation.

Keep the seed, the entire save folder and the original installation together. Back up the folder before trying a new server build. Arbitrary desktop Bunker saves cannot be imported. Before the first snapshot exists, a server boot failure can select the earlier limited C++ backend. Check for `APB boot rc=0` in the log before interpreting gameplay results.

## Audit

Run `python3 bunker/audit.py` at the repository root. The [RPC matrix](../docs/ReinNX-0.5.0-API.csv) retains the version of the last server change. It compares 174 methods in 40 services against client names, protobuf declarations, registrations, Go handlers and C++ routes. The offline implementation routes 159 methods to Go and seven to C++. Eight external-account or incoming friend-request methods are intentionally rejected. The static classification includes 154 implemented and 12 partial methods. See each row for its evidence.

An empty request can exercise rejection paths. A matching method body does not establish that its dependencies behave identically. The current matrix is a guide to testing, not a measure of campaign completion. HTTP endpoints for Octo, assets, master data, notices, rates and panels fall outside these counts. WebView display, multiplayer, live accounts, payments, desktop administration and the full Archive are outside the verified feature set.

`test/sources.json` stores the pinned inventory, including a [second Lunar Tear revision](https://github.com/Walter-Sparrow/lunar-tear/tree/b611783709b05cbe1d2a5532015353010c807036). Use `--refresh` only to re-baseline. It takes the original Lunar Tear server folder, a 0.4.18 source ZIP, a client method list ending in `ServiceClient.MethodAsync`, the second Lunar Tear server tree and the Bunker-patched tree before the Horizon adaptation, in that order.

## Reference replay

Build the NRO with `make apb` first. Run from the repository root on Linux with Go 1.25.8, OpenSSL, Python with msgpack and h2, Zig 0.13.0, devkitPro and qemu-aarch64. Supply [Bunker Server 2.0.1 for Linux x86_64](https://github.com/veritr1x/bunker/releases/tag/v2.0.1). The test uses temporary profiles and loopback ports 39003, 42803 and 42880. QEMU is used only for the PC comparison.

```bash
set -e
R="$(mktemp -d)"
BUNKER=/absolute/path/to/bunker-server-2.0.1-linux-x86_64
(cd bunker && python3 test/fixture.py "$R/master" && REIN_TEST_MASTER="$R/master" go test -count=1 -tags=rein_horizon ./cmd/nx && go test -count=1 ./internal/...)
c++ -std=c++17 -O2 tests/test_apb_save.cpp -o "$R/slots-test"
"$R/slots-test" "$R"
bash tests/build_apb_host.sh "$R"
python3 bunker/test/reference.py "$(command -v qemu-aarch64)" "$R/apbserver" "$R/master" "$BUNKER" "$R/matrix.json"
```

Pass `--dense` after the fixture path to generate the larger synthetic catalogue. The reference scenario depends on its specific IDs and rewards. The four fields per method in `test/*matrix.json` record acceptance by Bunker, acceptance on ARM64, byte equality of the two successful responses and inclusion in the scripted replay. See the [baseline](../docs/tests/0.5.0-replay.txt) and [dense replay](../docs/tests/0.5.0-dense.txt).
