"""scripts/release_assets.py refuses an image built as another version than the release's.

  python3 -m unittest discover -s test -p test_release_assets.py
"""

import os
import struct
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPT = os.path.join(HERE, "..", "scripts", "release_assets.py")

SLOT = 0x90000
SLOT_SIZE = 0x10000


def entry(label, ptype, subtype, offset, size):
    return (b"\xaa\x50" + struct.pack("<BBII", ptype, subtype, offset, size)
            + label.encode().ljust(16, b"\0") + b"\0\0\0\0")


def app_image(version, extra=b""):
    """A stand-in app: the image magic, some code, the user agent CfVersion.cpp builds from CROSSFADE_VERSION."""
    body = b"\xe9" + b"\x00" * 63
    if version is not None:
        body += b"CrossFade/" + version.encode() + b" (+https://crossfade.cc)\0"
    return body + extra + b"\x5a" * 256


class Fixture(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.build = os.path.join(self.tmp.name, "build")
        self.out = os.path.join(self.tmp.name, "out")
        os.makedirs(self.build)
        with open(os.path.join(self.build, "partitions.bin"), "wb") as f:
            f.write(entry("app0", 0x00, 0x10, SLOT, SLOT_SIZE) + b"\xff" * 32)

    def tearDown(self):
        self.tmp.cleanup()

    def write_app(self, version, extra=b""):
        path = os.path.join(self.build, "firmware.bin")
        with open(path, "wb") as f:
            f.write(app_image(version, extra))
        return path

    def run_script(self, *args):
        return subprocess.run([sys.executable, SCRIPT] + list(args), capture_output=True, text=True)

    def package(self, version):
        return self.run_script("--env", "test-env", "--device", "testboard", "--version", version,
                               "--out", self.out, "--build-dir", self.build)

    def packaged(self, version):
        return os.path.exists(os.path.join(self.out, "crossfade-%s-testboard.bin" % version))


class ReleaseAssetsVersion(Fixture):

    def test_the_release_version_is_packaged(self):
        self.write_app("1.0.1")
        r = self.package("1.0.1")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("version 1.0.1", r.stdout)
        self.assertTrue(self.packaged("1.0.1"))

    def test_another_version_is_refused(self):
        self.write_app("1.0.2")
        r = self.package("1.0.1")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("built as version 1.0.2, not 1.0.1", r.stderr)
        self.assertFalse(self.packaged("1.0.1"))

    def test_a_development_build_is_refused(self):
        self.write_app("1.0.1-dev-main-0123abc")
        r = self.package("1.0.1")
        self.assertNotEqual(r.returncode, 0)
        self.assertFalse(self.packaged("1.0.1"))

    def test_an_image_without_a_version_is_refused(self):
        self.write_app(None)
        r = self.package("1.0.1")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("(none found)", r.stderr)
        self.assertFalse(self.packaged("1.0.1"))

    def test_a_prerelease_tag_matches_the_release_candidate_build(self):
        self.write_app("1.0.1-rc+abc1234")
        r = self.package("1.0.1rc")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertTrue(self.packaged("1.0.1rc"))

    def test_a_prerelease_tag_refuses_another_versions_candidate(self):
        self.write_app("1.0.2-rc+abc1234")
        self.assertNotEqual(self.package("1.0.1rc").returncode, 0)

    def test_check_reads_each_files_version(self):
        good = self.write_app("1.0.1")
        r = self.run_script("--version", "1.0.1", "--check", good)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("version 1.0.1", r.stdout)
        old = os.path.join(self.tmp.name, "old.bin")
        with open(old, "wb") as f:
            f.write(app_image("1.0.0"))
        r = self.run_script("--version", "1.0.1", "--check", good, old)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("built as version 1.0.0, not 1.0.1", r.stderr)


class ReleaseAssetsBuildFolders(Fixture):
    """An image holding the build machine's home folder (an unmapped __FILE__) is refused."""

    def test_a_mac_home_folder_is_refused(self):
        self.write_app("1.0.1", b"/Users/someone/.platformio/packages/framework/cores/esp32/esp32-hal-uart.c\0")
        r = self.package("1.0.1")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("build machine's folder (/Users/someone/", r.stderr)
        self.assertFalse(self.packaged("1.0.1"))

    def test_a_linux_home_folder_is_refused(self):
        self.write_app("1.0.1", b"/home/runner/.platformio/packages/framework/cores/esp32/Wire.cpp\0")
        self.assertNotEqual(self.package("1.0.1").returncode, 0)

    def test_the_mapped_and_the_patched_folders_pass(self):
        self.write_app("1.0.1", b"/platformio/packages/framework/cores/esp32/HWCDC.cpp\0"
                                b"/Users/crossfade/.platformio/packages/framework/cores/esp32/SPI.cpp\0")
        r = self.package("1.0.1")
        self.assertEqual(r.returncode, 0, r.stderr)

    def test_check_refuses_a_home_folder(self):
        path = self.write_app("1.0.1", b"/Users/someone/x.c\0")
        r = self.run_script("--version", "1.0.1", "--check", path)
        self.assertNotEqual(r.returncode, 0)


if __name__ == "__main__":
    unittest.main()
