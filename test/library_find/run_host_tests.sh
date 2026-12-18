#!/usr/bin/env bash
# Host tests for the Library's Find (7a-16): Project Gutenberg's catalogue read and asked
# (src/crossfade/library/GutenbergCatalog.cpp) against the catalogue's real answers in fixtures/, on the firmware's own
# expat (lib/expat), the Library's fold and author key (lib/LibraryIndex/LibraryText.cpp) and the OPDS browser's file
# names (src/util/OpdsFilename.cpp). clang++ with ASan + UBSan and the googletest stand-in from
# test/audio_core/gtest_shim; no cmake, no PlatformIO.
#
#   test/library_find/run_host_tests.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
SHIM="${GTEST_SHIM_DIR:-$ROOT/test/audio_core/gtest_shim}"
BUILD="${BUILD_DIR:-${TMPDIR:-/tmp}/library_find_host_build}"
CXX="${CXX:-clang++}"
CC="${CC:-clang}"
mkdir -p "$BUILD"

SAN="-fsanitize=address,undefined -fno-omit-frame-pointer"
EXPAT="$ROOT/lib/expat"
for f in "$EXPAT"/xmlparse.c "$EXPAT"/xmlrole.c "$EXPAT"/xmltok.c; do
  "$CC" -std=gnu11 -O1 -g -w -fsanitize=address -fno-omit-frame-pointer -DXML_GE=0 -DXML_CONTEXT_BYTES=0 -I"$EXPAT" \
    -c "$f" -o "$BUILD/x_$(basename "$f" .c).o"
done

FLAGS="-std=gnu++2a -O1 -g -Wall -Wextra $SAN -DSHIM_MAIN -I$ROOT/src -I$ROOT/src/util -I$ROOT/lib/LibraryIndex"
FLAGS="$FLAGS -I$ROOT/lib/Utf8 -I$EXPAT -I$SHIM"

"$CXX" $FLAGS -DFIXTURE_DIR="\"$HERE/fixtures\"" "$HERE/LibraryFindTest.cpp" \
  "$ROOT/src/crossfade/library/GutenbergCatalog.cpp" "$ROOT/lib/LibraryIndex/LibraryText.cpp" \
  "$ROOT/src/util/OpdsFilename.cpp" "$ROOT/src/util/StringUtils.cpp" "$ROOT/lib/Utf8/Utf8.cpp" \
  "$BUILD"/x_*.o -o "$BUILD/library_find_tests"

"$BUILD/library_find_tests"
