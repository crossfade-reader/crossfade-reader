#!/usr/bin/env python3
"""Makes src/images/CrossFadeBoot.h: the CrossFade mark and wordmark for the boot and sleep screens; with
--card-mark instead, src/images/CrossFadeCardMark.h: the mark alone at the About card's sizes; with --small-word,
src/images/CrossFadeSmallWordmark.h: the logo (mark and wordmark) at the tiles sleep screen's foot size.

  python3 scripts/gen_crossfade_boot_art.py --font HankenGrotesk[wght].ttf [--preview out.png]
  python3 scripts/gen_crossfade_boot_art.py --card-mark [--preview out.png]
  python3 scripts/gen_crossfade_boot_art.py --small-word --font src/network/html/assets/HankenGrotesk-Latin.ttf

The pictures are the approved grey-steps logo (brand boards Mark, Wordmark and Lockups), stored as step numbers,
not as black and white: the firmware turns each step into a dither pattern or a panel grey (CfBootArt.cpp).

The mark is brand direction B, "S-curve", on a 64-unit square, in its grey variant: a falling S-curve in six
pieces of equal length, every piece 8 wide, stepping from ink (step 1) to the lightest grey (step 6); over it the
rising S-curve, solid ink (step 1), 8 wide, with a paper gap 13 wide where they cross. The path data is the
board's own (Mark.dc.html).
The wordmark is "CrossFade" in Hanken Grotesk Bold (700), -0.035 em: "Cross" is step 1, then F, a, d, e are
steps 2 to 5.
Both are drawn at 4 times the size and reduced: a pixel is inked when half of it or more is covered, and takes
the step that covers most of it.
The card marks are the same drawing (the same path data, stroke, knockout and six steps), drawn straight at each
size the card needs, 26, 28 and 31 px square (its title's line box less 2 px at Small, Medium and Large), from 8
times the size: the boot mark is not shrunk. No font is needed for them.
The small wordmark is the same wordmark set at 19.5 px, beside the same mark drawn at 23 px (the foot of the tiles
sleep screen; 6p: three quarters of the 26 px wordmark and 31 px card mark it had), both drawn from 8 times the size
as the card marks are. The web page's Latin subset of the font (src/network/html/assets/HankenGrotesk-Latin.ttf) has
every letter it needs.

Hanken Grotesk: Copyright 2021 The Hanken Grotesk Project Authors (https://github.com/marcologous/hanken-grotesk),
SIL Open Font License 1.1. The variable font is at
https://github.com/google/fonts/tree/main/ofl/hankengrotesk (Google Fonts' own repository). Only this picture of
nine letters is in the firmware, not the font, and the font file is not kept in this repository.

Format: each picture is cropped to its ink and stored as runs along its rows, top to bottom, running on from row
to row. One byte per run: the step in the high 3 bits (0 = paper), the length in the low 5 bits: 0 to 30 mean 1 to
31 pixels; 31 means the next byte holds the length minus 32 (32 to 287 pixels).
Needs numpy and Pillow (with Raqm, for the font's kerning).
"""
import argparse
import os
import re

import numpy as np
from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "src/images/CrossFadeBoot.h")
CARD_OUT = os.path.join(ROOT, "src/images/CrossFadeCardMark.h")
CARD_SIZES = (26, 28, 31)  # px, the ink box's side
CARD_OVER = 8
SMALL_WORD_OUT = os.path.join(ROOT, "src/images/CrossFadeSmallWordmark.h")
SMALL_WORD_PX = 19.5  # 6p: 3/4 of the 26 it was
SLEEP_MARK_PX = 23  # the mark beside it: 3/4 of the card's 31, the size it used

MARK = 288  # px for the 64 units: the ink is 216 x 216
WORD_PX = 60
TRACKING = -0.035  # em
OVER = 4

# Mark.dc.html, mark B: the falling curve's six pieces, first to last (later ones lie over earlier ones).
FALL = [
    "M8 12C11.4 12 14.64 13.52 17.77 15.97",
    "M17.48 15.74C20.16 17.79 22.77 20.51 25.34 23.56",
    "M25.07 23.24C27.4 25.98 29.7 28.99 32 32",
    "M31.72 31.64C34.03 34.65 36.33 37.67 38.66 40.44",
    "M38.38 40.1C40.95 43.18 43.55 45.94 46.23 48.03",
    "M45.94 47.8C49.17 50.38 52.5 52 56 52",
]
RISE = "M8 52C25.44 52 38.56 12 56 12"
STROKE = 8
KNOCKOUT = 13


