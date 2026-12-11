#!/usr/bin/env bash
# Host tests for the JPEG to BMP converter (lib/JpegToBmpConverter) on the paths the cover thumbnails take: built
# against the simulator's JPEGDEC stand-in (sim/host/src/JPEGDEC.h, decoding with stb_image), and against the real
# bitbank2/JPEGDEC when its source is on this machine (JPEGDEC_DIR, else a PlatformIO libdeps copy; nothing is
# downloaded: without one that half is skipped and says so). clang++ with ASan + UBSan, the googletest stand-in from
# test/audio_core/gtest_shim; no cmake, no PlatformIO.
#
#   test/jpeg_bmp/run_host_tests.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
SHIM="${GTEST_SHIM_DIR:-$ROOT/test/audio_core/gtest_shim}"
BUILD="${BUILD_DIR:-${TMPDIR:-/tmp}/jpeg_bmp_host_build}"
CXX="${CXX:-clang++}"
mkdir -p "$BUILD"

SAN="-fsanitize=address,undefined -fno-omit-frame-pointer"
BASE="-std=gnu++2a -O1 -g"
FLAGS="$BASE $SAN -DSHIM_MAIN -DFIXTURES=\"$HERE/fixtures\" -I$SHIM -I$HERE/stubs"
FLAGS="$FLAGS -I$ROOT/lib/JpegToBmpConverter -I$ROOT/lib/GfxRenderer -I$ROOT/lib/Memory"
SRC=("$HERE/JpegBmpTest.cpp" "$ROOT/lib/JpegToBmpConverter/JpegToBmpConverter.cpp"
     "$ROOT/lib/GfxRenderer/BmpStreamWriter.cpp" "$ROOT/lib/GfxRenderer/BitmapHelpers.cpp")

# The simulator's stand-in: the stubs come first, so only JPEGDEC.h (and what it includes) is taken from sim/host/src.
echo "== JPEGDEC: the simulator's stand-in"
"$CXX" $FLAGS -I"$ROOT/sim/host/src" "${SRC[@]}" "$ROOT/sim/host/src/SimulatorImageDecode.cpp" \
  -o "$BUILD/jpeg_bmp_tests_sim"
"$BUILD/jpeg_bmp_tests_sim"

REAL="${JPEGDEC_DIR:-}"
if [ -z "$REAL" ]; then
  for d in "$ROOT"/.pio/libdeps/*/JPEGDEC/src; do
    [ -f "$d/JPEGDEC.cpp" ] && REAL="$d" && break
  done
fi
if [ -z "$REAL" ] || [ ! -f "$REAL/JPEGDEC.cpp" ]; then
  echo "== JPEGDEC: the real decoder's source is not here (set JPEGDEC_DIR): skipped"
  exit 0
fi
echo "== JPEGDEC: $REAL"
# The decoder itself with ASan only: it reads its bit buffer through unaligned 64-bit loads and shifts by negative
# amounts in its Huffman tables on purpose, which UBSan reports as it is third-party code it cannot change.
"$CXX" $BASE -fsanitize=address -fno-omit-frame-pointer -I"$REAL" -Wno-everything -c "$REAL/JPEGDEC.cpp" \
  -o "$BUILD/JPEGDEC.o"
"$CXX" $FLAGS -I"$REAL" "${SRC[@]}" "$BUILD/JPEGDEC.o" -o "$BUILD/jpeg_bmp_tests_real"
"$BUILD/jpeg_bmp_tests_real"
