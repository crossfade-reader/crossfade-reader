// Every way an .ics gives a time, shown on a device in New York (and, for the 5k fault, on one that believes it is
// in UTC): the instant in UTC, then the device's wall time.

#include <gtest/gtest.h>

#include "CalTestSupport.h"

using namespace caltest;

namespace {

const char* kNy = "America/New_York";

std::string one(const std::string& start, const std::string& end, const char* device = kNy,
                const std::string& zones = "", const char* today = "2026-12-04") {
  return parsed(calendar(zones + event("UID:a\nSUMMARY:E\n" + start + "\n" + end)), today, 2, device);
}

}  // namespace

TEST(DeviceTime, UtcTime) {
  EXPECT_EQ(one("DTSTART:20261204T160000Z", "DTEND:20261204T170000Z"), "2026-12-04 11:00>12:00 E\n");
}

TEST(DeviceTime, ZoneWithItsBlockInTheFile) {
  EXPECT_EQ(one("DTSTART;TZID=America/New_York:20261204T110000", "DTEND;TZID=America/New_York:20261204T120000", kNy,
                newYorkBlock()),
            "2026-12-04 11:00>12:00 E\n");
  // Another zone's event on the same device.
  EXPECT_EQ(one("DTSTART;TZID=America/New_York:20261204T110000", "DTEND;TZID=America/New_York:20261204T120000",
                "America/Los_Angeles", newYorkBlock()),
            "2026-12-04 08:00>09:00 E\n");
}

TEST(DeviceTime, ZoneWithoutABlockUsesTheBuiltInRules) {
  EXPECT_EQ(one("DTSTART;TZID=America/New_York:20261204T110000", "DTEND;TZID=America/New_York:20261204T120000"),
            "2026-12-04 11:00>12:00 E\n");
  EXPECT_EQ(one("DTSTART;TZID=America/Los_Angeles:20261204T110000", "DTEND;TZID=America/Los_Angeles:20261204T120000"),
            "2026-12-04 14:00>15:00 E\n");
  EXPECT_EQ(one("DTSTART;TZID=Europe/London:20261204T160000", "DURATION:PT30M"), "2026-12-04 11:00>11:30 E\n");
}

TEST(DeviceTime, WindowsZoneNames) {
  EXPECT_EQ(one("DTSTART;TZID=Eastern Standard Time:20261204T110000", "DURATION:PT1H"), "2026-12-04 11:00>12:00 E\n");
  EXPECT_EQ(one("DTSTART;TZID=Pacific Standard Time:20261204T110000", "DURATION:PT1H"), "2026-12-04 14:00>15:00 E\n");
  EXPECT_EQ(one("DTSTART;TZID=\"(UTC-05:00) Eastern Time (US & Canada)\":20261204T110000", "DURATION:PT1H"),
            "2026-12-04 11:00>12:00 E\n");
  EXPECT_EQ(one("DTSTART;TZID=\"(UTC-08:00) Pacific Time (US & Canada)\":20261204T110000", "DURATION:PT1H"),
            "2026-12-04 14:00>15:00 E\n");
  // In summer the Windows name follows daylight saving like the place it stands for.
  EXPECT_EQ(one("DTSTART;TZID=Pacific Standard Time:20260704T110000", "DURATION:PT1H", kNy, "", "2026-07-04"),
            "2026-07-04 14:00>15:00 E\n");
  EXPECT_EQ(one("DTSTART;TZID=GMT Standard Time:20260704T160000", "DURATION:PT1H", kNy, "", "2026-07-04"),
            "2026-07-04 11:00>12:00 E\n");
}

