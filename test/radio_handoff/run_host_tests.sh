#!/usr/bin/env bash
# Host tests for what the radio's reader task and the main task share (src/radio/RadioHandoff.h), for when the
# reader may do something besides reading the station (src/radio/RadioExtras.h, 7a-11), for the addresses it asks
# for and a station's piece numbers (src/radio/RadioHls.h, 7a-13), and for the AAC decoder's fall back to plain decode
# when the earphones keep running dry (src/audio/AacDryRule.h, 7a-13), and for downloads to the card on the radio's
# network code (src/radio/CardRules.h, 7a-15), and for a download's fast mode and its time left
# (src/radio/DownloadRules.h, 7a-18), and for a station logo that is an ICO (src/radio/IcoPicture.h, 7a-19), and for a direct station opened again (src/radio/RadioSplice.h, 7a-28). clang++ with ASan + UBSan and the googletest
# stand-in from test/audio_core/gtest_shim; no cmake, no PlatformIO.
#
#   test/radio_handoff/run_host_tests.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
SHIM="${GTEST_SHIM_DIR:-$ROOT/test/audio_core/gtest_shim}"
BUILD="${BUILD_DIR:-${TMPDIR:-/tmp}/radio_handoff_host_build}"
CXX="${CXX:-clang++}"
mkdir -p "$BUILD"

SAN="-fsanitize=address,undefined -fno-omit-frame-pointer"
FLAGS="-std=gnu++2a -O1 -g -Wall -Wextra $SAN -DSHIM_MAIN -I$ROOT/src -I$SHIM"

"$CXX" $FLAGS "$HERE/RadioHandoffTest.cpp" -o "$BUILD/radio_handoff_tests"
"$CXX" $FLAGS "$HERE/RadioExtrasTest.cpp" -o "$BUILD/radio_extras_tests"
"$CXX" $FLAGS "$HERE/RadioHlsTest.cpp" -o "$BUILD/radio_hls_tests"
"$CXX" $FLAGS "$HERE/AacDryRuleTest.cpp" -o "$BUILD/aac_dry_rule_tests"
"$CXX" $FLAGS "$HERE/CardRulesTest.cpp" -o "$BUILD/card_rules_tests"
"$CXX" $FLAGS "$HERE/DownloadRulesTest.cpp" -o "$BUILD/download_rules_tests"
"$CXX" $FLAGS "$HERE/IcoPictureTest.cpp" -o "$BUILD/ico_picture_tests"
# 7a-28: a direct station opened again goes on where the ring left off (src/radio/RadioSplice.h; fixtures/: two real
# captures cut to what the match needs)
"$CXX" $FLAGS "$HERE/RadioSpliceTest.cpp" -o "$BUILD/radio_splice_tests"

"$BUILD/radio_handoff_tests"
"$BUILD/radio_extras_tests"
"$BUILD/radio_hls_tests"
"$BUILD/aac_dry_rule_tests"
"$BUILD/card_rules_tests"
"$BUILD/download_rules_tests"
"$BUILD/ico_picture_tests"
"$BUILD/radio_splice_tests"
