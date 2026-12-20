#!/usr/bin/env bash
# Host tests for the games' rules (src/apps/{checkers,chess,solitaire,crossword,wordsearch}): Klondike, checkers,
# the chess engine, the crossword bank parser and the word search generator, against the shipped puzzle bank, and the
# keys alone (GameKeys.h: the cursors and the ring on the menus, lists and dialogs).
# clang++ with ASan + UBSan and the googletest stand-in from test/audio_core/gtest_shim; no cmake, no PlatformIO.
#
#   test/apps_games/run_host_tests.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
SHIM="${GTEST_SHIM_DIR:-$ROOT/test/audio_core/gtest_shim}"
BUILD="${BUILD_DIR:-${TMPDIR:-/tmp}/apps_games_host_build}"
CXX="${CXX:-clang++}"
mkdir -p "$BUILD"

SAN="-fsanitize=address,undefined -fno-omit-frame-pointer"
FLAGS="-std=gnu++2a -O1 -g -Wall -Wextra $SAN -DCROSSFADE_AUDIO=1 -I$ROOT/src -I$SHIM"

# The stand-in's main() goes into one translation unit only (SHIM_MAIN).
objs=()
build_one() {  # source flags...
  local src="$1"; shift
  local obj="$BUILD/$(basename "$src" .cpp).o"
  "$CXX" $FLAGS "$@" -c "$src" -o "$obj"
  objs+=("$obj")
}
build_one "$HERE/KlondikeTest.cpp" -DSHIM_MAIN
build_one "$HERE/CheckersRulesTest.cpp"
build_one "$HERE/ChessEngineTest.cpp"
build_one "$HERE/CrosswordTest.cpp" -DCROSSWORD_BANK="\"$ROOT/src/apps/crossword/puzzles.txt\""
build_one "$HERE/WordSearchTest.cpp"
build_one "$HERE/GameKeysTest.cpp"
build_one "$ROOT/src/apps/chess/ChessEngine.cpp"

"$CXX" $SAN "${objs[@]}" -o "$BUILD/apps_games_tests"
"$BUILD/apps_games_tests"
