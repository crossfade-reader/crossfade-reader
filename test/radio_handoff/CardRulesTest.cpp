// Host tests for the pure parts of a download to the card on the radio's network code (src/radio/CardRules.h, 7a-15):
// the memory floor for a secure connection, where a redirect goes, Content-Range, and what an answer means for a part
// already on the card (a resume).
// test/radio_handoff/run_host_tests.sh

#include <gtest/gtest.h>

#include <cstdint>
#include <cstdio>
#include <string>

#include "radio/CardRules.h"

namespace card = radio::card;

namespace {

std::string target(const char* base, const char* location, const size_t cap = 1025) {
  char out[1100];
  size_t needed = 0;
  if (!card::redirectTarget(base, location, out, cap, needed)) return "TOO LONG " + std::to_string(needed);
  return out;
}

// What the radio's Http::get made of a redirect until 7a-15: "/path" from the host's root, anything else taken as
// a whole address.
std::string before(const char* base, const char* location) {
  if (location[0] != '/') return location;
  char host[96];
  uint16_t port = 80;
  const char* path = "/";
  bool secure = false;
  if (!radio::hls::splitUrl(base, host, sizeof(host), port, path, secure)) return "";
  char out[1100];
  if (port == (secure ? 443 : 80)) {
    snprintf(out, sizeof(out), "%s://%s%s", secure ? "https" : "http", host, location);
  } else {
    snprintf(out, sizeof(out), "%s://%s:%u%s", secure ? "https" : "http", host, static_cast<unsigned>(port), location);
  }
  return out;
}

}  // namespace

// 7a-14 logs: Find's lookup started with 5.7 KB free and went down to 1.75 KB; with 10.4 KB free it was fine.
// 7a-18: the floor was 8 KB free and refused Update and the downloads at 8032 beside the earbuds, while handshakes were
// succeeding from 9.2 KB down to 2.2 KB. Now 6 KB free and a 2 KB block (one Wi-Fi frame buffer, CardRules.h).
TEST(CardRules, NoSecureConnectionUnderTheFloor) {
  EXPECT_FALSE(card::secureMayStart(5584, 4000));  // the Update that failed beside the earbuds
  EXPECT_FALSE(card::secureMayStart(5708, 4000));  // Find's lookup that went down to 1752
  EXPECT_FALSE(card::secureMayStart(6143, 4000));
  EXPECT_TRUE(card::secureMayStart(6144, 2048));
  EXPECT_FALSE(card::secureMayStart(6144, 2047));  // free enough, but in pieces too small for a frame
  EXPECT_FALSE(card::secureMayStart(9000, 1800));
  EXPECT_TRUE(card::secureMayStart(8032, 4096));  // 7a-18: the refusal in the Podcasts app, now let through
  EXPECT_TRUE(card::secureMayStart(10428, 6000));  // Find's list in the first session
  EXPECT_EQ(card::kSecureFreeFloor, 6144u);
  EXPECT_EQ(card::kSecureBlockFloor, 2048u);
}

// A whole address and "/path" go where they went before 7a-15: the station's redirects are unchanged.
TEST(CardRules, RedirectsTheRadioFollowedGoWhereTheyWent) {
  const char* bases[] = {"http://ice.example.com/stream", "https://ice.example.com:8443/a/b.mp3?x=1",
                         "http://h.example/", "https://h.example"};
  const char* locations[] = {"https://cdn.example.net/x.mp3", "HTTP://Other.example/y", "/live/stream.aac", "/?q=1"};
  for (const char* b : bases) {
    for (const char* l : locations) EXPECT_EQ(target(b, l), before(b, l)) << b << " + " << l;
  }
}

// Podcast hosts: across hosts, http to https, from the root, beside the path, and without the scheme.
TEST(CardRules, PodcastRedirectChains) {
  EXPECT_EQ(target("https://dts.podtrac.com/redirect.mp3/traffic.megaphone.fm/ABC123.mp3",
                   "https://pdst.fm/e/traffic.megaphone.fm/ABC123.mp3"),
            "https://pdst.fm/e/traffic.megaphone.fm/ABC123.mp3");
  EXPECT_EQ(target("http://feeds.example.com/ep.mp3", "https://media.example.com/ep.mp3"),
            "https://media.example.com/ep.mp3");
  EXPECT_EQ(target("https://a.example.com/x/y/ep.mp3?t=1", "/z/ep2.mp3"), "https://a.example.com/z/ep2.mp3");
  EXPECT_EQ(target("https://a.example.com/x/y/ep.mp3?t=1", "ep2.mp3?u=2"), "https://a.example.com/x/y/ep2.mp3?u=2");
  EXPECT_EQ(target("https://a.example.com:8080/x/ep.mp3", "next.mp3"), "https://a.example.com:8080/x/next.mp3");
  EXPECT_EQ(target("https://a.example.com/x/ep.mp3", "//cdn.example.net/ep.mp3"), "https://cdn.example.net/ep.mp3");
  EXPECT_EQ(target("http://a.example.com/x/ep.mp3", "//cdn.example.net/ep.mp3"), "http://cdn.example.net/ep.mp3");
}

