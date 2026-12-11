#include <gtest/gtest.h>

#include "CalRecur.h"
#include "CalSubscriptions.h"
#include "CalTestSupport.h"
#include "CalTime.h"
#include "CalZones.h"

using namespace cal;
using caltest::at;
using caltest::day;

TEST(CalTime, CivilDaysRoundTrip) {
  EXPECT_EQ(daysFromCivil(1970, 1, 1), 0);
  EXPECT_EQ(daysFromCivil(2026, 12, 2), 20789);
  EXPECT_EQ(weekdayOf(daysFromCivil(2026, 12, 2)), 2);  // a Wednesday
  EXPECT_EQ(weekdayOf(daysFromCivil(1601, 1, 1)), 0);   // a Monday
  for (int32_t d = -140000; d < 90000; d += 37) {
    int y, m, dd;
    civilFromDays(d, y, m, dd);
    EXPECT_EQ(daysFromCivil(y, m, dd), d);
  }
  EXPECT_EQ(daysInMonth(2024, 2), 29);
  EXPECT_EQ(daysInMonth(2100, 2), 28);
  EXPECT_EQ(dayOf(-1), -1);
  EXPECT_EQ(secondOfDay(-1), 86399);
}

TEST(CalTime, NthWeekday) {
  int y, m, d;
  civilFromDays(nthWeekdayOfMonth(2026, 12, 2, 1), y, m, d);  // second Tuesday
  EXPECT_EQ(d, 8);
  civilFromDays(nthWeekdayOfMonth(2026, 12, -1, 4), y, m, d);  // last Friday
  EXPECT_EQ(d, 25);
  civilFromDays(nthWeekdayOfMonth(2026, 11, 4, 3), y, m, d);  // Thanksgiving
  EXPECT_EQ(d, 26);
  EXPECT_EQ(nthWeekdayOfMonth(2026, 12, 5, 4), INT32_MIN);  // no fifth Friday
  civilFromDays(nthWeekdayOfMonth(2026, 12, 5, 2), y, m, d);  // fifth Wednesday
  EXPECT_EQ(d, 30);
  civilFromDays(nthWeekdayOfMonth(2026, 12, -5, 2), y, m, d);
  EXPECT_EQ(d, 2);
  EXPECT_EQ(nthWeekdayOfMonth(2026, 12, -5, 4), INT32_MIN);
}

TEST(CalTime, ParsesDateValues) {
  DateValue v;
  ASSERT_TRUE(parseDateValue("20261203", v));
  EXPECT_TRUE(v.isDate);
  EXPECT_EQ(v.wall, day("2026-12-03"));
  ASSERT_TRUE(parseDateValue("20261203T093000", v));
  EXPECT_FALSE(v.isDate);
  EXPECT_FALSE(v.isUtc);
  EXPECT_EQ(v.wall, at("2026-12-03", 9, 30));
  ASSERT_TRUE(parseDateValue("20261203T093000Z", v));
  EXPECT_TRUE(v.isUtc);
  ASSERT_TRUE(parseDateValue("16010101T020000", v));  // Outlook's time zone rules
  for (const char* bad : {"", "2026", "20261303", "20260230", "20261203T", "20261203T250000", "20261203T0930",
                          "20261203X093000", "20261203T093000Y", "2026-12-03", "abcdefgh", "20261203T093000ZZ"}) {
    EXPECT_FALSE(parseDateValue(bad, v)) << bad;
  }
  EXPECT_FALSE(parseDateValue(nullptr, v));
}