def cubic(d, n=80):
    """Points along an "M x y C x1 y1 x2 y2 x y" path."""
    v = [float(s) for s in re.findall(r"-?\d+(?:\.\d+)?", d)]
    p = [(v[i], v[i + 1]) for i in range(0, 8, 2)]
    out = []
    for t in np.linspace(0, 1, n):
        mt = 1 - t
        out.append(
            tuple(mt**3 * p[0][i] + 3 * mt * mt * t * p[1][i] + 3 * mt * t * t * p[2][i] + t**3 * p[3][i] for i in (0, 1))
        )
    return out


def stroke(xs, ys, pts, width):
    """Pixels within width/2 of the polyline, with butt ends."""
    pts = np.array(pts, float)
    dmin = np.full(xs.shape, 1e9)
    for (ax, ay), (bx, by) in zip(pts[:-1], pts[1:]):
        dx, dy = bx - ax, by - ay
        l2 = dx * dx + dy * dy or 1e-9
        t = np.clip(((xs - ax) * dx + (ys - ay) * dy) / l2, 0, 1)
        dmin = np.minimum(dmin, np.hypot(xs - (ax + t * dx), ys - (ay + t * dy)))
    m = dmin <= width / 2
    (ax, ay), (bx, by) = pts[0], pts[1]
    m &= ((xs - ax) * (bx - ax) + (ys - ay) * (by - ay)) >= 0
    (ax, ay), (bx, by) = pts[-1], pts[-2]
    m &= ((xs - ax) * (bx - ax) + (ys - ay) * (by - ay)) >= 0
    return m


def reduce(steps, over):
    """Step numbers at `over` times the size -> at size: inked at half cover or more, the commonest step wins."""
    h, w = steps.shape[0] // over, steps.shape[1] // over
    cells = steps[: h * over, : w * over].reshape(h, over, w, over).transpose(0, 2, 1, 3).reshape(h, w, over * over)
    counts = np.stack([(cells == k).sum(axis=2) for k in range(8)], axis=2)
    inked = counts[:, :, 1:].sum(axis=2) * 2 >= over * over
    best = counts[:, :, 1:].argmax(axis=2) + 1
    return np.where(inked, best, 0).astype(np.uint8)


def crop(steps):
    ys, xs = np.nonzero(steps)
    return steps[ys.min() : ys.max() + 1, xs.min() : xs.max() + 1]


def mark_steps(xs, ys):
    """The mark's step at each sample point (x, y in the board's 64 units)."""
    steps = np.zeros(xs.shape, np.uint8)
    for k, d in enumerate(FALL):
        steps[stroke(xs, ys, cubic(d), STROKE)] = k + 1
    rise = cubic(RISE, 240)
    steps[stroke(xs, ys, rise, KNOCKOUT)] = 0
    steps[stroke(xs, ys, rise, STROKE)] = 1
    return steps


def mark():
    n = MARK * OVER
    c = (np.arange(n) + 0.5) / n * 64
    xs, ys = np.meshgrid(c, c)
    return crop(reduce(mark_steps(xs, ys), OVER))


def card_mark(px):
    """The mark with its ink box (units 8 to 56 both ways) at px pixels square."""
    n = px * CARD_OVER
    c = 8 + (np.arange(n) + 0.5) / n * 48
    xs, ys = np.meshgrid(c, c)
    return crop(reduce(mark_steps(xs, ys), CARD_OVER))


