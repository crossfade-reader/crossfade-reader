#!/usr/bin/env python3
"""Build the sample "SD card" the picco-sim simulator runs against (docs/simulator.md).

  python3 scripts/sim_make_sd.py [sd_dir]        default: sim/sd (not committed)

Makes, under <sd_dir>:
  music/<Artist>/<Album>/NN Title.flac   two tiny generated tones (about 4 s each, FLAC via macOS afconvert)
                                         with Vorbis tags and a cover.jpg beside them
  music/playlists/Evening.m3u            a playlist of both
  books/Sample Book.epub                 a one-chapter book, so Home has something to list
  crossword/puzzles.txt                  the Crossword game's bank (src/apps/crossword/puzzles.txt)
  podcasts/...                           two sample shows with episodes (scripts/sim_make_podcasts.py)

Needs macOS (afconvert) and Pillow. Safe to re-run: existing files are rewritten.
"""
import math
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import wave
import zipfile

try:
    from PIL import Image, ImageDraw
except ImportError:
    sys.exit("Pillow is needed: pip install Pillow")

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), "..", "sim", "sd"))

TRACKS = [
    # artist, album, track number, title, tone Hz, cover style
    ("Aurora Quartet", "Night Signals", 1, "Lantern Hours", 330.0, "rings"),
    ("Tidewater", "Low Water", 2, "Harbour Lights", 247.0, "stripes"),
]


