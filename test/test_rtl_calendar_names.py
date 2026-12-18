"""Pin the day and month lists of the right-to-left languages to their order.

STR_CAL_DAY_1..7 (short, cf::dates::dayShort) and STR_CF_WEEKDAY_1..7 (long, cf::dates::dayFull) run Monday to
Sunday in every language; STR_CAL_MONTH_1..12 and STR_CAL_MON_1..12 run January to December. Hebrew's short days once
started at Sunday (א'), so Weather and the Calendar named every day one day early.
"""
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
from gen_i18n import parse_yaml_file

# Monday first.
EXPECTED_DAYS = {
    "arabic": (["إثن", "ثلا", "أرب", "خمي", "جمع", "سبت", "أحد"],
               ["الاثنين", "الثلاثاء", "الأربعاء", "الخميس", "الجمعة", "السبت", "الأحد"]),
    "hebrew": (["ב'", "ג'", "ד'", "ה'", "ו'", "ש'", "א'"],
               ["יום שני", "יום שלישי", "יום רביעי", "יום חמישי", "יום שישי", "יום שבת", "יום ראשון"]),
    "persian": (["دوش", "سه‌ش", "چها", "پنج", "جمع", "شنب", "یکش"],
                ["دوشنبه", "سه‌شنبه", "چهارشنبه", "پنجشنبه", "جمعه", "شنبه", "یکشنبه"]),
}

EXPECTED_MONTHS = {
    "arabic": ["يناير", "فبراير", "مارس", "أبريل", "مايو", "يونيو", "يوليو", "أغسطس", "سبتمبر", "أكتوبر", "نوفمبر",
               "ديسمبر"],
    "hebrew": ["ינואר", "פברואר", "מרץ", "אפריל", "מאי", "יוני", "יולי", "אוגוסט", "ספטמבר", "אוקטובר", "נובמבר",
               "דצמבר"],
    "persian": ["ژانویه", "فوریه", "مارس", "آوریل", "مه", "ژوئن", "ژوئیه", "اوت", "سپتامبر", "اکتبر", "نوامبر",
                "دسامبر"],
}


class RtlCalendarNamesTest(unittest.TestCase):
    def setUp(self):
        self.directory = ROOT / "lib/I18n/translations"

    def test_english_is_monday_first(self):
        english = parse_yaml_file(str(self.directory / "english.yaml"))
        self.assertEqual([english[f"STR_CAL_DAY_{i}"] for i in range(1, 8)],
                         ["Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"])

    def test_days_in_order(self):
        for language, (short, full) in EXPECTED_DAYS.items():
            strings = parse_yaml_file(str(self.directory / f"{language}.yaml"))
            with self.subTest(language=language):
                self.assertEqual([strings[f"STR_CAL_DAY_{i}"] for i in range(1, 8)], short)
                self.assertEqual([strings[f"STR_CF_WEEKDAY_{i}"] for i in range(1, 8)], full)

    def test_months_in_order(self):
        for language, months in EXPECTED_MONTHS.items():
            strings = parse_yaml_file(str(self.directory / f"{language}.yaml"))
            with self.subTest(language=language):
                self.assertEqual([strings[f"STR_CAL_MONTH_{i}"] for i in range(1, 13)], months)

    def test_hebrew_short_days_are_their_long_days(self):
        # Hebrew numbers its days from Sunday: א' is יום ראשון ("first"), ב' is יום שני ("second"), ... ש' is שבת.
        strings = parse_yaml_file(str(self.directory / "hebrew.yaml"))
        letter = {"יום ראשון": "א'", "יום שני": "ב'", "יום שלישי": "ג'", "יום רביעי": "ד'", "יום חמישי": "ה'",
                  "יום שישי": "ו'", "יום שבת": "ש'"}
        for i in range(1, 8):
            with self.subTest(day=i):
                self.assertEqual(strings[f"STR_CAL_DAY_{i}"], letter[strings[f"STR_CF_WEEKDAY_{i}"]])


if __name__ == "__main__":
    unittest.main()
