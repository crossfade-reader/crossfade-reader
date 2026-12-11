#!/usr/bin/env bash
# Host tests for the tiles sleep screen's rules (src/crossfade/sleephub/SleepHubPlan.h): the tiles chosen and their
# order, the layout when some are missing, fitting the column, past transit departures, the clock text and the
# header's widest case on the three approved screens. clang++ with ASan + UBSan, the googletest stand-in from
# test/audio_core/gtest_shim; no cmake, no PlatformIO.
#
#   test/sleephub/run_host_tests.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
SHIM="${GTEST_SHIM_DIR:-$ROOT/test/audio_core/gtest_shim}"
BUILD="${BUILD_DIR:-${TMPDIR:-/tmp}/sleephub_host_build}"
CXX="${CXX:-clang++}"
mkdir -p "$BUILD"

SAN="-fsanitize=address,undefined -fno-omit-frame-pointer"
FLAGS="-std=gnu++2a -O1 -g -Wall -Wextra $SAN -DCF_HOST_TEST -DSHIM_MAIN -I$ROOT/src -I$ROOT/lib/EpdFont -I$SHIM"

"$CXX" $FLAGS \
  "$HERE/SleepHubTest.cpp" \
  "$ROOT/src/crossfade/sleephub/SleepHubPlan.cpp" \
  -o "$BUILD/sleephub_tests"

"$BUILD/sleephub_tests"
