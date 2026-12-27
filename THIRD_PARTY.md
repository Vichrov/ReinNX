# Third-party code and credits

**Aaronateataco is the original author of Android Horizon NX (Viridite).**
ReinNX is a free, source-available derivative. Keep the complete [Android Horizon NX Free & Source-Available License v1.0](LICENSE), prominent attribution and a public link to the full corresponding source with redistributed builds. The project is distributed free of charge. See the license for the precise terms. Third-party components retain their own notices and terms.

ReinNX source and build scripts: https://github.com/Vichrov/ReinNX

## Runtime

| Origin | Use in ReinNX | Notices |
| --- | --- | --- |
| [VNX Translation Core](https://github.com/Viridite/VNX-Translation-Core/tree/bcc2aa821696c1c9cdf795f6465a320fa7652cf3) and [VNX Unity Runtime](https://github.com/Viridite/VNX-Unity-Runtime/tree/60ef615c637775d551673bdd16e90d8887b6afe3) | Android ABI, JNI, Bionic, EGL, Unity integration, APK cache and audio | [Android Horizon NX license](LICENSE) |
| [vln_nx](https://github.com/NaGaa95/vln_nx/tree/e364f52d019432eacb528600437ad8469b1870f8) by NaGaa95 | Executable ELF mapping and OpenSL ES | MIT, [loader](native/LICENSE-vln.txt) and [audio](vendor/vln-audio/LICENSE) |
| [reincomp](https://github.com/veritr1x/reincomp/blob/4c60d106444275c9e6ecc7288e04b012bbdda593/build/linux_player/native_gc.cpp) | Global 3.7.1 garbage collector thread table | [MIT](notices/reincomp.txt) |
| [re[in]comp Switch material lookup](https://github.com/veritr1x/reincomp/commit/49448d2dd843963c9323c5e5df4459da175b4424) | Adapted the AArch64 vector search in `native/nx_material.hpp` to the ReinNX ELF loader | [MIT](notices/reincomp.txt) |
| [nghttp2 1.65.0](https://github.com/nghttp2/nghttp2/tree/v1.65.0) | Local HTTP/2 transport | [MIT](vendor/nghttp2/COPYING) |
| [Mbed TLS](https://github.com/Mbed-TLS/mbedtls) by the Mbed TLS Contributors | libmbedcrypto for Octo MD5 checks | [Apache 2.0](vendor/mbedcrypto-Apache-2.0.txt) |
| [LZ4](https://github.com/lz4/lz4) | Switch block compression | [BSD](vendor/lz4/COPYRIGHT) |

The NRO is built with [devkitPro](https://github.com/devkitPro), [libnx](https://github.com/switchbrew/libnx), the GCC runtime, newlib and Switch portlibs. See [notices](notices) for the included license texts for SDL2, Mesa, Nouveau/libdrm, MiniZip, zlib, FreeType, HarfBuzz and other dependencies. See the [package recipes](https://github.com/devkitPro/pacman-packages) for sources. The build scripts and Makefile allow rebuilding and relinking the runtime with replacement libraries.

### Controller adaptations

The rc3 controller includes adaptations from Bunker 2.14.0 for [short-lived observation caches](https://github.com/veritr1x/bunker/commit/470b5b252b554c0e048b7395220e4c9dbcf1fe97) and [field auto-run](https://github.com/veritr1x/bunker/commit/12a6b81d9d3d839d2234d0e9f096b24da8a4e9d2). See the [Bunker license](bunker/LICENSE.bunker).

The files under `native/pad/` derive from the following MIT-licensed sources by veritr1x (2026).

- [re[in]comp native player](https://github.com/veritr1x/reincomp/tree/233bc80b19cda0fc2738e746af64f644f368d84a/build/native_player) provided the routing, movement and focus headers. The [license](notices/reincomp.txt) applies. Switch uses managed object searches, keeps scan roots through GC, and cancels held gestures on interruptions.
- [Bunker controller](https://github.com/veritr1x/bunker/tree/8bc81415e47fbb34c0e51c0426d3068046604dfe/android/app/src/main/cpp) provided controller_actions and controller_rules. The [license](bunker/LICENSE.bunker) applies. ReinNX polls the live EventSystem without installing the Android hook, modifying startup or adding the real-time battle mod.

## Offline server and tools

- The 0.6.4-rc2 update incorporates services, data readers and rules from [Bunker 2.13.0](https://github.com/veritr1x/bunker/tree/8bc81415e47fbb34c0e51c0426d3068046604dfe) and [Lunar Tear](https://github.com/Walter-Sparrow/lunar-tear/tree/9e88aebf39a9c0969582cc24043d7c0d004905a0). The same MIT notices apply.

- [Bunker 2.0.1](https://github.com/veritr1x/bunker/tree/609215d41487af6095dab7cfb9e8509b25b0f371) by veritr1x and [Lunar Tear](https://github.com/Walter-Sparrow/lunar-tear/tree/63df7d70556a7180f04312abbafc56494cf70545) by Walter-Sparrow provide the Go services, registrations, schemas, rule tables and server UI strings. See [Bunker MIT](bunker/LICENSE.bunker), [Lunar Tear MIT](bunker/LICENSE.lunar), [server changes](bunker/README.md), [Go 1.25.8 and module notices](bunker/notices) and [UnityAsset notices](bunker/mobile/unityasset/THIRD-PARTY-NOTICES.md).
- C++ adaptations include one-player registration, local Lilium failure notifications, MemoryDB updates, quest progression, Android arguments and the local HTTP endpoints. Sources include [Bunker OnePlayer](https://github.com/veritr1x/bunker/blob/609215d41487af6095dab7cfb9e8509b25b0f371/overlays/server/internal/interceptor/bunker_one_player.go), [Bunker Android](https://github.com/veritr1x/bunker/tree/609215d41487af6095dab7cfb9e8509b25b0f371/android/no-play-services), [Lunar Tear services](https://github.com/Walter-Sparrow/lunar-tear/tree/b611783709b05cbe1d2a5532015353010c807036/server/internal/service) and [SQL, Octo and gRPC definitions](https://github.com/Walter-Sparrow/lunar-tear/tree/10bc08b4fdc899e2195be385fb859d59b843ee7b). See [Bunker MIT](vendor/bunker/LICENSE) and [Lunar Tear MIT](vendor/lunar-tear/LICENSE).
- The Windows platform probe uses Bunker's bundleplatform code and [pierrec/lz4 v4.1.26](https://github.com/pierrec/lz4/tree/v4.1.26), [BSD](tools/bundles/vendor/github.com/pierrec/lz4/v4/LICENSE). The APK profile uses [Bunker Android tools](https://github.com/veritr1x/bunker/tree/v1.14.1/android/tools), MIT.
- The separate developer tools for inspecting text and fonts use [Bunker](https://github.com/veritr1x/bunker/tree/9790202f42d3f7abbc84087256c250741a12d18f) ([MIT](tools/bundles/LICENSE-Bunker.txt)) and [lunar-base](https://github.com/NMeliksah/lunar-base/tree/b39154099b8f09f5926239e5838abc37260b9b9b) ([MIT](vendor/lunar-base/LICENSE)). Noto subsets are covered by the [SIL Open Font License](vendor/bunker/fonts/noto/OFL.txt) with [source information](vendor/bunker/fonts/noto/sources.json). Setup now ships Bunker bundle, text and font tools, the Noto subsets, Bunker server labels and [fontTools](https://github.com/fonttools/fonttools) 4.58.0. Its master helper reuses Bunker and Lunar Tear memorydb, msgpack, tagparser and LZ4. Their notices are included in Setup. No game text is shipped.

## ReinNX Setup

Setup includes the Windows x64 CPython 3.11.9 embedded distribution, h2, hpack and hyperframe. See [source URLs and SHA-256 digests](setup/deps.json). The **Licenses** button opens the component notices, including Python, OpenSSL and Go. Setup downloads [Bunker Server 2.0.1](https://github.com/veritr1x/bunker/releases/tag/v2.0.1) and, for 7z archives, [7zr](https://www.7-zip.org/download.html) separately. See the [7-Zip terms](https://www.7-zip.org/license.txt). The expected hashes are in setup/engine.py.

NieR Re[in]carnation and its associated assets belong to their respective rights holders. This independent project is unaffiliated with Square Enix, Applibot, Nintendo and Unity. Supply game files separately from your own copy.
