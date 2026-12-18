// Host tests for the pure parts of an update by way of the SD card (src/network/CardUpdatePlan.h).
// test/card_update/run_host_tests.sh

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <vector>

#include "network/CardUpdatePlan.h"

using namespace cardupdate;

namespace {

const char kShaA[] = "9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08";
const char kShaB[] = "60303ae22b998861bce3b28f33eec1be758a213c86c93c076dbe9f558c11c752";

std::vector<uint8_t> shaBytes(const char* hex) {
  std::vector<uint8_t> out(kShaLen);
  EXPECT_TRUE(parseSha(hex, strlen(hex), out.data()));
  return out;
}

// --- A synthetic ESP32 app image ------------------------------------------------------------------------------------

struct ImageSpec {
  uint16_t chip = 0x0009;  // ESP32-S3
  bool hashAppended = true;
  std::vector<std::vector<uint8_t>> segments = {std::vector<uint8_t>(100, 0x11), std::vector<uint8_t>(37, 0x22)};
};

// Header, segments, padding with the XOR checksum in its last byte, and 32 trailer bytes (any value: the walker
// hands the caller the body to hash and the trailer to compare).
std::vector<uint8_t> buildImage(const ImageSpec& spec) {
  std::vector<uint8_t> out(24, 0);
  out[0] = 0xE9;
  out[1] = static_cast<uint8_t>(spec.segments.size());
  out[12] = static_cast<uint8_t>(spec.chip & 0xFF);
  out[13] = static_cast<uint8_t>(spec.chip >> 8);
  out[23] = spec.hashAppended ? 1 : 0;
  uint8_t checksum = 0xEF;
  for (const auto& seg : spec.segments) {
    const uint32_t len = static_cast<uint32_t>(seg.size());
    const uint8_t head[8] = {0x00,
                             0x00,
                             0x00,
                             0x3C,
                             static_cast<uint8_t>(len),
                             static_cast<uint8_t>(len >> 8),
                             static_cast<uint8_t>(len >> 16),
                             static_cast<uint8_t>(len >> 24)};
    out.insert(out.end(), head, head + 8);
    out.insert(out.end(), seg.begin(), seg.end());
    for (const uint8_t b : seg) checksum ^= b;
  }
  const size_t padEnd = (out.size() + 16) & ~static_cast<size_t>(15);
  out.resize(padEnd, 0);
  out.back() = checksum;
  if (spec.hashAppended) {
    for (int i = 0; i < 32; i++) out.push_back(static_cast<uint8_t>(0xA0 + i));
  }
  return out;
}

std::vector<uint8_t> withTag(const char* board) {
  const std::string tag = std::string(kBoardTagMagic) + board + ";";
  std::vector<uint8_t> seg(40, 0x33);
  seg.insert(seg.end(), tag.begin(), tag.end());
  seg.resize(seg.size() + 20, 0x44);
  return seg;
}

struct Walk {
  ImageCheck check;
  std::vector<uint8_t> body;
  size_t imageSize;
  bool ended;
  bool hashAppended;
  std::vector<uint8_t> trailer;
  bool tagMatched;
};

Walk walk(const std::vector<uint8_t>& bytes, ImageWalker::Expect expect, const size_t chunk = 4096) {
  Walk w{};
  ImageWalker walker(
      expect,
      [](void* ctx, const uint8_t* data, size_t len) {
        auto* body = static_cast<std::vector<uint8_t>*>(ctx);
        body->insert(body->end(), data, data + len);
      },
      &w.body);
  for (size_t at = 0; at < bytes.size(); at += chunk) {
    const size_t n = std::min(chunk, bytes.size() - at);
    if (!walker.feed(bytes.data() + at, n)) break;
  }
  w.check = walker.finish();
  w.imageSize = walker.imageSize();
  w.ended = walker.ended();
  w.hashAppended = walker.hashAppended();
  w.trailer.assign(walker.trailer(), walker.trailer() + kShaLen);
  w.tagMatched = walker.tags().matched();
  return w;
}

ImageWalker::Expect fileOf(const std::vector<uint8_t>& bytes) {
  ImageWalker::Expect e;
  e.chip = 0x0009;
  e.board = "picco";
  e.boardLen = 5;
  e.limit = 1 << 20;
  e.fileSize = bytes.size();
  return e;
}

}  // namespace

// --- Hex and SHA256SUMS.txt -----------------------------------------------------------------------------------------

