#!/usr/bin/env python3
"""
A release's files for one reader, from a finished `pio run -e <env>` (build 7b2; .github/workflows/release.yml).

  crossfade-<version>-<device>.bin       the app alone: what a reader downloads to update itself by way of the SD card
                                         (src/network/OtaUpdater.cpp looks for exactly this name), and the Picco's
                                         browser install (written at its app slot, 0xE0000).
  crossfade-<version>-<device>-full.bin  readers whose table has the card installer's factory slot
                                         (partitions_crossfade_16mb_installer.csv): everything from address 0 for the
                                         browser install, i.e. bootloader 0x0, table 0x8000, boot_app0 0xe000, installer
                                         0x10000, app 0x90000. The platform's firmware.factory.bin, checked here
                                         against the parts it was made from.

The two names differ in their ending, so an update can never fetch the full image, nor the website the app alone.

Both are refused unless the app inside says it is the release's version: the version the firmware was built with
(CROSSFADE_VERSION) is read from its user agent, "CrossFade/<version> (+https://crossfade.cc)"
(src/crossfade/about/CfVersion.cpp), so a build left over from another version can never ship under this one's name.
A pre-release tag's version, "1.0.1rc", matches the release-candidate envs' "1.0.1-rc+<commit>".

Both are refused too when they hold a build machine's home folder ("/Users/<name>/", "/home/<name>/"): __FILE__ paths
that scripts/strip_build_paths.py should have rewritten. "/Users/crossfade/" is let through: the 1.0.1 images carried
the card installer's unmapped paths (card-installer/platformio.ini ran without that script) and were patched to it.

  scripts/release_assets.py --env x4pro-gh_release --device x4pro --version 1.0.1 --out dist
  scripts/release_assets.py --version 1.0.1 --check crossfade-1.0.1-*.bin     files already made: each one's version
"""

import argparse
import hashlib
import os
import re
import shutil
import struct
import sys

APP_TYPE = 0x00
FACTORY = 0x00
OTA_0 = 0x10


def read(path):
    with open(path, "rb") as f:
        return f.read()


def partitions(table):
    """{label: (type, subtype, offset, size)} from a binary partition table."""
    out = {}
    for i in range(0, len(table), 32):
        entry = table[i:i + 32]
        if len(entry) < 32 or entry[:2] != b"\xaa\x50":
            break
        ptype, subtype, offset, size = struct.unpack_from("<BBII", entry, 2)
        label = entry[12:28].split(b"\0", 1)[0].decode()
        out[label] = (ptype, subtype, offset, size)
    return out


def find(parts, ptype, subtype):
    for label, (t, s, offset, size) in parts.items():
        if t == ptype and s == subtype:
            return label, offset, size
    return None


def fail(message):
    sys.stderr.write("release_assets: %s\n" % message)
    sys.exit(1)


USER_AGENT = re.compile(rb"CrossFade/([0-9A-Za-z.+-]+) \(\+https://crossfade\.cc\)")


def embedded_version(image):
    """The CrossFade version an app image (or a full image holding one) was built with; None when it has none,
    or more than one."""
    found = set(USER_AGENT.findall(image))
    if len(found) != 1:
        return None
    return found.pop().decode("ascii")


def is_release_version(embedded, version):
    if embedded is None:
        return False
    if embedded == version:
        return True
    # A pre-release: the tag "v1.0.1rc" (.github/workflows/release.yml), the image "1.0.1-rc+<commit>".
    return version.endswith("rc") and embedded.startswith(version[:-2] + "-rc+")


def check_version(what, image, version):
    embedded = embedded_version(image)
    if not is_release_version(embedded, version):
        fail("%s: built as version %s, not %s" % (what, embedded or "(none found)", version))
    return embedded


BUILD_FOLDER = re.compile(rb"/(?:Users|home)/(?!crossfade/)[^/\x00\s]+/")


def check_paths(what, image):
    found = BUILD_FOLDER.search(image)
    if found:
        fail("%s: holds a build machine's folder (%s...)" % (what, found.group(0).decode("ascii", "replace")))