TEST(DeviceTime, QuotedAndOffsetZoneNames) {
  EXPECT_EQ(one("DTSTART;TZID=\"America/Chicago\":20261204T100000", "DURATION:PT1H"), "2026-12-04 11:00>12:00 E\n");
  EXPECT_EQ(one("DTSTART;TZID=\"America/Chicago\";VALUE=DATE-TIME:20261204T100000", "DURATION:PT1H"),
            "2026-12-04 11:00>12:00 E\n");
  EXPECT_EQ(one("DTSTART;TZID=\"UTC-08:00\":20261204T110000", "DURATION:PT1H"), "2026-12-04 14:00>15:00 E\n");
  EXPECT_EQ(one("DTSTART;TZID=GMT+0100:20261204T170000", "DURATION:PT1H"), "2026-12-04 11:00>12:00 E\n");
  EXPECT_EQ(one("DTSTART;TZID=Etc/GMT+5:20261204T110000", "DURATION:PT1H"), "2026-12-04 11:00>12:00 E\n");

  cal::Zone z;
  EXPECT_TRUE(cal::builtinZone("\"Eastern Standard Time\"", z));
  EXPECT_TRUE(cal::builtinZone("UTC+05:30", z));
  EXPECT_EQ(cal::zoneOffsetForUtc(z, 0), 19800);
  EXPECT_TRUE(cal::builtinZone("Etc/GMT-3", z));
  EXPECT_EQ(cal::zoneOffsetForUtc(z, 0), 3 * 3600);
  EXPECT_FALSE(cal::builtinZone("UTC+25", z));
  EXPECT_FALSE(cal::builtinZone("UTC+5x", z));
  // An offset in front of a name that is not known does not make a zone: the offset does not say when it changes.
  EXPECT_FALSE(cal::builtinZone("(UTC-04:00) Somewhere Else", z));
}

TEST(DeviceTime, FloatingAndAllDayAreShownAsWritten) {
  EXPECT_EQ(one("DTSTART:20261204T110000", "DTEND:20261204T120000"), "2026-12-04 11:00>12:00 E\n");
  EXPECT_EQ(one("DTSTART:20261204T110000", "DTEND:20261204T120000", "Asia/Tokyo"), "2026-12-04 11:00>12:00 E\n");
  EXPECT_EQ(one("DTSTART;VALUE=DATE:20261204", "DTEND;VALUE=DATE:20261205"), "2026-12-04 * E\n");
  EXPECT_EQ(one("DTSTART;VALUE=DATE:20261204", "DTEND;VALUE=DATE:20261205", "Pacific/Auckland"), "2026-12-04 * E\n");
}

TEST(DeviceTime, UnknownZoneIsNamedOnceAndShownAsWritten) {
  Run run;
  parse(run,
        calendar(event("UID:a\nSUMMARY:A\nDTSTART;TZID=Mars/Olympus_Mons:20261204T110000\nDURATION:PT1H") +
                 event("UID:b\nSUMMARY:B\nDTSTART;TZID=Mars/Olympus_Mons:20261204T130000\nDURATION:PT1H") +
                 event("UID:c\nSUMMARY:C\nDTSTART;TZID=America/Santiago:20261204T150000\nDURATION:PT1H") +
                 event("UID:d\nSUMMARY:D\nDTSTART;TZID=America/Denver:20261204T090000\nDURATION:PT1H")),
        "2026-12-04", 2, kNy);
  EXPECT_EQ(run.text(), "2026-12-04 11:00>12:00 A\n2026-12-04 11:00>12:00 D\n2026-12-04 13:00>14:00 B\n"
                        "2026-12-04 15:00>16:00 C\n");
  EXPECT_EQ(run.stats.unknownZoneTimes, 3u);
  ASSERT_EQ(run.stats.unknownZoneCount, 2);
  EXPECT_STREQ(run.stats.unknownZones[0].id, "Mars/Olympus_Mons");
  EXPECT_EQ(run.stats.unknownZones[0].events, 2u);
  EXPECT_STREQ(run.stats.unknownZones[1].id, "America/Santiago");
  EXPECT_EQ(run.stats.unknownZones[1].events, 1u);
}

