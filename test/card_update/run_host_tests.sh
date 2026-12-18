#!/usr/bin/env bash
# Host tests for an update by way of the SD card (src/network/CardUpdatePlan.h): the checksum list, the image
# walk and board tag, the job, attempt and result files, the installer's decision and the app's boot report. clang++
# with ASan + UBSan and the googletest stand-in from test/audio_core/gtest_shim; no cmake, no PlatformIO.
#
#   test/card_update/run_host_tests.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
SHIM="${GTEST_SHIM_DIR:-$ROOT/test/audio_core/gtest_shim}"
BUILD="${BUILD_DIR:-${TMPDIR:-/tmp}/card_update_host_build}"
CXX="${CXX:-clang++}"
mkdir -p "$BUILD"

SAN="-fsanitize=address,undefined -fno-omit-frame-pointer"
FLAGS="-std=gnu++2a -O1 -g -Wall -Wextra $SAN -DSHIM_MAIN -I$ROOT/src -I$SHIM"

"$CXX" $FLAGS "$HERE/CardUpdateTest.cpp" -o "$BUILD/card_update_tests"

"$BUILD/card_update_tests"

# The release parser's checksum-list asset (lib/JsonParser), with the same stand-in (which has no SUCCEED()).
"$CXX" $FLAGS -D'SUCCEED()=(void)0' -I"$ROOT" -I"$ROOT/lib/JsonParser" -I"$ROOT/freeink-sdk/libs/network/JsonSax/include" \
  "$ROOT/test/release_json_parser/ReleaseJsonParserTest.cpp" "$ROOT/lib/JsonParser/ReleaseJsonParser.cpp" \
  "$ROOT/freeink-sdk/libs/network/JsonSax/src/StreamingJsonParser.cpp" -o "$BUILD/release_json_parser_tests"

"$BUILD/release_json_parser_tests"
