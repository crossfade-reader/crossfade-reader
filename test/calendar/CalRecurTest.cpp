#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "CalRecur.h"
#include "CalTestSupport.h"

using namespace cal;

namespace {

bool collect(void* context, int32_t day) {
  static_cast<std::vector<int32_t>*>(context)->push_back(day);
  return true;
}

// The rule's days from `start` within [from, to], as "12-03 12-10 ..." (with the year when it is not 2026).
std::string days(const char* rule, const char* start, const char* from, const char* to, const char* until = nullptr) {
  RRule r;
  if (!parseRRule(rule, r)) return "bad rule";
  std::vector<int32_t> out;
  int32_t scratch[kRecurScratch];
  int64_t untilWall = INT64_MAX;
  if (r.hasUntil) untilWall = r.until.isDate ? r.until.wall + kDay - 1 : r.until.wall;
  (void)until;
  expandRRule(r, dayOf(caltest::day(start)), 9 * 3600, untilWall, dayOf(caltest::day(from)), dayOf(caltest::day(to)),
              &collect, &out, scratch);
  std::string text;
  for (const int32_t d : out) {
    int y, m, dd;
    civilFromDays(d, y, m, dd);
    char one[16];
    if (y == 2026) {
      snprintf(one, sizeof(one), "%02d-%02d", m, dd);
    } else {
      snprintf(one, sizeof(one), "%04d-%02d-%02d", y, m, dd);
    }
    if (!text.empty()) text += " ";
    text += one;
  }
  return text;
}

}  // namespace

TEST(CalRecur, ParsesARule) {
  RRule r;
  ASSERT_TRUE(parseRRule("FREQ=MONTHLY;INTERVAL=2;COUNT=10;BYDAY=2TU,-1FR;BYMONTHDAY=1,-1;BYMONTH=1,12;WKST=SU", r));
  EXPECT_EQ(r.freq, Freq::Monthly);
  EXPECT_EQ(r.interval, 2);
  EXPECT_EQ(r.count, 10);
  ASSERT_EQ(r.byDayCount, 2);
  EXPECT_EQ(r.byDay[0].ordinal, 2);
  EXPECT_EQ(r.byDay[0].weekday, 1);
  EXPECT_EQ(r.byDay[1].ordinal, -1);
  EXPECT_EQ(r.byDay[1].weekday, 4);
  ASSERT_EQ(r.byMonthDayCount, 2);
  EXPECT_EQ(r.byMonthDay[1], -1);
  EXPECT_EQ(r.byMonth, (1 << 1) | (1 << 12));
  EXPECT_EQ(r.wkst, 6);
  EXPECT_FALSE(r.unsupported);
  ASSERT_TRUE(parseRRule("freq=weekly;until=20261231T235959Z", r));
  EXPECT_TRUE(r.hasUntil);
  EXPECT_TRUE(r.until.isUtc);
  ASSERT_TRUE(parseRRule("FREQ=YEARLY;BYWEEKNO=20", r));
  EXPECT_TRUE(r.unsupported);
  ASSERT_TRUE(parseRRule("FREQ=HOURLY;INTERVAL=3", r));
  EXPECT_TRUE(r.unsupported);
  for (const char* bad : {"", "INTERVAL=2", "FREQ=SOMETIMES", "FREQ=DAILY;INTERVAL=0", "FREQ=DAILY;COUNT=x",
                          "FREQ=WEEKLY;BYDAY=XX", "FREQ=WEEKLY;BYDAY=M", "FREQ=MONTHLY;BYMONTHDAY=32",
                          "FREQ=MONTHLY;BYMONTHDAY=0", "FREQ=YEARLY;BYMONTH=13", "FREQ=DAILY;UNTIL=tomorrow",
                          "FREQ=WEEKLY;WKST=1", "FREQ=MONTHLY;BYDAY=99MO"}) {
    EXPECT_FALSE(parseRRule(bad, r)) << bad;
  }
  EXPECT_FALSE(parseRRule(nullptr, r));
}

