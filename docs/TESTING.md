# What has been tested

## Hardware baseline

The maintainer tested earlier builds on a Switch Lite with Horizon OS 22.1.0. Touch movement worked in the first playable 3D area. On the recorded 0.5.0 run, local Bunker started, all 17 logged RPCs returned status 0 and six save generations were written. After scene progress was recorded, the client attempted to create an Android AVPro player. Frames continued while the screen stayed black.

That trace points to video initialization as a likely blocker. The trace did not record the outer video-open result. Hardware validation of the failed-open fallback and the transition to The Cage is still needed. The 0.5.2 build has not yet been verified on a physical Switch.

## 0.5.2 checks on the development host

| Check | Result | Boundary |
| --- | --- | --- |
| NRO | devkitA64 build passed. NRO segments, ASET, NACP and all four RomFS files matched the inputs. | The embedded server image was reused from 0.5.1. Its Go implementation was unchanged. |
| Direct boot | The host test compiled the production entry point with modeled system APIs. It covered APK-only boot, local startup, LAN override, recovery of the previous valid settings slot, and errors before guest execution. | No controller input is required to start. Hardware session creation still needs a device. |
| ARM64 lab | 43 PASS markers including 417 Unity constructors, nine IL2CPP constructors, JNI registration, AVPro failure, retry and player isolation, touch events, keyboard input and EGL adaptation. | Used the pinned Global libraries and matching Bunker profile. The nativeRender test stopped at the real thread creation boundary. This test does not present a frame. |
| Setup | Verified x64 GUI PE and 106 payload entries. Ran the extracted worker with an original Global APK and a Unicode path, then repeated the import. The output verifier checked 4,145 files. | The host ran Python, not the Windows window or a full 7z data set. |
| Asset pipeline | A synthetic ZIP, two Octo objects, an original APK, a synthetic starter profile and the C++ Bunker cache verifier passed. Verified unchanged base APK, patched IL2CPP and metadata digests. | A real full-size resource dump was not used. |
| Compatibility | Reused an older stock Setup manifest, rejected in-place replacement of a customized build, kept the test save, and verified profile-only updates. | Keep an independent backup before hardware tests. |
| Server | Host transport, save corruption and recovery, legacy migration and a replay against Bunker Server 2.0.1 passed their assertions. | Synthetic master data, local sockets and a Linux adapter for the ARM64 server. |

The server replay compared **140 request pairs across 67 methods**. In this run 44 responses were byte-identical and 136 matched after normalization. Four quest completions permit variable material rewards. The replay checks allowed rewards and game state separately. The empty-request comparison agreed on acceptance or rejection for 153 of 159 methods. Six differences remain. No test establishes full campaign or battle parity.

## Reproduce

See the [build and test commands](BUILD.md) and [Bunker comparison](../bunker/README.md). With an existing private lab directory containing the matching Bunker-patched libraries and resource APK, run the following in a devkitPro shell with Unicorn and pyelftools installed.

```bash
python3 tests/test_unity_ctors.py --unity "$LIBS/libunity.so" \
  --libraries "$LIBS" --apk "$CACHE/base.apk" --bunker --player-init --surface-probe
```

Keep the original user files and the generated lab files outside source control. The historical server comparison data in this directory belongs to the 0.5.0 server baseline. It is included to make the static audit repeatable.
