#!/usr/bin/env bash
# Builds lib/AudioCore and src/audio plus their host tests with clang++ (ASan + UBSan) and runs them, without
# cmake or PlatformIO.
# AAC: Espressif's library is ESP32 code and cannot run on the host. -DCROSSFADE_AAC_HOST_TEST=1 leaves
# AacCodecEspressif.cpp out and test/audio_core/AacCodecDouble.cpp supplies a stand-in AacCodec (a fixed pattern of
# the right frame size), so the MP4 container, sample cursor and seek code run here; decoded audio is not tested.
# The tests are written against googletest macros; GTEST_SHIM_DIR points at a directory holding gtest/gtest.h
# (a minimal stand-in, by default test/audio_core/gtest_shim) so no googletest checkout is needed. With the real googletest use the CMake target instead.
#
#   test/audio_core/run_host_tests.sh            # build and run
#   BUILD_DIR=/some/dir ./run_host_tests.sh      # keep objects between runs (default: a per-user temp dir)
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
LIB="$ROOT/lib/AudioCore/src"
SHIM="${GTEST_SHIM_DIR:-$HERE/gtest_shim}"  # the in-repo stand-in (gtest_shim/gtest/gtest.h) unless one is given
BUILD="${BUILD_DIR:-${TMPDIR:-/tmp}/audio_core_host_build}"
CXX="${CXX:-clang++}"
CC="${CC:-clang}"
mkdir -p "$BUILD"

SAN="-fsanitize=address,undefined -fno-omit-frame-pointer"
CXXFLAGS="-std=gnu++2a -O1 -g -Wall -Wextra $SAN -I$LIB -I$SHIM -fno-exceptions -fno-rtti -DCROSSFADE_AAC_HOST_TEST=1"
# Vendored C (Sonic) and the vendored single-header libraries are third-party: ASan only, warnings off.
VENDOR_C="-std=gnu11 -O1 -g -w -fsanitize=address -fno-omit-frame-pointer -I$LIB"

objs=()
build_one() {  # src obj flags...
  local src="$1" obj="$2"; shift 2
  if [ ! -f "$obj" ] || [ "$src" -nt "$obj" ] || [ -n "$(find "$LIB" -name '*.h' -newer "$obj" -print -quit)" ]; then
    "$@" -c "$src" -o "$obj"
  fi
  objs+=("$obj")
}

