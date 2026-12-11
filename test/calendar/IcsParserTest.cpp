#include <gtest/gtest.h>

#include <random>
#include <string>

#include "CalTestSupport.h"

using namespace cal;
using namespace caltest;

// --- Lines and text ---------------------------------------------------------------------------------------------

TEST(IcsParser, UnfoldsLinesAndUnescapesText) {
  // Folded with a space and with a tab, once in the middle of a UTF-8 character (é = C3 A9), CRLF line ends.
  const std::string ics = calendar(
      "BEGIN:VEVENT\r\nUID:a\r\nDTSTART:20261203T100000\r\nSUMMARY:Lunch\\, then a walk\\; caf\xC3\r\n \xA9 "
      "by the\r\n\t river\\nsecond line \\\\ done\r\nLOCATION:Room 2\\, Main St\r\nEND:VEVENT\r\n");
  for (size_t piece : {size_t{0}, size_t{1}, size_t{2}, size_t{7}, size_t{64}}) {
    Run run;
    parse(run, ics, "2026-12-02", 7, "UTC", piece);
    ASSERT_EQ(run.list.count(), 1) << piece;
    EXPECT_STREQ(run.list[0].title, "Lunch, then a walk; caf\xC3\xA9 by the river second line \\ done");
    EXPECT_STREQ(run.list[0].location, "Room 2, Main St");
  }
}

TEST(IcsParser, TakesBareLineFeedsAndNoFinalNewline) {
  const std::string ics =
      "BEGIN:VCALENDAR\nX-WR-CALNAME:My \\\"own\\\" calendar\nBEGIN:VEVENT\nSUMMARY:One\nDTSTART:20261203T100000\n"
      "END:VEVENT\nEND:VCALENDAR";
  Run run;
  parse(run, ics, "2026-12-02", 7);
  EXPECT_EQ(run.text(), "2026-12-03 10:00>10:00 One\n");
  EXPECT_EQ(run.name, "My \"own\" calendar");
  EXPECT_TRUE(run.stats.sawCalendar);
  EXPECT_TRUE(run.stats.sawEnd);
}

TEST(IcsParser, CutsLongTextOnACharacterBoundary) {
  char out[8];
  unescapeText("abcdef\xC3\xA9xyz", out, sizeof(out));  // é would be cut in half at 7 bytes
  EXPECT_STREQ(out, "abcdef");
  unescapeText("abcde\xC3\xA9xyz", out, sizeof(out));
  EXPECT_STREQ(out, "abcde\xC3\xA9");
  unescapeText("abcd\xE2\x80\x99z", out, sizeof(out));  // a three-byte character that just fits
  EXPECT_STREQ(out, "abcd\xE2\x80\x99");
  unescapeText("abcde\xE2\x80\x99z", out, sizeof(out));
  EXPECT_STREQ(out, "abcde");
  unescapeText("  a \\n\\n  b\t\x01 ", out, sizeof(out));
  EXPECT_STREQ(out, "a b");
  unescapeText("", out, sizeof(out));
  EXPECT_STREQ(out, "");
  unescapeText("x\\", out, sizeof(out));
  EXPECT_STREQ(out, "x");
  // A title longer than the field.
  const std::string ics = calendar(event("DTSTART:20261203T100000\nSUMMARY:" + std::string(300, 'x')));
  Run run;
  parse(run, ics, "2026-12-02", 7);
  ASSERT_EQ(run.list.count(), 1);
  EXPECT_EQ(strlen(run.list[0].title), sizeof(Occurrence::title) - 1);
}

TEST(IcsParser, IgnoresAlarmsToDosAndPropertyParameters) {
  const std::string ics = calendar(
      "BEGIN:VTODO\r\nSUMMARY:A task\r\nDTSTART:20261203T080000\r\nEND:VTODO\r\n"
      "BEGIN:VEVENT\r\nDTSTART;VALUE=DATE-TIME:20261203T100000\r\nSUMMARY;LANGUAGE=en;X-P=\"a:b;c\":Real title\r\n"
      "item1.LOCATION:Grouped\r\n"
      "BEGIN:VALARM\r\nSUMMARY:Alarm title\r\nDURATION:PT5M\r\nDESCRIPTION:x\r\nBEGIN:X-NESTED\r\nSUMMARY:deeper\r\n"
      "END:X-NESTED\r\nEND:VALARM\r\nEND:VEVENT\r\n");
  Run run;
  parse(run, ics, "2026-12-02", 7);
  EXPECT_EQ(run.text(), "2026-12-03 10:00>10:00 Real title @ Grouped\n");
  EXPECT_EQ(run.stats.events, 1u);
}

// --- Kinds of time ----------------------------------------------------------------------------------------------

TEST(IcsParser, AllDayAndTimedEvents) {
  const std::string ics = calendar(
      event("DTSTART;VALUE=DATE:20261203\nDTEND;VALUE=DATE:20261204\nSUMMARY:Rent due") +
      event("DTSTART;VALUE=DATE:20261205\nSUMMARY:No end given") +
      event("DTSTART;VALUE=DATE:20261206\nDURATION:P2D\nSUMMARY:Two days by duration") +
      event("DTSTART:20261203T093000\nDTEND:20261203T094500\nSUMMARY:Stand-up") +
      event("DTSTART:20261203T150000\nDURATION:PT45M\nSUMMARY:Dentist\nLOCATION:Main Street") +
      event("DTSTART:20261204T120000\nSUMMARY:A moment"));
  EXPECT_EQ(parsed(ics, "2026-12-02", 30, "America/New_York"),
            "2026-12-03 * Rent due\n"
            "2026-12-03 09:30>09:45 Stand-up\n"
            "2026-12-03 15:00>15:45 Dentist @ Main Street\n"
            "2026-12-04 12:00>12:00 A moment\n"
            "2026-12-05 * No end given\n"
            "2026-12-06..2026-12-07 * Two days by duration\n");
}

TEST(IcsParser, UtcTimesBecomeDeviceTimes) {
  const std::string ics = calendar(event("DTSTART:20261203T160000Z\nDTEND:20261203T170000Z\nSUMMARY:Design review") +
                                   event("DTSTART:20260703T160000Z\nDTEND:20260703T170000Z\nSUMMARY:In summer") +
                                   event("DTSTART:20261204T033000Z\nDURATION:PT1H\nSUMMARY:Late call"));
  EXPECT_EQ(parsed(ics, "2026-12-02", 7, "America/New_York"),
            "2026-12-03 11:00>12:00 Design review\n2026-12-03 22:30>23:30 Late call\n");
  EXPECT_EQ(parsed(ics, "2026-07-01", 7, "America/New_York"), "2026-07-03 12:00>13:00 In summer\n");
  EXPECT_EQ(parsed(ics, "2026-12-02", 7, "Asia/Tokyo"),
            "2026-12-04 01:00>02:00 Design review\n2026-12-04 12:30>13:30 Late call\n");
  EXPECT_EQ(parsed(ics, "2026-12-02", 7, "UTC"),
            "2026-12-03 16:00>17:00 Design review\n2026-12-04 03:30>04:30 Late call\n");
}

