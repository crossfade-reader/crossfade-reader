#!/usr/bin/env python3
"""The reader's fallback font: one TrueType font, subset and merged from SIL OFL 1.1 Noto fonts, embedded in flash
and drawn at the reader's size when the reading font lacks a character (lib/EpdFont/ReaderFallbackFont.h).

    python3 lib/EpdFont/scripts/build-reader-fallback-font.py --sources <dir> [--download] [--ttf <out.ttf>]

writes lib/EpdFont/builtinFonts/reader_fallback.h (the font's bytes) and reader_fallback_ranges.h (the code points it
has, which the reader asks without loading the font).

<dir> holds the four downloaded sources below (--download fetches them there from the pinned addresses); Noto Sans
comes from the repository (lib/EpdFont/builtinFonts/source/NotoSans). Every source is checked against its SHA-256.
Each code point is taken from the first source in its block's list that has it; hinting, layout tables and glyph
names are left out (FreeType's light auto-hinter draws it, as every vector font here). The merged font is renamed
"CrossFade Reader Fallback" (its copyright notices kept; licence: licenses/fonts.txt). Needs fontTools.
"""

import argparse
import hashlib
import io
import os
import sys
import urllib.request

from fontTools import subset
from fontTools.merge import Merger
from fontTools.ttLib import TTFont

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.normpath(os.path.join(HERE, "..", "..", ".."))
NOTO_SANS = os.path.join(REPO, "lib/EpdFont/builtinFonts/source/NotoSans/NotoSans-Regular.ttf")

BASE = "https://github.com/notofonts/notofonts.github.io/raw/main/fonts"
# name: (file, address, SHA-256). Checked 2026-12-20.
SOURCES = {
    "sans": ("NotoSans-Regular.ttf", None, "fe8c022f48d8dd29f17b744d16f9346f4357e16f7d4f7be58b000ae7c291b614"),
    "math": ("NotoSansMath-Regular.ttf", BASE + "/NotoSansMath/hinted/ttf/NotoSansMath-Regular.ttf",
             "d51afd5739c7ba6c44fcab35a88160e25dfb69a2d4ad0bd99533f8d894af1f96"),
    "symbols": ("NotoSansSymbols-Regular.ttf", BASE + "/NotoSansSymbols/hinted/ttf/NotoSansSymbols-Regular.ttf",
                "d0e98e9a2c046594c5021437273943be7e79e0fd980fde125279e22302212595"),
    "symbols2": ("NotoSansSymbols2-Regular.ttf", BASE + "/NotoSansSymbols2/hinted/ttf/NotoSansSymbols2-Regular.ttf",
                 "c4a0a80f0041ce4be81e2478faad22776d23edb98ae3f0d19bd37044820ecf9d"),
    "mono": ("NotoSansMono-Regular.ttf", BASE + "/NotoSansMono/hinted/ttf/NotoSansMono-Regular.ttf",
             "db4d43374dcaf3d613296f6305c98b6c6a6a479fafa0c59fc4b5f3d3fafbf7d0"),
}

# (first, last, sources in order of preference). The reader's built-in Noto Sans already has Latin up to U+024F in
# part, U+0259, the combining marks, Cyrillic, Vietnamese, punctuation, super- and subscripts and currency signs: the
# fallback is asked only for what a reading font lacks, so overlaps cost bytes, never looks. Left out for the flash
# budget (about 250 KB): Latin Extended-B's rest (18 KB) and Latin Extended Additional (20 KB).
BLOCKS = [
    (0x0250, 0x02AF, ["sans", "math"]),                 # IPA Extensions
    (0x02B0, 0x02FF, ["sans", "math"]),                 # Spacing Modifier Letters (ˈ ˌ ː)
    (0x0370, 0x03FF, ["sans", "math"]),                 # Greek and Coptic
    (0x1D00, 0x1D7F, ["sans", "math"]),                 # Phonetic Extensions
    (0x1D80, 0x1DBF, ["sans"]),                         # Phonetic Extensions Supplement
    (0x1F00, 0x1FFF, ["sans"]),                         # Greek Extended (polytonic; 9 KB)
    (0x2100, 0x214F, ["sans", "math", "symbols"]),      # Letterlike Symbols (™ ℓ №)
    (0x2150, 0x218F, ["sans", "symbols", "math"]),      # Number Forms (⅓ Ⅳ)
    (0x2190, 0x21FF, ["math", "symbols", "symbols2"]),  # Arrows
    (0x2200, 0x22FF, ["math", "symbols2"]),             # Mathematical Operators
    (0x2300, 0x23FF, ["math", "symbols", "symbols2"]),  # Miscellaneous Technical
    (0x2500, 0x257F, ["mono", "math"]),                 # Box Drawing (monospaced: the lines join)
    (0x2580, 0x259F, ["mono", "math"]),                 # Block Elements
    (0x25A0, 0x25FF, ["math", "symbols2"]),             # Geometric Shapes
    (0x2600, 0x26FF, ["symbols", "symbols2", "math"]),  # Miscellaneous Symbols
    (0x2700, 0x27BF, ["symbols2", "symbols", "math"]),  # Dingbats
]

NAME = "CrossFade Reader Fallback"
PS_NAME = "CrossFadeReaderFallback-Regular"


