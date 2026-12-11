// Host tests for the productivity apps: the to-do file (TodoLine, TodoStore over an in-memory card), the
// Pomodoro cycle (PomodoroCore), the calculator's arithmetic and the line reader they share. The to-do, line
// reader and calculator cases come from WriteInk's test/apps/AppParsersTest.cpp.
#include <gtest/gtest.h>

#include <cstring>
#include <string>

#include "apps/AppLineReader.h"
#include "apps/pomodoro/PomodoroCore.h"
#include "apps/todo/TodoLine.h"
#include "apps/todo/TodoStore.h"
#include "apps/tools/Calculator.h"

#include <HalStorage.h>

namespace {

// In-memory stand-in for HalFile: read() hands out at most `chunk` bytes.
struct FakeFile {
  std::string data;
  size_t pos = 0;
  size_t chunk = 7;
  int read(void* buf, const size_t count) {
    const size_t n = std::min({count, chunk, data.size() - pos});
    memcpy(buf, data.data() + pos, n);
    pos += n;
    return static_cast<int>(n);
  }
};

using Reader = apps::LineReader<FakeFile, 16>;

}  // namespace

// --- LineReader ---

TEST(AppLineReader, SplitsLfCrlfAndCrWithOffsets) {
  FakeFile f{"one\ntwo\r\nthree\rfour"};
  Reader r(f);
  char buf[32];
  Reader::Line line{};
  ASSERT_TRUE(r.next(buf, sizeof(buf), line));
  EXPECT_STREQ(buf, "one");
  EXPECT_EQ(line.offset, 0u);
  ASSERT_TRUE(r.next(buf, sizeof(buf), line));
  EXPECT_STREQ(buf, "two");
  EXPECT_EQ(line.offset, 4u);
  ASSERT_TRUE(r.next(buf, sizeof(buf), line));
  EXPECT_STREQ(buf, "three");
  EXPECT_EQ(line.offset, 9u);
  ASSERT_TRUE(r.next(buf, sizeof(buf), line));
  EXPECT_STREQ(buf, "four");
  EXPECT_EQ(line.offset, 15u);
  EXPECT_FALSE(r.next(buf, sizeof(buf), line));
}

TEST(AppLineReader, KeepsEmptyLinesAndStopsAtTrailingNewline) {
  FakeFile f{"a\n\nb\n"};
  Reader r(f);
  char buf[8];
  Reader::Line line{};
  ASSERT_TRUE(r.next(buf, sizeof(buf), line));
  ASSERT_TRUE(r.next(buf, sizeof(buf), line));
  EXPECT_STREQ(buf, "");
  ASSERT_TRUE(r.next(buf, sizeof(buf), line));
  EXPECT_STREQ(buf, "b");
  EXPECT_FALSE(r.next(buf, sizeof(buf), line));
}

TEST(AppLineReader, SkipsBomAndReportsContentOffset) {
  FakeFile f{"\xEF\xBB\xBFhello\nx"};
  Reader r(f);
  char buf[16];
  Reader::Line line{};
  ASSERT_TRUE(r.next(buf, sizeof(buf), line));
  EXPECT_STREQ(buf, "hello");
  EXPECT_EQ(line.offset, 3u);
}

TEST(AppLineReader, TruncatesLongLinesOnCharacterBoundaryAndSkipsRest) {
  // "abcdé" + "é" ...: the cap would fall inside a 2-byte character.
  FakeFile f{"abcd\xC3\xA9\xC3\xA9xyz\nnext"};
  Reader r(f);
  char buf[7];  // 6 bytes + NUL: "abcd" + first byte of the second "é"?
  Reader::Line line{};
  ASSERT_TRUE(r.next(buf, sizeof(buf), line));
  EXPECT_TRUE(line.truncated);
  EXPECT_STREQ(buf, "abcd\xC3\xA9");
  char small[6];  // 5 bytes: "abcd" + lead byte only -> cut back to "abcd".
  FakeFile g{"abcd\xC3\xA9tail\nnext"};
  Reader r2(g);
  ASSERT_TRUE(r2.next(small, sizeof(small), line));
  EXPECT_STREQ(small, "abcd");
  ASSERT_TRUE(r2.next(small, sizeof(small), line));
  EXPECT_STREQ(small, "next");
  EXPECT_FALSE(line.truncated);
}