TEST(CalTime, ParsesDurationsAndOffsets) {
  int64_t s = 0;
  ASSERT_TRUE(parseDuration("PT45M", s));
  EXPECT_EQ(s, 2700);
  ASSERT_TRUE(parseDuration("P1DT2H3M4S", s));
  EXPECT_EQ(s, 86400 + 7200 + 180 + 4);
  ASSERT_TRUE(parseDuration("P2W", s));
  EXPECT_EQ(s, 14 * 86400);
  ASSERT_TRUE(parseDuration("-PT15M", s));
  EXPECT_EQ(s, -900);
  for (const char* bad : {"", "P", "PT", "45M", "P1H", "PT1D", "PTM", "P99999999999D"}) {
    EXPECT_FALSE(parseDuration(bad, s)) << bad;
  }
  int32_t o = 0;
  ASSERT_TRUE(parseUtcOffset("-0500", o));
  EXPECT_EQ(o, -18000);
  ASSERT_TRUE(parseUtcOffset("+0530", o));
  EXPECT_EQ(o, 19800);
  ASSERT_TRUE(parseUtcOffset("-045602", o));
  EXPECT_EQ(o, -(4 * 3600 + 56 * 60 + 2));
  for (const char* bad : {"", "0500", "+05", "+2500", "+05:00", "-05000"}) EXPECT_FALSE(parseUtcOffset(bad, o)) << bad;
}

TEST(CalZones, BuiltinNewYorkFollowsDaylightSaving) {
  Zone z;
  ASSERT_TRUE(builtinZone("America/New_York", z));
  EXPECT_EQ(zoneOffsetForWall(z, at("2026-01-15", 12)), -5 * 3600);
  EXPECT_EQ(zoneOffsetForWall(z, at("2026-07-15", 12)), -4 * 3600);
  // 2026: clocks go forward on 8 March and back on 1 November, at 02:00.
  EXPECT_EQ(zoneOffsetForWall(z, at("2026-03-08", 1, 59)), -5 * 3600);
  EXPECT_EQ(zoneOffsetForWall(z, at("2026-03-08", 3, 0)), -4 * 3600);
  EXPECT_EQ(zoneOffsetForWall(z, at("2026-11-01", 0, 30)), -4 * 3600);
  EXPECT_EQ(zoneOffsetForWall(z, at("2026-11-01", 2, 0)), -5 * 3600);
  // The same from UTC: 06:59 UTC is 01:59 EST, 07:00 UTC is 03:00 EDT.
  EXPECT_EQ(zoneOffsetForUtc(z, at("2026-03-08", 6, 59)), -5 * 3600);
  EXPECT_EQ(zoneOffsetForUtc(z, at("2026-03-08", 7, 0)), -4 * 3600);
  EXPECT_EQ(zoneOffsetForUtc(z, at("2026-11-01", 5, 59)), -4 * 3600);
  EXPECT_EQ(zoneOffsetForUtc(z, at("2026-11-01", 6, 0)), -5 * 3600);
}

TEST(CalZones, BuiltinEuropeAndTheSouth) {
  Zone z;
  ASSERT_TRUE(builtinZone("Europe/Berlin", z));
  // 2026: 29 March and 25 October, at 01:00 UTC.
  EXPECT_EQ(zoneOffsetForUtc(z, at("2026-03-29", 0, 59)), 3600);
  EXPECT_EQ(zoneOffsetForUtc(z, at("2026-03-29", 1, 0)), 7200);
  EXPECT_EQ(zoneOffsetForUtc(z, at("2026-10-25", 0, 59)), 7200);
  EXPECT_EQ(zoneOffsetForUtc(z, at("2026-10-25", 1, 0)), 3600);
  EXPECT_EQ(zoneOffsetForWall(z, at("2026-12-09", 15)), 3600);
  ASSERT_TRUE(builtinZone("Europe/London", z));
  EXPECT_EQ(zoneOffsetForWall(z, at("2026-06-01", 12)), 3600);
  EXPECT_EQ(zoneOffsetForWall(z, at("2026-12-01", 12)), 0);
  ASSERT_TRUE(builtinZone("Australia/Sydney", z));
  EXPECT_EQ(zoneOffsetForWall(z, at("2026-12-02", 12)), 11 * 3600);  // summer there
  EXPECT_EQ(zoneOffsetForWall(z, at("2026-06-02", 12)), 10 * 3600);
  EXPECT_EQ(zoneOffsetForWall(z, at("2026-04-05", 1, 0)), 11 * 3600);  // back on 5 April at 03:00
  EXPECT_EQ(zoneOffsetForWall(z, at("2026-04-05", 3, 0)), 10 * 3600);
  EXPECT_EQ(zoneOffsetForWall(z, at("2026-10-04", 2, 0)), 11 * 3600);  // forward on 4 October at 02:00
  ASSERT_TRUE(builtinZone("Pacific/Auckland", z));
  EXPECT_EQ(zoneOffsetForWall(z, at("2026-12-02", 12)), 13 * 3600);
  ASSERT_TRUE(builtinZone("Asia/Kolkata", z));
  EXPECT_EQ(zoneOffsetForWall(z, at("2026-07-02", 12)), 19800);
  ASSERT_TRUE(builtinZone("America/Phoenix", z));
  EXPECT_EQ(zoneOffsetForWall(z, at("2026-07-02", 12)), -7 * 3600);
}

