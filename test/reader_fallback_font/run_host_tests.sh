#!/usr/bin/env bash
# Host tests for the reader's fallback font (lib/EpdFont/ReaderFallbackFont.h): the characters it has (the generated
# table, lib/EpdFont/ReaderFallbackCoverage.h) and the order a reading family looks a character up in (its own font,
# then the fallback, then its own U+FFFD; lib/EpdFont/EpdFontFamily.cpp, EpdFont.cpp) with stand-in fonts. clang++
# with ASan + UBSan and the googletest stand-in from test/audio_core/gtest_shim; no FreeType, no PlatformIO.
#
#   test/reader_fallback_font/run_host_tests.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
SHIM="${GTEST_SHIM_DIR:-$ROOT/test/audio_core/gtest_shim}"
BUILD="${BUILD_DIR:-${TMPDIR:-/tmp}/reader_fallback_font_host_build}"
CXX="${CXX:-clang++}"
mkdir -p "$BUILD"

FLAGS="-std=gnu++2a -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer -DSHIM_MAIN"
FLAGS="$FLAGS -I$ROOT/lib/EpdFont -I$ROOT/lib/Utf8 -I$SHIM"

"$CXX" $FLAGS "$HERE/ReaderFallbackFontTest.cpp" "$ROOT/lib/EpdFont/EpdFont.cpp" "$ROOT/lib/EpdFont/EpdFontFamily.cpp" \
  "$ROOT/lib/Utf8/Utf8.cpp" -o "$BUILD/reader_fallback_font_tests"

"$BUILD/reader_fallback_font_tests"
