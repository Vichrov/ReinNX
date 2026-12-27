#!/bin/sh
set -eu
D=$(mktemp -d)
trap 'rm -rf "$D"' EXIT
cc -std=gnu11 -O2 -Inative -c native/pad/controller_rules.c -o "$D/rules.o"
c++ -std=c++17 -O2 -Inative tests/test_gamepad.cpp "$D/rules.o" -o "$D/gamepad"
"$D/gamepad"
cc -std=gnu11 -O2 -Inative tests/test_pad_context.c "$D/rules.o" -lm -o "$D/context"
"$D/context"
cc -std=gnu11 -O2 -Inative -c native/pad/controller_actions.c -o "$D/actions.o"
c++ -std=c++17 -O2 -Inative tests/test_pad_pan.cpp "$D/actions.o" "$D/rules.o" -o "$D/pan"
"$D/pan"
cc -std=gnu11 -O2 -Inative tests/test_pad_observe.c "$D/rules.o" -lm -o "$D/observe"
"$D/observe"
