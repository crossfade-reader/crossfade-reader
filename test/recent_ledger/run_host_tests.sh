#!/usr/bin/env bash
# Host tests for the recent ledger's book stamps (src/crossfade/recent/RecentLedger.cpp). clang++ with ASan + UBSan
# and the googletest stand-in from test/audio_core/gtest_shim; no cmake, no PlatformIO.
#
#   test/recent_ledger/run_host_tests.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
SHIM="${GTEST_SHIM_DIR:-$ROOT/test/audio_core/gtest_shim}"
BUILD="${BUILD_DIR:-${TMPDIR:-/tmp}/recent_ledger_host_build}"
CXX="${CXX:-clang++}"
mkdir -p "$BUILD"

SAN="-fsanitize=address,undefined -fno-omit-frame-pointer"
FLAGS="-std=gnu++2a -O1 -g -Wall -Wextra $SAN -DCF_HOST_TEST -DSHIM_MAIN -I$ROOT/src -I$SHIM"

"$CXX" $FLAGS "$HERE/RecentLedgerTest.cpp" "$ROOT/src/crossfade/recent/RecentLedger.cpp" -o "$BUILD/recent_ledger_tests"

"$BUILD/recent_ledger_tests"
