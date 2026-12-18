#!/usr/bin/env bash
# Host tests for Podcasts' Find (7a-14): the directory's answers read (src/audio/PodcastDirectory.cpp) against Apple's
# real answers in fixtures/, the JSON field reader under it (src/radio/RadioJson.h), the picture and question
# addresses, the same-feed rule and the country from the language. clang++ with ASan + UBSan and the googletest
# stand-in from test/audio_core/gtest_shim; no cmake, no PlatformIO. (The feeds file with names and the feed's own
# description are in test/audio_engine/PodcastTest.cpp, run by test/audio_core/run_host_tests.sh.)
#
#   test/podcast_find/run_host_tests.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
SHIM="${GTEST_SHIM_DIR:-$ROOT/test/audio_core/gtest_shim}"
BUILD="${BUILD_DIR:-${TMPDIR:-/tmp}/podcast_find_host_build}"
CXX="${CXX:-clang++}"
mkdir -p "$BUILD"

SAN="-fsanitize=address,undefined -fno-omit-frame-pointer"
FLAGS="-std=gnu++2a -O1 -g -Wall -Wextra $SAN -DSHIM_MAIN -I$ROOT/src -I$ROOT/lib/Memory -I$SHIM"

"$CXX" $FLAGS -DFIXTURE_DIR="\"$HERE/fixtures\"" "$HERE/PodcastFindTest.cpp" "$ROOT/src/audio/PodcastDirectory.cpp" \
  -o "$BUILD/podcast_find_tests"

"$BUILD/podcast_find_tests"