TEST(CardRules, ARedirectTooLongIsNotCut) {
  std::string longPath(1100, 'a');
  EXPECT_EQ(target("https://a.example.com/x", ("/" + longPath).c_str()), "TOO LONG 1122");
  EXPECT_EQ(target("https://a.example.com/x", ("//b.example.com/" + longPath).c_str()), "TOO LONG 1122");
  EXPECT_EQ(target("https://a.example.com/x", "/ok", 20), "TOO LONG 24");
  EXPECT_EQ(target("ftp://a.example.com/x", "//b.example.com/y"), "");  // not an address: nothing
}

TEST(CardRules, ContentRange) {
  int64_t first = 0, total = 0;
  EXPECT_TRUE(card::parseContentRange("bytes 1000-49999/50000", first, total));
  EXPECT_EQ(first, 1000);
  EXPECT_EQ(total, 50000);
  EXPECT_TRUE(card::parseContentRange(" bytes 0-0/1", first, total));
  EXPECT_EQ(first, 0);
  EXPECT_EQ(total, 1);
  EXPECT_TRUE(card::parseContentRange("bytes */123456789", first, total));  // a 416's
  EXPECT_EQ(first, -1);
  EXPECT_EQ(total, 123456789);
  EXPECT_TRUE(card::parseContentRange("bytes 104857600-209715199/209715200", first, total));  // 200 MB
  EXPECT_EQ(total, 209715200);
  EXPECT_FALSE(card::parseContentRange("bytes 10-5/100", first, total));
  EXPECT_FALSE(card::parseContentRange("bytes 10-99/*", first, total));
  EXPECT_FALSE(card::parseContentRange("items 1-2/3", first, total));
  EXPECT_FALSE(card::parseContentRange("bytes 100-199/100", first, total));
  EXPECT_EQ(first, -1);
}

TEST(CardRules, APartIsGoneOnFromOnlyWithItsSize) {
  EXPECT_EQ(card::resumeFrom(0, 0), 0u);
  EXPECT_EQ(card::resumeFrom(1000, 0), 0u);     // no .len: begun again
  EXPECT_EQ(card::resumeFrom(1000, 1000), 0u);  // complete, yet still a part: begun again
  EXPECT_EQ(card::resumeFrom(1000, 900), 0u);
  EXPECT_EQ(card::resumeFrom(1000, 50000), 1000u);
}

TEST(CardRules, WhatAnAnswerMeansForThePart) {
  uint64_t total = 0;
  card::Answer whole;
  whole.code = 200;
  whole.length = 50000;
  // Asked for whole.
  EXPECT_EQ(card::take(0, 0, whole, total), card::Take::Fresh);
  EXPECT_EQ(total, 50000u);
  // A Range the server did not honour: begun again from byte 0, whatever the part was.
  EXPECT_EQ(card::take(1000, 50000, whole, total), card::Take::Fresh);
  whole.length = -1;
  EXPECT_EQ(card::take(1000, 50000, whole, total), card::Take::Fresh);
  EXPECT_EQ(total, 0u);  // no size said
  // The rest of the same file.
  card::Answer rest;
  rest.code = 206;
  rest.length = 49000;
  rest.rangeFirst = 1000;
  rest.rangeTotal = 50000;
  EXPECT_EQ(card::take(1000, 50000, rest, total), card::Take::Append);
  EXPECT_EQ(total, 50000u);
  // The file is another size now (a host that puts in other adverts per request): the part goes.
  rest.rangeTotal = 52000;
  EXPECT_EQ(card::take(1000, 50000, rest, total), card::Take::Changed);
  // Another range than asked for, or none said.
  rest.rangeTotal = 50000;
  rest.rangeFirst = 0;
  EXPECT_EQ(card::take(1000, 50000, rest, total), card::Take::Changed);
  rest.rangeFirst = -1;
  EXPECT_EQ(card::take(1000, 50000, rest, total), card::Take::Changed);
  // A 206 that was not asked for.
  rest.rangeFirst = 0;
  EXPECT_EQ(card::take(0, 0, rest, total), card::Take::Changed);
}