TEST(CalZones, BuiltinNames) {
  Zone z;
  EXPECT_TRUE(builtinZone("america/new_york", z));
  EXPECT_TRUE(builtinZone("/citadel.org/20211207_1/America/New_York", z));
  EXPECT_EQ(zoneOffsetForWall(z, at("2026-07-15", 12)), -4 * 3600);
  EXPECT_TRUE(builtinZone("/freeassociation.sourceforge.net/America/Argentina/Buenos_Aires", z));
  EXPECT_TRUE(builtinZone("Eastern Standard Time", z));
  EXPECT_EQ(zoneOffsetForWall(z, at("2026-07-15", 12)), -4 * 3600);
  EXPECT_TRUE(builtinZone("UTC", z));
  EXPECT_EQ(zoneOffsetForWall(z, at("2026-07-15", 12)), 0);
  EXPECT_FALSE(builtinZone("Mars/Olympus_Mons", z));
  EXPECT_FALSE(builtinZone("America/Santiago", z));
  EXPECT_FALSE(builtinZone("", z));
  EXPECT_FALSE(builtinZone(nullptr, z));
}

TEST(CalZones, AFullZoneKeepsItsNewestObservances) {
  Zone z;
  for (int i = 0; i < 12; ++i) {
    Observance o;
    o.offsetFrom = 0;
    o.offsetTo = i * 60;
    o.first = static_cast<int64_t>(daysFromCivil(2000 + i, 1, 1)) * kDay;
    z.add(o);
  }
  EXPECT_EQ(z.count, Zone::kMaxObservances);
  EXPECT_EQ(zoneOffsetForWall(z, at("2026-01-01", 0)), 11 * 60);
  EXPECT_EQ(zoneOffsetForWall(z, at("2005-06-01", 0)), 5 * 60);
}

TEST(CalSubscriptions, ReadsNamesAndAddresses) {
  const char text[] =
      "\xEF\xBB\xBF# my calendars\r\n"
      "\r\n"
      "Home = webcal://p12-caldav.example.com/published/2/abc?x=1&y=2\r\n"
      "https://calendar.example.com/ical/work/basic.ics?key=a=b\n"
      "   Work stuff with a very long name indeed=https://example.org/w.ics  \n"
      "ftp://example.com/nope.ics\n"
      "http://example.com/plain.ics\n"
      "Broken = \n"
      "just words\n"
      "Spaces = https://example.com/a b.ics\n"
      "= https://example.com/noname.ics\n"
      "https://\n"
      "WEBCAL://Example.com/Caps.ics";
  Subscription subs[kMaxCalendars];
  const int n = parseSubscriptions(text, sizeof(text) - 1, subs, kMaxCalendars);
  ASSERT_EQ(n, 6);
  EXPECT_STREQ(subs[0].name, "Home");
  EXPECT_STREQ(subs[0].url, "https://p12-caldav.example.com/published/2/abc?x=1&y=2");
  EXPECT_STREQ(subs[1].name, "");
  EXPECT_STREQ(subs[1].url, "https://calendar.example.com/ical/work/basic.ics?key=a=b");
  EXPECT_STREQ(subs[2].name, "Work stuff with a very");
  EXPECT_STREQ(subs[2].url, "https://example.org/w.ics");
  EXPECT_STREQ(subs[3].url, "https://example.com/plain.ics");  // http is read as https
  EXPECT_STREQ(subs[4].name, "");
  EXPECT_STREQ(subs[4].url, "https://example.com/noname.ics");
  EXPECT_STREQ(subs[5].url, "https://Example.com/Caps.ics");
  EXPECT_NE(subs[0].id, subs[1].id);
  EXPECT_NE(subs[0].id, 0u);
}