// iCloud, Google and Outlook write these; none may count as unknown.
TEST(DeviceTime, TheUsualFeedsHaveNoUnknownZones) {
  const char* ids[] = {"America/New_York", "America/Los_Angeles", "America/Chicago", "America/Denver", "Europe/London",
                       "Europe/Paris", "Asia/Tokyo", "Asia/Kolkata", "Australia/Sydney", "UTC", "Etc/UTC", "GMT",
                       "US/Eastern", "US/Pacific", "Eastern Standard Time", "Central Standard Time",
                       "Mountain Standard Time", "Pacific Standard Time", "GMT Standard Time",
                       "W. Europe Standard Time", "India Standard Time", "(UTC-05:00) Eastern Time (US & Canada)",
                       "(UTC-06:00) Central Time (US & Canada)", "(UTC-07:00) Mountain Time (US & Canada)",
                       "(UTC-08:00) Pacific Time (US & Canada)", "(UTC) Coordinated Universal Time",
                       "(UTC+00:00) Dublin, Edinburgh, Lisbon, London", "GMT-0500", "UTC+01:00"};
  cal::Zone z;
  for (const char* id : ids) EXPECT_TRUE(cal::builtinZone(id, z)) << id;
}

// A long-lived calendar names more zones than the ten the parser used to keep (5k: "27 unknown-zone times").
TEST(DeviceTime, ManyZonesInOneFile) {
  const char* ids[] = {"America/Chicago", "America/Denver", "America/Phoenix", "America/Anchorage", "America/Halifax",
                       "Europe/London", "Europe/Paris", "Europe/Berlin", "Europe/Rome", "Europe/Madrid", "Asia/Tokyo",
                       "Asia/Kolkata", "Asia/Dubai", "Australia/Sydney", "America/Los_Angeles"};
  std::string body = newYorkBlock();
  int n = 0;
  for (const char* id : ids) {
    body += event("UID:z" + std::to_string(n++) + "\nSUMMARY:Z\nDTSTART;TZID=" + id + ":20261101T120000\nDURATION:PT1H");
  }
  body += event("UID:last\nSUMMARY:Last\nDTSTART;TZID=America/Los_Angeles:20261204T110000\nDURATION:PT1H");
  Run run;
  parse(run, calendar(body), "2026-12-04", 2, kNy);
  EXPECT_EQ(run.text(), "2026-12-04 14:00>15:00 Last\n");
  EXPECT_EQ(run.stats.unknownZoneTimes, 0u);
}

TEST(DeviceTime, RepeatingEventInAnotherZoneWithExdateAndRecurrenceId) {
  // Weekly at 09:00 Los Angeles = 12:00 New York. One date is removed, one is moved to 10:30.
  const std::string ics = calendar(
      event("UID:r\nSUMMARY:Sync\nDTSTART;TZID=America/Los_Angeles:20261102T090000\n"
            "DTEND;TZID=America/Los_Angeles:20261102T093000\nRRULE:FREQ=WEEKLY;BYDAY=MO\n"
            "EXDATE;TZID=America/Los_Angeles:20261207T090000") +
      event("UID:r\nSUMMARY:Sync moved\nRECURRENCE-ID;TZID=America/Los_Angeles:20261214T090000\n"
            "DTSTART;TZID=America/Los_Angeles:20261214T103000\nDTEND;TZID=America/Los_Angeles:20261214T110000"));
  EXPECT_EQ(parsed(ics, "2026-11-30", 23, kNy),
            "2026-11-30 12:00>12:30 Sync\n2026-12-14 13:30>14:00 Sync moved\n2026-12-21 12:00>12:30 Sync\n");
  // The exclusion and the replacement given in UTC name the same instants.
  const std::string utc = calendar(
      event("UID:r\nSUMMARY:Sync\nDTSTART;TZID=America/Los_Angeles:20261102T090000\nDURATION:PT30M\n"
            "RRULE:FREQ=WEEKLY;BYDAY=MO\nEXDATE:20261207T170000Z") +
      event("UID:r\nSUMMARY:Sync moved\nRECURRENCE-ID:20261214T170000Z\nDTSTART:20261214T183000Z\nDURATION:PT30M"));
  EXPECT_EQ(parsed(utc, "2026-11-30", 23, kNy),
            "2026-11-30 12:00>12:30 Sync\n2026-12-14 13:30>14:00 Sync moved\n2026-12-21 12:00>12:30 Sync\n");
}

