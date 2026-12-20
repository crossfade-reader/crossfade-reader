#!/usr/bin/env bash
# Host tests for the Cosmos data layer: lib/Cosmos (the weather, place, air, arrival and personal-reading parsers, the
# transit systems' table, station lists and readers, against saved real answers in test/cosmos/transit, the
# ephemeris and sky cache and the reading's summary, ported from WriteInk) and the pure parts
# of src/crossfade/cosmos (settings and cache files, the refresh rules, the snapshot the Home tiles read), with the
# Transit tile's own reckoning (src/crossfade/home/CfTilePlans) for the path from a saved answer to what a tile says.
# clang++ with ASan + UBSan, the googletest stand-in from test/audio_core/gtest_shim; no cmake, no PlatformIO.
#
#   test/cosmos/run_host_tests.sh             # build and run
#   test/cosmos/run_host_tests.sh Weather     # only the tests whose "Suite.Name" contains "Weather"
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
SHIM="${GTEST_SHIM_DIR:-$ROOT/test/audio_core/gtest_shim}"
BUILD="${BUILD_DIR:-${TMPDIR:-/tmp}/cosmos_host_build}"
CXX="${CXX:-clang++}"
CC="${CC:-clang}"
mkdir -p "$BUILD"

COSMOS="$ROOT/lib/Cosmos"
JSON="$ROOT/freeink-sdk/libs/network/JsonSax"
SAN="-fsanitize=address,undefined -fno-omit-frame-pointer"
DEFS="-DASTRONOMY_ENGINE_WHOLE_SECOND -DASTRONOMY_ENGINE_NO_ECLIPSE_DURATIONS -DCF_HOST_TEST"
# The translations (the horoscope vocabulary of src/crossfade/cosmos/CosmosVocab), generated as the firmware build
# does, into the build directory beside a copy of lib/I18n's code (so a firmware build's own generated files in
# lib/I18n, stripped of the keys it does not use, are never picked up); regenerated when a translation, lib/I18n's
# code or the generator changes.
I18N="$BUILD/i18n"
mkdir -p "$I18N"
if [ ! -f "$I18N/I18nStrings.cpp" ] || [ -n "$(find "$ROOT/lib/I18n/translations" "$ROOT/lib/I18n/I18n.h" "$ROOT/lib/I18n/I18n.cpp" "$ROOT/scripts/gen_i18n.py" -newer "$I18N/I18nStrings.cpp" -print -quit)" ]; then
  mkdir -p "$I18N/new"
  python3 "$ROOT/scripts/gen_i18n.py" "$ROOT/lib/I18n/translations" "$I18N/new" >"$I18N/gen.log" 2>&1 || { cat "$I18N/gen.log"; exit 1; }
  cp "$ROOT/lib/I18n/I18n.h" "$ROOT/lib/I18n/I18n.cpp" "$I18N/new/"
  # Only what changed is copied, so new words alone do not rebuild everything that includes the keys.
  for f in "$I18N"/new/*; do cmp -s "$f" "$I18N/$(basename "$f")" || cp "$f" "$I18N/"; done
  touch "$I18N/I18nStrings.cpp"
fi
CXXFLAGS="-std=gnu++2a -O1 -g -Wall -Wextra $SAN $DEFS -I$COSMOS -I$JSON/include -I$ROOT/src -I$I18N -I$SHIM"

objs=()
build_one() {  # src obj compiler flags...: rebuilt when it or any header it may include is newer
  local src="$1" obj="$2"; shift 2
  if [ ! -f "$obj" ] || [ "$src" -nt "$obj" ] || [ -n "$(find "$COSMOS" "$ROOT/src/crossfade/cosmos" "$ROOT/src/crossfade/home/CfTilePlans.h" "$HERE" "$I18N" -name '*.h' -newer "$obj" -print -quit)" ]; then
    "$@" -c "$src" -o "$obj"
  fi
  objs+=("$obj")
}

# Astronomy Engine (third-party, MIT, one 480 KB file): warnings off, ASan only, as the other vendored C in the tree;
# rebuilt only when it changes.
ASTRO="$COSMOS/third_party/astronomy"
if [ ! -f "$BUILD/astronomy.o" ] || [ "$ASTRO/astronomy.c" -nt "$BUILD/astronomy.o" ] || [ "$ASTRO/astronomy.h" -nt "$BUILD/astronomy.o" ]; then
  $CC -std=gnu11 -O1 -g -w -fsanitize=address -fno-omit-frame-pointer $DEFS -c "$ASTRO/astronomy.c" -o "$BUILD/astronomy.o"
fi
objs+=("$BUILD/astronomy.o")
build_one "$JSON/src/StreamingJsonParser.cpp" "$BUILD/StreamingJsonParser.o" $CXX $CXXFLAGS
for f in "$COSMOS"/*.cpp; do
  build_one "$f" "$BUILD/$(basename "$f" .cpp).o" $CXX $CXXFLAGS
done
# The pure halves of src/crossfade/cosmos (no Arduino, no SD card).
for f in "$ROOT"/src/crossfade/cosmos/CosmosText.cpp "$ROOT"/src/crossfade/cosmos/CosmosRules.cpp \
         "$ROOT"/src/crossfade/cosmos/CosmosSnapshot.cpp "$ROOT"/src/crossfade/cosmos/CosmosStations.cpp \
         "$ROOT"/src/crossfade/cosmos/TransitSetupPlan.cpp "$ROOT"/src/crossfade/cosmos/CosmosVocab.cpp \
         "$ROOT"/src/crossfade/home/CfTilePlans.cpp; do
  [ -f "$f" ] && build_one "$f" "$BUILD/cf_$(basename "$f" .cpp).o" $CXX $CXXFLAGS
done
build_one "$I18N/I18n.cpp" "$BUILD/I18n.o" $CXX $CXXFLAGS
build_one "$I18N/I18nStrings.cpp" "$BUILD/I18nStrings.o" $CXX $CXXFLAGS

for f in "$HERE"/*Test.cpp; do
  build_one "$f" "$BUILD/t_$(basename "$f" .cpp).o" $CXX $CXXFLAGS -I"$HERE" -DCOSMOS_TEST_DIR="\"$HERE\""
done

# The shim defines main() only when asked (the real googletest links gtest_main instead).
printf '#define SHIM_MAIN\n#include <gtest/gtest.h>\n' > "$BUILD/shim_main.cpp"
$CXX -std=gnu++2a -O1 -I"$SHIM" -c "$BUILD/shim_main.cpp" -o "$BUILD/shim_main.o"

$CXX $SAN -o "$BUILD/cosmos_tests" "${objs[@]}" "$BUILD/shim_main.o"
exec "$BUILD/cosmos_tests" "$@"