TEST(CalRecur, Daily) {
  EXPECT_EQ(days("FREQ=DAILY", "2026-12-01", "2026-12-02", "2026-12-05"), "12-02 12-03 12-04 12-05");
  EXPECT_EQ(days("FREQ=DAILY;INTERVAL=3", "2026-11-20", "2026-12-02", "2026-12-12"), "12-02 12-05 12-08 12-11");
  EXPECT_EQ(days("FREQ=DAILY;COUNT=3", "2026-12-01", "2026-11-01", "2026-12-31"), "12-01 12-02 12-03");
  // COUNT used up before the range.
  EXPECT_EQ(days("FREQ=DAILY;COUNT=5", "2026-11-01", "2026-12-02", "2026-12-31"), "");
  // The 30th of 40 falls in range: COUNT counts from the start, not from the range.
  EXPECT_EQ(days("FREQ=DAILY;COUNT=40", "2026-11-01", "2026-12-08", "2026-12-31"), "12-08 12-09 12-10");
  EXPECT_EQ(days("FREQ=DAILY;UNTIL=20261204", "2026-12-01", "2026-12-02", "2026-12-31"), "12-02 12-03 12-04");
  // UNTIL at 08:00 on the 4th is before that day's 09:00 occurrence.
  EXPECT_EQ(days("FREQ=DAILY;UNTIL=20261204T080000", "2026-12-01", "2026-12-02", "2026-12-31"), "12-02 12-03");
  EXPECT_EQ(days("FREQ=DAILY;BYDAY=SA,SU", "2026-12-01", "2026-12-01", "2026-12-14"),
            "12-01 12-05 12-06 12-12 12-13");
  EXPECT_EQ(days("FREQ=DAILY;BYMONTH=1", "2026-12-30", "2026-12-01", "2027-01-02"),
            "12-30 2027-01-01 2027-01-02");
  // A start ten years back costs nothing without COUNT.
  EXPECT_EQ(days("FREQ=DAILY;INTERVAL=7", "2016-12-07", "2026-12-02", "2026-12-20"), "12-02 12-09 12-16");
}

TEST(CalRecur, Weekly) {
  EXPECT_EQ(days("FREQ=WEEKLY", "2026-11-04", "2026-12-02", "2026-12-20"), "12-02 12-09 12-16");
  EXPECT_EQ(days("FREQ=WEEKLY;BYDAY=MO,WE,FR", "2026-11-30", "2026-12-02", "2026-12-09"),
            "12-02 12-04 12-07 12-09");
  EXPECT_EQ(days("FREQ=WEEKLY;INTERVAL=2;BYDAY=TU,TH", "2026-12-01", "2026-12-01", "2026-12-31"),
            "12-01 12-03 12-15 12-17 12-29 12-31");
  // The start is a Wednesday the rule does not name: it still happens, once.
  EXPECT_EQ(days("FREQ=WEEKLY;BYDAY=MO", "2026-12-02", "2026-12-01", "2026-12-15"), "12-02 12-07 12-14");
  EXPECT_EQ(days("FREQ=WEEKLY;COUNT=4;BYDAY=TU,TH", "2026-12-01", "2026-12-01", "2026-12-31"),
            "12-01 12-03 12-08 12-10");
  EXPECT_EQ(days("FREQ=WEEKLY;UNTIL=20261216T090000", "2026-12-02", "2026-12-01", "2026-12-31"),
            "12-02 12-09 12-16");
  // RFC 5545's WKST example: every other week on Tuesday and Sunday, from a Tuesday. With the week starting on
  // Monday the Sunday is in the same week; starting on Sunday it belongs to the week before (the skipped one).
  EXPECT_EQ(days("FREQ=WEEKLY;INTERVAL=2;COUNT=4;BYDAY=TU,SU;WKST=MO", "1997-08-05", "1997-08-01", "1997-09-30"),
            "1997-08-05 1997-08-10 1997-08-19 1997-08-24");
  EXPECT_EQ(days("FREQ=WEEKLY;INTERVAL=2;COUNT=4;BYDAY=TU,SU;WKST=SU", "1997-08-05", "1997-08-01", "1997-09-30"),
            "1997-08-05 1997-08-17 1997-08-19 1997-08-31");
}

