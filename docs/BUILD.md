# Building ReinNX

Start in the root of a clean checkout. Both programs build without game files. Keep private inputs, logs and prepared output outside the checkout. Use a short path without spaces for GNU Make.

## Switch build with Docker

Use Docker Desktop with the WSL2 Linux backend on Windows x64, or Docker with BuildKit on Linux x86_64.

```powershell
.\Build-Docker.ps1
```

The equivalent command on Linux is:

```sh
docker build --platform linux/amd64 --output type=local,dest=dist .
python3 tests/check_nro.py dist/rein-nx.nro dist/romfs
```

The [Dockerfile](../Dockerfile) builds the ARM64 Bunker image first, then uses a pinned devkitPro toolchain. The outputs are `dist/rein-nx.nro`, `dist/rein-nx.elf` and `dist/romfs/`. The NRO already includes its RomFS. Copy only the NRO to the console.

## Switch build on Linux or WSL2

Install [devkitPro](https://devkitpro.org/wiki/Getting_Started) with devkitA64, libnx, tools and the Switch portlibs in the [Makefile](../Makefile). These include SDL2, SDL2_ttf, SDL2_mixer, MiniZip, mbedcrypto, LZ4, Mesa and their dependencies. The Dockerfile identifies the reference SDK image. Install [Go 1.25.8](https://go.dev/dl/) exactly for Bunker, Python 3.11 or later, pip, GNU Make 4.3 or later and Bash. The overlay matches this Go runtime version. It fails on other versions by design.

```bash
export DEVKITPRO=/opt/devkitpro
export DEVKITA64="$DEVKITPRO/devkitA64"
export PATH="$DEVKITPRO/tools/bin:$DEVKITA64/bin:$PATH"
python3 -m venv .venv
source .venv/bin/activate
python3 -m pip install pyelftools==0.32
make apb
bash build-wsl.sh --clean
python3 tests/check_nro.py build/rein-nx.nro
```

For C++ changes, rerun `bash build-wsl.sh`. After Go changes, rerun `make apb` before building the NRO. Keep the matching `build/rein-nx.elf` for symbolication. The shell script also stages the NRO at `microsd/switch/rein-nx/rein-nx.nro`. If Go cannot retrieve a module, check the network connection and `bunker/go.sum` before changing versions.

## Windows Setup build

The target is Windows x64. The build host can be Linux x86_64. Install Python 3.11+, Go 1.25.8 and [Zig 0.13.0](https://ziglang.org/download/). Put `zig` on PATH or set `ZIG` to the executable. Use the same Go version for the master helper and embedded server. No Android SDK or Visual Studio is needed.

```bash
python3 setup/build.py --out dist/ReinNX-Setup.exe
python3 tests/test_setup_exe.py dist/ReinNX-Setup.exe
```

[setup/deps.json](../setup/deps.json) pins the embedded Python runtime and HTTP/2 packages. Use `--cache PATH` to change the build download cache. The build compiles the platform and bundle helper from vendored Go code and the master helper from the pinned Bunker module and checks the PE architecture, GUI subsystem and every payload entry. Setup includes language export, import and optional font tools. Keep the NRO separate so a runtime update never requires repacking game assets.

## Host regression checks

The following assume Linux, a built Switch tree with `romfs/probe`, a native C++17 compiler, zlib and OpenSSL development headers, liblz4, Python and Go. Use a native SDL2 installation for optional audio tests. The localizer is built here only to run its separate regression tests.

```bash
python3 -m pip install h2 msgpack -r tools/requirements-l10n.txt
bash setup/build-probe.sh
bash tools/build-localizer.sh
bash tests/test_boot.sh
bash tests/run_host.sh
python3 tests/test_setup.py
python3 tests/test_setup_names.py
python3 bunker/audit.py
```

Optional tests with your own **unmodified** APK use temporary output. Never commit that output.

```bash
APK=/absolute/path/to/game.apk
python3 tests/test_setup.py "$APK"
python3 tests/test_setup_pipeline.py "$APK"
python3 tests/test_bunker_profile.py "$APK"
python3 tests/test_setup_exe.py dist/ReinNX-Setup.exe "$APK"
```

For the service comparison, see [embedded Bunker](../bunker/README.md). For CPU-only Unity checks, see `python3 tests/test_unity_ctors.py --help` with Unicorn, pyelftools and the original ARM64 files available. The lab models Horizon services. Rendering, input timing and memory pressure still require a physical console.

## Sharing a build

Include the [license](../LICENSE), [credits](../THIRD_PARTY.md) and a public link to the exact source commit. Publish the NRO and Windows app separately. Never include a test APK, a generated profile, your seed, saves or original assets. Test a new build on a backup before using it with your main profile.