TEST(AppLineReader, StartOffsetKeepsOffsetsAbsolute) {
  FakeFile f{"one\ntwo\n"};
  f.pos = 4;
  Reader r(f, 4);
  char buf[8];
  Reader::Line line{};
  ASSERT_TRUE(r.next(buf, sizeof(buf), line));
  EXPECT_STREQ(buf, "two");
  EXPECT_EQ(line.offset, 4u);
}

// --- To-do lines ---

TEST(TodoLine, ParsesMarkersAndPriority) {
  apps::todo::TodoLine t;
  ASSERT_TRUE(apps::todo::parseTodoLine("X !! Pay rent", t));
  EXPECT_TRUE(t.done);
  EXPECT_TRUE(t.hasMarker);
  EXPECT_EQ(t.priority, 2);
  EXPECT_STREQ(t.text, "Pay rent");
  ASSERT_TRUE(apps::todo::parseTodoLine("- Buy milk", t));
  EXPECT_FALSE(t.done);
  ASSERT_TRUE(apps::todo::parseTodoLine("Xmas cards", t));  // No marker: a task to do.
  EXPECT_FALSE(t.hasMarker);
  EXPECT_FALSE(t.done);
  EXPECT_STREQ(t.text, "Xmas cards");
  EXPECT_FALSE(apps::todo::parseTodoLine("x ", t));
  EXPECT_FALSE(apps::todo::parseTodoLine("", t));
}


// --- Calculator ---

TEST(Calculator, EvaluatesLeftToRight) {
  apps::tools::Calculator c;
  for (const char k : std::string("12+3*2=")) c.press(k);
  EXPECT_STREQ(c.display(), "30");
  for (const char k : std::string("C7/2=")) c.press(k);
  EXPECT_STREQ(c.display(), "3.5");
}

TEST(Calculator, DeleteNegatePercentAndDivideByZero) {
  apps::tools::Calculator c;
  for (const char k : std::string("123D")) c.press(k);
  EXPECT_STREQ(c.display(), "12");
  c.press('N');
  EXPECT_STREQ(c.display(), "-12");
  c.press('%');
  EXPECT_STREQ(c.display(), "-0.12");
  for (const char k : std::string("C5/0=")) c.press(k);
  EXPECT_TRUE(c.error());
  c.press('4');
  EXPECT_FALSE(c.error());
  EXPECT_STREQ(c.display(), "4");
}

// --- To-do file ---

namespace {
using apps::todo::Task;

void put(const std::string& text) {
  Storage.reset();
  Storage.put(apps::todo::kPath, text);
}
}  // namespace

TEST(TodoStore, CountsAndPagesTheList) {
  put("- a\nX b\n- c\n\n!! d\n- e\n");
  Task t[3];
  int got = 0;
  auto c = apps::todo::load(1, 3, t, got);
  EXPECT_EQ(c.total, 5);
  EXPECT_EQ(c.done, 1);
  ASSERT_EQ(got, 3);
  EXPECT_STREQ(t[0].text, "b");
  EXPECT_TRUE(t[0].done);
  EXPECT_EQ(t[0].index, 1);
  EXPECT_STREQ(t[1].text, "c");
  EXPECT_STREQ(t[2].text, "d");  // the blank line is not a task
  EXPECT_EQ(t[2].priority, 2);
  EXPECT_EQ(t[2].index, 3);
}

TEST(TodoStore, OnlyOpenSkipsDoneTasksAndKeepsFileIndexes) {
  put("X a\n- b\nX c\n- d\n- e\n");
  Task t[2];
  int got = 0;
  const auto c = apps::todo::load(0, 2, t, got, true);
  EXPECT_EQ(c.total - c.done, 3);
  ASSERT_EQ(got, 2);
  EXPECT_STREQ(t[0].text, "b");
  EXPECT_EQ(t[0].index, 1);
  EXPECT_STREQ(t[1].text, "d");
  EXPECT_EQ(t[1].index, 3);
}

