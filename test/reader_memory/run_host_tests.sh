#!/usr/bin/env bash
# Host tests for 5i's reader memory work: the background build's pacing next to audio
# (src/activities/reader/BackgroundIndexPolicy.h), psram::ScopeTable (lib/Memory/PsramAlloc.h), the routed build of
# PsramAlloc.h with src/PsramNew.cpp, and the switch's guard (lib/Memory/PsramSwitch.h). clang++ with
# ASan + UBSan and the googletest stand-in from test/audio_core/gtest_shim; no cmake, no PlatformIO.
#
#   test/reader_memory/run_host_tests.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
SHIM="${GTEST_SHIM_DIR:-$ROOT/test/audio_core/gtest_shim}"
BUILD="${BUILD_DIR:-${TMPDIR:-/tmp}/reader_memory_host_build}"
CXX="${CXX:-clang++}"
mkdir -p "$BUILD"

SAN="-fsanitize=address,undefined -fno-omit-frame-pointer"
FLAGS="-std=gnu++2a -O1 -g -Wall -Wextra -Werror $SAN -DSHIM_MAIN -I$ROOT/src -I$ROOT/lib/Memory -I$SHIM"

"$CXX" $FLAGS "$HERE/ReaderMemoryTest.cpp" -o "$BUILD/reader_memory_tests"

"$BUILD/reader_memory_tests"

# The routed side, as every reader builds it (ESP_PLATFORM and BOARD_HAS_PSRAM, lib/Memory/PsramSwitch.h):
# PsramAlloc.h and src/PsramNew.cpp's operator new over two pretend heaps (esp_stubs/, PsramRoutingTest.cpp).
ROUTED="-DESP_PLATFORM -DBOARD_HAS_PSRAM -I$HERE/esp_stubs"
"$CXX" $FLAGS $ROUTED "$HERE/PsramRoutingTest.cpp" "$ROOT/src/PsramNew.cpp" -o "$BUILD/psram_routing_tests"
"$BUILD/psram_routing_tests"

# The switch is PsramSwitch.h's alone: a file that sets it itself does not compile.
if echo '#include <PsramAlloc.h>' |
  "$CXX" -std=gnu++2a -fsyntax-only -DCROSSFADE_PSRAM_INDEXING=1 -I"$ROOT/lib/Memory" -x c++ - 2>"$BUILD/switch.txt"; then
  echo "FAIL: PsramAlloc.h took a CROSSFADE_PSRAM_INDEXING set elsewhere"
  exit 1
fi
grep -q "decided in lib/Memory/PsramSwitch.h only" "$BUILD/switch.txt" || {
  cat "$BUILD/switch.txt"
  exit 1
}
echo "PASS: a CROSSFADE_PSRAM_INDEXING set outside PsramSwitch.h is refused"