for f in "$LIB"/*.cpp; do
  b="$(basename "$f" .cpp)"
  case "$b" in
    Mp3Decoder|FlacDecoder) # include the vendored single headers: third-party warnings off, ASan only
      build_one "$f" "$BUILD/$b.o" $CXX -std=gnu++2a -O1 -g -w -fsanitize=address -fno-omit-frame-pointer -I"$LIB" -fno-exceptions -fno-rtti -DCROSSFADE_AAC_HOST_TEST=1 ;;
    *) build_one "$f" "$BUILD/$b.o" $CXX $CXXFLAGS ;;
  esac
done
for f in "$LIB"/vendor/sonic/sonic.c; do
  build_one "$f" "$BUILD/v_$(basename "$f" .c).o" $CC $VENDOR_C
done
# expat (lib/expat, the firmware's own copy) for the podcast feed parser, with the firmware's settings.
EXPAT="$ROOT/lib/expat"
for f in "$EXPAT"/xmlparse.c "$EXPAT"/xmlrole.c "$EXPAT"/xmltok.c; do
  build_one "$f" "$BUILD/x_$(basename "$f" .c).o" $CC -std=gnu11 -O1 -g -w -fsanitize=address -fno-omit-frame-pointer -DXML_GE=0 -DXML_CONTEXT_BYTES=0 -I"$EXPAT"
done

# Bluetooth LE Audio (CROSSFADE_AUDIO_LE): on by default here, as in the picco build. LE=0 builds and runs the
# wired-audio configuration instead (AudioOutputNoLe.cpp, no liblc3, no LeAudioTest).
LE="${LE:-1}"
LC3="$ROOT/lib/liblc3"
if [ "$LE" = 1 ]; then
  # Google liblc3 (lib/liblc3, vendored unchanged): the earbuds' LC3 encoder, third-party like the above.
  for f in "$LC3"/src/*.c; do
    build_one "$f" "$BUILD/lc3_$(basename "$f" .c).o" $CC -std=gnu11 -O1 -g -w -fsanitize=address -fno-omit-frame-pointer -I"$LC3/include"
  done
fi

# Test sources (exceptions stay on in tests: the shim uses them for ASSERT_*).
tests=()
for f in "$HERE"/*.cpp; do
  b="$(basename "$f" .cpp)"
  obj="$BUILD/t_$b.o"
  if [ ! -f "$obj" ] || [ "$f" -nt "$obj" ] || [ -n "$(find "$LIB" "$HERE" -name '*.h' -newer "$obj" -print -quit)" ]; then
    $CXX -std=gnu++2a -O1 -g -Wall -Wextra $SAN -I"$LIB" -I"$SHIM" -I"$HERE" -I"$ROOT/src" -DCROSSFADE_AAC_HOST_TEST=1 -DAUDIO_FIXTURE_DIR="\"$HERE/fixtures\"" -c "$f" -o "$obj"
  fi
  tests+=("$obj")
done

# src/audio (the engine, the output's feeder and pretend earphones, the player and the libraries), built
# for the host (-DSIMULATOR: no USB host, the earphones are a stand-in) against test/audio_engine/stubs: a
# clock the tests move by hand and an SD card in memory. Its tests live in test/audio_engine and run in the
# same binary.
ENGINE="$ROOT/test/audio_engine"
ENGINE_FLAGS="-std=gnu++2a -O1 -g -Wall -Wextra $SAN -DSIMULATOR -DCROSSFADE_AUDIO=1 -DCROSSFADE_AAC_HOST_TEST=1 -DCROSSFADE_AUDIO_LE=$LE -I$ENGINE/stubs -I$ENGINE -I$ROOT/src -I$ROOT/src/audio -I$LIB -I$ROOT/lib/Memory -I$LC3/include -I$SHIM -I$HERE -I$EXPAT"
if [ "$LE" = 1 ]; then
  LE_SOURCES="$ROOT/src/audio/AudioOutputLe.cpp $ROOT/src/audio/LeAudioStream.cpp $ROOT/src/audio/LeNullLink.cpp $ROOT/src/audio/LeLc3.cpp"
else
  LE_SOURCES="$ROOT/src/audio/AudioOutputNoLe.cpp"
fi
engine_dirty() {  # obj: true when any header it may include is newer
  [ -n "$(find "$LIB" "$ROOT/src/audio" "$ROOT/src/apps/AppStorage.h" "$ENGINE" "$HERE" -name '*.h' -newer "$1" -print -quit)" ]
}
for f in "$ROOT"/src/audio/AudioEngine.cpp "$ROOT"/src/audio/AudioOutput.cpp "$ROOT"/src/audio/AudioPlayer.cpp \
         "$ROOT"/src/audio/AudioLog.cpp "$ROOT"/src/audio/AudioSettings.cpp "$ROOT"/src/audio/BookLibrary.cpp \
         "$ROOT"/src/audio/MusicLibrary.cpp "$ROOT"/src/audio/PodcastFeed.cpp "$ROOT"/src/audio/PodcastLibrary.cpp \
         "$ROOT"/src/audio/RecentAudio.cpp "$ROOT"/src/audio/AdtsStreamDecoder.cpp $LE_SOURCES \
         "$ROOT"/src/apps/AppStorage.cpp "$ENGINE"/HostStorage.cpp; do
  obj="$BUILD/e${LE}_$(basename "$f" .cpp).o"
  if [ ! -f "$obj" ] || [ "$f" -nt "$obj" ] || engine_dirty "$obj"; then
    $CXX $ENGINE_FLAGS -fno-exceptions -fno-rtti -c "$f" -o "$obj"
  fi
  objs+=("$obj")
done
for f in "$ENGINE"/*Test.cpp; do
  if [ "$LE" != 1 ] && [ "$(basename "$f")" = LeAudioTest.cpp ]; then continue; fi
  obj="$BUILD/et${LE}_$(basename "$f" .cpp).o"
  if [ ! -f "$obj" ] || [ "$f" -nt "$obj" ] || engine_dirty "$obj"; then
    $CXX $ENGINE_FLAGS -DAUDIO_FIXTURE_DIR="\"$HERE/fixtures\"" -c "$f" -o "$obj"
  fi
  tests+=("$obj")
done

# The shim defines main() only when asked (the real googletest links gtest_main instead).
printf '#define SHIM_MAIN\n#include <gtest/gtest.h>\n' > "$BUILD/shim_main.cpp"
$CXX -std=gnu++2a -O1 -I"$SHIM" -c "$BUILD/shim_main.cpp" -o "$BUILD/shim_main.o"
tests+=("$BUILD/shim_main.o")

$CXX $SAN -o "$BUILD/audio_core_tests_le$LE" "${tests[@]}" "${objs[@]}" -lpthread
exec "$BUILD/audio_core_tests_le$LE"
