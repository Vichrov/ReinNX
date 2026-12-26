# ReinNX

Experimental native Nintendo Switch port of NieR Re[in]carnation. ReinNX runs the original Android ARM64 client on Horizon OS and includes a single-player Bunker server. The game runs on the console without Android, CPU emulation, streaming or a PC server.

**Development preview 0.6.2** — A Switch Lite reached a main quest with translated bundles and the original client database on 0.6.0. Setup now preserves that combination. The CPU changes need hardware testing. A full playthrough and the squad menu exit still need verification.

**Android Horizon NX / Viridite was created by Aaronateataco.** ReinNX is a free, source-available derivative. Read the [license](LICENSE) and [third-party credits](THIRD_PARTY.md) before redistributing a build.

[Install](#installation) · [Build from source](docs/BUILD.md) · [Server and RPC coverage](bunker/README.md) · [Test results](docs/TESTING.md) · [Contribute](CONTRIBUTING.md)

## A note from the maintainer

> I am not a programmer. ChatGPT Astra wrote the ReinNX port under my direction. I tested builds on my Nintendo Switch Lite, reported failures and supplied the logs used to debug them. GLM also contributed fixes in version 0.2.0 that helped bring up the first image on the console. The port builds on the work of the projects credited below.
>
> I am publishing the source so other developers can pick it up, review the code and help finish the game. If you have experience with Unity, Android compatibility, homebrew graphics, audio or server testing, I would welcome your help.

## What works

| Area | Current evidence |
| --- | --- |
| Native client | Global 3.7.1 ARM64 Unity and IL2CPP reached gameplay on Switch Lite. The NRO starts Unity directly, with no launcher menu. |
| Controls | Touch movement, text input and player name registration worked on hardware. Native controller support is a test feature in 0.6.4-rc1. See [the layout](docs/Gamepad.md). |
| Local server | Bunker booted on the console, handled scene progress and saved a profile. [174 RPCs audited](docs/ReinNX-0.5.0-API.csv). |
| Movies | Some cutscenes work. A failed AVPro open can leave the screen black. The runtime can skip a failed open. Native AVPro playback remains unfinished. |
| Performance | A long first launch, frame drops, crashes and scene stalls remain possible. A stable 30 FPS throughout the game has not been demonstrated. |

## Installation

### 1. Get the two programs

Check [Releases](https://github.com/Vichrov/ReinNX/releases) for published builds. You need **ReinNX-Setup.exe** on a Windows x64 PC and **rein-nx.nro** for the Switch. For development builds, sign in to GitHub and open a successful [Build ReinNX run](https://github.com/Vichrov/ReinNX/actions/workflows/build.yml). Under **Artifacts**, download and extract **ReinNX-Windows** and **ReinNX-Switch**. If no binaries are available, follow the [build instructions](docs/BUILD.md). The source ZIP is for development. It contains no game files.

**Already using 0.5.x?** Back up `/rein-nx/save/`, then replace only `/switch/rein-nx/rein-nx.nro`. Keep your seed, resources, cache and settings. There is no need to run Setup again.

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

Unity starts automatically. The screen may stay dark for several minutes while files are verified and the cache is created. Use touch or the [controller](docs/Gamepad.md). Press **+** to exit during gameplay. Before reporting a failure, keep the latest files under `/rein-nx/logs/` and see [how to report a problem](CONTRIBUTING.md).

## Optional translations

Work on a PC with your **original, complete Setup output**. Keep it unchanged. The examples below use `ReinSD` as the **Output folder**, with `ReinSD/rein-nx/content/server/objects.idx`, the parts, list and master already present. The PC data and card must be from the same preparation. Do not select the live card, a localized copy or a folder of metadata alone. The language buttons do not need an APK path or another 7z extraction.

1. In **ReinNX-Setup.exe**, select that Output folder. Set **Code** to a language tag such as `ru`, `it` or `pt-BR` and click **Export text**. Setup reads the indexed text bundles, five Global master tables and the embedded Bunker English catalogue. Existing project folders are protected.
2. Open `ReinSD/Translations/ru/target` (replace `ru` with your code). Edit only JSON values. Files contain up to 80 keys. `game/story_main` contains main story text. `game/ui` includes menus and other strings. `master` and `bunker` hold separate catalogues. Sibling folders contain English, Japanese and Korean references where available. English is the runtime language slot. Leave missing, empty or unchanged values for English fallback.
3. For a local model, use `Qwen.txt` as a starting prompt and send one JSON file at a time. Save plain UTF-8 JSON with the original keys and filenames. Keep tags and placeholders such as `{0}`. In game files use `\\n` for line breaks, not a literal newline in a value. Setup does not run an AI model or send any text to a service. Additional Bunker plural forms such as `.few` or `.many` may go in a flat `plurals.json` beside `project.json`.
4. Click **Build update** with the same code. For a complete or partial Bunker v1 pack, use **Import pack...** instead and select the pack JSON. The pack supplies its own language tag. Setup checks the keys, placeholders and tags, rebuilds changed English bundles and verifies the rebuilt text. The output includes a private `LanguageUpdate/translation.json` and a report. A new build replaces the previous generated update, so save any pack you wish to keep elsewhere.
5. Close the game. Merge **only** `LanguageUpdate/rein-nx` into the card root, replacing the included files together. Keep the original numbered parts, saves and player.seed. This adds a reserved part 9999 and refreshes the catalogue, index and server labels. Setup copies the original master.bin.e unchanged to repair older installations. Master strings remain available to Bunker and to translators. Some client text will stay in English. ReinNX 0.6.1 and later ignore leftover language.rev files. If you already restored the stock master and the translation works, replace only the NRO. On the console select English. **Restore English** prepares a fresh stock text update to copy the same way.
6. For Cyrillic or extended font support, click **Build fonts** once, then also merge `FontUpdate/rein-nx` into the card root. If startup stops at a base.apk cache checksum error, use Setup 0.6.2 or newer to rebuild this folder from your original PC output and copy it together with the updated NRO. Keep your saves, server parts and LanguageUpdate. Setup finishes the font APK on the PC. The NRO verifies this APK against the manifest and profile and opens it directly, even with an older cache present. The update includes the resource APK, three font files, verification manifest and matching Bunker profile from your stock PC copy. Keep these files together. English text restoration keeps the extra glyphs. To revert fonts, restore the same files from the stock PC output.

Keep all exports and generated updates private. A language code cannot guarantee glyphs, shaping or layout. Check `LanguageUpdate/report.json` for characters outside the extended font coverage. Image text, voices, pre-rendered subtitles, hard-coded strings and desktop-only Bunker functionality are outside this pipeline. Actual in-game coverage, font layout, cache refresh and right-to-left scripts are unverified on hardware.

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
- [Windows Setup](setup) prepares the APK, Bunker profile, seed and indexed data files. Translation and font updates are optional and separate from the stock build.

This is an independent fan project. The game and its assets remain the property of their respective rights holders. Do not upload game files, personal saves or private logs to this repository.
