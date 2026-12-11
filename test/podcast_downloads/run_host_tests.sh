#!/usr/bin/env bash
# Host tests for the Podcasts app's Downloading group (src/apps/podcasts/DownloadList.h): taps, the X, the Wi-Fi
# session, the player, leaving and opening the app, the full group and the copy on the card. clang++ with ASan +
# UBSan and the googletest stand-in from test/audio_core/gtest_shim; no cmake, no PlatformIO.
#
#   test/podcast_downloads/run_host_tests.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
SHIM="${GTEST_SHIM_DIR:-$ROOT/test/audio_core/gtest_shim}"
BUILD="${BUILD_DIR:-${TMPDIR:-/tmp}/podcast_downloads_host_build}"
CXX="${CXX:-clang++}"
mkdir -p "$BUILD"

SAN="-fsanitize=address,undefined -fno-omit-frame-pointer"
FLAGS="-std=gnu++2a -O1 -g -Wall -Wextra $SAN -DCF_HOST_TEST -DSHIM_MAIN -I$ROOT/src -I$SHIM"

"$CXX" $FLAGS "$HERE/PodcastDownloadsTest.cpp" -o "$BUILD/podcast_downloads_tests"

"$BUILD/podcast_downloads_tests"
