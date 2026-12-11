#!/usr/bin/env bash
# Host tests for the Set-up page's text editing (src/network/SetupFiles.h): podcast feeds and calendars, listed by
# name only, added and removed by line. clang++ with ASan + UBSan and the googletest stand-in from
# test/audio_core/gtest_shim; no cmake, no PlatformIO.
#
#   test/web_setup/run_host_tests.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
SHIM="${GTEST_SHIM_DIR:-$ROOT/test/audio_core/gtest_shim}"
BUILD="${BUILD_DIR:-${TMPDIR:-/tmp}/web_setup_host_build}"
CXX="${CXX:-clang++}"
mkdir -p "$BUILD"

SAN="-fsanitize=address,undefined -fno-omit-frame-pointer"
FLAGS="-std=gnu++2a -O1 -g -Wall -Wextra $SAN -DSHIM_MAIN -I$ROOT/src -I$ROOT/lib/Calendar -I$SHIM"

"$CXX" $FLAGS "$HERE/SetupFilesTest.cpp" "$ROOT/lib/Calendar/CalSubscriptions.cpp" -o "$BUILD/web_setup_tests"

"$BUILD/web_setup_tests"
