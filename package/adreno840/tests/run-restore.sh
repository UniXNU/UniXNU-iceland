#!/bin/sh
# SPDX-License-Identifier: MIT
# Linux: run-restore.sh /path/to/UniXNU/drivers/Adreno740 /path/to/UniXNU/kits/AdrenoPM4
set -eu
here=$(cd "$(dirname "$0")" && pwd)
gpu=${1:?Adreno740 source directory required}
pm4=${2:?AdrenoPM4 source directory required}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/IOKit"
# IOKit types and functions come from the shared host fixture.
touch "$tmp/IOKit/IOTypes.h" "$tmp/IOKit/IOLib.h"
"${CC:-cc}" -std=c11 -c "$pm4/AdrenoPM4.c" -o "$tmp/pm4.o"
# Discard unused preemption-record helpers that depend on ARM-only code.
"${CXX:-c++}" -std=c++17 -ffunction-sections -Wl,--gc-sections -I"$tmp" -I"$gpu" -I"$pm4" -include "$gpu/tests/XnuMemoryFixture.h" \
    "$here/test_restore.cpp" "$here/../NativeAdrenoRing.cpp" \
    "$tmp/pm4.o" -o "$tmp/test"
"$tmp/test"
