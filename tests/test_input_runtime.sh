#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
c++ -std=c++17 -O2 -pthread tests/test_uri_prefs.cpp -o "$tmp/uri-prefs"
c++ -std=c++17 -O2 -pthread tests/test_preferences.cpp -o "$tmp/preferences"
c++ -std=c++17 -O2 -Itests/boot_host tests/test_exit.cpp -o "$tmp/exit"
c++ -std=c++17 -O2 tests/test_ui_text.cpp -o "$tmp/text"
"$tmp/text"
(cd "$tmp" && ./uri-prefs && ./preferences && ./exit)