TEST(CardUpdateHex, RoundTrip) {
  const auto sha = shaBytes(kShaA);
  char hex[kShaHexLen + 1];
  toHex(sha.data(), kShaLen, hex);
  EXPECT_STREQ(hex, kShaA);
}

TEST(CardUpdateHex, UpperCaseAndBadDigits) {
  uint8_t out[kShaLen];
  std::string upper = kShaA;
  for (char& c : upper) c = static_cast<char>(toupper(c));
  EXPECT_TRUE(parseSha(upper.c_str(), upper.size(), out));
  std::string bad = kShaA;
  bad[10] = 'g';
  EXPECT_FALSE(parseSha(bad.c_str(), bad.size(), out));
  EXPECT_FALSE(parseSha(kShaA, 63, out));
  // A 65th hex digit means it is not a SHA-256.
  const std::string longer = std::string(kShaA) + "0";
  EXPECT_FALSE(parseSha(longer.c_str(), longer.size(), out));
}

TEST(CardUpdateSums, Sha256sumTextAndBinaryModes) {
  const std::string sums =
      std::string(kShaB) + "  crossfade-1.0.0-x4pro.bin\n" + kShaA + " *crossfade-1.0.0-picco.bin\n";
  uint8_t out[kShaLen];
  ASSERT_TRUE(findSum(sums.data(), sums.size(), "crossfade-1.0.0-picco.bin", out));
  EXPECT_EQ(memcmp(out, shaBytes(kShaA).data(), kShaLen), 0);
  ASSERT_TRUE(findSum(sums.data(), sums.size(), "crossfade-1.0.0-x4pro.bin", out));
  EXPECT_EQ(memcmp(out, shaBytes(kShaB).data(), kShaLen), 0);
}

TEST(CardUpdateSums, CrlfAndNoFinalNewline) {
  const std::string sums = std::string(kShaB) + "  LICENSE\r\n" + kShaA + "  crossfade-1.0.0-picco.bin";
  uint8_t out[kShaLen];
  ASSERT_TRUE(findSum(sums.data(), sums.size(), "crossfade-1.0.0-picco.bin", out));
  EXPECT_EQ(memcmp(out, shaBytes(kShaA).data(), kShaLen), 0);
}

TEST(CardUpdateSums, BsdFormat) {
  const std::string sums = std::string("SHA256 (crossfade-1.0.0-picco.bin) = ") + kShaA + "\n";
  uint8_t out[kShaLen];
  ASSERT_TRUE(findSum(sums.data(), sums.size(), "crossfade-1.0.0-picco.bin", out));
  EXPECT_EQ(memcmp(out, shaBytes(kShaA).data(), kShaLen), 0);
}

TEST(CardUpdateSums, OnlyTheExactName) {
  const std::string sums = std::string(kShaA) + "  crossfade-1.0.0-picco.bin.sig\n" + kShaB +
                           "  old-crossfade-1.0.0-picco.bin\n" + kShaB + "  crossfade-1.0.0-picco\n";
  uint8_t out[kShaLen];
  EXPECT_FALSE(findSum(sums.data(), sums.size(), "crossfade-1.0.0-picco.bin", out));
  EXPECT_FALSE(findSum("", 0, "crossfade-1.0.0-picco.bin", out));
}

TEST(CardUpdateSums, ABadLineIsNotAMatch) {
  std::string bad = kShaA;
  bad[0] = 'z';
  const std::string sums = bad + "  crossfade-1.0.0-picco.bin\n" + kShaA + "\tcrossfade-1.0.0-picco.bin\n";
  uint8_t out[kShaLen];
  EXPECT_FALSE(findSum(sums.data(), sums.size(), "crossfade-1.0.0-picco.bin", out));
}

// --- The board tag --------------------------------------------------------------------------------------------------

TEST(CardUpdateTag, SameBoardOtherBoardNoTag) {
  const std::string same = std::string("xx") + kBoardTagMagic + "picco;yy";
  TagScanner a("picco", 5);
  a.feed(reinterpret_cast<const uint8_t*>(same.data()), same.size());
  EXPECT_FALSE(a.mismatch());
  EXPECT_TRUE(a.matched());

  const std::string other = std::string(kBoardTagMagic) + "x4pro;";
  TagScanner b("picco", 5);
  b.feed(reinterpret_cast<const uint8_t*>(other.data()), other.size());
  EXPECT_TRUE(b.mismatch());
  EXPECT_STREQ(b.found(), "x4pro");

  TagScanner c("picco", 5);
  c.feed(reinterpret_cast<const uint8_t*>("no tag here"), 11);
  EXPECT_FALSE(c.mismatch());
  EXPECT_FALSE(c.matched());
}

