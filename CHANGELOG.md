# ReinNX development builds

## 0.6.4-rc7 — Movement restart and frame diagnostics

- Reuse the ordered MonoBehaviour query on full controller observations after idle and on screen changes. Keep phased checks, typed fallback and control mode. Exercise movement restarts in the host test.
- Record HITCH7 for successful presentation intervals of at least 100 ms. Match seq and zero-based slot to FT5. Compile and link timings cover calls on the presenting thread only. No extra GPU synchronization.
- Keep the rc6 PlayerPrefs fix and existing save formats. Switch performance validation is pending.

## 0.6.4-rc6 — Unity PlayerPrefs startup fix

- Implement the one-string android.net.Uri.encode and Uri.decode calls used by this Unity build. Preserve distinct preference names and string values, with Android UTF-8 percent escaping, literal plus signs, nulls and JNI modified UTF-8.
- Route static JNI V, A and variadic calls through the checked class and signature. Include counters without logging preference names or values.
- Test the empty-name collision from rc4/rc5, independent settings, a restart with old data, and the actual SharedPreferences bridge. A choice lost to a previous collision may need to be entered once. Keep both existing preference slots and all player data.
- Retain the rc5 performance modes, graphics, server and localization. No Setup change. Physical Switch testing is pending.

## 0.6.4-rc5 — Performance comparison build

- Extend the ordered per-poll MonoBehaviour projection to navigation. Cache subclass matches per distinct type with a bounded fallback, avoid duplicate scans when leaving UI and measure actual searches and raycasts.
- Route uncontended libnx recursive locks directly through the recursive try primitive. Keep watchdog registration for blocking waits. Reduce the sampling frequency of heap walks, group journal flushes and accumulate draw counters locally on presenting threads.
- Run Octo copy and digest work on a bounded worker after synchronous lookup and open. Keep the existing poll path on queue saturation or worker startup failure. Reserve the final rename against cancellation and discard partial output on errors. Reuse an existing loose asset stat and avoid APK catalog locks on Octo cache misses.
- Retain displaced method metadata in a second per-thread lookup table. Reuse classification on timed hot calls while still reporting failures and slow calls. MAIN5 includes player-thread intercepted allocation requests, frees and managed invocation counts.
- Record lossless EGL intervals in FT5 blocks. COST5 describes the slowest player iteration in each block. Optional rein-nx/gpu-time.flag requests nonblocking timestamp samples every 30 swaps on supported GLES drivers. These cover elapsed time from the first intercepted draw to presentation submission, including idle time.
- For a paired measurement create an empty rein-nx/rc4-perf.flag before startup. Remove it for the optimized runs. This selects the reference algorithms within rc5, including polling IO, input scans, lock instrumentation, draw counters and journal cadence. The shared tracing and watchdog code differ from the original rc4 binary.
- Run bash tests/test_perf.sh and python3 tools/frame_report.py run.log for reproducible checks. No change to save formats, localization files, game data, frame target or rendering quality. Hardware validation is pending.

## 0.6.4-rc4 — Input, preferences and UI text test

- Implement typed JNI SharedPreferences including independent editors, apply, commit and deletion. Persist the actual selections to two rotating `rein-nx/save/unity-prefs-*.bin` slots. An unreadable pair stays protected. Answers discarded by earlier builds must be entered once. The existing APB save files have separate names and ownership.
- Drain local server workers and the log writer on normal Plus exit. Request applet termination via Horizon before the fallback process exit. The expected destination in application mode is HOME.
- Batch button-edge scene lookups through one ordered MonoBehaviour query. Use GC handles and managed arrays, check object visibility and hit-test the focused button. Discard the batch after each poll. Large scenes and unsupported types keep typed search. For comparison, `rein-nx/pad-cache.off` disables the batch and observations.
- Increase the per-thread Unity method cache to 256 slots. Report slow input polls, preference counts, text matches and specific GL cache failures. Check desktop GL 4.1+ binary support as well as GLES 3. No assumption that the device advertises a usable binary format.
- Optional performance test. An empty `rein-nx/540p.flag` requests 960×540 on the next launch without writing the game's graphics settings. Remove it to use the previous render dimensions.
- An optional `rein-nx/ui-extra.tsv` links English text fingerprints to the installed Setup master translations. Exact visible spans may also have supplemental translations. Hooks require the checked 3.7.1 layout and an eligible language. Rich text tags and links stay intact. Removing the TSV restores the rc3 text path. Images, videos and unmatched text stay unchanged.
- Create a private index with `python3 tools/ui_overlay.py /path/to/en/master ui-extra.tsv --language ru --extra supplement.json`. The JSON maps complete visible English runs to plain translated runs. Use `--fragments marked.json` for short spans that should only change inside rich text. Build with `make ICON=/path/to/private-256x256.jpg` for a personal hbmenu icon. Do not commit proprietary assets.
- Host checks include `bash tests/test_input_runtime.sh`, `bash tests/test_boot.sh` and `bash tests/test_gamepad.sh`. The optional AArch64 Linux check in `tests/run_ui_arm64.sh` combines the existing title and movie probes with the UI hooks. It uses a supplied libil2cpp.so and synthetic return sequences. Hardware testing is pending.

## 0.6.4-rc3 — Switch performance test

