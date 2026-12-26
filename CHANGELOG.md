# ReinNX development builds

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