TEST(CardUpdateTag, SplitAcrossChunksAndPrefixOfAName) {
  const std::string other = std::string("C") + kBoardTagMagic + "piccolo;";
  TagScanner s("picco", 5);
  for (const char ch : other) s.feed(reinterpret_cast<const uint8_t*>(&ch), 1);
  EXPECT_TRUE(s.mismatch());
}

TEST(CardUpdateTag, NotATagWhenTheNameIsNotPrintableOrTooLong) {
  const std::string cut = std::string(kBoardTagMagic) + "\x01x4pro;";
  const std::string longName = std::string(kBoardTagMagic) + std::string(30, 'a') + ";";
  TagScanner s("picco", 5);
  s.feed(reinterpret_cast<const uint8_t*>(cut.data()), cut.size());
  s.feed(reinterpret_cast<const uint8_t*>(longName.data()), longName.size());
  EXPECT_FALSE(s.mismatch());
}

// --- The image walker -----------------------------------------------------------------------------------------------

TEST(CardUpdateImage, AWholeImageInAnyChunking) {
  const auto bytes = buildImage({});
  for (const size_t chunk : {size_t{1}, size_t{7}, size_t{24}, size_t{4096}}) {
    const Walk w = walk(bytes, fileOf(bytes), chunk);
    EXPECT_EQ(w.check, ImageCheck::Ok) << "chunk " << chunk;
    EXPECT_TRUE(w.ended);
    EXPECT_EQ(w.imageSize, bytes.size());
    EXPECT_TRUE(w.hashAppended);
    // The body is everything before the trailer; the trailer is the last 32 bytes.
    ASSERT_EQ(w.body.size(), bytes.size() - kShaLen);
    EXPECT_TRUE(std::equal(w.body.begin(), w.body.end(), bytes.begin()));
    EXPECT_TRUE(std::equal(w.trailer.begin(), w.trailer.end(), bytes.end() - kShaLen));
  }
}

TEST(CardUpdateImage, NoTrailerWhenNoHashIsAppended) {
  ImageSpec spec;
  spec.hashAppended = false;
  const auto bytes = buildImage(spec);
  const Walk w = walk(bytes, fileOf(bytes));
  EXPECT_EQ(w.check, ImageCheck::Ok);
  EXPECT_FALSE(w.hashAppended);
  EXPECT_EQ(w.body.size(), bytes.size());
}

TEST(CardUpdateImage, PaddingIsAlwaysAtLeastTheChecksumByte) {
  // 24 + 8 + 103 = 135: one byte to 136? No, the checksum ends the next 16-byte block: padded to 144.
  ImageSpec spec;
  spec.segments = {std::vector<uint8_t>(103, 0x5A)};
  const auto bytes = buildImage(spec);
  EXPECT_EQ(bytes.size(), 144u + kShaLen);
  EXPECT_EQ(walk(bytes, fileOf(bytes)).check, ImageCheck::Ok);
  // Ending exactly on a 16-byte boundary still pads a whole block for the checksum.
  spec.segments = {std::vector<uint8_t>(96, 0x5A)};
  const auto aligned = buildImage(spec);
  EXPECT_EQ(aligned.size(), 144u + kShaLen);
  EXPECT_EQ(walk(aligned, fileOf(aligned)).check, ImageCheck::Ok);
}

TEST(CardUpdateImage, BadMagicWrongChipBadSegments) {
  auto bytes = buildImage({});
  auto noMagic = bytes;
  noMagic[0] = 0x00;
  EXPECT_EQ(walk(noMagic, fileOf(noMagic)).check, ImageCheck::BadMagic);

  ImageSpec c3;
  c3.chip = 0x0005;
  const auto other = buildImage(c3);
  EXPECT_EQ(walk(other, fileOf(other)).check, ImageCheck::WrongChip);
  // Any chip when none is expected.
  ImageWalker::Expect any = fileOf(other);
  any.chip = 0xFFFF;
  EXPECT_EQ(walk(other, any).check, ImageCheck::Ok);

  auto none = bytes;
  none[1] = 0;
  EXPECT_EQ(walk(none, fileOf(none)).check, ImageCheck::BadSegments);
  auto many = bytes;
  many[1] = 17;
  EXPECT_EQ(walk(many, fileOf(many)).check, ImageCheck::BadSegments);
}

