#!/usr/bin/env bash
# Builds and runs the host tests of lib/Serialization/WriteMemo.h (the "no card write when nothing changed" memo
# behind PersistableStoreBase::writeDocToFile) and of src/util/BookProgressCache.h (Home's remembered reading
# percents) with clang++ (ASan + UBSan), without cmake or PlatformIO.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
SHIM="${GTEST_SHIM_DIR:-$ROOT/test/audio_core/gtest_shim}"
BUILD="${BUILD_DIR:-${TMPDIR:-/tmp}/store_memo_host_build}"
CXX="${CXX:-clang++}"
mkdir -p "$BUILD"

SAN="-fsanitize=address,undefined -fno-omit-frame-pointer"
FLAGS="-std=gnu++2a -O1 -g -Wall -Wextra -Werror $SAN -DSHIM_MAIN -I$ROOT/lib/Serialization -I$ROOT/src -I$SHIM"

# One main(): the shim defines it where SHIM_MAIN is set.
"$CXX" $FLAGS -USHIM_MAIN -c "$HERE/BookProgressCacheTest.cpp" -o "$BUILD/BookProgressCacheTest.o"
"$CXX" $FLAGS "$HERE/WriteMemoTest.cpp" "$BUILD/BookProgressCacheTest.o" -o "$BUILD/store_memo_tests"

"$BUILD/store_memo_tests"