TEST(CalSubscriptions, StopsAtSixAndTakesEmptyInput) {
  std::string text;
  for (int i = 0; i < 9; ++i) text += "https://example.com/" + std::to_string(i) + ".ics\n";
  Subscription subs[kMaxCalendars];
  EXPECT_EQ(parseSubscriptions(text.data(), text.size(), subs, kMaxCalendars), 6);
  EXPECT_STREQ(subs[5].url, "https://example.com/5.ics");
  EXPECT_EQ(parseSubscriptions("", 0, subs, kMaxCalendars), 0);
  EXPECT_EQ(parseSubscriptions(nullptr, 0, subs, kMaxCalendars), 0);
  EXPECT_EQ(parseSubscriptions("# only a comment\n\n", 18, subs, kMaxCalendars), 0);
  const std::string longUrl = "https://example.com/" + std::string(500, 'a');
  EXPECT_EQ(parseSubscriptions(longUrl.data(), longUrl.size(), subs, kMaxCalendars), 0);
}

// Every line of the file is accounted for: accepted, or rejected with a reason. The tally holds line numbers, names
// and hosts, never the rest of an address.
TEST(CalSubscriptions, TalliesEachLine) {
  const char text[] =
      "# my calendars\n"                                             // 1: a comment, not counted
      "Work = https://calendar.google.com/calendar/ical/a%40b/private-SECRET/basic.ics\n"  // 2
      "\n"                                                           // 3
      "just words\n"                                                 // 4: not an address
      "Old = ftp://example.com/nope.ics\n"                           // 5: not https
      "https://\n"                                                   // 6: no host
      "Gap = https://example.com/a b.ics\n"                          // 7: bad character
      "http://example.org/plain.ics\n"                               // 8: http read as https
      "webcal://p12-caldav.icloud.com/published/2/SECRET2\n";        // 9
  Subscription subs[kMaxCalendars];
  SubscriptionTally t;
  ASSERT_EQ(parseSubscriptions(text, sizeof(text) - 1, subs, kMaxCalendars, &t), 3);
  EXPECT_FALSE(t.rtf);
  EXPECT_EQ(t.lines, 7);
  EXPECT_EQ(t.accepted, 3);
  EXPECT_EQ(t.rejected, 4);
  ASSERT_EQ(t.lineCount, 7);
  const LineResult want[] = {LineResult::Accepted,     LineResult::NotAnAddress, LineResult::NotHttps,
                             LineResult::EmptyHost,    LineResult::BadCharacter, LineResult::AcceptedHttp,
                             LineResult::Accepted};
  const int numbers[] = {2, 4, 5, 6, 7, 8, 9};
  for (int i = 0; i < 7; ++i) {
    EXPECT_EQ(t.line[i].result, want[i]);
    EXPECT_EQ(t.line[i].number, numbers[i]);
    EXPECT_EQ(strstr(t.line[i].host, "SECRET"), nullptr);
    EXPECT_EQ(strstr(t.line[i].name, "SECRET"), nullptr);
  }
  EXPECT_STREQ(t.line[0].name, "Work");
  EXPECT_STREQ(t.line[0].host, "calendar.google.com");
  EXPECT_STREQ(t.line[2].name, "Old");
  EXPECT_STREQ(t.line[4].host, "example.com");
  EXPECT_STREQ(t.line[5].host, "example.org");
  EXPECT_STREQ(t.line[6].host, "p12-caldav.icloud.com");
  EXPECT_STREQ(subs[1].url, "https://example.org/plain.ics");
  EXPECT_STREQ(lineResultText(LineResult::NotAnAddress), "not an address");
  EXPECT_STREQ(lineResultText(LineResult::AcceptedHttp), "accepted, http read as https");
  // An address with a sign-in before the host gives no host to the log.
  SubscriptionTally u;
  const char signIn[] = "https://me:SECRET@example.com/x.ics";
  ASSERT_EQ(parseSubscriptions(signIn, sizeof(signIn) - 1, subs, kMaxCalendars, &u), 1);
  EXPECT_STREQ(u.line[0].host, "");
}