def make_wav(path, hz, seconds=4.0, rate=22050):
    n = int(rate * seconds)
    with wave.open(path, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(rate)
        frames = bytearray()
        for i in range(n):
            env = min(1.0, i / 800.0, (n - i) / 2000.0)
            v = 0.35 * env * (math.sin(2 * math.pi * hz * i / rate) + 0.4 * math.sin(2 * math.pi * hz * 1.5 * i / rate))
            frames += struct.pack("<h", int(v * 32767 * 0.7))
        w.writeframes(bytes(frames))


def add_vorbis_comment(flac_path, tags):
    """Insert a VORBIS_COMMENT block after STREAMINFO (no flac/metaflac tool on a stock Mac)."""
    data = open(flac_path, "rb").read()
    assert data[:4] == b"fLaC"
    pos = 4
    blocks = []
    while True:
        hdr = data[pos]
        last, btype = hdr >> 7, hdr & 0x7F
        size = int.from_bytes(data[pos + 1:pos + 4], "big")
        blocks.append((btype, data[pos + 4:pos + 4 + size]))
        pos += 4 + size
        if last:
            break
    audio = data[pos:]
    blocks = [b for b in blocks if b[0] != 4]
    vendor = b"picco-sim"
    body = struct.pack("<I", len(vendor)) + vendor + struct.pack("<I", len(tags))
    for k, v in tags:
        item = f"{k}={v}".encode("utf-8")
        body += struct.pack("<I", len(item)) + item
    blocks.insert(1, (4, body))
    out = b"fLaC"
    for i, (t, b) in enumerate(blocks):
        out += bytes([(0x80 if i == len(blocks) - 1 else 0) | t]) + len(b).to_bytes(3, "big") + b
    open(flac_path, "wb").write(out + audio)


def make_cover(path, style, size=480):
    img = Image.new("L", (size, size), 235)
    d = ImageDraw.Draw(img)
    if style == "rings":
        for r in range(size // 2, 0, -24):
            d.ellipse([size / 2 - r, size / 2 - r, size / 2 + r, size / 2 + r], fill=40 if (r // 24) % 2 else 200)
        d.rectangle([0, size - 70, size, size], fill=20)
    else:
        for i in range(0, size, 40):
            d.rectangle([0, i, size, i + 20], fill=60 + (i * 3) % 140)
        d.polygon([(0, size), (size, size // 3), (size, size)], fill=30)
    img.convert("RGB").save(path, "JPEG", quality=88)


def make_epub(path):
    container = ('<?xml version="1.0"?><container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container">'
                 '<rootfiles><rootfile full-path="OEBPS/content.opf" media-type="application/oebps-package+xml"/></rootfiles></container>')
    opf = ('<?xml version="1.0"?><package xmlns="http://www.idpf.org/2007/opf" version="2.0" unique-identifier="id">'
           '<metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:title>Sample Book</dc:title><dc:creator>A. Writer</dc:creator>'
           '<dc:identifier id="id">picco-sim-sample</dc:identifier><dc:language>en</dc:language></metadata>'
           '<manifest><item id="c1" href="c1.xhtml" media-type="application/xhtml+xml"/>'
           '<item id="ncx" href="toc.ncx" media-type="application/x-dtbncx+xml"/></manifest>'
           '<spine toc="ncx"><itemref idref="c1"/></spine></package>')
    ncx = ('<?xml version="1.0"?><ncx xmlns="http://www.daisy.org/z3986/2005/ncx/" version="2005-1"><head/><docTitle><text>Sample Book</text></docTitle>'
           '<navMap><navPoint id="n1" playOrder="1"><navLabel><text>Chapter One</text></navLabel><content src="c1.xhtml"/></navPoint></navMap></ncx>')
    body = "".join(f"<p>Paragraph {i}. The harbour was quiet and the lamps were lit along the quay.</p>" for i in range(1, 40))
    c1 = ('<?xml version="1.0"?><html xmlns="http://www.w3.org/1999/xhtml"><head><title>Chapter One</title></head>'
          f'<body><h1>Chapter One</h1>{body}</body></html>')
    with zipfile.ZipFile(path, "w") as z:
        z.writestr("mimetype", "application/epub+zip", compress_type=zipfile.ZIP_STORED)
        z.writestr("META-INF/container.xml", container)
        z.writestr("OEBPS/content.opf", opf)
        z.writestr("OEBPS/toc.ncx", ncx)
        z.writestr("OEBPS/c1.xhtml", c1)


def main():
    shutil.rmtree(os.path.join(ROOT, "music"), ignore_errors=True)
    names = []
    for artist, album, num, title, hz, style in TRACKS:
        d = os.path.join(ROOT, "music", artist, album)
        os.makedirs(d, exist_ok=True)
        with tempfile.TemporaryDirectory() as tmp:
            wav = os.path.join(tmp, "t.wav")
            make_wav(wav, hz)
            flac = os.path.join(d, f"{num:02d} {title}.flac")
            subprocess.run(["afconvert", "-f", "flac", "-d", "flac", wav, flac], check=True)
        add_vorbis_comment(flac, [("TITLE", title), ("ARTIST", artist), ("ALBUM", album), ("TRACKNUMBER", str(num))])
        make_cover(os.path.join(d, "cover.jpg"), style)
        names.append(os.path.relpath(flac, os.path.join(ROOT, "music")))
    os.makedirs(os.path.join(ROOT, "music", "playlists"), exist_ok=True)
    with open(os.path.join(ROOT, "music", "playlists", "Evening.m3u"), "w") as f:
        f.write("#EXTM3U\n" + "".join(f"../{n}\n" for n in names))
    os.makedirs(os.path.join(ROOT, "books"), exist_ok=True)
    make_epub(os.path.join(ROOT, "books", "Sample Book.epub"))
    # The Crossword game's puzzle bank, where the firmware looks for it on a real card (/crossword/puzzles.txt).
    os.makedirs(os.path.join(ROOT, "crossword"), exist_ok=True)
    shutil.copyfile(os.path.join(HERE, "..", "src", "apps", "crossword", "puzzles.txt"),
                    os.path.join(ROOT, "crossword", "puzzles.txt"))
    # Sample podcasts (two shows as an Update would have stored them), for the Podcasts app's list.
    subprocess.run([sys.executable, os.path.join(HERE, "sim_make_podcasts.py"), ROOT], check=True)
    print("sample SD card at", ROOT)


if __name__ == "__main__":
    main()