TEST(CardRules, ErrorsAndTheEnd) {
  EXPECT_TRUE(card::rangeRefused(1000, 416));
  EXPECT_FALSE(card::rangeRefused(0, 416));
  EXPECT_FALSE(card::rangeRefused(1000, 404));
  EXPECT_TRUE(card::dropPartAfter(404));
  EXPECT_TRUE(card::dropPartAfter(410));
  EXPECT_FALSE(card::dropPartAfter(503));  // the server's own trouble: the part stays
  EXPECT_FALSE(card::dropPartAfter(0));    // no answer: the part stays
  EXPECT_FALSE(card::tooLarge(25u << 20, 0));
  EXPECT_FALSE(card::tooLarge(25u << 20, 25u << 20));
  EXPECT_TRUE(card::tooLarge((25u << 20) + 1, 25u << 20));
  EXPECT_TRUE(card::complete(true, 50000, 50000));
  EXPECT_TRUE(card::complete(true, 1234, 0));  // no size said: the body's own end
  EXPECT_FALSE(card::complete(true, 49999, 50000));
  EXPECT_FALSE(card::complete(false, 50000, 50000));
  char line[48];
  card::rangeLine(0, line, sizeof(line));
  EXPECT_EQ(std::string(line), "");
  card::rangeLine(104857600, line, sizeof(line));
  EXPECT_EQ(std::string(line), "Range: bytes=104857600-\r\n");
}

// One episode over three tries, as CardDownload.cpp goes through them: the first drops at 40 %, the second goes on
// from the part and drops again, the third is answered whole by a server that ignores the Range.
TEST(CardRules, AnEpisodeOverThreeTries) {
  const uint64_t size = 30u * 1024 * 1024;
  uint64_t part = 0, held = 0;
  // Try 1: nothing on the card.
  uint64_t from = card::resumeFrom(part, held);
  EXPECT_EQ(from, 0u);
  card::Answer a;
  a.code = 200;
  a.length = static_cast<int64_t>(size);
  uint64_t total = 0;
  ASSERT_EQ(card::take(from, held, a, total), card::Take::Fresh);
  held = total;  // .len
  part = size * 4 / 10;
  EXPECT_FALSE(card::complete(false, part, total));
  // Try 2: from the part.
  from = card::resumeFrom(part, held);
  EXPECT_EQ(from, part);
  a = card::Answer{};
  a.code = 206;
  a.rangeFirst = static_cast<int64_t>(from);
  a.rangeTotal = static_cast<int64_t>(size);
  ASSERT_EQ(card::take(from, held, a, total), card::Take::Append);
  part = size * 7 / 10;
  // Try 3: the server answers whole.
  from = card::resumeFrom(part, held);
  a = card::Answer{};
  a.code = 200;
  a.length = static_cast<int64_t>(size);
  ASSERT_EQ(card::take(from, held, a, total), card::Take::Fresh);
  part = size;
  EXPECT_TRUE(card::complete(true, part, total));
}

// 7a-23 (item 6): a server that sent no answer within the usual wait is asked once more, with a longer wait; a
// connection that never came up, an answer cut short or a refusal is not, and never twice.
TEST(CardRules, ASlowServerIsAskedOnceMore) {
  EXPECT_GT(card::kSlowHeadWaitMs, 6000u);
  EXPECT_TRUE(card::slowRetryDue(card::End::NoAnswer, /*headLate=*/true, /*retried=*/false));
  EXPECT_FALSE(card::slowRetryDue(card::End::NoAnswer, true, /*retried=*/true));      // once only
  EXPECT_FALSE(card::slowRetryDue(card::End::NoAnswer, /*headLate=*/false, false));   // no connection, no handshake
  EXPECT_FALSE(card::slowRetryDue(card::End::Short, true, false));
  EXPECT_FALSE(card::slowRetryDue(card::End::Refused, true, false));
  EXPECT_FALSE(card::slowRetryDue(card::End::Cut, true, false));
  EXPECT_FALSE(card::slowRetryDue(card::End::Stalled, true, false));
}

