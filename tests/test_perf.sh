#!/bin/bash
set -eu
python3 tests/test_frame_report.py
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
c++ -std=c++17 -O2 -pthread -Inative -Itests/perf_host tests/test_perf.cpp -lcrypto -o "$d/worker"
(cd "$d" && timeout 40 ./worker)
c++ -std=c++17 -O2 tests/unity_scheduling.cpp -o "$d/clock"
"$d/clock"
cc -std=gnu11 -O2 -Inative tests/test_projection.c native/pad/controller_rules.c -lm -o "$d/types"
"$d/types"
