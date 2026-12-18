#!/usr/bin/env bash
# Host tests for Audiobooks' Find (7a-17): LibriVox's catalogue read and asked (src/apps/audiobooks/LibriVox.cpp)
# against the catalogue's real answers in fixtures/, on the SDK's streaming JSON parser
# (freeink-sdk/libs/network/JsonSax) and the Library's fold and author key (lib/LibraryIndex/LibraryText.cpp); the
# names a download writes on the card and its chapter list (src/audio/BookChapterList.h); the download queue's rules
# (src/apps/audiobooks/DownloadQueue.h). clang++ with ASan + UBSan and the googletest stand-in from
# test/audio_core/gtest_shim; no cmake, no PlatformIO.
#
#   test/audiobooks_find/run_host_tests.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
SHIM="${GTEST_SHIM_DIR:-$ROOT/test/audio_core/gtest_shim}"
BUILD="${BUILD_DIR:-${TMPDIR:-/tmp}/audiobooks_find_host_build}"
CXX="${CXX:-clang++}"
mkdir -p "$BUILD"

SAN="-fsanitize=address,undefined -fno-omit-frame-pointer"
JSON="$ROOT/freeink-sdk/libs/network/JsonSax"
FLAGS="-std=gnu++2a -O1 -g -Wall -Wextra $SAN -DSHIM_MAIN -I$ROOT/src -I$ROOT/src/apps/audiobooks"
FLAGS="$FLAGS -I$ROOT/lib/LibraryIndex -I$ROOT/lib/Utf8 -I$JSON/include -I$SHIM"

"$CXX" $FLAGS -DFIXTURE_DIR="\"$HERE/fixtures\"" "$HERE/AudiobooksFindTest.cpp" \
  "$ROOT/src/apps/audiobooks/LibriVox.cpp" "$ROOT/lib/LibraryIndex/LibraryText.cpp" "$ROOT/lib/Utf8/Utf8.cpp" \
  "$JSON/src/StreamingJsonParser.cpp" -o "$BUILD/audiobooks_find_tests"

"$BUILD/audiobooks_find_tests"
