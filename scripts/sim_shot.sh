#!/bin/sh
# Headless screenshot of the CrossFade UI on the Picco's 480x800 screen (docs/simulator.md).
#
#   scripts/sim_shot.sh <screen> <out.png>             a named screen: sim/screens/<screen>.txt
#   scripts/sim_shot.sh --script <file.txt> <out.png>  your own input script (see sim/host/src/SimShot.h)
#   scripts/sim_shot.sh --steps "tap 240 400; wait 500" <out.png>   the same, inline (';' = newline); a final
#                                                      "shot <out>" is added for you
#   scripts/sim_shot.sh --list                         the named screens
#   scripts/sim_shot.sh --build                        only (re)build the simulator
#
# Every run boots the simulator fresh on a throw-away copy of the sample SD card (sim/sd, made by
# scripts/sim_make_sd.py), so shots do not depend on earlier runs. Set SIM_KEEP=1 to keep that copy,
# SIM_WINDOW=1 to watch in a window instead of headless, SIM_SD=<dir> to use another card image,
# SIM_ENV=picco-sim-release for the release-like build (CrossFade's plain version, no test tools); SIM_ENV=x4c-sim for
# the X4 Classic (keys, no touchscreen): "key down 1500" holds a key, "open language|text-settings|library" a list.
# SIM_SIZE=<w>x<h> for another reader's screen (e.g. 552x768, 540x960; default 480x800).
# SIM_SLOW_PANEL=1 makes refreshes take about as long as the Picco's (frame 450 ms, small area 150 ms).
set -eu
HERE=$(cd "$(dirname "$0")/.." && pwd)
PIO=${PIO:-$HOME/.platformio/penv/bin/pio}
SIM_ENV=${SIM_ENV:-picco-sim}
BIN="$HERE/.pio/build/$SIM_ENV/program"

build() {
  "$PIO" run -d "$HERE" -e "$SIM_ENV" >"${TMPDIR:-/tmp}/$SIM_ENV-build.log" 2>&1 || {
    tail -40 "${TMPDIR:-/tmp}/$SIM_ENV-build.log" >&2
    echo "sim_shot: build failed (full log: ${TMPDIR:-/tmp}/$SIM_ENV-build.log)" >&2
    exit 1
  }
}

case "${1:-}" in
  --list) ls "$HERE/sim/screens" | sed 's/\.txt$//'; exit 0 ;;
  --build) build; echo "built $BIN"; exit 0 ;;
  "" | -h | --help) sed -n '2,18p' "$HERE/scripts/sim_shot.sh" | sed 's/^# \{0,1\}//'; exit 2 ;;
esac

MODE=screen
case "$1" in
  --script) MODE=script; SRC=$2; shift 2 ;;
  --steps) MODE=steps; SRC=$2; shift 2 ;;
  *) SRC=$1; shift ;;
esac
OUT=${1:?usage: sim_shot.sh <screen> <out.png>}
case "$OUT" in /*) ;; *) OUT="$PWD/$OUT" ;; esac
mkdir -p "$(dirname "$OUT")"

[ -x "$BIN" ] || build
# Rebuild when any firmware or simulator source is newer than the binary.
if [ -n "$(find "$HERE/src" "$HERE/lib" "$HERE/sim/host" "$HERE/freeink-sdk/libs" -type f \( -name '*.cpp' -o -name '*.h' -o -name '*.c' \) -newer "$BIN" -print -quit 2>/dev/null)" ]; then
  build
fi

[ -d "${SIM_SD:-$HERE/sim/sd}" ] || python3 "$HERE/scripts/sim_make_sd.py" "$HERE/sim/sd"
WORK=$(mktemp -d "${TMPDIR:-/tmp}/picco-sim.XXXXXX")
[ -n "${SIM_KEEP:-}" ] || trap 'rm -rf "$WORK"' EXIT
cp -R "${SIM_SD:-$HERE/sim/sd}" "$WORK/sd"

SCRIPT="$WORK/script.txt"
case "$MODE" in
  screen)
    [ -f "$HERE/sim/screens/$SRC.txt" ] || { echo "sim_shot: no screen '$SRC' (try --list)" >&2; exit 1; }
    sed "s|@OUT@|$OUT|g" "$HERE/sim/screens/$SRC.txt" >"$SCRIPT" ;;
  script) sed "s|@OUT@|$OUT|g" "$SRC" >"$SCRIPT" ;;
  steps) { printf '%s\n' "$SRC" | tr ';' '\n'; echo "shot $OUT"; } >"$SCRIPT" ;;
esac

rm -f "$OUT"
export SIM_SCRIPT="$SCRIPT" CROSSPOINT_SIM_SD="$WORK/sd" SIM_NOW=${SIM_NOW:-1796118060} TZ=${TZ:-UTC}
[ -n "${SIM_WINDOW:-}" ] || export SIM_HEADLESS=1
cd "$WORK"
"$BIN" >"$WORK/sim.log" 2>&1 &
PID=$!
# No `timeout` on a stock Mac: give the run SIM_TIMEOUT seconds (default 120), then stop it.
i=0
while kill -0 "$PID" 2>/dev/null && [ "$i" -lt "${SIM_TIMEOUT:-120}" ]; do sleep 1; i=$((i + 1)); done
kill "$PID" 2>/dev/null || true
wait "$PID" 2>/dev/null || true
if [ ! -s "$OUT" ]; then
  tail -30 "$WORK/sim.log" >&2
  echo "sim_shot: no screenshot written (log above; SIM_KEEP=1 keeps $WORK)" >&2
  exit 1
fi
echo "$OUT"