TEST(IcsParser, ZoneFromTheFeedsOwnBlock) {
  // A zone only this feed knows: UTC+05:45 in winter, +06:45 from the first Sunday of April to the last of October.
  const std::string zone =
      "BEGIN:VTIMEZONE\r\nTZID:Test/Odd\r\nBEGIN:STANDARD\r\nDTSTART:20001029T030000\r\nTZOFFSETFROM:+0645\r\n"
      "TZOFFSETTO:+0545\r\nRRULE:FREQ=YEARLY;BYMONTH=10;BYDAY=-1SU\r\nEND:STANDARD\r\nBEGIN:DAYLIGHT\r\n"
      "DTSTART:20000402T020000\r\nTZOFFSETFROM:+0545\r\nTZOFFSETTO:+0645\r\nRRULE:FREQ=YEARLY;BYMONTH=4;BYDAY=1SU\r\n"
      "END:DAYLIGHT\r\nEND:VTIMEZONE\r\n";
  const std::string ics =
      calendar(zone + event("DTSTART;TZID=Test/Odd:20261203T120000\nDTEND;TZID=Test/Odd:20261203T130000\nSUMMARY:Winter") +
               event("DTSTART;TZID=\"Test/Odd\":20260703T120000\nDTEND;TZID=\"Test/Odd\":20260703T130000\nSUMMARY:Summer"));
  Run run;
  parse(run, ics, "2026-12-02", 7, "UTC");
  EXPECT_EQ(run.text(), "2026-12-03 06:15>07:15 Winter\n");
  EXPECT_EQ(run.stats.unknownZoneTimes, 0u);
  EXPECT_EQ(parsed(ics, "2026-07-01", 7, "UTC"), "2026-07-03 05:15>06:15 Summer\n");
}

TEST(IcsParser, ZoneFromTheBuiltInTableWhenTheFeedHasNone) {
  const std::string ics = calendar(
      event("DTSTART;TZID=Europe/Berlin:20261209T150000\nDTEND;TZID=Europe/Berlin:20261209T160000\nSUMMARY:Berlin call") +
      event("DTSTART;TZID=Pacific Standard Time:20261209T090000\nDURATION:PT30M\nSUMMARY:Seattle"));
  Run run;
  parse(run, ics, "2026-12-02", 14, "America/New_York");
  EXPECT_EQ(run.text(), "2026-12-09 09:00>10:00 Berlin call\n2026-12-09 12:00>12:30 Seattle\n");
  EXPECT_EQ(run.stats.unknownZoneTimes, 0u);
}

TEST(IcsParser, TheFeedsBlockWinsOverTheBuiltInTable) {
  // A feed that defines "America/New_York" as UTC-3 all year: its word is taken.
  const std::string zone =
      "BEGIN:VTIMEZONE\r\nTZID:America/New_York\r\nBEGIN:STANDARD\r\nDTSTART:19700101T000000\r\nTZOFFSETFROM:-0300\r\n"
      "TZOFFSETTO:-0300\r\nEND:STANDARD\r\nEND:VTIMEZONE\r\n";
  const std::string ics = calendar(zone + event("DTSTART;TZID=America/New_York:20261203T120000\nSUMMARY:Noon"));
  EXPECT_EQ(parsed(ics, "2026-12-02", 7, "UTC"), "2026-12-03 15:00>15:00 Noon\n");
}

TEST(IcsParser, FloatingTimesAreTheDevicesOwn) {
  const std::string ics = calendar(event("DTSTART:20261203T080000\nDTEND:20261203T083000\nSUMMARY:Wake up"));
  EXPECT_EQ(parsed(ics, "2026-12-02", 7, "America/New_York"), "2026-12-03 08:00>08:30 Wake up\n");
  EXPECT_EQ(parsed(ics, "2026-12-02", 7, "Asia/Tokyo"), "2026-12-03 08:00>08:30 Wake up\n");
}

TEST(IcsParser, AnUnknownZoneIsShownAsLocalAndCounted) {
  const std::string ics = calendar(
      event("DTSTART;TZID=Mars/Olympus_Mons:20261203T080000\nDTEND;TZID=Mars/Olympus_Mons:20261203T090000\nSUMMARY:Dust") +
      event("DTSTART;TZID=Mars/Olympus_Mons:20261204T080000\nSUMMARY:More dust") +
      event("DTSTART;TZID=Europe/Paris:20261204T080000\nSUMMARY:Known"));
  Run run;
  parse(run, ics, "2026-12-02", 7, "America/New_York");
  EXPECT_EQ(run.text(), "2026-12-03 08:00>09:00 Dust\n2026-12-04 02:00>02:00 Known\n2026-12-04 08:00>08:00 More dust\n");
  EXPECT_EQ(run.stats.unknownZoneTimes, 2u);
}

TEST(IcsParser, NineOClockInNewYorkAcrossAClockChange) {
  // A weekly 09:00 New York meeting. Europe leaves daylight saving on 25 October 2026, the US a week later on
  // 1 November, so read in London the meeting moves for one week.
  const std::string meeting = event(
      "UID:m1\nDTSTART;TZID=America/New_York:20261007T090000\nDTEND;TZID=America/New_York:20261007T093000\n"
      "RRULE:FREQ=WEEKLY\nSUMMARY:Sync");
  for (const std::string& ics : {calendar(std::string(newYorkBlock()) + meeting), calendar(meeting)}) {
    EXPECT_EQ(parsed(ics, "2026-10-12", 28, "Europe/London"),
              "2026-10-14 14:00>14:30 Sync\n"   // both on summer time: 5 hours apart
              "2026-10-21 14:00>14:30 Sync\n"
              "2026-10-28 13:00>13:30 Sync\n"   // London back on GMT, New York still EDT: 4 hours
              "2026-11-04 14:00>14:30 Sync\n");  // New York on EST: 5 hours again
    // On a device in New York it is 09:00 every week, either side of the change.
    EXPECT_EQ(parsed(ics, "2026-10-26", 14, "America/New_York"),
              "2026-10-28 09:00>09:30 Sync\n2026-11-04 09:00>09:30 Sync\n");
    // And in spring (8 March 2026): 09:00 before and after, while UTC sees it move from 14:00 to 13:00.
    const std::string spring = calendar(event(
        "DTSTART;TZID=America/New_York:20260304T090000\nDURATION:PT30M\nRRULE:FREQ=WEEKLY;COUNT=2\nSUMMARY:Sync"));
    EXPECT_EQ(parsed(spring, "2026-03-01", 14, "America/New_York"),
              "2026-03-04 09:00>09:30 Sync\n2026-03-11 09:00>09:30 Sync\n");
    EXPECT_EQ(parsed(spring, "2026-03-01", 14, "UTC"), "2026-03-04 14:00>14:30 Sync\n2026-03-11 13:00>13:30 Sync\n");
  }
}