TEST(CardUpdateImage, ASegmentLongerThanTheFile) {
  auto bytes = buildImage({});
  bytes[24 + 4 + 2] = 0x10;  // the first segment claims 1 MB more
  EXPECT_EQ(walk(bytes, fileOf(bytes)).check, ImageCheck::BadSegments);
}

TEST(CardUpdateImage, AFlippedByteFailsTheChecksum) {
  auto bytes = buildImage({});
  bytes[24 + 8 + 50] ^= 0x01;
  EXPECT_EQ(walk(bytes, fileOf(bytes)).check, ImageCheck::BadChecksum);
}

TEST(CardUpdateImage, AFileLongerOrShorterThanItsImage) {
  const auto bytes = buildImage({});
  auto longer = bytes;
  longer.push_back(0xFF);
  EXPECT_EQ(walk(longer, fileOf(longer)).check, ImageCheck::BadSize);
  auto shorter = bytes;
  shorter.pop_back();
  EXPECT_EQ(walk(shorter, fileOf(shorter)).check, ImageCheck::BadSize);
  // The stream ending early, with the size right.
  const std::vector<uint8_t> cut(bytes.begin(), bytes.end() - 5);
  EXPECT_EQ(walk(cut, fileOf(bytes)).check, ImageCheck::Short);
}

TEST(CardUpdateImage, LargerThanTheSlot) {
  const auto bytes = buildImage({});
  ImageWalker::Expect e = fileOf(bytes);
  e.limit = bytes.size() - 1;
  EXPECT_EQ(walk(bytes, e).check, ImageCheck::TooLarge);
  // A slot read (no file size) finds out at the end of the segments.
  e.fileSize = 0;
  EXPECT_EQ(walk(bytes, e).check, ImageCheck::TooLarge);
}

TEST(CardUpdateImage, ASlotEndsWhereItsImageEnds) {
  const auto bytes = buildImage({});
  auto slot = bytes;
  slot.resize(bytes.size() + 4096, 0xFF);  // the rest of the slot, erased
  ImageWalker::Expect e = fileOf(bytes);
  e.fileSize = 0;
  e.limit = slot.size();
  const Walk w = walk(slot, e, 1000);
  EXPECT_EQ(w.check, ImageCheck::Ok);
  EXPECT_EQ(w.imageSize, bytes.size());
  // An erased slot is no image.
  const std::vector<uint8_t> erased(8192, 0xFF);
  EXPECT_EQ(walk(erased, e).check, ImageCheck::BadMagic);
  // Half a copy is not one either.
  const std::vector<uint8_t> half(bytes.begin(), bytes.begin() + 60);
  EXPECT_EQ(walk(half, e).check, ImageCheck::Short);
}

TEST(CardUpdateImage, TheBoardTag) {
  ImageSpec mine;
  mine.segments = {std::vector<uint8_t>(30, 1), withTag("picco")};
  const auto good = buildImage(mine);
  const Walk w = walk(good, fileOf(good), 5);
  EXPECT_EQ(w.check, ImageCheck::Ok);
  EXPECT_TRUE(w.tagMatched);

  ImageSpec theirs;
  theirs.segments = {std::vector<uint8_t>(30, 1), withTag("x4pro"), std::vector<uint8_t>(5000, 2)};
  const auto bad = buildImage(theirs);
  ImageWalker walker(fileOf(bad));
  // Refused as the tag goes by, before the rest of the image.
  EXPECT_FALSE(walker.feed(bad.data(), 30 + 24 + 16 + 100));
  EXPECT_EQ(walker.finish(), ImageCheck::WrongBoard);

  // No check without a board.
  ImageWalker::Expect anyBoard = fileOf(bad);
  anyBoard.board = nullptr;
  EXPECT_EQ(walk(bad, anyBoard).check, ImageCheck::Ok);
}

TEST(CardUpdateImage, ReasonsForProblems) {
  EXPECT_EQ(reasonFor(ImageCheck::Ok), Reason::None);
  EXPECT_EQ(reasonFor(ImageCheck::WrongBoard), Reason::Board);
  EXPECT_EQ(reasonFor(ImageCheck::WrongChip), Reason::Chip);
  EXPECT_EQ(reasonFor(ImageCheck::TooLarge), Reason::TooLarge);
  EXPECT_EQ(reasonFor(ImageCheck::BadSize), Reason::Size);
  EXPECT_EQ(reasonFor(ImageCheck::BadChecksum), Reason::Image);
  EXPECT_EQ(reasonFor(ImageCheck::Short), Reason::Image);
}

