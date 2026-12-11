#!/usr/bin/env bash
# Host tests for the productivity apps' pure logic (src/apps): the to-do file, the Pomodoro cycle, the
# calculator and the line reader. clang++ with ASan + UBSan, the googletest stand-in from
# test/audio_core/gtest_shim, an in-memory SD card (stubs/); no cmake, no PlatformIO.
#
#   test/apps_productivity/run_host_tests.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
SHIM="${GTEST_SHIM_DIR:-$ROOT/test/audio_core/gtest_shim}"
BUILD="${BUILD_DIR:-${TMPDIR:-/tmp}/apps_productivity_host_build}"
CXX="${CXX:-clang++}"
mkdir -p "$BUILD"

SAN="-fsanitize=address,undefined -fno-omit-frame-pointer"
FLAGS="-std=gnu++2a -O1 -g -Wall -Wextra $SAN -DCF_HOST_TEST -DSHIM_MAIN -I$HERE/stubs -I$ROOT/src -I$SHIM"

"$CXX" $FLAGS \
  "$HERE/AppsProductivityTest.cpp" \
  "$ROOT/src/apps/todo/TodoStore.cpp" \
  -o "$BUILD/apps_productivity_tests"

"$BUILD/apps_productivity_tests"