// --- Repeating events ---------------------------------------------------------------------------------------------

TEST(IcsParser, RepeatingEventsInTheWindow) {
  const std::string ics = calendar(
      std::string(newYorkBlock()) +
      event("UID:1\nDTSTART;TZID=America/New_York:20260105T093000\nDTEND;TZID=America/New_York:20260105T094500\n"
            "RRULE:FREQ=WEEKLY;BYDAY=MO,TU,WE,TH,FR\nSUMMARY:Stand-up") +
      event("UID:2\nDTSTART;VALUE=DATE:20260103\nRRULE:FREQ=MONTHLY;BYMONTHDAY=3\nSUMMARY:Rent due") +
      event("UID:3\nDTSTART;TZID=America/New_York:20260112T140000\nDURATION:PT1H\nRRULE:FREQ=MONTHLY;BYDAY=2MO\n"
            "SUMMARY:Planning") +
      event("UID:4\nDTSTART;VALUE=DATE:20200316\nRRULE:FREQ=YEARLY\nSUMMARY:Birthday") +
      event("UID:5\nDTSTART:20261101T180000Z\nDURATION:PT1H\nRRULE:FREQ=DAILY;INTERVAL=10;COUNT=4\nSUMMARY:Every ten days") +
      event("UID:6\nDTSTART;TZID=America/New_York:20261006T180000\nDURATION:PT1H\n"
            "RRULE:FREQ=WEEKLY;UNTIL=20261209T045959Z\nSUMMARY:Class"));
  // Planning (14 Dec) and the birthday are outside the week; "Every ten days" used up its four on 1 December; the
  // class ends with UNTIL at 23:59:59 New York time on the 8th, so the 8th is its last.
  EXPECT_EQ(parsed(ics, "2026-12-02", 7, "America/New_York"),
            "2026-12-02 09:30>09:45 Stand-up\n"
            "2026-12-03 * Rent due\n"
            "2026-12-03 09:30>09:45 Stand-up\n"
            "2026-12-04 09:30>09:45 Stand-up\n"
            "2026-12-07 09:30>09:45 Stand-up\n"
            "2026-12-08 09:30>09:45 Stand-up\n"
            "2026-12-08 18:00>19:00 Class\n");
  EXPECT_EQ(parsed(ics, "2026-12-09", 7, "America/New_York"),
            "2026-12-09 09:30>09:45 Stand-up\n"
            "2026-12-10 09:30>09:45 Stand-up\n"
            "2026-12-11 09:30>09:45 Stand-up\n"
            "2026-12-14 09:30>09:45 Stand-up\n"
            "2026-12-14 14:00>15:00 Planning\n"
            "2026-12-15 09:30>09:45 Stand-up\n");
}

TEST(IcsParser, UnsupportedRulesShowOnlyTheFirstDate) {
  const std::string ics = calendar(event("DTSTART:20261203T100000\nRRULE:FREQ=YEARLY;BYWEEKNO=49\nSUMMARY:Week 49") +
                                   event("DTSTART:20261204T100000\nRRULE:FREQ=HOURLY\nSUMMARY:Hourly") +
                                   event("DTSTART:20261205T100000\nRRULE:FREQ=NEVER\nSUMMARY:Bad rule"));
  Run run;
  parse(run, ics, "2026-12-02", 30);
  EXPECT_EQ(run.text(),
            "2026-12-03 10:00>10:00 Week 49\n2026-12-04 10:00>10:00 Hourly\n2026-12-05 10:00>10:00 Bad rule\n");
  EXPECT_EQ(run.stats.unsupportedRules, 2u);
  EXPECT_EQ(run.stats.badLines, 1u);
}

TEST(IcsParser, ExcludedDates) {
  const std::string ics = calendar(
      std::string(newYorkBlock()) +
      // One EXDATE per line with TZID (Google), several on a line, one in UTC, one as a plain date.
      event("UID:1\nDTSTART;TZID=America/New_York:20261130T093000\nDURATION:PT15M\nRRULE:FREQ=DAILY\n"
            "EXDATE;TZID=America/New_York:20261203T093000\n"
            "EXDATE;TZID=America/New_York:20261205T093000,20261206T093000\n"
            "EXDATE:20261208T143000Z\n"
            "EXDATE;VALUE=DATE:20261210\n"
            "EXDATE;TZID=America/New_York:20261204T100000\n"  // another time of day: excludes nothing
            "EXDATE:garbage\n"
            "SUMMARY:Daily") +
      event("UID:2\nDTSTART;VALUE=DATE:20261201\nRRULE:FREQ=DAILY;COUNT=5\nEXDATE;VALUE=DATE:20261203\n"
            "EXDATE;VALUE=DATE:20261204\nSUMMARY:Whole days"));
  Run run;
  parse(run, ics, "2026-12-02", 10, "America/New_York");
  EXPECT_EQ(run.text(),
            "2026-12-02 * Whole days\n"
            "2026-12-02 09:30>09:45 Daily\n"
            "2026-12-04 09:30>09:45 Daily\n"
            "2026-12-05 * Whole days\n"
            "2026-12-07 09:30>09:45 Daily\n"
            "2026-12-09 09:30>09:45 Daily\n"
            "2026-12-11 09:30>09:45 Daily\n");
  EXPECT_EQ(run.stats.badLines, 1u);
}