TEST(TodoStore, MissingFileIsAnEmptyList) {
  Storage.reset();
  Task t[2];
  int got = 7;
  const auto c = apps::todo::load(0, 2, t, got);
  EXPECT_EQ(c.total, 0);
  EXPECT_EQ(got, 0);
}

TEST(TodoStore, ToggleRewritesOnlyTheMarker) {
  put("- one\nX two\nthree\n- four\n");
  const uint32_t v = apps::todo::version();
  EXPECT_TRUE(apps::todo::toggle(0));
  EXPECT_EQ(Storage.text(apps::todo::kPath), "X one\nX two\nthree\n- four\n");
  EXPECT_TRUE(apps::todo::toggle(1));
  EXPECT_EQ(Storage.text(apps::todo::kPath), "X one\n- two\nthree\n- four\n");
  EXPECT_TRUE(apps::todo::toggle(2));  // no marker: gains one, text kept
  EXPECT_EQ(Storage.text(apps::todo::kPath), "X one\n- two\nX three\n- four\n");
  EXPECT_TRUE(apps::todo::toggle(2));
  EXPECT_EQ(Storage.text(apps::todo::kPath), "X one\n- two\n- three\n- four\n");
  EXPECT_NE(apps::todo::version(), v);
  EXPECT_FALSE(apps::todo::toggle(9));
  EXPECT_FALSE(apps::todo::toggle(-1));
  EXPECT_FALSE(Storage.exists(apps::todo::kTempPath));
}

TEST(TodoStore, ToggleWorksOnListsLongerThanTwentyLines) {
  std::string text;
  for (int i = 0; i < 100; ++i) text += "- task " + std::to_string(i) + "\n";
  put(text);
  EXPECT_TRUE(apps::todo::toggle(77));
  Task t[1];
  int got = 0;
  const auto c = apps::todo::load(77, 1, t, got);
  EXPECT_EQ(c.total, 100);
  EXPECT_EQ(c.done, 1);
  EXPECT_TRUE(t[0].done);
  EXPECT_STREQ(t[0].text, "task 77");
}

TEST(TodoStore, AppendAddsALineAndTheMissingNewline) {
  put("- one");
  EXPECT_TRUE(apps::todo::append("  two  "));
  EXPECT_EQ(Storage.text(apps::todo::kPath), "- one\n- two\n");
  Storage.reset();
  EXPECT_TRUE(apps::todo::append("first"));
  EXPECT_EQ(Storage.text(apps::todo::kPath), "- first\n");
  EXPECT_FALSE(apps::todo::append("   "));
  EXPECT_FALSE(apps::todo::append(""));
  EXPECT_EQ(Storage.text(apps::todo::kPath), "- first\n");
  EXPECT_FALSE(Storage.exists(apps::todo::kTempPath));
}

TEST(TodoStore, LongTasksAreCutOnACharacterBoundary) {
  std::string line = "- ";
  for (int i = 0; i < 60; ++i) line += "\xC3\xA9";  // 120 bytes of é
  put(line + "\n");
  Task t[1];
  int got = 0;
  apps::todo::load(0, 1, t, got);
  ASSERT_EQ(got, 1);
  const size_t len = strlen(t[0].text);
  EXPECT_LT(len, apps::todo::kMaxText);
  EXPECT_EQ(len % 2, 0u);
}

TEST(TodoStore, FinishedRewriteThatLostPowerIsRecovered) {
  Storage.reset();
  Storage.put(apps::todo::kTempPath, "- kept\n");
  Task t[1];
  int got = 0;
  const auto c = apps::todo::load(0, 1, t, got);
  EXPECT_EQ(c.total, 1);
  EXPECT_TRUE(Storage.exists(apps::todo::kPath));
}

// --- Pomodoro cycle ---

using namespace apps::pomodoro;