TEST(CalSubscriptions, TooLongAndTooMany) {
  Subscription subs[kMaxCalendars];
  SubscriptionTally t;
  std::string text = "https://example.com/" + std::string(400, 'a') + "\n";
  for (int i = 0; i < 8; ++i) text += "https://example.com/" + std::to_string(i) + ".ics\n";
  EXPECT_EQ(parseSubscriptions(text.data(), text.size(), subs, kMaxCalendars, &t), 6);
  EXPECT_EQ(t.lines, 9);
  EXPECT_EQ(t.accepted, 6);
  EXPECT_EQ(t.rejected, 3);
  EXPECT_EQ(t.line[0].result, LineResult::TooLong);
  EXPECT_STREQ(t.line[0].host, "example.com");
  EXPECT_EQ(t.line[6].result, LineResult::Accepted);
  EXPECT_EQ(t.line[7].result, LineResult::TooMany);
  EXPECT_EQ(t.line[8].result, LineResult::TooMany);
  // 390 characters after https:// still fit.
  text = "https://" + std::string(390, 'b');
  EXPECT_EQ(parseSubscriptions(text.data(), text.size(), subs, kMaxCalendars, &t), 1);
  // A file with more bad lines than the tally lists still counts them all.
  text.clear();
  for (int i = 0; i < 20; ++i) text += "nothing here\n";
  EXPECT_EQ(parseSubscriptions(text.data(), text.size(), subs, kMaxCalendars, &t), 0);
  EXPECT_EQ(t.rejected, 20);
  EXPECT_EQ(t.lineCount, SubscriptionTally::kMaxLines);
}

TEST(CalSubscriptions, RichTextIsNotRead) {
  const char rtf[] = "{\\rtf1\\ansi\\ansicpg1252\\cocoartf2761\n{\\fonttbl\\f0\\fswiss Helvetica;}\n"
                     "\\f0\\fs24 Work = https://example.com/a.ics\\\n}";
  Subscription subs[kMaxCalendars];
  SubscriptionTally t;
  EXPECT_EQ(parseSubscriptions(rtf, sizeof(rtf) - 1, subs, kMaxCalendars, &t), 0);
  EXPECT_TRUE(t.rtf);
  EXPECT_EQ(t.lines, 0);
  const char bomRtf[] = "\xEF\xBB\xBF{\\rtf1 x}";
  EXPECT_EQ(parseSubscriptions(bomRtf, sizeof(bomRtf) - 1, subs, kMaxCalendars, &t), 0);
  EXPECT_TRUE(t.rtf);
}