TEST(IcsParser, AnOverrideReplacesOneOccurrence) {
  const std::string master = event(
      "UID:standup\nDTSTART;TZID=America/New_York:20261130T093000\nDURATION:PT15M\nRRULE:FREQ=DAILY\nSUMMARY:Stand-up");
  const std::string moved = event(
      "UID:standup\nRECURRENCE-ID;TZID=America/New_York:20261203T093000\n"
      "DTSTART;TZID=America/New_York:20261203T110000\nDURATION:PT30M\nSUMMARY:Stand-up (late)\nLOCATION:Room 4");
  // Moved to another day altogether, named in UTC (09:30 New York on the 4th is 14:30 UTC).
  const std::string movedDay = event(
      "UID:standup\nRECURRENCE-ID:20261204T143000Z\nDTSTART:20261206T150000Z\nDURATION:PT15M\nSUMMARY:Stand-up (Sunday)");
  const std::string cancelledOne = event(
      "UID:standup\nRECURRENCE-ID;TZID=America/New_York:20261205T093000\n"
      "DTSTART;TZID=America/New_York:20261205T093000\nSTATUS:CANCELLED\nSUMMARY:Stand-up");
  // The same RECURRENCE-ID under another UID touches nothing.
  const std::string stranger = event(
      "UID:other\nRECURRENCE-ID;TZID=America/New_York:20261202T093000\n"
      "DTSTART;TZID=America/New_York:20261202T200000\nSUMMARY:Unrelated");
  const char* expected =
      "2026-12-02 09:30>09:45 Stand-up\n"
      "2026-12-02 20:00>20:00 Unrelated\n"
      "2026-12-03 11:00>11:30 Stand-up (late) @ Room 4\n"
      "2026-12-06 09:30>09:45 Stand-up\n"
      "2026-12-06 10:00>10:15 Stand-up (Sunday)\n"
      "2026-12-07 09:30>09:45 Stand-up\n";
  // The overrides after the repeating event, before it, and around it.
  const std::string zone = newYorkBlock();
  for (const std::string& body : {zone + master + moved + movedDay + cancelledOne + stranger,
                                  zone + moved + movedDay + cancelledOne + stranger + master,
                                  zone + cancelledOne + moved + master + stranger + movedDay}) {
    Run run;
    parse(run, calendar(body), "2026-12-02", 6, "America/New_York");
    EXPECT_EQ(run.text(), expected);
    EXPECT_EQ(run.stats.overridden, 3u);
    EXPECT_EQ(run.stats.cancelled, 1u);
  }
}

TEST(IcsParser, AnOverrideOfAnAllDayEventAndFromOutsideTheWindow) {
  const std::string ics = calendar(
      event("UID:rent\nDTSTART;VALUE=DATE:20260103\nRRULE:FREQ=MONTHLY\nSUMMARY:Rent due") +
      event("UID:rent\nRECURRENCE-ID;VALUE=DATE:20261203\nDTSTART;VALUE=DATE:20261204\nSUMMARY:Rent due (moved)") +
      // Next month's is moved INTO this window from outside it.
      event("UID:rent\nRECURRENCE-ID;VALUE=DATE:20270103\nDTSTART;VALUE=DATE:20261208\nSUMMARY:January's rent, early"));
  EXPECT_EQ(parsed(ics, "2026-12-02", 14),
            "2026-12-04 * Rent due (moved)\n2026-12-08 * January's rent, early\n");
  // And seen from January, that occurrence is gone.
  EXPECT_EQ(parsed(ics, "2026-12-30", 14), "");
}

TEST(IcsParser, CancelledEventsAreLeftOut) {
  const std::string ics = calendar(event("DTSTART:20261203T100000\nSTATUS:CANCELLED\nSUMMARY:Off") +
                                   event("DTSTART:20261203T110000\nSTATUS:cancelled\nSUMMARY:Off too") +
                                   event("DTSTART:20261203T120000\nSTATUS:TENTATIVE\nSUMMARY:Maybe") +
                                   event("DTSTART:20261203T130000\nSTATUS:CONFIRMED\nSUMMARY:On") +
                                   event("DTSTART:20261201T100000\nRRULE:FREQ=DAILY\nSTATUS:CANCELLED\nSUMMARY:Series off"));
  Run run;
  parse(run, ics, "2026-12-02", 7);
  EXPECT_EQ(run.text(), "2026-12-03 12:00>12:00 Maybe\n2026-12-03 13:00>13:00 On\n");
  EXPECT_EQ(run.stats.cancelled, 3u);
}

// --- The window -------------------------------------------------------------------------------------------------

TEST(IcsParser, KeepsOnlyTheWindow) {
  const std::string ics = calendar(
      event("DTSTART:20261201T235900\nSUMMARY:Yesterday, a moment") +
      event("DTSTART:20261201T230000\nDTEND:20261202T000000\nSUMMARY:Ended at midnight") +
      event("DTSTART:20261201T230000\nDTEND:20261202T003000\nSUMMARY:Ran into today") +
      event("DTSTART;VALUE=DATE:20261201\nSUMMARY:Yesterday all day") +
      event("DTSTART;VALUE=DATE:20261128\nDTEND;VALUE=DATE:20261203\nSUMMARY:Five days into today") +
      event("DTSTART:20261202T000000\nSUMMARY:Midnight sharp") +
      event("DTSTART:20261208T235900\nSUMMARY:Last minute") +
      event("DTSTART:20261209T000000\nSUMMARY:Just after") +
      event("DTSTART;VALUE=DATE:20261209\nSUMMARY:Day after") +
      event("DTSTART;VALUE=DATE:20261208\nDTEND;VALUE=DATE:20261212\nSUMMARY:Starts on the last day"));
  EXPECT_EQ(parsed(ics, "2026-12-02", 7),
            "2026-11-28..2026-12-02 * Five days into today\n"
            "2026-12-01 23:00>2026-12-02 00:30 Ran into today\n"
            "2026-12-02 00:00>00:00 Midnight sharp\n"
            "2026-12-08..2026-12-11 * Starts on the last day\n"
            "2026-12-08 23:59>23:59 Last minute\n");
}