TEST(Pomodoro, StartsPausesAndKeepsTheRemainingTime) {
  Core c;
  EXPECT_EQ(c.state(), RunState::Ready);
  EXPECT_EQ(c.remainingMs(0), kFocusMs);
  c.start(1000);
  EXPECT_TRUE(c.running());
  EXPECT_EQ(c.remainingMs(1000 + 60000), kFocusMs - 60000);
  c.pause(1000 + 60000);
  EXPECT_EQ(c.state(), RunState::Paused);
  EXPECT_EQ(c.remainingMs(1000 + 999999), kFocusMs - 60000);
  c.start(5000000);
  EXPECT_EQ(c.remainingMs(5000000 + 1000), kFocusMs - 61000);
}

TEST(Pomodoro, FullCycleIsFocusBreakFocusBreakFocusBreakFocusLongBreak) {
  Core c;
  uint32_t now = 100;
  c.start(now);
  const Phase expected[] = {Phase::ShortBreak, Phase::Focus, Phase::ShortBreak, Phase::Focus,
                            Phase::ShortBreak, Phase::Focus, Phase::LongBreak,  Phase::Focus};
  Phase cur = Phase::Focus;
  for (const Phase next : expected) {
    now += phaseDuration(cur);
    EXPECT_TRUE(c.update(now));
    EXPECT_EQ(c.phase(), next);
    EXPECT_TRUE(c.running());
    cur = next;
  }
  EXPECT_EQ(c.completed(), 0);  // the long break closed the cycle
}

TEST(Pomodoro, DotsCountFinishedFocusPhases) {
  Core c;
  c.start(0);
  c.update(kFocusMs);
  EXPECT_EQ(c.completed(), 1);
  c.update(kFocusMs + kShortBreakMs + kFocusMs);  // late by a whole phase: both are counted
  EXPECT_EQ(c.completed(), 2);
  EXPECT_EQ(c.phase(), Phase::ShortBreak);
}

TEST(Pomodoro, NextPhaseStartsWhereTheLastEnded) {
  Core c;
  c.start(0);
  c.update(kFocusMs + 4000);  // seen 4 s late
  EXPECT_EQ(c.remainingMs(kFocusMs + 4000), kShortBreakMs - 4000);
}

TEST(Pomodoro, SkipAndResetBehaveLikeTheOriginalButtons) {
  Core c;
  c.skip(0);  // Ready: moves on, stays ready
  EXPECT_EQ(c.phase(), Phase::ShortBreak);
  EXPECT_EQ(c.state(), RunState::Ready);
  EXPECT_EQ(c.remainingMs(0), kShortBreakMs);
  c.reset(0);  // Ready: back to the first focus of the cycle
  EXPECT_EQ(c.phase(), Phase::Focus);
  EXPECT_EQ(c.completed(), 0);
  c.start(1000);
  c.skip(2000);  // running: goes on running in the next phase
  EXPECT_TRUE(c.running());
  EXPECT_EQ(c.phase(), Phase::ShortBreak);
  EXPECT_EQ(c.remainingMs(2000), kShortBreakMs);
  c.reset(3000);  // running: the phase restarts
  EXPECT_EQ(c.remainingMs(3000), kShortBreakMs);
  EXPECT_TRUE(c.running());
}

TEST(Pomodoro, SavedRunningTimerCatchesUpWithTheTimeAway) {
  Core a;
  a.start(0);
  const Save s = a.toSave(10 * 60 * 1000, true, 1000000);  // 10 minutes in, saved at UTC 1000000
  EXPECT_EQ(s.runState, static_cast<uint8_t>(RunState::Running));
  Core b;
  b.restore(s, 500, true, 1000000 + 5 * 60);  // 5 more minutes away
  EXPECT_TRUE(b.running());
  EXPECT_EQ(b.phase(), Phase::Focus);
  EXPECT_EQ(b.remainingMs(500), kFocusMs - 15 * 60 * 1000);
  Core c;
  c.restore(s, 500, true, 1000000 + 18 * 60);  // 18 minutes away: focus (15 left) ended, 3 min into the break
  EXPECT_TRUE(c.running());
  EXPECT_EQ(c.phase(), Phase::ShortBreak);
  EXPECT_EQ(c.completed(), 1);
  EXPECT_EQ(c.remainingMs(500), kShortBreakMs - 3 * 60 * 1000);
}

