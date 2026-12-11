#!/usr/bin/env bash
# Host tests for 5i's reader memory work: the background build's pacing next to audio
# (src/activities/reader/BackgroundIndexPolicy.h) and psram::ScopeTable (lib/Memory/PsramAlloc.h). clang++ with
# ASan + UBSan and the googletest stand-in from test/audio_core/gtest_shim; no cmake, no PlatformIO.
#
#   test/reader_memory/run_host_tests.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
SHIM="${GTEST_SHIM_DIR:-$ROOT/test/audio_core/gtest_shim}"
BUILD="${BUILD_DIR:-${TMPDIR:-/tmp}/reader_memory_host_build}"
CXX="${CXX:-clang++}"
mkdir -p "$BUILD"

SAN="-fsanitize=address,undefined -fno-omit-frame-pointer"
FLAGS="-std=gnu++2a -O1 -g -Wall -Wextra -Werror $SAN -DSHIM_MAIN -I$ROOT/src -I$ROOT/lib/Memory -I$SHIM"

"$CXX" $FLAGS "$HERE/ReaderMemoryTest.cpp" -o "$BUILD/reader_memory_tests"

"$BUILD/reader_memory_tests"
