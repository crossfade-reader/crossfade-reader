#!/usr/bin/env bash
# Host tests for the paths no web request or plugin may reach (src/network/ProtectedPaths.h). clang++ with ASan +
# UBSan and the googletest stand-in from test/audio_core/gtest_shim; no cmake, no PlatformIO. The CMake target
# ProtectedPathsTest builds the same file against the real googletest.
#
#   test/protected_paths/run_host_tests.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
SHIM="${GTEST_SHIM_DIR:-$ROOT/test/audio_core/gtest_shim}"
BUILD="${BUILD_DIR:-${TMPDIR:-/tmp}/protected_paths_host_build}"
CXX="${CXX:-clang++}"
mkdir -p "$BUILD"

SAN="-fsanitize=address,undefined -fno-omit-frame-pointer"
FLAGS="-std=gnu++2a -O1 -g -Wall -Wextra $SAN -DSHIM_MAIN -I$ROOT/src -I$SHIM"

"$CXX" $FLAGS "$HERE/ProtectedPathsTest.cpp" -o "$BUILD/protected_paths_tests"

"$BUILD/protected_paths_tests"