TEST(Pomodoro, RestoreAfterALongAbsenceStartsOver) {
  Core a;
  a.start(0);
  const Save s = a.toSave(0, true, 1000);
  Core b;
  b.restore(s, 0, true, 1000 + 400 * 3600);
  EXPECT_EQ(b.state(), RunState::Ready);
  EXPECT_EQ(b.phase(), Phase::Focus);
  EXPECT_EQ(b.remainingMs(0), kFocusMs);
}

TEST(Pomodoro, WithoutAClockARunningTimerIsSavedAndRestoredPaused) {
  Core a;
  a.start(0);
  const Save s = a.toSave(60000, false, 0);
  EXPECT_EQ(s.runState, static_cast<uint8_t>(RunState::Paused));
  Core b;
  b.restore(s, 0, true, 123456789);
  EXPECT_EQ(b.state(), RunState::Paused);
  EXPECT_EQ(b.remainingMs(0), kFocusMs - 60000);
  Core clockLost;  // saved with a clock, restored without one
  clockLost.restore(a.toSave(60000, true, 5000), 0, false, 0);
  EXPECT_EQ(clockLost.state(), RunState::Paused);
}

TEST(Pomodoro, PausedAndReadyStatesRoundTrip) {
  Core a;
  a.start(0);
  a.pause(120000);
  Core b;
  b.restore(a.toSave(120000, true, 77), 9, true, 99999);
  EXPECT_EQ(b.state(), RunState::Paused);
  EXPECT_EQ(b.remainingMs(9), kFocusMs - 120000);
  Save bad;
  bad.magic = 1;
  Core c;
  c.restore(bad, 0, true, 0);
  EXPECT_EQ(c.state(), RunState::Ready);
}

TEST(Pomodoro, SurvivesTheMillisecondCounterWrapping) {
  Core c;
  const uint32_t start = UINT32_MAX - 1000;
  c.start(start);
  EXPECT_EQ(c.remainingMs(start + 2000), kFocusMs - 2000);
  EXPECT_FALSE(c.update(start + 2000));
}

// --- Calculator, more cases ---

TEST(Calculator, PendingOperatorChainsAndRepeatedEquals) {
  apps::tools::Calculator c;
  for (const char k : std::string("2+3+4=")) c.press(k);
  EXPECT_STREQ(c.display(), "9");
  EXPECT_EQ(c.pendingOp(), '\0');
  c.press('C');
  for (const char k : std::string("9-")) c.press(k);
  EXPECT_EQ(c.pendingOp(), '-');
  for (const char k : std::string("0.5=")) c.press(k);
  EXPECT_STREQ(c.display(), "8.5");
}

TEST(Calculator, DigitLimitAndLeadingZero) {
  apps::tools::Calculator c;
  for (const char k : std::string("0007")) c.press(k);
  EXPECT_STREQ(c.display(), "7");
  c.press('C');
  for (int i = 0; i < 20; ++i) c.press('9');
  EXPECT_EQ(strlen(c.display()), 12u);
  c.press('C');
  for (const char k : std::string("1.5.2")) c.press(k);
  EXPECT_STREQ(c.display(), "1.52");
}

// --- Calculator, the maths row of a tall screen (R = square root, S = square, I = 1/x, P = pi) ---

namespace {
void keys(apps::tools::Calculator& c, const char* s) {
  for (; *s; ++s) c.press(*s);
}
}  // namespace

