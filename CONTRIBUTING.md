# Contributing to ReinNX

The most useful contribution is a change another developer can reproduce. Please keep a backup of your saves and work on a copy of your prepared data.

## First hardware target

Start the Global client, load an existing profile, enter the first 3D area and interact with the door to The Cage. Record whether the transition finishes, whether input returns, and whether reloading the game restores the same or a later scene.

The 0.5.0 log reached a successful scene-progress RPC. The next significant failure involved the Android AVPro player. [movie_wait.inc](native/movie_wait.inc) tracks the actual open result and routes failed opens through the game's completion paths. A valid open that later stalls is still a separate case. Preserve signature checks, per-player isolation and the original success path. Do not simulate completion of unrelated server requests.

Other useful work includes mapping controller input, supporting video and audio output, profiling SD reads and heap use, and expanding the [server replay](bunker/README.md). Check the existing Bunker handler before adding a new C++ endpoint.

## Reporting a failure

Include the build or commit, console model, Horizon version, launch mode, whether this is a fresh profile, the last working scene, steps to reproduce and time spent waiting. Note whether animations or sound continued.

Logs are under `/rein-nx/logs/`. Match `run-*.log` with the corresponding `.log.crash`. A crash report may include watchdog snapshots even when the process did not terminate. Setup's **View log** opens `%TEMP%\ReinNX-Setup.log`.

Inspect logs locally first. Remove personal names, account and device identifiers, IP addresses, paths, credentials and session tokens. Post only the relevant redacted lines. Never attach an APK, metadata, SO, microSD image, game assets, seed, save or full setup folder. The optional `tools/collect_logs.py` collector does not redact its output.

## Pull requests

1. Start from the current main branch. Read [BUILD.md](docs/BUILD.md), [the license](LICENSE) and [credits](THIRD_PARTY.md).
2. Keep the Global version checks and save compatibility intact. Document new dependencies and their licenses. Keep translation experiments separate from the public Windows app.
3. Add a regression test when possible. For server changes, run the RPC audit and compare state and rewards with Bunker, including replay after restart. An empty successful message is not a valid replacement for a missing handler.
4. Summarize the change and distinguish host, ARM64 lab and physical console results. Write project documentation, diagnostics and comments in English.
5. Check `git diff --cached --stat` for private files and generated binaries. Include source only. Keep the Android Horizon NX credit and license intact.