TEST(CalRecur, Monthly) {
  EXPECT_EQ(days("FREQ=MONTHLY", "2026-10-15", "2026-12-01", "2027-02-28"), "12-15 2027-01-15 2027-02-15");
  // The 31st: only in months that have one.
  EXPECT_EQ(days("FREQ=MONTHLY", "2026-10-31", "2026-11-01", "2027-03-31"), "12-31 2027-01-31 2027-03-31");
  EXPECT_EQ(days("FREQ=MONTHLY;BYDAY=2TU", "2026-01-13", "2026-12-01", "2027-02-28"), "12-08 2027-01-12 2027-02-09");
  EXPECT_EQ(days("FREQ=MONTHLY;BYDAY=-1FR", "2026-01-30", "2026-11-01", "2027-01-31"),
            "11-27 12-25 2027-01-29");
  EXPECT_EQ(days("FREQ=MONTHLY;BYDAY=1MO,-1MO", "2026-12-07", "2026-12-01", "2027-01-31"),
            "12-07 12-28 2027-01-04 2027-01-25");
  EXPECT_EQ(days("FREQ=MONTHLY;BYMONTHDAY=1,15,-1", "2026-12-01", "2026-12-01", "2027-01-20"),
            "12-01 12-15 12-31 2027-01-01 2027-01-15");
  EXPECT_EQ(days("FREQ=MONTHLY;INTERVAL=3;BYMONTHDAY=10", "2026-03-10", "2026-12-01", "2027-07-01"),
            "12-10 2027-03-10 2027-06-10");
  EXPECT_EQ(days("FREQ=MONTHLY;COUNT=3;BYDAY=1WE", "2026-11-04", "2026-11-01", "2027-06-01"),
            "11-04 12-02 2027-01-06");
  // Friday the 13th.
  EXPECT_EQ(days("FREQ=MONTHLY;BYDAY=FR;BYMONTHDAY=13", "2026-02-13", "2026-01-01", "2027-12-31"),
            "02-13 03-13 11-13 2027-08-13");
  // Every weekday of a month, and the last working day by BYSETPOS.
  EXPECT_EQ(days("FREQ=MONTHLY;BYDAY=MO,TU,WE,TH,FR;BYSETPOS=-1", "2026-10-30", "2026-11-01", "2027-01-31"),
            "11-30 12-31 2027-01-29");
  EXPECT_EQ(days("FREQ=MONTHLY;BYMONTH=6,12;BYMONTHDAY=24", "2026-06-24", "2026-07-01", "2027-12-31"),
            "12-24 2027-06-24 2027-12-24");
  EXPECT_EQ(days("FREQ=MONTHLY;UNTIL=20270115T090000Z", "2026-11-15", "2026-12-01", "2027-06-01"),
            "12-15 2027-01-15");
}

TEST(CalRecur, Yearly) {
  EXPECT_EQ(days("FREQ=YEARLY", "2020-12-25", "2026-12-01", "2028-12-31"), "12-25 2027-12-25 2028-12-25");
  // 29 February: leap years only.
  EXPECT_EQ(days("FREQ=YEARLY", "2020-02-29", "2026-01-01", "2032-12-31"), "2028-02-29 2032-02-29");
  EXPECT_EQ(days("FREQ=YEARLY;BYMONTH=11;BYDAY=4TH", "2020-11-26", "2026-01-01", "2027-12-31"),
            "11-26 2027-11-25");
  EXPECT_EQ(days("FREQ=YEARLY;BYDAY=-1MO;BYMONTH=5", "2025-05-26", "2026-01-01", "2027-12-31"),
            "05-25 2027-05-31");
  EXPECT_EQ(days("FREQ=YEARLY;INTERVAL=2;BYMONTH=1,7;BYMONTHDAY=4", "2024-07-04", "2026-01-01", "2028-12-31"),
            "01-04 07-04 2028-01-04 2028-07-04");
  EXPECT_EQ(days("FREQ=YEARLY;COUNT=5", "2025-01-01", "2026-12-02", "2031-12-31"),
            "2027-01-01 2028-01-01 2029-01-01");
  EXPECT_EQ(days("FREQ=YEARLY;BYMONTH=12", "2021-12-02", "2026-12-01", "2027-12-31"), "12-02 2027-12-02");
  // The 20th Monday of the year.
  EXPECT_EQ(days("FREQ=YEARLY;BYDAY=20MO", "2026-05-18", "2026-01-01", "2027-12-31"), "05-18 2027-05-17");
  EXPECT_EQ(days("FREQ=YEARLY;UNTIL=20271231", "2020-03-16", "2026-01-01", "2030-12-31"), "03-16 2027-03-16");
}

TEST(CalRecur, EndsOnRulesThatNeverMatch) {
  EXPECT_EQ(days("FREQ=MONTHLY;BYMONTH=2;BYMONTHDAY=30", "2026-01-30", "2026-01-01", "2030-12-31"), "01-30");
  EXPECT_EQ(days("FREQ=YEARLY;BYMONTH=2;BYMONTHDAY=31;COUNT=3", "2026-01-30", "2026-01-01", "2199-12-31"), "01-30");
  EXPECT_EQ(days("FREQ=DAILY;INTERVAL=100000", "2026-01-30", "2026-01-01", "2199-12-31"), "01-30");
  RRule r;
  ASSERT_TRUE(parseRRule("FREQ=DAILY", r));
  std::vector<int32_t> out;
  EXPECT_EQ(expandRRule(r, 0, 0, INT64_MAX, 0, 10, &collect, &out, nullptr), 0);
}
