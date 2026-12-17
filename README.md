# ReinNX

Experimental native Nintendo Switch port of NieR Re[in]carnation. ReinNX runs the original Android ARM64 client on Horizon OS and includes a single-player Bunker server. The game runs on the console without Android, CPU emulation, streaming or a PC server.

**Development preview · 0.5.2** — On a Switch Lite, an earlier build reached the first playable 3D area with touch controls. The transition into The Cage is the next hardware checkpoint. A complete playthrough has not been verified.

**Android Horizon NX / Viridite was created by Aaronateataco.** ReinNX is a free, source-available derivative. Read the [license](LICENSE) and [third-party credits](THIRD_PARTY.md) before redistributing a build.

[Install](#installation) · [Build from source](docs/BUILD.md) · [Server and RPC coverage](bunker/README.md) · [Test results](docs/TESTING.md) · [Contribute](CONTRIBUTING.md)

## A note from the maintainer

> I am not a programmer. ChatGPT Astra wrote the ReinNX port under my direction. I tested builds on my Nintendo Switch Lite, reported failures and supplied the logs used to debug them. GLM also contributed fixes in version 0.2.0 that helped bring up the first image on the console. The port builds on the work of the projects credited below.
>
> I am publishing the source so other developers can pick it up, review the code and help finish the game. If you have experience with Unity, Android compatibility, homebrew graphics, audio or server testing, I would welcome your help.

## What works

| Area | Current evidence |
| --- | --- |
| Native client | Global 3.7.1 ARM64 Unity and IL2CPP reached gameplay on Switch Lite. Version 0.5.2 starts Unity directly, with no launcher menu. |
| Controls | Touch movement, text input and player name registration worked on hardware. Full controller mapping is still open. |
| Local server | Bunker booted on the console, handled scene progress and saved a profile. [174 RPCs audited](docs/ReinNX-0.5.0-API.csv). |
| Movies | Some cutscenes work. A failed AVPro open can leave the screen black. The runtime can skip a failed open. Native AVPro playback remains unfinished. |
| Performance | A long first launch, frame drops, crashes and scene stalls remain possible. A stable 30 FPS throughout the game has not been demonstrated. |

## Installation

### 1. Get the two programs

Check [Releases](https://github.com/Vichrov/ReinNX/releases) for published builds. You need **ReinNX-Setup.exe** on a Windows x64 PC and **rein-nx.nro** for the Switch. For development builds, sign in to GitHub and open a successful [Build ReinNX run](https://github.com/Vichrov/ReinNX/actions/workflows/build.yml). Under **Artifacts**, download and extract **ReinNX-Windows** and **ReinNX-Switch**. If no binaries are available, follow the [build instructions](docs/BUILD.md). The source ZIP is for development. It contains no game files.

**Already using 0.5.0 or 0.5.1?** Back up `/rein-nx/save/`, then replace only `/switch/rein-nx/rein-nx.nro`. Keep your seed, resources, cache and settings. There is no need to run Setup again.

### 2. Locate your own game files

Use a homebrew-enabled Switch with full-memory application mode. The test device is a Switch Lite with 4 GB of RAM running Horizon OS 22.1.0. Use a FAT32 microSD with room for the prepared folder, runtime cache and saves.

| Setup field | Select this on your PC |
| --- | --- |
| **Original APK** | Your unmodified Global 3.7.1 ARM64 APK, build 152. The filename can vary. |
| **Android assets** | Your Android resource backup, typically `resource_dump_android.7z`, a ZIP, or an extracted folder containing `revisions/0/android/list.bin` or `revisions/0/list.bin` and its data. |
| **Master data** | Your Global `20240404193219.bin.e`. Leave this blank if the data set already contains that file. |
| **Output folder** | A separate folder on the PC, for example `D:\ReinSD`. Keep the inputs outside this folder. |

The APK, master data and resource backup are separate inputs. Extracting the APK alone will not produce the resource backup. See [Bunker's Android file requirements](https://github.com/veritr1x/bunker/blob/609215d41487af6095dab7cfb9e8509b25b0f371/docs/ANDROID-REGIONS.md) for the differences between regions. ReinNX accepts only the Global client. Japanese, iOS and already patched builds are unsupported.

Expected original APK SHA-256:

```text
9ded0797ee607b6892b531ba3a02f4c4510774f5fe098ccada78ccff881c9209
```

### 3. Prepare the card

1. Run `ReinNX-Setup.exe` on Windows. The app includes its own Python runtime. Select the inputs above and click **Prepare files**. APK-only mode is a developer test and cannot provide offline gameplay.
2. On first use, Setup downloads [Bunker Server 2.0.1](https://github.com/veritr1x/bunker/releases/tag/v2.0.1) and, for 7z archives, [7zr](https://www.7-zip.org/download.html). It checks SHA-256 before running either program. The cache is `%LOCALAPPDATA%\ReinNX\components`. Your game files stay local.
3. Wait for **Files ready**. Copy the generated `rein-nx` folder to the **root** of the microSD. Keep all `part-*.bin` files together. Do not copy the whole output folder into `/switch/`.
4. Put the separate `rein-nx.nro` in `/switch/rein-nx/`. If a previous LAN test left `/rein-nx/bunker-host.txt` on the card, rename it to `bunker-host.off` for offline play.

Check these paths before launching. This is a partial list. Copy the entire prepared folder.

```text
/switch/rein-nx/rein-nx.nro
/rein-nx/bunker.rnp
/rein-nx/content/base.apk
/rein-nx/content/verify.tsv
/rein-nx/content/lib/libunity.so
/rein-nx/content/lib/libil2cpp.so
/rein-nx/content/server/master.bin.e
/rein-nx/content/server/list.bin
/rein-nx/content/server/objects.idx
/rein-nx/content/server/part-0000.bin
/rein-nx/content/server/player.seed
```

### 4. Launch

Open hbmenu in **application mode**. With the usual Atmosphère configuration, hold **R** while starting an installed game until hbmenu opens. Launch **NieR Re[in]carnation NX**. Avoid the Album applet because of its memory limit.

Unity starts automatically. The screen may stay dark for several minutes while files are verified and the cache is created. Use the touchscreen in the game. Press **+** to exit during gameplay. Before reporting a failure, keep the latest files under `/rein-nx/logs/` and see [how to report a problem](CONTRIBUTING.md).

## Troubleshooting

| Symptom | What to check |
| --- | --- |
| Setup cannot find `list.bin` | Select the resource archive or its extracted root. The APK folder does not contain this file. |
| Extraction failed late | If Setup kept a `ReinDump-…` folder, select it using **Folder** to retry. Check **View log** and `missing.tsv` if present. |
| A component digest changed | Stop and verify the source. For a 7zr mismatch, a trusted, already extracted Android folder or ZIP avoids the 7z helper. Keep checksum verification enabled. |
| Setup created only `ReinUpdate` | You selected an existing server folder. This mode refreshes a starter profile for an existing installation. Use an Android backup for a new card. Do not overwrite a working seed just to update the NRO. |
| No player profile or connection error | Check `player.seed`, `bunker.rnp` and any LAN override. Look for `APB boot rc=0` in the log. |
| Black screen after the first area | Keep your saves. Check `MOVIE`, `AVPro`, `APB`, `gRPC` and `OCTO` lines around the last scene change. A running frame counter alone does not confirm progress. |

## Where to start developing

- [Entry point](native/main.cpp) and [Unity startup](native/runtime.cpp) handle settings, server selection, library loading and JNI initialization.
- [Android compatibility](runtime/source) and [movie handling](native/movie_wait.inc) are the starting points for the next scene transition.
- [Embedded Bunker](bunker/README.md) explains the server ABI, save format and reference tests.
- [Windows Setup](setup) prepares the APK, Bunker profile, seed and indexed data files. The standalone app applies no language pack or font replacement.

This is an independent fan project. The game and its assets remain the property of their respective rights holders. Do not upload game files, personal saves or private logs to this repository.
