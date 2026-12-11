#!/usr/bin/env bash
# Host tests for CrossFade's own files that the Library and the file browser leave out (lib/FsHelpers/CrossFadeFiles.h).
# clang++ with ASan + UBSan and the googletest stand-in from test/audio_core/gtest_shim; no cmake, no PlatformIO.
# The CMake target CrossFadeFilesTest builds the same file against the real googletest.
#
#   test/crossfade_files/run_host_tests.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
SHIM="${GTEST_SHIM_DIR:-$ROOT/test/audio_core/gtest_shim}"
BUILD="${BUILD_DIR:-${TMPDIR:-/tmp}/crossfade_files_host_build}"
CXX="${CXX:-clang++}"
mkdir -p "$BUILD"

SAN="-fsanitize=address,undefined -fno-omit-frame-pointer"
FLAGS="-std=gnu++2a -O1 -g -Wall -Wextra $SAN -DSHIM_MAIN -I$ROOT/lib/FsHelpers -I$ROOT/src -I$SHIM"

"$CXX" $FLAGS "$HERE/CrossFadeFilesTest.cpp" -o "$BUILD/crossfade_files_tests"

"$BUILD/crossfade_files_tests"
