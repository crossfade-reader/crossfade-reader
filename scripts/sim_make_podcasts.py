#!/usr/bin/env python3
"""Sample podcasts for the picco-sim sample card (called by scripts/sim_make_sd.py).

  python3 scripts/sim_make_podcasts.py <sd_dir>

Writes /podcasts as an Update would have left it (src/audio/PodcastLibrary.h): feeds.txt, and per show its
show.bin, episodes.bin, state.bin, notes.bin (the descriptions), a cover.jpg, and a small stand-in file for each
episode that counts as downloaded. No network and no real audio: the list, its open row and its buttons can be
looked at, nothing more. The dates are set against the simulator's clock (SIM_NOW in scripts/sim_shot.sh).
"""
import os
import shutil
import struct
import sys
import time

try:
    from PIL import Image, ImageDraw
except ImportError:
    sys.exit("Pillow is needed: pip install Pillow")

SIM_NOW = 1796118060  # scripts/sim_shot.sh: 2026-12-01 09:41 UTC
DAY = 86400

# show: title, author, feed address, cover grey, episodes
# episode: title, days before SIM_NOW, minutes, downloaded, listened minutes (0: not begun), played, description
SHOWS = [
    ("The Lantern Quay Hour", "Quayside Desk", "https://feeds.example.com/lantern-quay-hour", 85, [
        ("Nine lanterns on the quay", 0, 31, False, 0, False,
         "The harbour lights were meant to be switched off at eight. By two in the morning nine of them were still "
         "burning, and nobody on the quay would say who had the key. What happened in the hours between, from the "
         "people who were there."),
        ("What the tide brought in", 1, 27, True, 0, False,
         "Two days after the water went down, a street of forty houses decides who stays. A reporter walks it "
         "house by house."),
        ("The year the ferry stopped", 4, 29, False, 0, False,
         "A town that grew up beside a ferry learns to live beside a road."),
        ("Three letters and a tide table", 6, 33, False, 0, True, ""),
        ("An argument about a footbridge", 8, 26, False, 0, False,
         "It was meant to take two years. It has taken eleven, and nobody agrees on why."),
    ]),
    ("Signal Workbench", "Mara Quell", "https://feeds.example.com/signal-workbench", 170, [
        ("The quiet record that took four winters: a songwriter takes apart the title track", 3, 24, True, 12, False,
         "The demo was recorded on a phone in a stairwell. Four winters and three studios later, almost nothing "
         "from it survived except the hum under the first verse. In this episode she plays the stems one at a "
         "time and explains what stayed, what went, and why the drums come in late. She also plays the two "
         "versions the label turned down, talks about the week the tapes were thought lost, and says which "
         "line she would still change. Recorded at her kitchen table with the windows open; the birds are "
         "hers. With thanks to the engineer who kept every take, and to the neighbours."),
        ("Two chords and a broken tape loop", 10, 22, False, 0, False,
         "A band with one idea and a broken tape machine makes it last six minutes."),
        ("The bass line came first on the night bus", 17, 25, False, 0, False,
         "Written on a borrowed bass on a night bus, and never changed."),
    ]),
]


def fnv(text):
    h = 2166136261
    for b in text.encode("utf-8"):
        h = ((h ^ b) * 16777619) & 0xFFFFFFFF
    return h


def cstr(text, size):
    b = text.encode("utf-8")[: size - 1]
    return b + b"\0" * (size - len(b))


def make_cover(path, grey, size=480):
    img = Image.new("L", (size, size), grey)
    d = ImageDraw.Draw(img)
    for i in range(0, size, 50):
        d.line([(0, i), (size, i + 60)], fill=255 - grey, width=6)
    d.ellipse([size * 0.3, size * 0.3, size * 0.7, size * 0.7], fill=30 if grey > 120 else 225)
    img.convert("RGB").save(path, "JPEG", quality=88)


def main():
    root = os.path.abspath(sys.argv[1])
    pod = os.path.join(root, "podcasts")
    shutil.rmtree(pod, ignore_errors=True)
    os.makedirs(pod)
    with open(os.path.join(pod, "feeds.txt"), "w") as f:
        f.write("# sample feeds (not real addresses)\n" + "".join(s[2] + "\n" for s in SHOWS))
    for title, author, feed, grey, episodes in SHOWS:
        d = os.path.join(pod, title)
        os.makedirs(d)
        make_cover(os.path.join(d, "cover.jpg"), grey)
        # ShowRecord: magic "SHW1", feedId, feedUrl[512], title[96], author[64], artwork[512], coverFile[16]
        with open(os.path.join(d, "show.bin"), "wb") as f:
            f.write(struct.pack("<II", 0x31574853, fnv(feed)) + cstr(feed, 512) + cstr(title, 96) + cstr(author, 64) +
                    cstr(feed + "/cover.jpg", 512) + cstr("cover.jpg", 16))
        eps = b""
        states = []
        notes = []
        for name, days, minutes, downloaded, heard, played, text in episodes:
            published = SIM_NOW - days * DAY - 3 * 3600
            url = f"{feed}/{fnv(name):08x}.mp3"
            eid = fnv(url) or 1
            stamp = time.strftime("%Y-%m-%d", time.gmtime(published))
            safe = "".join(" " if c in '/\\:*?"<>|' else c for c in name)[:60].strip()
            file = f"{stamp} {safe}.mp3"
            # Episode (PodcastFeed.h), 960 bytes: id, pad, published (int64), durationS, sizeBytes, format,
            # reserved[3], title[160], url[640], type[32], file[96], pad to 8.
            eps += struct.pack("<I4xqIIB3x", eid, published, minutes * 60, minutes * 60 * 16000, 1) + \
                cstr(name, 160) + cstr(url, 640) + cstr("audio/mpeg", 32) + cstr(file, 96) + b"\0" * 4
            if downloaded:
                with open(os.path.join(d, file), "wb") as f:
                    f.write(b"\0" * 1024)  # a stand-in, not audio
            if heard or played:
                # EpisodeState: id, positionMs, durationMs, played, reserved[3]
                states.append(struct.pack("<IIIB3x", eid, heard * 60000, minutes * 60000, 1 if played else 0))
            if text:
                b = text.encode("utf-8")[:1499]
                notes.append(struct.pack("<IH", eid, len(b)) + b)
        with open(os.path.join(d, "episodes.bin"), "wb") as f:
            f.write(struct.pack("<II", 0x31535045, len(episodes)) + eps)  # "EPS1"
        with open(os.path.join(d, "state.bin"), "wb") as f:
            f.write(struct.pack("<II", 0x31545345, len(states)) + b"".join(states))  # "EST1"
        with open(os.path.join(d, "notes.bin"), "wb") as f:
            f.write(struct.pack("<II", 0x3143534E, len(notes)) + b"".join(notes))  # "NSC1"
    print("sample podcasts at", pod)


if __name__ == "__main__":
    main()
