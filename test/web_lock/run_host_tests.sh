#!/usr/bin/env bash
# Host tests for the transfer lock code and the hotspot passphrase (src/network/WebLock.h). clang++ with ASan + UBSan
# and the googletest stand-in from test/audio_core/gtest_shim; no cmake, no PlatformIO.
#
#   test/web_lock/run_host_tests.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
SHIM="${GTEST_SHIM_DIR:-$ROOT/test/audio_core/gtest_shim}"
BUILD="${BUILD_DIR:-${TMPDIR:-/tmp}/web_lock_host_build}"
CXX="${CXX:-clang++}"
mkdir -p "$BUILD"

SAN="-fsanitize=address,undefined -fno-omit-frame-pointer"
FLAGS="-std=gnu++2a -O1 -g -Wall -Wextra $SAN -DSHIM_MAIN -I$ROOT/src -I$SHIM"

"$CXX" $FLAGS "$HERE/WebLockTest.cpp" -o "$BUILD/web_lock_tests"

"$BUILD/web_lock_tests"