def sha256(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def source_path(key, src_dir, download):
    name, url, digest = SOURCES[key]
    path = NOTO_SANS if key == "sans" else os.path.join(src_dir, name)
    if not os.path.exists(path) and download and url:
        os.makedirs(src_dir, exist_ok=True)
        with urllib.request.urlopen(url) as r, open(path, "wb") as out:
            out.write(r.read())
    if not os.path.exists(path):
        sys.exit(f"missing {path} (run with --download, or put {name} there)")
    got = sha256(path)
    if got != digest:
        sys.exit(f"{path}: SHA-256 {got}, expected {digest}")
    return path


def assign(cmaps):
    """Code point -> source key, by each block's order of preference."""
    chosen = {}
    for first, last, order in BLOCKS:
        for cp in range(first, last + 1):
            for key in order:
                if cp in cmaps[key]:
                    chosen[cp] = key
                    break
    return chosen


def subset_bytes(path, unicodes):
    font = TTFont(path)
    opts = subset.Options()
    opts.layout_features = []
    opts.hinting = False
    opts.glyph_names = False
    opts.name_IDs = []
    opts.notdef_outline = True
    opts.drop_tables += ["DSIG", "GDEF", "GSUB", "GPOS", "MATH", "kern", "STAT", "meta", "vhea", "vmtx", "gasp",
                         "cvt ", "fpgm", "prep"]
    s = subset.Subsetter(options=opts)
    s.populate(unicodes=sorted(unicodes))
    s.subset(font)
    buf = io.BytesIO()
    font.save(buf)
    return buf.getvalue()


def rename(font, copyrights):
    name = font["name"]
    name.names = []
    notice = " ".join(sorted(set(copyrights)))
    for nid, value in (
        (0, notice),
        (1, NAME),
        (2, "Regular"),
        (3, "1.000;" + PS_NAME),
        (4, NAME),
        (5, "Version 1.000"),
        (6, PS_NAME),
        (13, "This Font Software is licensed under the SIL Open Font License, Version 1.1."),
        (14, "https://openfontlicense.org"),
    ):
        name.setName(value, nid, 3, 1, 0x409)
    font["post"].formatType = 3.0  # no glyph names
    # The same bytes on every run: no save time in the head table.
    font["head"].created = font["head"].modified = 0xE39A3600  # 2025-01-01, in seconds from 1904
    font.recalcTimestamp = False
    if "OS/2" in font:
        font["OS/2"].achVendID = "NONE"


def intervals(cps):
    out = []
    for cp in sorted(cps):
        if out and cp == out[-1][1] + 1:
            out[-1][1] = cp
        else:
            out.append([cp, cp])
    return out


def preamble(counts):
    return [
        "// Generated by lib/EpdFont/scripts/build-reader-fallback-font.py: do not edit.",
        "// The reader's fallback font (\"" + NAME + "\"), subset from Noto Sans, Noto Sans Math, Noto Sans Symbols,",
        "// Noto Sans Symbols 2 and Noto Sans Mono (SIL Open Font License 1.1; licenses/fonts.txt).",
        "// Glyphs by source: " + ", ".join(f"{k} {v}" for k, v in sorted(counts.items())) + ".",
        "#pragma once",
        "",
        "#include <cstdint>",
        "",
        "namespace reader_fallback {",
        "",
    ]


def ttf_header(ttf, counts):
    lines = preamble(counts) + [
        f"constexpr uint32_t kTtfBytes = {len(ttf)};",
        "alignas(4) static const uint8_t kTtf[kTtfBytes] = {",
    ]
    for i in range(0, len(ttf), 24):
        lines.append("    " + ",".join(f"0x{b:02x}" for b in ttf[i:i + 24]) + ",")
    lines += ["};", "", "}  // namespace reader_fallback", ""]
    return "\n".join(lines)


def ranges_header(ranges, counts):
    lines = preamble(counts) + [
        "// The code points it has, as sorted ranges {first, last}.",
        f"constexpr int kRangeCount = {len(ranges)};",
        "static const uint32_t kRanges[kRangeCount][2] = {",
    ]
    for i in range(0, len(ranges), 6):
        lines.append("    " + " ".join(f"{{0x{a:04X}, 0x{b:04X}}}," for a, b in ranges[i:i + 6]))
    lines += ["};", "", "}  // namespace reader_fallback", ""]
    return "\n".join(lines)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--sources", required=True, help="folder with the downloaded source fonts")
    ap.add_argument("--download", action="store_true", help="fetch missing sources from their pinned addresses")
    ap.add_argument("--ttf", help="also write the merged font here")
    ap.add_argument("--out-dir", default=os.path.join(REPO, "lib/EpdFont/builtinFonts"))
    a = ap.parse_args()

    paths = {k: source_path(k, a.sources, a.download) for k in SOURCES}
    fonts = {k: TTFont(p) for k, p in paths.items()}
    cmaps = {k: set(f.getBestCmap()) for k, f in fonts.items()}
    chosen = assign(cmaps)
    copyrights = [str(f["name"].getDebugName(0) or "") for f in fonts.values()]
    order = [k for k in SOURCES if any(v == k for v in chosen.values())]
    parts = []
    counts = {}
    for key in order:
        cps = {cp for cp, k in chosen.items() if k == key}
        counts[key] = len(cps)
        parts.append(io.BytesIO(subset_bytes(paths[key], cps)))
    merged = Merger().merge(parts)
    rename(merged, [c for c in copyrights if c])
    buf = io.BytesIO()
    merged.save(buf)
    ttf = buf.getvalue()
    have = set(merged.getBestCmap())
    lost = set(chosen) - have
    if lost:
        sys.exit(f"{len(lost)} code points lost in the merge, e.g. U+{min(lost):04X}")
    if a.ttf:
        with open(a.ttf, "wb") as f:
            f.write(ttf)
    with open(os.path.join(a.out_dir, "reader_fallback.h"), "w") as f:
        f.write(ttf_header(ttf, counts))
    with open(os.path.join(a.out_dir, "reader_fallback_ranges.h"), "w") as f:
        f.write(ranges_header(intervals(have & set(chosen)), counts))
    print(f"{len(ttf)} bytes, {len(chosen)} code points ({counts}), {a.out_dir}")


if __name__ == "__main__":
    main()
