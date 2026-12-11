#!/usr/bin/env bash
# Host tests for the CrossFade Library's pure arithmetic (src/crossfade/library/LibraryPages.h): the Recent tab's
# pinned books, rows and covers per page, paging and the count. clang++ with ASan + UBSan and the googletest
# stand-in from test/audio_core/gtest_shim; no cmake, no PlatformIO.
#
#   test/crossfade_library/run_host_tests.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
SHIM="${GTEST_SHIM_DIR:-$ROOT/test/audio_core/gtest_shim}"
BUILD="${BUILD_DIR:-${TMPDIR:-/tmp}/crossfade_library_host_build}"
CXX="${CXX:-clang++}"
mkdir -p "$BUILD"

SAN="-fsanitize=address,undefined -fno-omit-frame-pointer"
FLAGS="-std=gnu++2a -O1 -g -Wall -Wextra $SAN -DSHIM_MAIN -I$ROOT/src -I$SHIM"

"$CXX" $FLAGS "$HERE/CrossfadeLibraryTest.cpp" -o "$BUILD/crossfade_library_tests"

"$BUILD/crossfade_library_tests"
