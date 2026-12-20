#!/usr/bin/env bash
# Host tests for the CrossFade UI shell's pure logic (src/crossfade): carousel order, the recent ledger, settings
# pagination, the Settings > Audio card wording, the Tiles Home layout's rules, the Transit and Horoscope tiles' pages, the Calendar tile's states and picks, the weather page's pages, the front light schedule, the Index Home's shortcuts, the Device info page's words, the About card's marks, the right-to-left mirror (CfGeometry.h), the keys' focus (CfFocus.h), the audio apps' list keys (apps/audioui/ListKeys.h) and the calendar page's keys (crossfade/calendar/CalendarKeys.h). clang++ with ASan + UBSan, the googletest stand-in from
# test/audio_core/gtest_shim; no cmake, no PlatformIO.
#
#   test/crossfade_ui/run_host_tests.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
SHIM="${GTEST_SHIM_DIR:-$ROOT/test/audio_core/gtest_shim}"
BUILD="${BUILD_DIR:-${TMPDIR:-/tmp}/crossfade_ui_host_build}"
CXX="${CXX:-clang++}"
mkdir -p "$BUILD"

SAN="-fsanitize=address,undefined -fno-omit-frame-pointer"
FLAGS="-std=gnu++2a -O1 -g -Wall -Wextra $SAN -DCF_HOST_TEST -DSHIM_MAIN -I$ROOT/src -I$SHIM"

"$CXX" $FLAGS \
  "$HERE/CrossfadeUiTest.cpp" \
  "$ROOT/src/crossfade/recent/RecentMerge.cpp" \
  "$ROOT/src/crossfade/recent/RecentLedger.cpp" \
  "$ROOT/src/crossfade/recent/RecentItems.cpp" \
  "$ROOT/src/crossfade/settings/CfPaginate.cpp" \
  "$ROOT/src/crossfade/home/CfTilesLayout.cpp" \
  "$ROOT/src/crossfade/home/CfTilePlans.cpp" \
  "$ROOT/src/crossfade/home/CfCalendarTile.cpp" \
  "$ROOT/src/crossfade/home/CfWeatherPages.cpp" \
  "$ROOT/src/crossfade/light/CfLightSchedule.cpp" \
  "$ROOT/src/crossfade/home/CfIndexShortcuts.cpp" \
  "$ROOT/src/crossfade/home/CfRowWrap.cpp" \
  "$ROOT/src/crossfade/ui/CfGlyphsLine.cpp" \
  "$ROOT/src/crossfade/about/CfAboutText.cpp" \
  -o "$BUILD/crossfade_ui_tests"

"$BUILD/crossfade_ui_tests"