TEST(IcsParser, ThousandsOfOldEventsCostNothing) {
  // Ten years of history: 6000 single events, 300 finished series and 200 series still running, then a few events in
  // the window. Only those few and the running series' occurrences are kept.
  std::string body = newYorkBlock();
  for (int i = 0; i < 6000; ++i) {
    char properties[256];
    const int y = 2015 + i % 11;
    const int m = 1 + i % 11;  // never December 2026
    snprintf(properties, sizeof(properties),
             "UID:old-%d\nDTSTART;TZID=America/New_York:%04d%02d%02dT%02d0000\nDURATION:PT1H\nSUMMARY:Old event %d\n"
             "DESCRIPTION:Notes that go on\\, and on\\, for a while.",
             i, y, m, 1 + i % 28, 8 + i % 10, i);
    body += event(properties);
  }
  for (int i = 0; i < 300; ++i) {
    char properties[256];
    snprintf(properties, sizeof(properties),
             "UID:done-%d\nDTSTART:%04d0%d15T120000Z\nRRULE:FREQ=WEEKLY;COUNT=%d\nSUMMARY:Finished series %d", i,
             2016 + i % 8, 1 + i % 9, 10 + i % 40, i);
    body += event(properties);
  }
  for (int i = 0; i < 200; ++i) {
    char properties[256];
    // Monthly on the 20th: one occurrence each in a 30-day window from 2 December.
    snprintf(properties, sizeof(properties),
             "UID:live-%d\nDTSTART;VALUE=DATE:%04d0120\nRRULE:FREQ=MONTHLY\nSUMMARY:Running series %03d", i,
             2015 + i % 10, i);
    body += event(properties);
  }
  body += event("UID:new-1\nDTSTART:20261203T160000Z\nDURATION:PT1H\nSUMMARY:Design review");
  body += event("UID:new-2\nDTSTART;VALUE=DATE:20261225\nSUMMARY:Christmas");
  const std::string ics = calendar(body);
  EXPECT_GT(ics.size(), 1000000u);
  Run run;
  parse(run, ics, "2026-12-02", 30, "America/New_York", 4096);
  EXPECT_EQ(run.stats.events, 6502u);
  EXPECT_EQ(run.list.count(), 202);
  EXPECT_EQ(run.list.dropped(), 0);
  EXPECT_EQ(describe(run.list[0]), "2026-12-03 11:00>12:00 Design review");
  EXPECT_EQ(describe(run.list[1]), "2026-12-20 * Running series 000");
  EXPECT_EQ(describe(run.list[201]), "2026-12-25 * Christmas");
}

TEST(IcsParser, AFullListKeepsTheNearestEvents) {
  std::string body;
  // 30 days x 20 events, written latest first.
  for (int d = 29; d >= 0; --d) {
    for (int k = 0; k < 20; ++k) {
      char properties[160];
      const int32_t dayNumber = dayOf(day("2026-12-02")) + d;
      int y, m, dd;
      civilFromDays(dayNumber, y, m, dd);
      snprintf(properties, sizeof(properties), "DTSTART:%04d%02d%02dT%02d0000\nSUMMARY:Day %02d event %02d", y, m, dd,
               k, d, k);
      body += event(properties);
    }
  }
  Run run(400);
  parse(run, calendar(body), "2026-12-02", 30);
  EXPECT_EQ(run.stats.added, 600u);
  EXPECT_EQ(run.list.count(), 400);
  EXPECT_EQ(run.list.dropped(), 200);
  EXPECT_EQ(describe(run.list[0]), "2026-12-02 00:00>00:00 Day 00 event 00");
  EXPECT_EQ(describe(run.list[399]), "2026-12-21 19:00>19:00 Day 19 event 19");
  // A list with no room at all.
  Run none(0);
  parse(none, calendar(body), "2026-12-02", 30);
  EXPECT_EQ(none.list.count(), 0);
  EXPECT_EQ(none.list.dropped(), 600);
}

// --- Days and "next" ----------------------------------------------------------------------------------------------

namespace {
std::string dayText(const Run& run, const char* ymd) {
  DayEntry entries[16];
  const int n = eventsOnDay(run.list.data(), run.list.count(), day(ymd), entries, 16);
  static const char* kParts[] = {"", " [first day]", " [middle]", " [last day]"};
  std::string out;
  for (int i = 0; i < n; ++i) {
    out += std::string(entries[i].allDay ? "all-day " : "timed ") + entries[i].occurrence->title +
           kParts[static_cast<int>(entries[i].part)] + "\n";
  }
  return out;
}
}  // namespace

TEST(CalAgenda, MultiDayEventsAppearOnEachDay) {
  const std::string ics = calendar(
      event("DTSTART;VALUE=DATE:20261205\nDTEND;VALUE=DATE:20261208\nSUMMARY:Trip") +
      event("DTSTART:20261204T220000\nDTEND:20261206T020000\nSUMMARY:Night shift") +
      event("DTSTART:20261205T090000\nDTEND:20261205T100000\nSUMMARY:Breakfast") +
      event("DTSTART:20261205T083000\nSUMMARY:Alarm") +
      event("DTSTART;VALUE=DATE:20261205\nSUMMARY:Anniversary") +
      event("DTSTART:20261206T230000\nDTEND:20261207T000000\nSUMMARY:Ends at midnight"));
  Run run;
  parse(run, ics, "2026-12-02", 30);
  EXPECT_EQ(dayText(run, "2026-12-03"), "");
  EXPECT_EQ(dayText(run, "2026-12-04"), "timed Night shift [first day]\n");
  EXPECT_EQ(dayText(run, "2026-12-05"),
            "all-day Anniversary\nall-day Night shift [middle]\nall-day Trip [first day]\ntimed Alarm\ntimed Breakfast\n");
  EXPECT_EQ(dayText(run, "2026-12-06"),
            "all-day Trip [middle]\ntimed Night shift [last day]\ntimed Ends at midnight\n");
  EXPECT_EQ(dayText(run, "2026-12-07"), "all-day Trip [middle]\n");
  EXPECT_EQ(dayText(run, "2026-12-08"), "");
  // More than fits: the earliest are kept.
  DayEntry two[2];
  ASSERT_EQ(eventsOnDay(run.list.data(), run.list.count(), day("2026-12-05"), two, 2), 2);
  EXPECT_STREQ(two[0].occurrence->title, "Anniversary");
  EXPECT_STREQ(two[1].occurrence->title, "Night shift");
  EXPECT_EQ(eventsOnDay(run.list.data(), run.list.count(), day("2026-12-05"), two, 0), 0);
  EXPECT_EQ(eventsOnDay(nullptr, 0, day("2026-12-05"), two, 2), 0);
}