// --- The job, the attempts, the result ------------------------------------------------------------------------------

TEST(CardUpdateJob, RoundTrip) {
  Job job;
  job.size = 9703152;
  memcpy(job.sha, shaBytes(kShaA).data(), kShaLen);
  snprintf(job.board, sizeof(job.board), "picco");
  snprintf(job.version, sizeof(job.version), "1.0.1");
  char text[256];
  const size_t len = formatJob(job, text, sizeof(text));
  ASSERT_GT(len, 0u);
  EXPECT_EQ(std::string(text, len),
            std::string("crossfade-update-job 1\nsize=9703152\nsha256=") + kShaA + "\nboard=picco\nversion=1.0.1\n");
  Job back;
  ASSERT_TRUE(parseJob(text, len, back));
  EXPECT_EQ(back.size, job.size);
  EXPECT_EQ(memcmp(back.sha, job.sha, kShaLen), 0);
  EXPECT_STREQ(back.board, "picco");
  EXPECT_STREQ(back.version, "1.0.1");
  // Too small a buffer writes nothing usable.
  EXPECT_EQ(formatJob(job, text, 40), 0u);
}

TEST(CardUpdateJob, WhatAJobNeeds) {
  const std::string sha = std::string("sha256=") + kShaA + "\n";
  Job job;
  EXPECT_TRUE(
      parseJob(("crossfade-update-job 1\r\nsize=10\r\n" + sha + "board=picco\r\n").c_str(), 28 + sha.size() + 13, job));
  EXPECT_TRUE(parseJob(("crossfade-update-job 1\nnew=1\nsize=10\n" + sha + "board=picco\n").c_str(),
                       std::string("crossfade-update-job 1\nnew=1\nsize=10\n").size() + sha.size() + 12, job));
  const auto parse = [](const std::string& text) {
    Job j;
    return parseJob(text.data(), text.size(), j);
  };
  EXPECT_FALSE(parse("crossfade-update-job 2\nsize=10\n" + sha + "board=picco\n"));
  EXPECT_FALSE(parse("crossfade-update-job 1\n" + sha + "board=picco\n"));
  EXPECT_FALSE(parse("crossfade-update-job 1\nsize=0\n" + sha + "board=picco\n"));
  EXPECT_FALSE(parse("crossfade-update-job 1\nsize=12x\n" + sha + "board=picco\n"));
  EXPECT_FALSE(parse("crossfade-update-job 1\nsize=99999999999\n" + sha + "board=picco\n"));
  EXPECT_FALSE(parse("crossfade-update-job 1\nsize=10\nsha256=abc\nboard=picco\n"));
  EXPECT_FALSE(parse("crossfade-update-job 1\nsize=10\n" + sha));
  EXPECT_FALSE(parse("crossfade-update-job 1\nsize=10\n" + sha + "board=\n"));
  EXPECT_FALSE(parse(""));
}

TEST(CardUpdateAttempts, MissingCountedDamaged) {
  char text[16];
  const size_t len = formatAttempts(2, text, sizeof(text));
  EXPECT_EQ(parseAttempts(true, text, len), 2u);
  EXPECT_EQ(parseAttempts(false, "", 0), 0u);
  // A count that does not read gives no more automatic copies.
  EXPECT_EQ(parseAttempts(true, "", 0), kAutoAttempts);
  EXPECT_EQ(parseAttempts(true, "two\n", 4), kAutoAttempts);
  EXPECT_EQ(parseAttempts(true, "1\r\n", 3), 1u);
}