def check_files(paths, version):
    for path in paths:
        image = read(path)
        embedded = check_version(path, image, version)
        check_paths(path, image)
        print("%-44s version %s, no build folders" % (os.path.basename(path), embedded))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--env")
    ap.add_argument("--device", help="the board tag (src/network/FirmwareBoardName.h)")
    ap.add_argument("--version", required=True)
    ap.add_argument("--out")
    ap.add_argument("--build-dir", default=None, help="default: .pio/build/<env>")
    ap.add_argument("--check", nargs="+", metavar="FILE", help="only check these images' version")
    args = ap.parse_args()
    if args.check:
        check_files(args.check, args.version)
        return
    if not (args.env and args.device and args.out):
        ap.error("--env, --device and --out are required (or --check FILE ...)")

    build = args.build_dir or os.path.join(".pio", "build", args.env)
    app = read(os.path.join(build, "firmware.bin"))
    parts = partitions(read(os.path.join(build, "partitions.bin")))
    slot = find(parts, APP_TYPE, OTA_0)
    if not slot:
        fail("%s: no ota_0 app slot in partitions.bin" % args.env)
    if app[:1] != b"\xe9":
        fail("%s: firmware.bin is not an app image" % args.env)
    if len(app) > slot[2]:
        fail("%s: the app (%d bytes) is larger than its slot (%d)" % (args.env, len(app), slot[2]))
    embedded = check_version("%s: firmware.bin" % args.env, app, args.version)
    check_paths("%s: firmware.bin" % args.env, app)

    os.makedirs(args.out, exist_ok=True)
    stem = "crossfade-%s-%s" % (args.version, args.device)
    app_name = stem + ".bin"
    shutil.copyfile(os.path.join(build, "firmware.bin"), os.path.join(args.out, app_name))
    print("%-44s %9d bytes  app alone, version %s (slot '%s' at %s, %d bytes)  sha256 %s"
          % (app_name, len(app), embedded, slot[0], hex(slot[1]), slot[2], hashlib.sha256(app).hexdigest()))

    factory = find(parts, APP_TYPE, FACTORY)
    if not factory or factory[0] != "installer":
        return
    table = read(os.path.join(build, "partitions.bin"))
    installer = read(os.path.join(build, "card_installer", "card_installer.bin"))
    full = read(os.path.join(build, "firmware.factory.bin"))
    if len(installer) > factory[2]:
        fail("%s: the installer (%d bytes) is larger than its slot (%d)" % (args.env, len(installer), factory[2]))
    checks = [
        ("bootloader at 0x0", full[:1] == b"\xe9"),
        ("partition table at 0x8000", full[0x8000:0x8000 + len(table)] == table),
        # boot_app0.bin: sequence 1, which selects ota_0 (the app), not the installer.
        ("boot_app0 at 0xe000", full[0xE000:0xE004] == b"\x01\x00\x00\x00"),
        ("installer at %s" % hex(factory[1]), full[factory[1]:factory[1] + len(installer)] == installer),
        ("app at %s" % hex(slot[1]), full[slot[1]:slot[1] + len(app)] == app),
        ("nothing after the app", len(full) == slot[1] + len(app)),
    ]
    for what, ok in checks:
        if not ok:
            fail("%s: firmware.factory.bin: %s does not hold" % (args.env, what))
    check_paths("%s: firmware.factory.bin" % args.env, full)
    full_name = stem + "-full.bin"
    shutil.copyfile(os.path.join(build, "firmware.factory.bin"), os.path.join(args.out, full_name))
    print("%-44s %9d bytes  from address 0: bootloader 0x0, table 0x8000, boot_app0 0xe000, installer %s (%d of %d"
          " bytes), app %s  sha256 %s"
          % (full_name, len(full), hex(factory[1]), len(installer), factory[2], hex(slot[1]),
             hashlib.sha256(full).hexdigest()))


if __name__ == "__main__":
    main()