TEST(DeviceTime, ClockChangeDays) {
  // 1 November 2026: New York goes back at 02:00. A UTC event keeps its instant; the local time moves an hour.
  EXPECT_EQ(parsed(calendar(event("UID:a\nSUMMARY:Before\nDTSTART:20261031T150000Z\nDURATION:PT1H") +
                            event("UID:b\nSUMMARY:After\nDTSTART:20261101T150000Z\nDURATION:PT1H")),
                   "2026-10-31", 2, kNy),
            "2026-10-31 11:00>12:00 Before\n2026-11-01 10:00>11:00 After\n");
  // A daily 09:00 London event across both changes (London went back a week earlier, on 25 October).
  EXPECT_EQ(parsed(calendar(event("UID:d\nSUMMARY:D\nDTSTART;TZID=Europe/London:20261023T090000\nDURATION:PT15M\n"
                                  "RRULE:FREQ=DAILY")),
                   "2026-10-24", 2, kNy),
            "2026-10-24 04:00>04:15 D\n2026-10-25 05:00>05:15 D\n");
  EXPECT_EQ(parsed(calendar(event("UID:d\nSUMMARY:D\nDTSTART;TZID=Europe/London:20261023T090000\nDURATION:PT15M\n"
                                  "RRULE:FREQ=DAILY")),
                   "2026-10-31", 2, kNy),
            "2026-10-31 05:00>05:15 D\n2026-11-01 04:00>04:15 D\n");
  // 8 March 2026: New York goes forward. A weekly 08:00 New York event stays at 08:00.
  EXPECT_EQ(parsed(calendar(event("UID:w\nSUMMARY:W\nDTSTART;TZID=America/New_York:20260301T080000\nDURATION:PT1H\n"
                                  "RRULE:FREQ=WEEKLY")),
                   "2026-03-01", 9, kNy),
            "2026-03-01 08:00>09:00 W\n2026-03-08 08:00>09:00 W\n");
}

// The public moon and astronomy calendar the owner follows writes every timed event in UTC with no zone block,
// and its all-day events as dates (its own December 2026 lines).
TEST(DeviceTime, AstronomyFeedForms) {
  const std::string ics = calendar(event("UID:1\nSUMMARY:New Moon\nDTSTART:20261209T005146Z\nDTEND:20261209T005146Z") +
                                   event("UID:2\nSUMMARY:Geminids\nDTSTART;VALUE=DATE:20261213\nDTEND;VALUE=DATE:20261215"));
  EXPECT_EQ(parsed(ics, "2026-12-08", 8, kNy), "2026-12-08 19:51>19:51 New Moon\n2026-12-13..2026-12-14 * Geminids\n");
  // 5k, a device that believed it was in UTC: the same event a day and hours off.
  EXPECT_EQ(parsed(ics, "2026-12-08", 8, "UTC"), "2026-12-09 00:51>00:51 New Moon\n2026-12-13..2026-12-14 * Geminids\n");
}

// Which fault makes "11:00 am" show as "7:00 pm" for someone in New York? 5k's device believed it was in UTC
// (offset 0). Each candidate, as 5k showed it and as it is shown now.
TEST(DeviceTime, The5kFaultReplayed) {
  struct Case {
    const char* what;
    const char* start;
    const char* in5k;
    const char* now;
  };
  const Case cases[] = {
      {"11:00 Eastern, in UTC", "DTSTART:20261204T160000Z", "16:00", "11:00"},
      {"11:00 Eastern, by zone", "DTSTART;TZID=America/New_York:20261204T110000", "16:00", "11:00"},
      {"11:00 Eastern, Windows name", "DTSTART;TZID=Eastern Standard Time:20261204T110000", "16:00", "11:00"},
      {"11:00 floating", "DTSTART:20261204T110000", "11:00", "11:00"},
      {"11:00 in an unknown zone", "DTSTART;TZID=Mars/Olympus_Mons:20261204T110000", "11:00", "11:00"},
      // The only ones that give 19:00: the instant is 19:00 UTC, which is 11:00 on the US Pacific coast.
      {"11:00 Pacific, in UTC", "DTSTART:20261204T190000Z", "19:00", "14:00"},
      {"11:00 Pacific, by zone", "DTSTART;TZID=America/Los_Angeles:20261204T110000", "19:00", "14:00"},
  };
  for (const Case& c : cases) {
    const std::string body = calendar(event(std::string("UID:a\nSUMMARY:E\nDURATION:PT1H\n") + c.start));
    EXPECT_EQ(parsed(body, "2026-12-04", 2, "UTC").substr(11, 5), c.in5k) << c.what;
    EXPECT_EQ(parsed(body, "2026-12-04", 2, kNy).substr(11, 5), c.now) << c.what;
  }
}

