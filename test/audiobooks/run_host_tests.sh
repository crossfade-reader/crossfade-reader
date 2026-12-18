#!/usr/bin/env bash
# Host tests for Audiobooks' list and book page arithmetic (src/apps/audiobooks/BookListModel.*): the order of the
# books (the Library's title and author keys), a row's second line, the pages and the remembered choices. clang++
# with ASan + UBSan, the googletest stand-in from test/audio_core/gtest_shim; no cmake, no PlatformIO.
# (The cache on the card and deleting a book: test/audio_engine/BookMetaTest.cpp, run by test/audio_core.)
#
#   test/audiobooks/run_host_tests.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
SHIM="${GTEST_SHIM_DIR:-$ROOT/test/audio_core/gtest_shim}"
BUILD="${BUILD_DIR:-${TMPDIR:-/tmp}/audiobooks_host_build}"
CXX="${CXX:-clang++}"
mkdir -p "$BUILD"

SAN="-fsanitize=address,undefined -fno-omit-frame-pointer"
FLAGS="-std=gnu++2a -O1 -g -Wall -Wextra $SAN -DSHIM_MAIN -I$ROOT/src -I$ROOT/src/apps/audiobooks -I$ROOT/lib/LibraryIndex -I$ROOT/lib/Utf8 -I$SHIM"

"$CXX" $FLAGS \
  "$HERE/AudiobooksListTest.cpp" \
  "$ROOT/src/apps/audiobooks/BookListModel.cpp" \
  "$ROOT/lib/LibraryIndex/LibraryText.cpp" \
  "$ROOT/lib/Utf8/Utf8.cpp" \
  -o "$BUILD/audiobooks_tests"

"$BUILD/audiobooks_tests"