// What an editor, a phone or a paste does to the file.
// 5k on the owner's card: three entries pasted with soft returns (U+2028) read as one line with a bad character.
TEST(CalSubscriptions, PastedLineBreaks) {
  Subscription subs[kMaxCalendars];
  SubscriptionTally t;
  const char soft[] = "Home = webcal://example.com/h.ics\n"
                      "Work = webcal://example.com/w.ics\xE2\x80\xA8Gmail = https://example.com/g.ics\xE2\x80\xA8"
                      "Astro = https://example.com/a.ics\n";
  ASSERT_EQ(parseSubscriptions(soft, sizeof(soft) - 1, subs, kMaxCalendars, &t), 4);
  EXPECT_EQ(t.lines, 4);
  EXPECT_EQ(t.rejected, 0);
  EXPECT_STREQ(subs[1].name, "Work");
  EXPECT_STREQ(subs[1].url, "https://example.com/w.ics");
  EXPECT_STREQ(subs[2].name, "Gmail");
  EXPECT_STREQ(subs[3].url, "https://example.com/a.ics");
  EXPECT_EQ(t.line[3].number, 4);
  // Paragraph separator, NEL, vertical tab, form feed; a break at the very end; two breaks in a row.
  const char others[] = "https://example.com/1.ics\xE2\x80\xA9https://example.com/2.ics\xC2\x85"
                        "https://example.com/3.ics\vhttps://example.com/4.ics\f\xE2\x80\xA8"
                        "https://example.com/5.ics\xE2\x80\xA8";
  ASSERT_EQ(parseSubscriptions(others, sizeof(others) - 1, subs, kMaxCalendars, &t), 5);
  EXPECT_STREQ(subs[0].url, "https://example.com/1.ics");
  EXPECT_STREQ(subs[4].url, "https://example.com/5.ics");
  EXPECT_EQ(t.rejected, 0);
  EXPECT_EQ(t.line[4].number, 6);  // the empty line between the form feed and the soft return counts
  // Other characters that start with the same bytes are left alone (a non-breaking space, a curly quote).
  const char near[] = "Caf\xC3\xA9\xC2\xA0= \xE2\x80\x9Chttps://example.com/c.ics\xE2\x80\x9D";
  ASSERT_EQ(parseSubscriptions(near, sizeof(near) - 1, subs, kMaxCalendars, &t), 1);
  EXPECT_STREQ(subs[0].name, "Caf\xC3\xA9");
  // Cut off in the middle of such a character: no read past the end.
  const char cut[] = "https://example.com/x.ics\xE2\x80";
  parseSubscriptions(cut, sizeof(cut) - 1, subs, kMaxCalendars, &t);
  EXPECT_EQ(t.lines, 1);
}

