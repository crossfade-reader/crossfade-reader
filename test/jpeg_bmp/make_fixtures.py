#!/usr/bin/env python3
"""The pictures test/jpeg_bmp/JpegBmpTest.cpp converts (made once with Pillow and kept in fixtures/):

  cover-480.jpg              480 x 480 baseline: the sample card's album size, decoded at 1/2 for a 232 px cover
  cover-500.jpg              500 x 500 baseline: 1/2 too
  cover-500-progressive.jpg  500 x 500 progressive: JPEGDEC decodes these at 1/8, then smooths up
  book-300x450.jpg           a book cover's shape, on the full-size path the book thumbnails take

Rings of dark and light grey, so that a thumbnail that comes out blank or flat is told from one with the picture.
"""
import os

from PIL import Image, ImageDraw

HERE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "fixtures")


def rings(w, h):
    img = Image.new("L", (w, h), 230)
    d = ImageDraw.Draw(img)
    for r in range(max(w, h) // 2, 0, -40):
        d.ellipse([w / 2 - r, h / 2 - r, w / 2 + r, h / 2 + r], fill=40 if (r // 40) % 2 else 210)
    return img.convert("RGB")


os.makedirs(HERE, exist_ok=True)
rings(480, 480).save(os.path.join(HERE, "cover-480.jpg"), "JPEG", quality=70)
rings(500, 500).save(os.path.join(HERE, "cover-500.jpg"), "JPEG", quality=70)
rings(500, 500).save(os.path.join(HERE, "cover-500-progressive.jpg"), "JPEG", quality=70, progressive=True)
rings(300, 450).save(os.path.join(HERE, "book-300x450.jpg"), "JPEG", quality=70)