TEST(Calculator, SquareRootOfTheShownNumber) {
  apps::tools::Calculator c;
  keys(c, "16R");
  EXPECT_STREQ(c.display(), "4");
  keys(c, "C2R");
  EXPECT_STREQ(c.display(), "1.41421356");
  // As the second operand: the root is the entry, "=" finishes the sum.
  keys(c, "C9+16R=");
  EXPECT_STREQ(c.display(), "13");
  // After "=" it acts on the result.
  keys(c, "C2+2=R");
  EXPECT_STREQ(c.display(), "2");
  // A following operator first finishes the pending one.
  keys(c, "C9+16R+");
  EXPECT_STREQ(c.display(), "13");
  EXPECT_EQ(c.pendingOp(), '+');
  keys(c, "1=");
  EXPECT_STREQ(c.display(), "14");
  // A digit after it starts a new number.
  keys(c, "C25R7");
  EXPECT_STREQ(c.display(), "7");
}

TEST(Calculator, SquareRootOfANegativeNumberIsAnError) {
  apps::tools::Calculator c;
  keys(c, "5NR");
  EXPECT_TRUE(c.error());
  EXPECT_EQ(c.pendingOp(), '\0');
  // The next key clears it, as after 5 / 0.
  c.press('7');
  EXPECT_FALSE(c.error());
  EXPECT_STREQ(c.display(), "7");
  keys(c, "C3-8=R");
  EXPECT_TRUE(c.error());
  // The root of zero is zero.
  keys(c, "C0R");
  EXPECT_FALSE(c.error());
  EXPECT_STREQ(c.display(), "0");
}

TEST(Calculator, SquareOfTheShownNumber) {
  apps::tools::Calculator c;
  keys(c, "12S");
  EXPECT_STREQ(c.display(), "144");
  keys(c, "C3NS");
  EXPECT_STREQ(c.display(), "9");
  keys(c, "C1.5S");
  EXPECT_STREQ(c.display(), "2.25");
  keys(c, "C2+3S=");
  EXPECT_STREQ(c.display(), "11");
  keys(c, "C4=S");
  EXPECT_STREQ(c.display(), "16");
  // Squaring again and again: shown in exponent form, then past what a double holds: the error.
  keys(c, "C999999999999SSSS");
  EXPECT_FALSE(c.error());
  EXPECT_STREQ(c.display(), "1e+192");
  c.press('S');
  EXPECT_TRUE(c.error());
}

TEST(Calculator, ReciprocalAndDivisionByZero) {
  apps::tools::Calculator c;
  keys(c, "4I");
  EXPECT_STREQ(c.display(), "0.25");
  keys(c, "C3I");
  EXPECT_STREQ(c.display(), "0.333333333");
  keys(c, "C8+2I=");
  EXPECT_STREQ(c.display(), "8.5");
  keys(c, "C5NI");
  EXPECT_STREQ(c.display(), "-0.2");
  keys(c, "C0I");
  EXPECT_TRUE(c.error());
  // A fresh calculator shows 0: 1/x of it is the error too, and any key but C clears it.
  keys(c, "CI");
  EXPECT_TRUE(c.error());
  keys(c, "2I");
  EXPECT_FALSE(c.error());
  EXPECT_STREQ(c.display(), "0.5");
}

TEST(Calculator, PiEntersTheConstant) {
  apps::tools::Calculator c;
  c.press('P');
  EXPECT_STREQ(c.display(), "3.14159265");
  keys(c, "C2*P=");
  EXPECT_STREQ(c.display(), "6.28318531");
  // It takes the place of a number being typed, and a digit after it starts a new one.
  keys(c, "C12P");
  EXPECT_STREQ(c.display(), "3.14159265");
  c.press('5');
  EXPECT_STREQ(c.display(), "5");
  keys(c, "C2+P+");
  EXPECT_STREQ(c.display(), "5.14159265");
  EXPECT_EQ(c.pendingOp(), '+');
  keys(c, "CPS");
  EXPECT_STREQ(c.display(), "9.8696044");
}

TEST(Calculator, PercentKeepsItsOwnChaining) {
  // '%' is as before the maths row: its result is not taken as the pending operator's operand.
  apps::tools::Calculator c;
  keys(c, "50+10%");
  EXPECT_STREQ(c.display(), "0.1");
  keys(c, "+1=");
  EXPECT_STREQ(c.display(), "1.1");
}
