"""The PSRAM routing switch (5i) is decided in one place, from facts every file of a build sees alike.

lib/Memory/PsramSwitch.h turns ESP_PLATFORM and BOARD_HAS_PSRAM into CROSSFADE_PSRAM_INDEXING. Both come from the
compiler's command line (the framework, and each env or its board), so every file of a build computes the same
answer whatever it included first. Until 1.0.2 the switch read FREEINK_DEVICE_PICCO, which the SDK's BoardConfig.h
sets to 0 on the other readers: files that included BoardConfig.h first built routed while src/PsramNew.cpp did not,
and operator new was never replaced. These checks keep a header, a library or an env from setting the switch or its
inputs again, and keep the files that read it on the one definition. PsramSwitch.h itself refuses a switch that was
set before it (test/reader_memory/run_host_tests.sh checks that).
"""
from pathlib import Path
import json
import re
import unittest

ROOT = Path(__file__).resolve().parents[1]
SOURCE_DIRS = [ROOT / 'src', ROOT / 'lib', ROOT / 'freeink-sdk']
SOURCE_SUFFIXES = {'.h', '.hpp', '.c', '.cc', '.cpp', '.ino'}
SWITCH = 'lib/Memory/PsramSwitch.h'
READERS = ['lib/Memory/PsramAlloc.h', 'lib/XmlParserUtils/XmlParserCreate.h', 'src/PsramNew.cpp']
INPUTS = ('ESP_PLATFORM', 'BOARD_HAS_PSRAM')


def sources():
    for base in SOURCE_DIRS:
        if not base.exists():
            continue
        for path in base.rglob('*'):
            if path.suffix in SOURCE_SUFFIXES and path.is_file() and '/.pio/' not in path.as_posix():
                yield path


def relative(path):
    return path.relative_to(ROOT).as_posix()


class PsramSwitchTest(unittest.TestCase):
    def test_the_switch_is_defined_in_one_header(self):
        define = re.compile(r'^\s*#\s*(define|undef)\s+CROSSFADE_PSRAM_INDEXING\b', re.M)
        found = sorted(relative(p) for p in sources() if define.search(p.read_text(errors='replace')))
        self.assertEqual(found, [SWITCH])

    def test_no_file_sets_its_inputs(self):
        define = re.compile(r'^\s*#\s*(define|undef)\s+(%s)\b' % '|'.join(INPUTS), re.M)
        found = sorted(relative(p) for p in sources() if define.search(p.read_text(errors='replace')))
        self.assertEqual(found, [])

    def test_the_switch_reads_no_device_macro(self):
        # BoardConfig.h gives every FREEINK_DEVICE_* a value on every board: a header-set macro.
        text = (ROOT / SWITCH).read_text()
        for line in text.splitlines():
            if re.match(r'\s*#\s*(if|elif|ifdef|ifndef)\b', line):
                self.assertNotIn('FREEINK_DEVICE', line)

    def test_the_files_that_route_read_the_one_switch(self):
        for name in READERS:
            text = (ROOT / name).read_text()
            conditions = [line for line in text.splitlines() if re.match(r'\s*#\s*(if|elif|ifdef|ifndef)\b', line)]
            for line in conditions:
                for word in ('FREEINK_DEVICE', 'BOARD_HAS_PSRAM', 'ESP_PLATFORM'):
                    if name == 'lib/Memory/PsramAlloc.h' and word == 'ESP_PLATFORM':
                        continue  # the ESP-IDF headers and internalHeap(), not the switch
                    self.assertNotIn(word, line, '%s decides routing itself: %s' % (name, line))
            self.assertTrue(re.search(r'CROSSFADE_PSRAM_INDEXING', text), name)
        self.assertIn('#include "PsramSwitch.h"', (ROOT / 'lib/Memory/PsramAlloc.h').read_text())
        self.assertIn('#include "../Memory/PsramSwitch.h"', (ROOT / 'lib/XmlParserUtils/XmlParserCreate.h').read_text())
        self.assertIn('#include <PsramAlloc.h>', (ROOT / 'src/PsramNew.cpp').read_text())

    def test_every_file_of_a_build_gets_the_same_flags(self):
        # Flags for some files only (build_src_flags, a library's own build flags) or taken away (build_unflags)
        # would split a build again.
        ini = (ROOT / 'platformio.ini').read_text()
        section = None
        for line in ini.splitlines():
            stripped = line.strip()
            if not stripped or stripped.startswith(';') or stripped.startswith('#'):
                continue
            key = re.match(r'^([A-Za-z_]+)\s*=', line)
            if key:
                section = key.group(1)
            if any(word in stripped for word in INPUTS + ('CROSSFADE_PSRAM_INDEXING',)):
                self.assertNotIn('CROSSFADE_PSRAM_INDEXING', stripped)
                self.assertNotEqual(section, 'build_src_flags', stripped)
                self.assertNotEqual(section, 'build_unflags', stripped)
                self.assertFalse(re.search(r'-U\s*(%s)' % '|'.join(INPUTS), stripped), stripped)
        for base in SOURCE_DIRS:
            for manifest in base.rglob('library.json') if base.exists() else []:
                text = manifest.read_text(errors='replace')
                for word in INPUTS + ('CROSSFADE_PSRAM_INDEXING',):
                    self.assertNotIn(word, text, relative(manifest))
                json.loads(text)  # still a manifest PlatformIO reads


if __name__ == '__main__':
    unittest.main()