TEST(CalAgenda, NextEvent) {
  const std::string ics = calendar(
      event("DTSTART;VALUE=DATE:20261202\nSUMMARY:Holiday") +
      event("DTSTART:20261202T093000\nDTEND:20261202T094500\nSUMMARY:Stand-up") +
      event("DTSTART:20261202T150000\nDTEND:20261202T154500\nSUMMARY:Dentist") +
      event("DTSTART:20261202T193000\nSUMMARY:Dinner") +
      event("DTSTART;VALUE=DATE:20261203\nSUMMARY:Rent due") +
      event("DTSTART:20261203T110000\nDTEND:20261203T120000\nSUMMARY:Design review") +
      event("DTSTART:20261215T110000\nSUMMARY:Far off"));
  Run run;
  parse(run, ics, "2026-12-02", 30);
  const auto next = [&](const char* ymd, int h, int m) {
    const Occurrence* o = nextEvent(run.list.data(), run.list.count(), at(ymd, h, m), 7);
    return std::string(o ? o->title : "(none)");
  };
  EXPECT_EQ(next("2026-12-02", 8, 0), "Stand-up");
  EXPECT_EQ(next("2026-12-02", 9, 40), "Stand-up");   // still running
  EXPECT_EQ(next("2026-12-02", 9, 45), "Dentist");    // ended on the minute
  EXPECT_EQ(next("2026-12-02", 15, 15), "Dentist");
  EXPECT_EQ(next("2026-12-02", 17, 16), "Dinner");
  EXPECT_EQ(next("2026-12-02", 19, 30), "Dinner");    // a moment event counts at its minute
  EXPECT_EQ(next("2026-12-02", 19, 31), "Holiday");   // nothing timed left today: today's all-day event
  EXPECT_EQ(next("2026-12-03", 0, 0), "Design review");
  EXPECT_EQ(next("2026-12-03", 12, 0), "Rent due");
  EXPECT_EQ(next("2026-12-04", 9, 0), "(none)");      // the 15th is more than 7 days off
  EXPECT_EQ(next("2026-12-09", 9, 0), "Far off");
  EXPECT_EQ(next("2026-12-16", 9, 0), "(none)");
  EXPECT_TRUE(nextEvent(nullptr, 0, at("2026-12-02", 8), 7) == nullptr);
}

TEST(CalAgenda, OnlyTheCalendarsAskedFor) {
  // Two feeds in one list, as after a fetch: calendar 0 and calendar 3.
  Run run;
  parse(run, calendar(event("DTSTART:20261202T100000\nSUMMARY:Home thing") + event("DTSTART;VALUE=DATE:20261202\nSUMMARY:Home day")),
        "2026-12-02", 7, "UTC", 0, 0);
  parse(run, calendar(event("DTSTART:20261202T090000\nSUMMARY:Work thing")), "2026-12-02", 7, "UTC", 0, 3);
  ASSERT_EQ(run.list.count(), 3);
  DayEntry entries[8];
  EXPECT_EQ(eventsOnDay(run.list.data(), run.list.count(), day("2026-12-02"), entries, 8), 3);
  ASSERT_EQ(eventsOnDay(run.list.data(), run.list.count(), day("2026-12-02"), entries, 8, 1u << 3), 1);
  EXPECT_STREQ(entries[0].occurrence->title, "Work thing");
  ASSERT_EQ(eventsOnDay(run.list.data(), run.list.count(), day("2026-12-02"), entries, 8, 1u << 0), 2);
  EXPECT_STREQ(entries[0].occurrence->title, "Home day");
  EXPECT_EQ(eventsOnDay(run.list.data(), run.list.count(), day("2026-12-02"), entries, 8, 0), 0);
  const int64_t eight = at("2026-12-02", 8);
  EXPECT_STREQ(nextEvent(run.list.data(), run.list.count(), eight, 7)->title, "Work thing");
  EXPECT_STREQ(nextEvent(run.list.data(), run.list.count(), eight, 7, 1u << 0)->title, "Home thing");
  EXPECT_TRUE(nextEvent(run.list.data(), run.list.count(), eight, 7, 1u << 1) == nullptr);
}

// --- Bad input --------------------------------------------------------------------------------------------------

TEST(IcsParser, MalformedLinesAreSkipped) {
  const std::string ics = calendar(
      "this line has no colon\r\n:\r\n;;;:::\r\nBEGIN\r\nEND:\r\nEND:VEVENT\r\n"
      "BEGIN:VEVENT\r\nSUMMARY:No start\r\nEND:VEVENT\r\n"
      "BEGIN:VEVENT\r\nDTSTART:2026-12-03\r\nSUMMARY:Bad start\r\nEND:VEVENT\r\n"
      "BEGIN:VEVENT\r\nDTSTART:20261203T100000\r\nDTEND:nonsense\r\nDURATION:PXYZ\r\nRRULE:FREQ=\r\n"
      "EXDATE:,,,\r\nRECURRENCE-ID:x\r\nSUMMARY:Good start\\\r\nEND:VEVENT\r\n"
      "BEGIN:VEVENT\r\nDTSTART:20261203T120000\r\nDTEND:20261203T110000\r\nSUMMARY:Ends before it starts\r\nEND:VEVENT\r\n"
      "BEGIN:VEVENT\r\nDTSTART:20261204T120000\r\nSUMMARY:" + std::string(5000, 'y') + "\r\nLOCATION:after the long line\r\nEND:VEVENT\r\n"
      "BEGIN:VTIMEZONE\r\nBEGIN:STANDARD\r\nTZOFFSETTO:bad\r\nEND:STANDARD\r\nEND:VTIMEZONE\r\n"
      "BEGIN:VEVENT\r\nDTSTART;TZID=:20261205T120000\r\nSUMMARY:Empty zone name\r\nEND:VEVENT\r\n");
  Run run;
  parse(run, ics, "2026-12-02", 7);
  ASSERT_EQ(run.list.count(), 4);
  EXPECT_EQ(describe(run.list[0]), "2026-12-03 10:00>10:00 Good start");
  EXPECT_EQ(describe(run.list[1]), "2026-12-03 12:00>12:00 Ends before it starts");
  EXPECT_STREQ(run.list[2].location, "after the long line");
  EXPECT_EQ(describe(run.list[3]), "2026-12-05 12:00>12:00 Empty zone name");
  EXPECT_EQ(run.stats.malformed, 2u);
  EXPECT_EQ(run.stats.longLines, 1u);
  EXPECT_GE(run.stats.badLines, 4u);
}

TEST(IcsParser, NotACalendar) {
  for (const std::string& text :
       {std::string(), std::string("<!DOCTYPE html><html><body>Sign in</body></html>"), std::string(3000, '\0'),
        std::string("\x1f\x8b\x08\x00\x00\x00\x00\x00", 8), std::string(100000, 'A'), std::string(5000, '\n'),
        std::string(5000, ':'), std::string("BEGIN:VEVENT\r\nDTSTART:20261203T100000\r\nEND:VEVENT\r\n")}) {
    Run run;
    parse(run, text, "2026-12-02", 7);
    EXPECT_EQ(run.list.count(), 0);
    EXPECT_FALSE(run.stats.sawCalendar);
  }
  // Cut off in the middle: what was whole is kept, and the cut shows.
  const std::string whole = calendar(event("DTSTART:20261203T100000\nSUMMARY:One") +
                                     event("DTSTART:20261204T100000\nSUMMARY:Two"));
  Run run;
  parse(run, whole.substr(0, whole.size() - 40), "2026-12-02", 7);
  EXPECT_EQ(run.text(), "2026-12-03 10:00>10:00 One\n");
  EXPECT_TRUE(run.stats.sawCalendar);
  EXPECT_FALSE(run.stats.sawEnd);
}

