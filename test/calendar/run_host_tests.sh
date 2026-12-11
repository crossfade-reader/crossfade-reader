#!/usr/bin/env bash
# Host tests for the calendar: lib/Calendar (the streaming .ics parser, recurrence rules, time zones, the
# subscriptions file and the agenda queries). clang++ with ASan + UBSan and the googletest stand-in from
# test/audio_core/gtest_shim; no cmake, no PlatformIO (as test/cosmos).
#
#   test/calendar/run_host_tests.sh            # build and run
#   test/calendar/run_host_tests.sh Recur      # only the tests whose "Suite.Name" contains "Recur"
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
SHIM="${GTEST_SHIM_DIR:-$ROOT/test/audio_core/gtest_shim}"
BUILD="${BUILD_DIR:-${TMPDIR:-/tmp}/calendar_host_build}"
CXX="${CXX:-clang++}"
mkdir -p "$BUILD"

CAL="$ROOT/lib/Calendar"
SAN="-fsanitize=address,undefined -fno-omit-frame-pointer"
CXXFLAGS="-std=gnu++2a -O1 -g -Wall -Wextra $SAN -DCF_HOST_TEST -I$CAL -I$SHIM"

objs=()
build_one() {  # src obj: rebuilt when it or any header it may include is newer
  local src="$1" obj="$2"
  if [ ! -f "$obj" ] || [ "$src" -nt "$obj" ] || [ -n "$(find "$CAL" "$HERE" -name '*.h' -newer "$obj" -print -quit)" ]; then
    $CXX $CXXFLAGS -I"$HERE" -DCALENDAR_TEST_DIR="\"$HERE\"" -c "$src" -o "$obj"
  fi
  objs+=("$obj")
}

for f in "$CAL"/*.cpp; do build_one "$f" "$BUILD/$(basename "$f" .cpp).o"; done
for f in "$HERE"/*Test.cpp; do build_one "$f" "$BUILD/t_$(basename "$f" .cpp).o"; done

# The shim defines main() only when asked (the real googletest links gtest_main instead).
printf '#define SHIM_MAIN\n#include <gtest/gtest.h>\n' > "$BUILD/shim_main.cpp"
$CXX -std=gnu++2a -O1 -I"$SHIM" -c "$BUILD/shim_main.cpp" -o "$BUILD/shim_main.o"

$CXX $SAN -o "$BUILD/calendar_tests" "${objs[@]}" "$BUILD/shim_main.o"
exec "$BUILD/calendar_tests" "$@"
