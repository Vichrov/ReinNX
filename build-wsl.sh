#!/usr/bin/env bash
# Run in devkitPro's devkita64 container or an existing devkitPro WSL2 install.
set -euo pipefail
cd "$(dirname "$0")"
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
export DEVKITA64="${DEVKITA64:-$DEVKITPRO/devkitA64}"
export PATH="$DEVKITPRO/tools/bin:$DEVKITA64/bin:$PATH"
if [[ ! -x "$DEVKITA64/bin/aarch64-none-elf-g++" ]]; then
    echo "Missing devkitA64. Use Build-Docker.ps1 or install switch-dev in WSL2." >&2
    exit 2
fi
if [[ "${1:-}" == '--clean' ]]; then make clean; fi
bash tools/build_fixture.sh
jobs="$(nproc)"
if ((jobs>6)); then jobs=6;fi
make -j"${REIN_JOBS:-$jobs}"
mkdir -p microsd/switch/rein-nx
cp build/rein-nx.nro microsd/switch/rein-nx/rein-nx.nro
sha256sum microsd/switch/rein-nx/rein-nx.nro
