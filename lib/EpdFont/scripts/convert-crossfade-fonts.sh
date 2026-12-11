#!/bin/bash
# CrossFade UI fonts: Inter 4.1 (SIL OFL 1.1, lib/EpdFont/builtinFonts/source/Inter, notice in licenses/fonts.txt).
# Built-in, 1-bit like the Ubuntu UI fonts, tabular figures (the clock and the percentages do not move). Only
# CROSSFADE_AUDIO builds include them (src/crossfade/ui/CfFonts.cpp), so other boards pay nothing.
#
# fontconvert.py renders <size> pt at 150 dpi: <size> * 150 / 72 px per em. Text below the titles comes in three
# sizes (Settings > Display > Text size). 6m: a role's point size is its 6l Medium size plus one (Small), two
# (Medium) or three (Large); the owner found 6l's text too small next to stock CrossPoint, even at Large:
#   role                     Small  Medium  Large  weight        8 pt = 16.7 px    13 pt = 27.1 px
#   small lines                8      9      10    medium        9 pt = 18.8 px    14 pt = 29.2 px
#   labels, captions           9     10      11    semibold     10 pt = 20.8 px    15 pt = 31.3 px
#   subtitles, notes, body    10     11      12    medium       11 pt = 22.9 px    16 pt = 33.3 px
#   row labels                11     12      13    semibold     12 pt = 25.0 px
#   row values                11     12      13    medium
#   row titles                12     13      14    semibold
#   card titles               13     14      15    bold
#   Home title                14     15      16    bold
# The top bar keeps 9 pt semibold at every size. Home and its quick panel on a larger screen add one more
# (CfScale.h); each ladder stops at its largest size. Medium comes in 8 to 13 pt, semibold in 8 to 14 pt, bold in
# 13 to 16 pt. Medium stands in for regular: at these sizes, 1-bit, Regular's stems (about 1.5 px) come out one or
# two pixels by turns and the text looks ragged on the panel; Medium's land on two. Page titles (16 pt) and the
# Home words (18 pt) do not change with the setting.
# The two large sizes use Inter Display, the cut a browser picks for them (font-optical-sizing: auto).
# Slimmed for the public build (the image has to fit 7.5 MB app slots on boards other than the Picco): the faces
# carry Western and Central European Latin, punctuation, currency signs and arrows, and only the letters the
# translations use of four more scripts (the lists below), so those languages look like English does:
#   Cyrillic (Russian, Ukrainian, Belarusian, Bulgarian, Kazakh) and Vietnamese: Inter itself.
#   Hebrew and Arabic/Persian (the presentation forms the shaper emits, the same list as the Ubuntu UI fonts in
#   convert-builtin-fonts.sh): Noto Sans Hebrew and Noto Sans Arabic (SIL OFL 1.1, notice in licenses/fonts.txt),
#   stacked after Inter in the same face. Noto has only Regular and Bold: Regular goes with the Medium faces, Bold
#   with the SemiBold, Bold and ExtraBold faces. Same point size as the Latin beside them.
# Greek is not carried and still falls back to the Ubuntu UI fonts at draw time (CfFonts.cpp). The text sizes carry no
# kerning tables (at 17 to 33 px, 1-bit, a fraction of a pixel between pairs does not show); the two display sizes do.
#
# Run from anywhere: lib/EpdFont/scripts/convert-crossfade-fonts.sh (needs requirements.txt; ruby is not needed).

set -e

cd "$(dirname "$0")"

SRC=../builtinFonts/source/Inter
OUT=../builtinFonts
LATIN=(--only-intervals 0x0000,0x007F --only-intervals 0x0080,0x00FF --only-intervals 0x0100,0x017F
       --only-intervals 0x018F,0x018F --only-intervals 0x01C4,0x021F --only-intervals 0x0259,0x0259
       --only-intervals 0x2000,0x206F --only-intervals 0x20A0,0x20CF --only-intervals 0x2190,0x21FF
       --only-intervals 0xFB00,0xFB06)

# Cyrillic: Russian, Ukrainian, Belarusian, Bulgarian, Kazakh; Vietnamese (with o-horn and u-horn); Hebrew;
# Arabic and Persian (as convert-builtin-fonts.sh).
SCRIPTS=(--only-intervals 0x0400,0x045F --only-intervals 0x0490,0x0493 --only-intervals 0x049A,0x049B
         --only-intervals 0x04A2,0x04A3 --only-intervals 0x04AE,0x04B1 --only-intervals 0x04BA,0x04BB
         --only-intervals 0x04D8,0x04D9 --only-intervals 0x04E8,0x04E9 --only-intervals 0x2116,0x2116
         --only-intervals 0x01A0,0x01A1 --only-intervals 0x01AF,0x01B0 --only-intervals 0x1EA0,0x1EF9
         --only-intervals 0x05D0,0x05EA --only-intervals 0x05F3,0x05F4
         --only-intervals 0x060C,0x060C --only-intervals 0x061B,0x061B --only-intervals 0x061F,0x061F
         --only-intervals 0x0621,0x0621 --only-intervals 0x0640,0x0640 --only-intervals 0x064B,0x0652
         --only-intervals 0x0654,0x0654 --only-intervals 0x0660,0x0669 --only-intervals 0x06BA,0x06BA
         --only-intervals 0x06D4,0x06D5 --only-intervals 0x06F0,0x06F9 --only-intervals 0xFB56,0xFB59
         --only-intervals 0xFB66,0xFB69 --only-intervals 0xFB7A,0xFB7D --only-intervals 0xFB88,0xFB95
         --only-intervals 0xFB9E,0xFB9F --only-intervals 0xFBA6,0xFBB1 --only-intervals 0xFBFC,0xFBFF
         --only-intervals 0xFE80,0xFEFC)
