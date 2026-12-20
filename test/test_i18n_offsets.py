"""scripts/gen_i18n.py's offset tables: the "as in English" marker and the per-language size limit."""
from pathlib import Path
import re
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import gen_i18n  # noqa: E402


def generate(english, german):
    """I18nStrings.cpp for two languages and their strings (one key each, in order)."""
    keys = [f"STR_K{i}" for i in range(len(english))]
    translations = {k: [e, g] for k, e, g in zip(keys, english, german)}
    with tempfile.TemporaryDirectory() as d:
        path = Path(d) / "I18nStrings.cpp"
        gen_i18n.generate_strings_cpp(["EN", "DE"], ["English", "Deutsch"], keys, translations, str(path))
        return path.read_text(encoding="utf-8")


def offsets(cpp, code):
    body = re.search(r"const uint16_t OFFSETS_%s\[\] = \{(.*?)\};" % code, cpp, re.S).group(1)
    return [int(v) for v in re.findall(r"\d+", body)]


class I18nOffsetsTest(unittest.TestCase):
    def test_limit_is_the_16_bit_range_below_the_marker(self):
        self.assertEqual(gen_i18n.OFFSET_USE_ENGLISH, 0xFFFF)
        self.assertEqual(gen_i18n.BLOB_LIMIT_BYTES, 0xFFFE * 2)

    def test_strings_as_in_english_are_marked(self):
        cpp = generate(["One", "Two", "Three"], ["Eins", "Two", "Drei"])
        self.assertEqual(offsets(cpp, "EN"), [0, 2, 4])
        self.assertEqual(offsets(cpp, "DE"), [0, 0xFFFF, 3])

    def test_a_blob_at_the_limit_is_taken_and_one_over_it_refused(self):
        # Strings of 999 bytes take 1,000 with their terminator; the last one makes the total exact.
        whole, rest = divmod(gen_i18n.BLOB_LIMIT_BYTES, 1000)
        at_limit = ["x" * 999] * whole + ["y" * (rest - 1)]
        cpp = generate(["e"] * len(at_limit), at_limit)
        self.assertEqual(offsets(cpp, "DE")[-1], (gen_i18n.BLOB_LIMIT_BYTES - rest) // 2)
        over = at_limit[:-1] + ["y" * (rest + 1)]
        with self.assertRaises(ValueError):
            generate(["e"] * len(over), over)


if __name__ == "__main__":
    unittest.main()