def wordmark(font_path, size=WORD_PX, over=OVER):
    px = int(round(size * over))
    font = ImageFont.truetype(font_path, px, layout_engine=ImageFont.Layout.RAQM)
    font.set_variation_by_axes([700])
    text = "CrossFade"
    step_of = {5: 2, 6: 3, 7: 4, 8: 5}
    width = int(font.getlength(text)) + px
    steps = np.zeros((px * 2, width), np.uint8)
    for i, ch in enumerate(text):
        # Where the letter starts in the set word (kerning included), plus the tracking of the letters before it.
        x = font.getlength(text[: i + 1]) - font.getlength(ch) + i * TRACKING * px + px / 4
        im = Image.new("L", (width, px * 2), 0)
        ImageDraw.Draw(im).text((round(x), px // 2), ch, font=font, fill=255)
        steps[np.array(im) >= 128] = step_of.get(i, 1)
    return crop(reduce(steps, over))


def runs(steps):
    flat = steps.reshape(-1)
    out = bytearray()
    i = 0
    while i < len(flat):
        j = i
        while j < len(flat) and flat[j] == flat[i] and j - i < 287:
            j += 1
        n = j - i
        if n <= 31:
            out.append((int(flat[i]) << 5) | (n - 1))
        else:
            out += bytes([(int(flat[i]) << 5) | 31, n - 32])
        i = j
    return bytes(out)


def c_array(name, steps):
    h, w = steps.shape
    data = runs(steps)
    lines = [", ".join(f"0x{b:02x}" for b in data[i : i + 16]) for i in range(0, len(data), 16)]
    body = ",\n    ".join(lines)
    return (
        f"constexpr int {name}Width = {w};\nconstexpr int {name}Height = {h};\n"
        f"// {len(data)} bytes\nstatic const uint8_t {name}[] = {{\n    {body},\n}};\n"
    ), len(data)


def write_card_marks(preview):
    marks = [card_mark(px) for px in CARD_SIZES]
    parts, total = [], 0
    for px, m in zip(CARD_SIZES, marks):
        text, n = c_array(f"CfCardMark{px}", m)
        parts.append(text)
        total += n
    table = ",\n    ".join(
        f"{{CfCardMark{px}, sizeof(CfCardMark{px}), CfCardMark{px}Width, CfCardMark{px}Height}}" for px in CARD_SIZES
    )
    with open(CARD_OUT, "w") as f:
        f.write(
            "#pragma once\n#include <cstddef>\n#include <cstdint>\n\n"
            "// The CrossFade mark (S-curve) at the About card's sizes, as step numbers: 0 is paper, 1 ink and 2 to 6\n"
            "// the fading curve's lighter pieces, as in CrossFadeBoot.h's CfBootMark, drawn at each size from the same\n"
            "// path data (not reduced from the boot mark).\n"
            "// Generated by scripts/gen_crossfade_boot_art.py --card-mark: do not edit. Runs along the rows, top to\n"
            "// bottom, one byte each: the step in the high 3 bits, the length in the low 5 (0 to 30: 1 to 31 pixels;\n"
            "// 31: the next byte is the length minus 32).\n\n"
            + "\n".join(parts)
            + "\nstruct CfCardMarkSize {\n  const uint8_t* runs;\n  size_t bytes;\n  int width, height;\n};\n"
            + "// Smallest first.\n"
            + f"static const CfCardMarkSize CfCardMarks[] = {{\n    {table},\n}};\n"
        )
    sizes = ", ".join(f"{m.shape[1]}x{m.shape[0]}" for m in marks)
    print(f"{CARD_OUT}: card marks {sizes}, {total} bytes")
    if preview:
        mg = np.array([255, 0x11, 0x38, 0x5C, 0x80, 0xA6, 0xCC], np.uint8)
        h = max(m.shape[0] for m in marks)
        canvas = np.full((h + 16, sum(m.shape[1] + 8 for m in marks) + 8), 255, np.uint8)
        x = 8
        for m in marks:
            canvas[8 : 8 + m.shape[0], x : x + m.shape[1]] = mg[m]
            x += m.shape[1] + 8
        Image.fromarray(canvas).resize((canvas.shape[1] * 4, canvas.shape[0] * 4), Image.NEAREST).save(preview)


def write_small_word(font_path, preview):
    w = wordmark(font_path, SMALL_WORD_PX, CARD_OVER)
    m = card_mark(SLEEP_MARK_PX)
    text, n = c_array("CfSmallWordmark", w)
    mark_text, mn = c_array("CfSleepMark", m)
    with open(SMALL_WORD_OUT, "w") as f:
        f.write(
            "#pragma once\n#include <cstdint>\n\n"
            f"// The CrossFade logo for the foot of the tiles sleep screen, as step numbers: the wordmark at {SMALL_WORD_PX} px\n"
            "// (0 is paper, 1 is \"Cross\" and 2 to 5 are F, a, d, e, as CrossFadeBoot.h's CfBootWordmark, set again at this\n"
            f"// size) and the mark at {SLEEP_MARK_PX} px (0 paper, 1 ink, 2 to 6 the fading curve, as CrossFadeCardMark.h's, drawn\n"
            "// at this size from the same path data).\n"
            "// Generated by scripts/gen_crossfade_boot_art.py --small-word: do not edit. Runs along the rows, top to\n"
            "// bottom, one byte each: the step in the high 3 bits, the length in the low 5 (0 to 30: 1 to 31 pixels; 31: the\n"
            "// next byte is the length minus 32).\n"
            "// The wordmark is set in Hanken Grotesk Bold (c) 2021 The Hanken Grotesk Project Authors, SIL OFL 1.1.\n\n"
            + text + "\n" + mark_text
        )
    print(f"{SMALL_WORD_OUT}: wordmark {w.shape[1]}x{w.shape[0]}, mark {m.shape[1]}x{m.shape[0]}, {n + mn} bytes")
    if preview:
        wg = np.array([255, 0x11, 0x33, 0x55, 0x74, 0x94], np.uint8)
        canvas = np.full((w.shape[0] + 16, w.shape[1] + 16), 255, np.uint8)
        canvas[8 : 8 + w.shape[0], 8 : 8 + w.shape[1]] = wg[w]
        Image.fromarray(canvas).resize((canvas.shape[1] * 4, canvas.shape[0] * 4), Image.NEAREST).save(preview)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--font", help="Hanken Grotesk variable font (HankenGrotesk[wght].ttf)")
    ap.add_argument("--card-mark", action="store_true", help="write the About card's marks instead (no font needed)")
    ap.add_argument("--small-word", action="store_true", help="write the sleep screen's small wordmark instead")
    ap.add_argument("--preview", help="a PNG of the pictures in the brand's greys")
    args = ap.parse_args()
    if args.card_mark:
        write_card_marks(args.preview)
        return
    if args.small_word:
        if not args.font:
            ap.error("--small-word needs --font")
        write_small_word(args.font, args.preview)
        return
    if not args.font:
        ap.error("--font is required (or --card-mark)")
    m = mark()
    w = wordmark(args.font)
    a, na = c_array("CfBootMark", m)
    b, nb = c_array("CfBootWordmark", w)
    with open(OUT, "w") as f:
        f.write(
            "#pragma once\n#include <cstdint>\n\n"
            "// The CrossFade mark (S-curve) and wordmark for the boot and sleep screens, as step numbers: 0 is paper;\n"
            "// in the mark 1 is ink and 2 to 6 the fading curve's lighter pieces; in the wordmark 1 is \"Cross\" and\n"
            "// 2 to 5 are F, a, d, e.\n"
            "// Generated by scripts/gen_crossfade_boot_art.py: do not edit. Runs along the rows, top to bottom, one\n"
            "// byte each: the step in the high 3 bits, the length in the low 5 (0 to 30: 1 to 31 pixels; 31: the next\n"
            "// byte is the length minus 32).\n"
            "// The wordmark is set in Hanken Grotesk Bold (c) 2021 The Hanken Grotesk Project Authors, SIL OFL 1.1.\n\n"
            + a
            + "\n"
            + b
        )
    print(f"{OUT}: mark {m.shape[1]}x{m.shape[0]} {na} bytes, wordmark {w.shape[1]}x{w.shape[0]} {nb} bytes, total {na + nb}")
    if args.preview:
        mg = np.array([255, 0x11, 0x38, 0x5C, 0x80, 0xA6, 0xCC], np.uint8)
        wg = np.array([255, 0x11, 0x33, 0x55, 0x74, 0x94], np.uint8)
        canvas = np.full((m.shape[0] + 56 + w.shape[0] + 40, max(m.shape[1], w.shape[1]) + 40), 255, np.uint8)
        mx = (canvas.shape[1] - m.shape[1]) // 2
        canvas[20 : 20 + m.shape[0], mx : mx + m.shape[1]] = mg[m]
        wy = 20 + m.shape[0] + 56
        canvas[wy : wy + w.shape[0], 20 : 20 + w.shape[1]] = wg[w]
        Image.fromarray(canvas).save(args.preview)


if __name__ == "__main__":
    main()