TEST(CardUpdateResult, RoundTripAndUnknownReason) {
  Result r;
  r.outcome = Outcome::Failed;
  r.reason = Reason::Board;
  r.attempts = 0;
  snprintf(r.version, sizeof(r.version), "1.0.1");
  char text[192];
  const size_t len = formatResult(r, text, sizeof(text));
  ASSERT_GT(len, 0u);
  Result back;
  ASSERT_TRUE(parseResult(text, len, back));
  EXPECT_EQ(back.outcome, Outcome::Failed);
  EXPECT_EQ(back.reason, Reason::Board);
  EXPECT_STREQ(back.version, "1.0.1");

  const std::string newer = "crossfade-update-result 1\noutcome=installed\nreason=solar-flare\nattempts=2\n";
  ASSERT_TRUE(parseResult(newer.data(), newer.size(), back));
  EXPECT_EQ(back.outcome, Outcome::Installed);
  EXPECT_EQ(back.reason, Reason::None);
  EXPECT_EQ(back.attempts, 2u);
  const std::string noOutcome = "crossfade-update-result 1\noutcome=maybe\n";
  EXPECT_FALSE(parseResult(noOutcome.data(), noOutcome.size(), back));
}

TEST(CardUpdateResult, EveryReasonHasItsOwnToken) {
  for (uint8_t i = 0; i <= static_cast<uint8_t>(Reason::NotRun); i++) {
    const Reason r = static_cast<Reason>(i);
    Reason back = Reason::GaveUp;
    const char* token = reasonToken(r);
    ASSERT_TRUE(reasonFromToken(token, strlen(token), back)) << token;
    EXPECT_EQ(back, r) << token;
  }
}

// --- The installer's decision ---------------------------------------------------------------------------------------

namespace {
InstallerFacts ready() {
  InstallerFacts f;
  f.cardMounted = true;
  f.jobPresent = true;
  f.jobValid = true;
  f.appValid = true;
  return f;
}
}  // namespace

TEST(CardUpdateDecide, ACheckedImageIsCopied) {
  const InstallerDecision d = decide(ready());
  EXPECT_EQ(d.step, Step::Install);
  EXPECT_EQ(d.reason, Reason::None);
}

// Before anything is erased, every refusal boots the app that is there.
TEST(CardUpdateDecide, RefusedBeforeTheEraseBootsTheApp) {
  InstallerFacts f = ready();
  f.cardMounted = false;
  EXPECT_EQ(decide(f).step, Step::BootApp);
  EXPECT_EQ(decide(f).reason, Reason::NoCard);
  f = ready();
  f.jobPresent = false;
  EXPECT_EQ(decide(f).step, Step::BootApp);
  EXPECT_EQ(decide(f).reason, Reason::NoJob);
  f = ready();
  f.jobValid = false;
  EXPECT_EQ(decide(f).reason, Reason::BadJob);
  for (const Reason r :
       {Reason::NoImage, Reason::Size, Reason::Sha256, Reason::Image, Reason::Chip, Reason::Board, Reason::TooLarge}) {
    f = ready();
    f.imageProblem = r;
    EXPECT_EQ(decide(f).step, Step::BootApp);
    EXPECT_EQ(decide(f).reason, r);
  }
}

// After an erase the app is gone: nothing boots until the copy is finished.
TEST(CardUpdateDecide, AnAppSlotThatIsNotWholeWaitsOrCopiesAgain) {
  InstallerFacts f = ready();
  f.appValid = false;
  f.attempts = 1;
  EXPECT_EQ(decide(f).step, Step::Install);
  f.cardMounted = false;
  EXPECT_EQ(decide(f).step, Step::Wait);
  EXPECT_EQ(decide(f).reason, Reason::NoCard);
  f = ready();
  f.appValid = false;
  f.imageProblem = Reason::Sha256;
  EXPECT_EQ(decide(f).step, Step::Wait);
  f = ready();
  f.appValid = false;
  f.jobPresent = false;
  EXPECT_EQ(decide(f).step, Step::Wait);
}

TEST(CardUpdateDecide, ACopyAlreadyInPlaceIsFinished) {
  InstallerFacts f = ready();
  f.appIsStaged = true;
  f.attempts = 7;
  EXPECT_EQ(decide(f).step, Step::Finalize);
}

TEST(CardUpdateDecide, AttemptsRunOutThenOnlyAPersonGivesMore) {
  InstallerFacts f = ready();
  f.appValid = false;
  f.attempts = kAutoAttempts - 1;
  EXPECT_EQ(decide(f).step, Step::Install);
  f.attempts = kAutoAttempts;
  EXPECT_EQ(decide(f).step, Step::Wait);
  EXPECT_EQ(decide(f).reason, Reason::GaveUp);
  f.userWake = true;
  EXPECT_EQ(decide(f).step, Step::Install);
  // An app slot still whole (an erase that failed at once) boots, and says so.
  f = ready();
  f.attempts = kAutoAttempts;
  EXPECT_EQ(decide(f).step, Step::BootApp);
  EXPECT_EQ(decide(f).reason, Reason::GaveUp);
}

