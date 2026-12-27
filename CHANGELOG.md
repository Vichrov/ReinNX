# ReinNX development builds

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
