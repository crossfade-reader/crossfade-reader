#!/usr/bin/env bash
# Host tests for the on-screen keyboard's press queue, its pressed-key restore rule and the area feedback's glass
# (src/activities/util/KeyPressQueue.h). clang++ with ASan + UBSan and the googletest stand-in from
# test/audio_core/gtest_shim; no cmake, no PlatformIO.
#
#   test/keyboard_press_queue/run_host_tests.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
SHIM="${GTEST_SHIM_DIR:-$ROOT/test/audio_core/gtest_shim}"
BUILD="${BUILD_DIR:-${TMPDIR:-/tmp}/keyboard_press_queue_host_build}"
CXX="${CXX:-clang++}"
mkdir -p "$BUILD"

SAN="-fsanitize=address,undefined -fno-omit-frame-pointer"
FLAGS="-std=gnu++2a -O1 -g -Wall -Wextra $SAN -DSHIM_MAIN -I$ROOT/src -I$SHIM"

"$CXX" $FLAGS "$HERE/KeyboardPressQueueTest.cpp" -o "$BUILD/keyboard_press_queue_tests"

"$BUILD/keyboard_press_queue_tests"