TEST(CalSubscriptions, ForgivingOfHowTheFileWasTyped) {
  Subscription subs[kMaxCalendars];
  SubscriptionTally t;
  // Old Mac line endings (CR alone), and CRLF.
  const char cr[] = "A = https://example.com/a.ics\rB = https://example.com/b.ics\r\nhttps://example.com/c.ics\r";
  ASSERT_EQ(parseSubscriptions(cr, sizeof(cr) - 1, subs, kMaxCalendars, &t), 3);
  EXPECT_STREQ(subs[0].url, "https://example.com/a.ics");
  EXPECT_STREQ(subs[1].name, "B");
  EXPECT_STREQ(subs[2].url, "https://example.com/c.ics");
  EXPECT_EQ(t.line[0].number, 1);
  EXPECT_EQ(t.line[1].number, 2);
  EXPECT_EQ(t.line[2].number, 3);
  // A byte-order mark, non-breaking spaces, a zero-width space.
  const char spaces[] = "\xEF\xBB\xBF\xC2\xA0Home\xC2\xA0=\xC2\xA0https://example.com/h.ics\xC2\xA0\n"
                        "\xE2\x80\x8Bhttps://example.com/z.ics\xE2\x80\x8B\n";
  ASSERT_EQ(parseSubscriptions(spaces, sizeof(spaces) - 1, subs, kMaxCalendars, &t), 2);
  EXPECT_STREQ(subs[0].name, "Home");
  EXPECT_STREQ(subs[0].url, "https://example.com/h.ics");
  EXPECT_STREQ(subs[1].url, "https://example.com/z.ics");
  // Quotes: curly around the address, straight around the name, angle brackets, single quotes.
  const char quotes[] = "Work = \xE2\x80\x9Chttps://example.com/w.ics\xE2\x80\x9D\n"
                        "\"My family\" = \"https://example.com/f.ics\"\n"
                        "<https://example.com/angle.ics>\n"
                        "\xE2\x80\x98Kids\xE2\x80\x99 = 'webcal://example.com/k.ics'\n";
  ASSERT_EQ(parseSubscriptions(quotes, sizeof(quotes) - 1, subs, kMaxCalendars, &t), 4);
  EXPECT_STREQ(subs[0].name, "Work");
  EXPECT_STREQ(subs[0].url, "https://example.com/w.ics");
  EXPECT_STREQ(subs[1].name, "My family");
  EXPECT_STREQ(subs[1].url, "https://example.com/f.ics");
  EXPECT_STREQ(subs[2].url, "https://example.com/angle.ics");
  EXPECT_STREQ(subs[3].name, "Kids");
  EXPECT_STREQ(subs[3].url, "https://example.com/k.ics");
  // The '=' left out: "Name: address", "Name address", "Name - address".
  const char noEq[] = "Work: https://example.com/w.ics?a=1\nHome webcal://example.com/h.ics\n"
                      "Club - HTTP://example.com/c.ics\nwebcals://example.com/s.ics\n";
  ASSERT_EQ(parseSubscriptions(noEq, sizeof(noEq) - 1, subs, kMaxCalendars, &t), 4);
  EXPECT_STREQ(subs[0].name, "Work");
  EXPECT_STREQ(subs[0].url, "https://example.com/w.ics?a=1");
  EXPECT_STREQ(subs[1].name, "Home");
  EXPECT_STREQ(subs[1].url, "https://example.com/h.ics");
  EXPECT_STREQ(subs[2].name, "Club");
  EXPECT_STREQ(subs[2].url, "https://example.com/c.ics");
  EXPECT_EQ(t.line[2].result, LineResult::AcceptedHttp);
  EXPECT_STREQ(subs[3].url, "https://example.com/s.ics");
  // The same address gives the same id however it was written.
  const char same[] = "https://example.com/x.ics\n\"webcal://example.com/x.ics\"\nhttp://example.com/x.ics\r";
  ASSERT_EQ(parseSubscriptions(same, sizeof(same) - 1, subs, kMaxCalendars, &t), 3);
  EXPECT_EQ(subs[0].id, subs[1].id);
  EXPECT_EQ(subs[0].id, subs[2].id);
  // The three shapes of address a person has: Google's secret address, iCloud's published one, a public file.
  const char real[] =
      "Work = https://calendar.google.com/calendar/ical/someone%40gmail.com/private-0123456789abcdef/basic.ics\n"
      "Family = webcal://p47-caldav.icloud.com/published/2/MTIzNDU2Nzg5MDEyMzQ1Njc4OTAxMjM0NTY3ODkwMTIzNDU2Nzg5MA\n"
      "Holidays = https://www.officeholidays.com/ics/usa\n";
  ASSERT_EQ(parseSubscriptions(real, sizeof(real) - 1, subs, kMaxCalendars, &t), 3);
  EXPECT_EQ(t.rejected, 0);
  EXPECT_STREQ(t.line[0].host, "calendar.google.com");
  EXPECT_STREQ(t.line[1].host, "p47-caldav.icloud.com");
  EXPECT_STREQ(subs[1].url,
               "https://p47-caldav.icloud.com/published/2/MTIzNDU2Nzg5MDEyMzQ1Njc4OTAxMjM0NTY3ODkwMTIzNDU2Nzg5MA");
}
