#!/usr/bin/env bash
# Host tests for lib/I18n's lookup (I18n::get) over the tables scripts/gen_i18n.py generates, built twice: from the
# real translations (every string of every language) and from a made-up set whose blobs pass 65,534 bytes
# (make_large_set.py: strings past offset 0x7FFF, missing ones falling back to English). clang++ with ASan + UBSan and
# the googletest stand-in from test/audio_core/gtest_shim; no cmake, no PlatformIO (as test/cosmos).
#
#   test/i18n/run_host_tests.sh             # build and run both
#   test/i18n/run_host_tests.sh LargeSet    # only the tests whose "Suite.Name" contains "LargeSet"
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
SHIM="${GTEST_SHIM_DIR:-$ROOT/test/audio_core/gtest_shim}"
BUILD="${BUILD_DIR:-${TMPDIR:-/tmp}/i18n_host_build}"
CXX="${CXX:-clang++}"
SAN="-fsanitize=address,undefined -fno-omit-frame-pointer"
mkdir -p "$BUILD"

# The shim defines main() only when asked (the real googletest links gtest_main instead).
printf '#define SHIM_MAIN\n#include <gtest/gtest.h>\n' > "$BUILD/shim_main.cpp"
$CXX -std=gnu++2a -O1 -I"$SHIM" -c "$BUILD/shim_main.cpp" -o "$BUILD/shim_main.o"

# build_set <name> <translations dir> [extra flags]: the tables generated from that set (in the build directory, from
# there, so the generator finds no src/ or lib/ to strip keys by), lib/I18n's code, the test; then runs it.
build_set() {
  local name="$1" translations="$2"
  shift 2
  local out="$BUILD/$name"
  rm -rf "$out"
  mkdir -p "$out"
  (cd "$out" && python3 "$ROOT/scripts/gen_i18n.py" "$translations" "$out" >"$out/gen.log" 2>&1) || {
    cat "$out/gen.log"
    exit 1
  }
  cp "$ROOT/lib/I18n/I18n.h" "$ROOT/lib/I18n/I18n.cpp" "$out/"
  local flags="-std=gnu++2a -O1 -g -Wall -Wextra $SAN -I$out -I$SHIM -DI18N_TRANSLATIONS_DIR=\"$translations\" $*"
  $CXX $flags -c "$out/I18n.cpp" -o "$out/I18n.o"
  $CXX $flags -c "$out/I18nStrings.cpp" -o "$out/I18nStrings.o"
  $CXX $flags -c "$HERE/I18nLookupTest.cpp" -o "$out/I18nLookupTest.o"
  $CXX $SAN -o "$out/i18n_tests" "$out/I18n.o" "$out/I18nStrings.o" "$out/I18nLookupTest.o" "$BUILD/shim_main.o"
  echo "== $name"
  if [ -n "$FILTER" ]; then "$out/i18n_tests" "$FILTER"; else "$out/i18n_tests"; fi
}

FILTER="${1:-}"
build_set real "$ROOT/lib/I18n/translations"
python3 "$HERE/make_large_set.py" "$BUILD/large-translations"
build_set large "$BUILD/large-translations" -DI18N_LARGE_SET