- Keep the rc2 offline server, save format, translations, controls and Setup output. Replace only `switch/rein-nx/rein-nx.nro`. Keep your previous NRO and back up your saves before testing.
- Search two Unity material property ranges with ARM NEON on the pinned Global player. Validate both calls and both function bodies before changing the mapped image. Leave special IDs to Unity. Skip the optimization if the layout differs.
- Reuse short-lived IL2CPP handles for background controller observations and cache successful metadata lookups. Refresh action targets and invalidate observations across scene changes and interruptions. Let X toggle field auto-run when the game hides its button and the field is clear.
- Include controller processing in the frame deadline. Report aggregate controller and shader costs in FRAME_COST every 60 frames. Speed up cache lookups for Octo file metadata and GLES binaries without changing either on-disk format.
- For comparison, create an empty `rein-nx/material-search.off` or `rein-nx/pad-cache.off` on the SD card before launch to disable the respective acceleration. Remove the file to enable it again.
- The optional differential test uses Zig and qemu-aarch64 on Linux. Run `sh tests/run_material_arm64.sh /path/to/libunity.so` with the original Global 3.7.1 ARM64 player. Hardware performance and stability remain unverified.

## 0.6.4-rc2 — Offline server test branch

- Keep the 0.6.4-rc1 gamepad, runtime and Setup format. Update selected offline rules and service code to Bunker 2.13.0 and its pinned Lunar Tear revision.
- Handle battle wave results, story choices, restricted party power, hidden story eligibility, portal fruit and inventory changes. Update mission targeting, events, equipment costs, summons and shop awards.
- Resolve side story resets from either a chapter run or its member battle. Reject missing scenes and invalid equipment upgrades. Forward client error codes and screen transitions via the HTTP/2 trailers.
- Deep-copy mutable player extensions. Commit bounded start and completion receipts in the same snapshot as the reward. Exercise rejection, replay, restart and old gob decoding with synthetic data.
- Bind the local Arena and friends to the current catalog. Check opponents and battle points. Persist retries for Arena and exploration. Verify Explorer tickets, mission identifiers, daily roulette limits and box reset eligibility. Test both Octo index cache modes.
- Keep the local arena and friend simulation. See [handler comparison](docs/ReinNX-0.6.4-rc2-API.csv) for exceptions. An implemented route does not establish campaign playability.
- Back up the entire save folder before testing. Only replace switch/rein-nx/rein-nx.nro. Hardware and full master tests pending.

## 0.6.4-rc1 — Native Switch controls, hardware test pending

- Start from 0.6.3-rc2 (ee84fee). The embedded server, GC fixes, allocator, shader cache, saves, translation support and Setup data format are unchanged.
- Read handheld and paired controller HID on the render loop. Drive the game's movement, limited camera look, menu controls, interactions and combat actions through resolved IL2CPP methods.
- Draw a focus marker at presentation. Hold Minus to control a single touch cursor on exceptional screens. Suppress stale input across touch, text entry, focus loss and reconnection.
- Add host input tests and an optional read-only check for the original or prepared metadata. See [Gamepad](docs/Gamepad.md). Install only switch/rein-nx/rein-nx.nro.

## 0.6.3-rc2 — Switch Lite test build

Based on 0.6.3-rc1, including its single Unity job worker and allocator watchdog.

- Keep both temporary IL2CPP liveness arrays in dedicated reusable storage. Check the five code regions for the supported Global builds before changing either entry point. Keep the original root traversal, restart callbacks and collection. Reserve 10 MiB of BSS and allow checked growth when necessary.
- Protect newlib heap operations during suspension. Retry parking the known Unity allocator owner for up to 50 ms. Record stop windows, retries, stack limits, outstanding wait times and the latest RPC without request data. Make first-use mutex initialization atomic. Distinguish invalid condition waits from timeouts.
- Cache 64 IL2CPP method pointers per thread. Sample pending scenes and real render intervals. Only correct verified 30 Hz updates with interval 3 in active play when the normal target is 30. Leave physics, timing, custom caps and animation rates alone.
- Reuse program binaries produced by the current GLES driver when available. Check the source, attributes, driver, limits and CRC. Fall back to linking from source on a miss. An empty /rein-nx/shader-cache.off disables this cache. Cache files gles-v1.idx and gles-v1.bin are disposable. No PC shader binaries.
- Reduce path allocation on Octo lookups without persisting missed files.
- Backport extension comparisons and independent PvP copies. Validate weapon and costume ascension materials and payment before applying changes. Preserve existing player data and the Setup format.

### Validation scope

No new game resources, master data or Setup installation are required. Replace only switch/rein-nx/rein-nx.nro. Back up the existing save directory before testing. This is a candidate for real console validation. No complete campaign, sustained frame rate or parity with every upstream service is claimed.

### Additional server changes

- Apply the Bunker 2.12 Story Jump rules for switching the two Season 2 routes and keeping the completed branch in Season 3. No new in-game menu is exposed.
- Normalize future stamina, arena, exploration and renewable pickup timers after a clock reversal. Skip weekly rewards for unclosed weeks.
- Combine ten fragments into one item for the eight Bunker material pairs. Convert legacy balances once without replaying a popup. Include new conversions in IUserPossessionAutoConvert and the change set.