namespace {
std::vector<std::string> g_trace;
void record(void*, const char* written, bool hasUtc, int64_t utc, int64_t wall) {
  g_trace.push_back(std::string(written) + " | " + (hasUtc ? stamp(utc, true) + " UTC" : std::string("-")) + " | " +
                    stamp(wall, true).substr(11));
}
}  // namespace

TEST(DeviceTime, TraceSaysWhatWasWrittenTheInstantAndTheLocalTime) {
  g_trace.clear();
  cal::Zone zone;
  ASSERT_TRUE(cal::builtinZone(kNy, zone));
  std::vector<cal::Occurrence> storage(20);
  cal::EventList list(storage.data(), 20);
  auto* parser = new cal::IcsParser(list, day("2026-12-04"), 2, &deviceOffset, &zone, 0);
  parser->setTrace(&record, nullptr, 4);
  const std::string ics = calendar(event("UID:a\nSUMMARY:A\nDTSTART;TZID=America/Los_Angeles:20261204T110000\nDURATION:PT1H") +
                                   event("UID:b\nSUMMARY:B\nDTSTART:20261204T160000Z\nDURATION:PT1H") +
                                   event("UID:c\nSUMMARY:C\nDTSTART:20261204T093000\nDURATION:PT1H") +
                                   event("UID:d\nSUMMARY:D\nDTSTART;VALUE=DATE:20261204") +
                                   event("UID:e\nSUMMARY:E\nDTSTART:20261204T170000Z\nDURATION:PT1H"));
  parser->feed(ics.data(), ics.size());
  parser->finish();
  delete parser;
  ASSERT_EQ(g_trace.size(), 4u);  // no more than asked
  EXPECT_EQ(g_trace[0], "2026-12-04 11:00 America/Los_Angeles | 2026-12-04 19:00 UTC | 14:00");
  EXPECT_EQ(g_trace[1], "2026-12-04 16:00 Z | 2026-12-04 16:00 UTC | 11:00");
  EXPECT_EQ(g_trace[2], "2026-12-04 09:30 (no zone) | - | 09:30");
  EXPECT_EQ(g_trace[3], "2026-12-04 (all day) | - | 00:00");
}

// The 5m fault: the clock chip read 09:44 local, and the calendar's "now" came out as 04:44 because the place's
// offset was added to it a second time.
TEST(DeviceTime, NowIsTheClockAsItReads) {
  const int64_t clock = static_cast<int64_t>(cal::daysFromCivil(2026, 12, 4)) * cal::kDay + 9 * 3600 + 44 * 60;
  int64_t wall = 0;
  ASSERT_TRUE(cal::deviceNowWall(true, clock, 0, -5 * 3600, wall));
  EXPECT_EQ(wall, clock);
  EXPECT_EQ(cal::secondOfDay(wall), 9 * 3600 + 44 * 60);
  // A network time alongside changes nothing.
  ASSERT_TRUE(cal::deviceNowWall(true, clock, clock + 5 * 3600, -5 * 3600, wall));
  EXPECT_EQ(wall, clock);
}

TEST(DeviceTime, NowWithoutAClockIsTheNetworkTimeMovedToThePlace) {
  const int64_t utc = static_cast<int64_t>(cal::daysFromCivil(2026, 12, 4)) * cal::kDay + 14 * 3600 + 44 * 60;
  int64_t wall = 0;
  ASSERT_TRUE(cal::deviceNowWall(false, 0, utc, -5 * 3600, wall));
  EXPECT_EQ(cal::secondOfDay(wall), 9 * 3600 + 44 * 60);
  EXPECT_FALSE(cal::deviceNowWall(false, 0, 0, -5 * 3600, wall));
}
