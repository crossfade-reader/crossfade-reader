#!/usr/bin/env bash
# Host tests for a Wi-Fi session's pure parts (src/network/NetPlan.h): the pending jobs, the podcast download queue,
# when a job may start, the order saved networks are joined in, when the device restarts, and the record kept across
# the restart. clang++ with ASan + UBSan
# and the googletest stand-in from test/audio_core/gtest_shim; no cmake, no PlatformIO.
#
#   test/net_session/run_host_tests.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
SHIM="${GTEST_SHIM_DIR:-$ROOT/test/audio_core/gtest_shim}"
BUILD="${BUILD_DIR:-${TMPDIR:-/tmp}/net_session_host_build}"
CXX="${CXX:-clang++}"
mkdir -p "$BUILD"

SAN="-fsanitize=address,undefined -fno-omit-frame-pointer"
FLAGS="-std=gnu++2a -O1 -g -Wall -Wextra $SAN -DCF_HOST_TEST -DSHIM_MAIN -I$ROOT/src -I$SHIM"

"$CXX" $FLAGS "$HERE/NetPlanTest.cpp" -o "$BUILD/net_session_tests"

"$BUILD/net_session_tests"