TEST(IcsParser, DeepNestingAndManyZones) {
  std::string body;
  for (int i = 0; i < 5000; ++i) body += "BEGIN:X-BOX\r\n";
  for (int i = 0; i < 5000; ++i) body += "END:X-BOX\r\n";
  for (int i = 0; i < 60; ++i) {
    body += "BEGIN:VTIMEZONE\r\nTZID:Zone/" + std::to_string(i) + "\r\n";
    for (int k = 0; k < 30; ++k) {
      char o[160];
      snprintf(o, sizeof(o), "BEGIN:STANDARD\r\nDTSTART:%04d0101T000000\r\nTZOFFSETFROM:+0000\r\nTZOFFSETTO:+0%d00\r\nEND:STANDARD\r\n",
               1990 + k, i % 10);
      body += o;
    }
    body += "END:VTIMEZONE\r\n";
  }
  body += event("DTSTART;TZID=Zone/3:20261203T100000\nSUMMARY:Third zone");
  body += event("DTSTART;TZID=Zone/59:20261203T100000\nSUMMARY:A zone too many");
  std::string many = "DTSTART:20261203T100000\nRRULE:FREQ=DAILY\nSUMMARY:Many exclusions\n";
  for (int i = 0; i < 400; ++i) many += "EXDATE:20261203T100000,20261204T100000\n";
  body += event(many);
  Run run;
  parse(run, calendar(body), "2026-12-03", 3);
  EXPECT_EQ(run.text(),
            "2026-12-03 07:00>07:00 Third zone\n2026-12-03 10:00>10:00 A zone too many\n"
            "2026-12-05 10:00>10:00 Many exclusions\n");
  EXPECT_EQ(run.stats.unknownZoneTimes, 1u);
}

TEST(IcsParser, SurvivesDamagedFeeds) {
  // The hand-written fixtures with bytes changed, dropped, repeated or cut, 3000 times; the sanitizers watch.
  std::mt19937 rng(20261202);
  const std::string sources[] = {fixture("google-export.ics"), fixture("icloud-export.ics")};
  const char* interesting[] = {"\r\n", "\n ", ":", ";", "=", ",", "\\", "\"", "BEGIN:", "END:", "VEVENT", "RRULE:FREQ=",
                               "TZID=", "99999999", "T", "Z", "-", "\0"};
  for (int round = 0; round < 3000; ++round) {
    std::string text = sources[round % 2];
    const int edits = 1 + static_cast<int>(rng() % 12);
    for (int e = 0; e < edits && !text.empty(); ++e) {
      const size_t at = rng() % text.size();
      switch (rng() % 6) {
        case 0:
          text[at] = static_cast<char>(rng());
          break;
        case 1:
          text.erase(at, 1 + rng() % 40);
          break;
        case 2:
          text.insert(at, text.substr(rng() % text.size(), rng() % 200));
          break;
        case 3:
          text.insert(at, interesting[rng() % (sizeof(interesting) / sizeof(interesting[0]))]);
          break;
        case 4:
          text.resize(at);
          break;
        default:
          text.insert(at, std::string(rng() % 3000, static_cast<char>('0' + rng() % 10)));
          break;
      }
    }
    Run run(64);
    parse(run, text, "2026-12-02", 30, "America/New_York", 1 + rng() % 500);
    EXPECT_LE(run.list.count(), 64);
    for (int i = 0; i < run.list.count(); ++i) {
      EXPECT_LE(run.list[i].start, run.list[i].end);
      EXPECT_LT(strlen(run.list[i].title), sizeof(Occurrence::title));
    }
  }
}

// --- Whole feeds ------------------------------------------------------------------------------------------------

TEST(IcsFeeds, GoogleHolidayFeed) {
  // Real: Google's public "Holidays in United States" feed, fetched 2 December 2026 and cut down to its events from
  // November 2026 to March 2027.
  const std::string ics = fixture("google-us-holidays.ics");
  ASSERT_FALSE(ics.empty());
  Run run;
  parse(run, ics, "2026-12-02", 31, "America/New_York", 512);
  EXPECT_EQ(run.name, "Holidays in United States");
  EXPECT_TRUE(run.stats.sawEnd);
  EXPECT_EQ(run.stats.events, 16u);
  EXPECT_EQ(run.stats.badLines, 0u);
  EXPECT_EQ(run.text(),
            "2026-12-24 * Christmas Eve\n2026-12-25 * Christmas Day\n2026-12-31 * New Year's Eve\n"
            "2027-01-01 * New Year's Day\n");
}

TEST(IcsFeeds, AppleHolidayFeed) {
  // Real: Apple's public US holiday feed (calendars.icloud.com/holidays/us_en.ics), fetched 2 December 2026, whole.
  // Its repeating holidays are yearly rules with COUNT=5 from 2025, by weekday ordinals.
  const std::string ics = fixture("apple-us-holidays.ics");
  ASSERT_FALSE(ics.empty());
  Run run;
  parse(run, ics, "2026-11-01", 61, "America/New_York", 1000);
  EXPECT_EQ(run.name, "US Holidays");
  EXPECT_TRUE(run.stats.sawEnd);
  EXPECT_EQ(run.stats.events, 122u);
  EXPECT_EQ(run.stats.badLines, 0u);
  EXPECT_EQ(run.stats.unsupportedRules, 0u);
  const std::string text = run.text();
  EXPECT_NE(text.find("2026-11-01 * Daylight Saving Time End\n"), std::string::npos) << text;
  EXPECT_NE(text.find("2026-11-11 * Veterans Day\n"), std::string::npos) << text;
  EXPECT_NE(text.find("2026-11-26 * Thanksgiving\n"), std::string::npos) << text;
  EXPECT_NE(text.find("2026-12-25 * Christmas Day\n"), std::string::npos) << text;
  EXPECT_NE(text.find("2026-12-31 * New Year\xE2\x80\x99s Eve\n"), std::string::npos) << text;
  // Nothing from another year's Thanksgiving or Christmas.
  EXPECT_EQ(text.find("2025-"), std::string::npos);
  EXPECT_EQ(text.find("2027-"), std::string::npos);
}