HEB=../builtinFonts/source/NotoSansHebrew/NotoSansHebrew
ARA=../builtinFonts/source/NotoSansArabic/NotoSansArabic

gen() {  # name size ttf noto-weight (Regular|Bold) [more converter options]
  local name=$1 size=$2 ttf=$3 noto=$4
  shift 4
  python fontconvert.py "$name" "$size" "$SRC/$ttf" "$HEB-$noto.ttf" "$ARA-$noto.ttf" "${LATIN[@]}" "${SCRIPTS[@]}" "$@" > "$OUT/$name.h"
  echo "Generated $OUT/$name.h"
}

gen inter_8_medium 8 Inter-Medium.ttf Regular --no-kerning
gen inter_9_medium 9 Inter-Medium.ttf Regular --no-kerning
gen inter_10_medium 10 Inter-Medium.ttf Regular --no-kerning
gen inter_11_medium 11 Inter-Medium.ttf Regular --no-kerning
gen inter_12_medium 12 Inter-Medium.ttf Regular --no-kerning
gen inter_13_medium 13 Inter-Medium.ttf Regular --no-kerning
gen inter_8_semibold 8 Inter-SemiBold.ttf Bold --no-kerning
gen inter_9_semibold 9 Inter-SemiBold.ttf Bold --no-kerning
gen inter_10_semibold 10 Inter-SemiBold.ttf Bold --no-kerning
gen inter_11_semibold 11 Inter-SemiBold.ttf Bold --no-kerning
gen inter_12_semibold 12 Inter-SemiBold.ttf Bold --no-kerning
gen inter_13_semibold 13 Inter-SemiBold.ttf Bold --no-kerning
gen inter_14_semibold 14 Inter-SemiBold.ttf Bold --no-kerning
gen inter_13_bold 13 Inter-Bold.ttf Bold --no-kerning
gen inter_14_bold 14 Inter-Bold.ttf Bold --no-kerning
gen inter_15_bold 15 Inter-Bold.ttf Bold --no-kerning
gen inter_16_bold 16 Inter-Bold.ttf Bold --no-kerning
gen interdisplay_16_extrabold 16 InterDisplay-ExtraBold.ttf Bold
gen interdisplay_18_extrabold 18 InterDisplay-ExtraBold.ttf Bold
# The Index Home's day number (84 px in the mock-up: 40 pt is 83 px): the ten digits only, about 4 KB.
python fontconvert.py interdisplay_40_digits 40 "$SRC/InterDisplay-ExtraBold.ttf" --only-intervals 0x0030,0x0039 \
  --no-kerning > "$OUT/interdisplay_40_digits.h"
echo "Generated $OUT/interdisplay_40_digits.h"

mkdir -p ../../../src/crossfade/ui
# Font ids, the same hash build-font-ids.sh uses (sum of the files' SHA-256 values, mod 2^32, signed).
python - "$OUT" > ../../../src/crossfade/ui/CfFontIds.h <<'EOF'
import hashlib, sys, os
out = sys.argv[1]
fams = [
    ("CF_INTER_PT8_FONT_ID", ["inter_8_medium", "inter_8_semibold"]),
    ("CF_INTER_PT9_FONT_ID", ["inter_9_medium", "inter_9_semibold"]),
    ("CF_INTER_PT10_FONT_ID", ["inter_10_medium", "inter_10_semibold"]),
    ("CF_INTER_PT11_FONT_ID", ["inter_11_medium", "inter_11_semibold"]),
    ("CF_INTER_PT12_FONT_ID", ["inter_12_medium", "inter_12_semibold"]),
    ("CF_INTER_PT13_FONT_ID", ["inter_13_medium", "inter_13_semibold"]),
    ("CF_INTER_PT14_FONT_ID", ["inter_14_semibold"]),
    ("CF_INTER_BOLD13_FONT_ID", ["inter_13_bold"]),
    ("CF_INTER_BOLD14_FONT_ID", ["inter_14_bold"]),
    ("CF_INTER_BOLD15_FONT_ID", ["inter_15_bold"]),
    ("CF_INTER_BOLD16_FONT_ID", ["inter_16_bold"]),
    ("CF_INTER_33_FONT_ID", ["interdisplay_16_extrabold"]),
    ("CF_INTER_38_FONT_ID", ["interdisplay_18_extrabold"]),
    ("CF_INTER_84_DIGITS_FONT_ID", ["interdisplay_40_digits"]),
]
print("// Generated by lib/EpdFont/scripts/convert-crossfade-fonts.sh")
print("#pragma once")
print("")
for name, files in fams:
    total = sum(int(hashlib.sha256(open(os.path.join(out, f + ".h"), "rb").read()).hexdigest(), 16) for f in files)
    print("#define %s (%d)" % (name, total % (2 ** 32) - (2 ** 31)))
print("")
for name, _ in fams:
    print('static_assert(%s != 0, "Font ID collision with sentinel");' % name)
EOF
echo "Generated src/crossfade/ui/CfFontIds.h"