// --- The app's side -------------------------------------------------------------------------------------------------

TEST(CardUpdateApp, ThePath) {
  EXPECT_EQ(choosePath(true, true), Path::TwoSlot);
  EXPECT_EQ(choosePath(true, false), Path::TwoSlot);
  EXPECT_EQ(choosePath(false, true), Path::Card);
  EXPECT_EQ(choosePath(false, false), Path::None);
}

TEST(CardUpdateApp, BootReport) {
  EXPECT_FALSE(bootReport(nullptr, false).showFailure);
  BootReport notRun = bootReport(nullptr, true);
  EXPECT_TRUE(notRun.showFailure);
  EXPECT_EQ(notRun.reason, Reason::NotRun);

  Result installed;
  installed.outcome = Outcome::Installed;
  const BootReport ok = bootReport(&installed, false);
  EXPECT_TRUE(ok.installed);
  EXPECT_FALSE(ok.showFailure);

  Result failed;
  failed.outcome = Outcome::Failed;
  failed.reason = Reason::Sha256;
  const BootReport bad = bootReport(&failed, true);
  EXPECT_TRUE(bad.showFailure);
  EXPECT_EQ(bad.reason, Reason::Sha256);

  Result waiting;
  waiting.outcome = Outcome::Waiting;
  EXPECT_FALSE(bootReport(&waiting, true).showFailure);
}

TEST(CardUpdateApp, BatteryRule) {
  // On battery alone: the threshold decides.
  EXPECT_FALSE(batteryAllowsUpdate(true, 0, false));
  EXPECT_FALSE(batteryAllowsUpdate(true, kMinBatteryPercent - 1, false));
  EXPECT_TRUE(batteryAllowsUpdate(true, kMinBatteryPercent, false));
  EXPECT_TRUE(batteryAllowsUpdate(true, 100, false));
  // External power: any charge.
  EXPECT_TRUE(batteryAllowsUpdate(true, 0, true));
  EXPECT_TRUE(batteryAllowsUpdate(true, kMinBatteryPercent - 1, true));
  // A board that cannot read its battery (or a reading that failed) is not held back.
  EXPECT_TRUE(batteryAllowsUpdate(false, 0, false));
  EXPECT_TRUE(batteryAllowsUpdate(false, 0, true));
  EXPECT_EQ(kMinBatteryPercent, 20);
}

TEST(CardUpdateApp, ConsoleRequests) {
  ConsoleRequest r;
  ASSERT_TRUE(parseConsole(" URL http://192.168.1.20:8000/crossfade-picco.bin", r));
  EXPECT_FALSE(r.fromCard);
  EXPECT_STREQ(r.where, "http://192.168.1.20:8000/crossfade-picco.bin");
  EXPECT_FALSE(r.haveSha);

  ASSERT_TRUE(parseConsole((std::string("file /update-test.bin ") + kShaA + "\r").c_str(), r));
  EXPECT_TRUE(r.fromCard);
  EXPECT_STREQ(r.where, "/update-test.bin");
  ASSERT_TRUE(r.haveSha);
  EXPECT_EQ(memcmp(r.sha, shaBytes(kShaA).data(), kShaLen), 0);

  EXPECT_FALSE(parseConsole("", r));
  EXPECT_FALSE(parseConsole("URL", r));
  EXPECT_FALSE(parseConsole("URL ftp://host/x.bin", r));
  EXPECT_FALSE(parseConsole("FILE update.bin", r));
  EXPECT_FALSE(parseConsole("FILE /a.bin 1234", r));
  EXPECT_FALSE(parseConsole((std::string("FILE /a.bin ") + kShaA + " extra").c_str(), r));
  EXPECT_FALSE(parseConsole("COPY /a.bin", r));
  // Not the update's own folder: it is cleared before the copy starts.
  EXPECT_FALSE(parseConsole("FILE /.crosspoint/crossfade/update/firmware.bin", r));
  EXPECT_FALSE(parseConsole("FILE /.CrossPoint/CrossFade/Update/x.bin", r));
  EXPECT_FALSE(parseConsole("FILE /.crosspoint/crossfade/update", r));
  EXPECT_TRUE(parseConsole("FILE /.crosspoint/crossfade/updates.bin", r));
}