// 7a-27 (f): a calendar larger than one borrow, in pieces. Work on p173-caldav.icloud.com sent 360448 bytes in 12.65 s
// before the floor cut it (7a-25 at 96.7 s), in chunks with no size: its part is gone on from by its version (If-Range)
// when the first answer named one and took ranges; a changed calendar comes whole and the part begins again; a 206
// from elsewhere, or naming another version, is Changed; at most kCalendarPiecesMax borrows in one update.
TEST(CardRules, ACalendarComesInPiecesByItsVersion) {
  // The first answer: 200 in chunks (no size), a strong ETag and Accept-Ranges.
  card::Answer first;
  first.code = 200;
  snprintf(first.version, sizeof(first.version), "%s", "\"C=4711@U=abc\"");
  first.acceptRanges = true;
  EXPECT_TRUE(card::taggable(first));
  uint64_t total = 0;
  EXPECT_EQ(card::take(0, 0, first, total), card::Take::Fresh);
  EXPECT_EQ(total, 0u);  // no size said: only its version lets the part go on
  // Piece 1 cut at the floor with 360448 bytes kept: piece 2 asks from there.
  const uint64_t part = 360448;
  EXPECT_EQ(card::resumeFromTagged(part, 0, /*tagged=*/true), part);
  EXPECT_EQ(card::resumeFromTagged(part, 0, /*tagged=*/false), 0u);  // no version, no size: begun again
  EXPECT_EQ(card::resumeFromTagged(part, 500000, false), part);       // a size said: as for chapters
  EXPECT_EQ(card::resumeFromTagged(0, 0, true), 0u);
  // The same calendar: 206 from the part's end, the same version.
  card::Answer same;
  same.code = 206;
  same.rangeFirst = static_cast<int64_t>(part);
  same.rangeTotal = 512000;
  snprintf(same.version, sizeof(same.version), "%s", first.version);
  EXPECT_EQ(card::take(part, 0, same, total), card::Take::Append);
  EXPECT_TRUE(card::versionAgrees(first.version, same));
  EXPECT_EQ(total, 512000u);
  EXPECT_FALSE(card::complete(true, part + 100000, total));  // not whole: never put in place as the feed
  EXPECT_TRUE(card::complete(true, 512000, total));
  // Changed between pieces: If-Range makes the server send it whole (200): the part begins again.
  card::Answer whole;
  whole.code = 200;
  EXPECT_EQ(card::take(part, 0, whole, total), card::Take::Fresh);
  // A 206 from elsewhere, or naming another version: Changed (the part goes, asked whole).
  card::Answer elsewhere = same;
  elsewhere.rangeFirst = 0;
  EXPECT_EQ(card::take(part, 0, elsewhere, total), card::Take::Changed);
  card::Answer other = same;
  snprintf(other.version, sizeof(other.version), "%s", "\"C=4712@U=abc\"");
  EXPECT_FALSE(card::versionAgrees(first.version, other));
  // A server that takes no ranges, or names no version: not taggable (today's behaviour: dropped when cut).
  card::Answer noRanges = first;
  noRanges.acceptRanges = false;
  EXPECT_FALSE(card::taggable(noRanges));
  card::Answer noVersion = first;
  noVersion.version[0] = '\0';
  EXPECT_FALSE(card::taggable(noVersion));
}

TEST(CardRules, ACalendarTakesAFewBorrowsAtMost) {
  using card::Piece;
  EXPECT_EQ(card::kCalendarPiecesMax, 4);
  // Whole at once.
  EXPECT_EQ(card::nextPiece(true, false, false, false, false, 1), Piece::Done);
  // Cut at the floor, part kept and resumable: the next borrow, up to the cap.
  EXPECT_EQ(card::nextPiece(false, true, true, true, false, 1), Piece::Next);
  EXPECT_EQ(card::nextPiece(false, true, true, true, false, card::kCalendarPiecesMax - 1), Piece::Next);
  EXPECT_EQ(card::nextPiece(false, true, true, true, false, card::kCalendarPiecesMax), Piece::Stop);
  // Not resumable (no version or no ranges), no part, or not a floor cut: stop (dropped).
  EXPECT_EQ(card::nextPiece(false, true, true, false, false, 1), Piece::Stop);
  EXPECT_EQ(card::nextPiece(false, true, false, true, false, 1), Piece::Stop);
  EXPECT_EQ(card::nextPiece(false, false, true, true, false, 1), Piece::Stop);  // refused, busy, dropped connection
  // A later piece that got the whole file again (it changed, or the range was ignored): stop, no endless restarts.
  EXPECT_EQ(card::nextPiece(false, true, true, true, /*begunAgain=*/true, 2), Piece::Stop);
}

// 7a-28: Work (7a-27 at 684.7 s: 64614 bytes in one borrow, no version or ranges, cut for the station) is marked and
// left at once beside a station; without one it is fetched, and keeps its mark unless it is small enough after all.
TEST(CardRules, ACalendarTooLargeBesideAStationIsLeftAtOnce) {
  EXPECT_TRUE(card::markTooLarge(/*done=*/false, /*floorCut=*/true, /*resumable=*/false));
  EXPECT_FALSE(card::markTooLarge(false, true, /*resumable=*/true));  // it can come in pieces
  EXPECT_FALSE(card::markTooLarge(false, /*floorCut=*/false, false));  // refused, busy, dropped: not a size matter
  EXPECT_FALSE(card::markTooLarge(/*done=*/true, true, false));
  EXPECT_TRUE(card::skipBesideStation(/*marked=*/true, /*station=*/true));
  EXPECT_FALSE(card::skipBesideStation(true, /*station=*/false));  // no station: fetched as usual
  EXPECT_FALSE(card::skipBesideStation(false, true));
  EXPECT_TRUE(card::keepTooLarge(/*whole=*/400000, /*oneBorrow=*/64614));
  EXPECT_FALSE(card::keepTooLarge(60000, 64614));  // it fits one borrow after all: the mark goes
}
