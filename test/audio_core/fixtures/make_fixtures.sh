#!/usr/bin/env bash
# Regenerates the AudioCore test fixtures (macOS: needs afconvert, sips and python3 with the lameenc wheel).
#
#   test/audio_core/fixtures/make_fixtures.sh [venv-dir]
#
# The venv (default: $TMPDIR/audiocore-fixture-venv) is created on first use and gets `pip install lameenc`.
# ffmpeg is not needed. Output goes next to this script.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
VENV="${1:-${TMPDIR:-/tmp}/audiocore-fixture-venv}"
if [ ! -x "$VENV/bin/python" ]; then
  python3 -m venv "$VENV"
  "$VENV/bin/pip" install -q lameenc
fi
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
"$VENV/bin/python" "$HERE/make_fixtures.py" "$HERE" "$TMP"