TEST(IcsFeeds, GoogleCalendarExport) {
  // Hand-written in the shape Google Calendar exports: VTIMEZONE blocks with yearly rules from 1970, repeating
  // events with TZID, single events in UTC, EXDATE with TZID, an override, a cancelled event, an alarm.
  const std::string ics = fixture("google-export.ics");
  ASSERT_FALSE(ics.empty());
  for (size_t piece : {size_t{0}, size_t{1}, size_t{333}}) {
    Run run;
    parse(run, ics, "2026-12-02", 15, "America/New_York", piece);
    EXPECT_EQ(run.name, "Work");
    EXPECT_EQ(run.stats.events, 8u);
    EXPECT_EQ(run.stats.cancelled, 1u);
    EXPECT_EQ(run.stats.overridden, 1u);
    EXPECT_EQ(run.stats.badLines, 0u);
    EXPECT_EQ(run.stats.unknownZoneTimes, 0u);
    EXPECT_EQ(run.text(),
              "2026-12-02 09:30>09:45 Stand-up\n"
              "2026-12-03 09:30>09:45 Stand-up\n"
              "2026-12-03 11:00>12:00 Design review\n"
              "2026-12-04 09:30>09:45 Stand-up\n"
              "2026-12-08 10:30>10:45 Stand-up (moved)\n"
              "2026-12-09 09:00>10:00 Call with the Berlin team about the quarterly planning and next steps @ "
              "Video call, Berlin office\n"
              "2026-12-09 09:30>09:45 Stand-up\n"
              "2026-12-10 09:30>09:45 Stand-up\n"
              "2026-12-11 09:30>09:45 Stand-up\n"
              "2026-12-14..2026-12-16 * Team offsite @ Hudson, NY\n"
              "2026-12-14 09:30>09:45 Stand-up\n"
              "2026-12-14 14:00>15:00 Planning\n"
              "2026-12-15 09:30>09:45 Stand-up\n"
              "2026-12-16 09:30>09:45 Stand-up\n");
  }
}

TEST(IcsFeeds, ICloudExport) {
  // Hand-written in the shape iCloud exports: a VTIMEZONE with its history (1883, the rules to 2006 with UNTIL, the
  // rules since 2007), DTEND before DTSTART, X-APPLE fields (one with a quoted ':' in a parameter), alarms with
  // their own UID and SUMMARY, typographic apostrophes.
  const std::string ics = fixture("icloud-export.ics");
  ASSERT_FALSE(ics.empty());
  Run run;
  parse(run, ics, "2026-12-02", 31, "America/New_York", 100);
  EXPECT_EQ(run.name, "Home");
  EXPECT_EQ(run.stats.events, 9u);
  EXPECT_EQ(run.stats.badLines, 0u);
  EXPECT_EQ(run.stats.unknownZoneTimes, 0u);
  EXPECT_EQ(run.text(),
            "2026-12-02 15:00>15:45 Dentist @ Main Street, 45 min\n"
            "2026-12-02 19:30>21:30 Dinner with Sam\n"
            "2026-12-03 * Rent due\n"
            "2026-12-03 19:00>20:30 Book club @ The library, room 2\n"
            "2026-12-04 18:15>20:10 Train to Hudson @ Penn Station\n"
            "2026-12-05..2026-12-06 * Weekend in Hudson\n"
            "2026-12-08 18:00>19:00 Pottery class\n"
            "2026-12-22 18:00>19:00 Pottery class\n"
            "2026-12-31 21:00>2027-01-01 01:00 New Year\xE2\x80\x99s Eve party\n");
  // The same feed read on a device in Berlin: six hours later (so Tuesday evening's class is Wednesday's first).
  Run berlin;
  parse(berlin, ics, "2026-12-02", 2, "Europe/Berlin");
  EXPECT_EQ(berlin.text(),
            "2026-12-02 00:00>01:00 Pottery class\n"
            "2026-12-02 21:00>21:45 Dentist @ Main Street, 45 min\n"
            "2026-12-03 * Rent due\n"
            "2026-12-03 01:30>03:30 Dinner with Sam\n");
  // In July 2005, under the rules that ended in 2006, the zone was on daylight time too: 19:00 is 23:00 UTC.
  const std::string old = ics.substr(0, ics.find("BEGIN:VEVENT")) +
                          event("DTSTART;TZID=America/New_York:20050706T190000\nSUMMARY:Long ago") + "END:VCALENDAR\r\n";
  EXPECT_EQ(parsed(old, "2005-07-01", 10, "UTC"), "2005-07-06 23:00>23:00 Long ago\n");
  EXPECT_EQ(parsed(ics.substr(0, ics.find("BEGIN:VEVENT")) +
                       event("DTSTART;TZID=America/New_York:20051206T190000\nSUMMARY:Long ago") + "END:VCALENDAR\r\n",
                   "2005-12-01", 10, "UTC"),
            "2005-12-07 00:00>00:00 Long ago\n");
}

TEST(IcsFeeds, OutlookShapedZones) {
  // Hand-written in the shape Outlook / Exchange publish: Windows zone names, rules dated from 1601.
  const std::string ics = calendar(
      "BEGIN:VTIMEZONE\r\nTZID:Eastern Standard Time\r\nBEGIN:STANDARD\r\nDTSTART:16010101T020000\r\n"
      "TZOFFSETFROM:-0400\r\nTZOFFSETTO:-0500\r\nRRULE:FREQ=YEARLY;INTERVAL=1;BYDAY=1SU;BYMONTH=11\r\nEND:STANDARD\r\n"
      "BEGIN:DAYLIGHT\r\nDTSTART:16010101T020000\r\nTZOFFSETFROM:-0500\r\nTZOFFSETTO:-0400\r\n"
      "RRULE:FREQ=YEARLY;INTERVAL=1;BYDAY=2SU;BYMONTH=3\r\nEND:DAYLIGHT\r\nEND:VTIMEZONE\r\n" +
      event("DTSTART;TZID=\"Eastern Standard Time\":20261203T090000\nDTEND;TZID=\"Eastern Standard Time\":20261203T100000\n"
            "SUMMARY:Winter") +
      event("DTSTART;TZID=Eastern Standard Time:20260703T090000\nDTEND;TZID=Eastern Standard Time:20260703T100000\n"
            "SUMMARY:Summer") +
      event("DTSTART;TZID=W. Europe Standard Time:20261203T090000\nSUMMARY:Not described: from the table"));
  EXPECT_EQ(parsed(ics, "2026-12-02", 7, "UTC"),
            "2026-12-03 08:00>08:00 Not described: from the table\n2026-12-03 14:00>15:00 Winter\n");
  EXPECT_EQ(parsed(ics, "2026-07-01", 7, "UTC"), "2026-07-03 13:00>14:00 Summer\n");
}
