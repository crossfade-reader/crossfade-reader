#include <gtest/gtest.h>

#include <cstdint>

#include "activities/util/KeyPressQueue.h"

namespace {
struct Press {
  int16_t value = 0;
  uint32_t atMs = 0;
};

Press press(const int16_t value, const uint32_t atMs = 0) {
  Press p;
  p.value = value;
  p.atMs = atMs;
  return p;
}
}  // namespace

TEST(KeyPressQueue, StartsEmpty) {
  KeyPressQueue<Press, 4> q;
  Press out;
  EXPECT_TRUE(q.empty());
  EXPECT_EQ(q.size(), 0u);
  EXPECT_FALSE(q.pop(out));
}

TEST(KeyPressQueue, PressesComeOutInTheOrderTheyWereMade) {
  KeyPressQueue<Press, 8> q;
  const char typed[] = "hello";
  for (int i = 0; typed[i]; ++i) ASSERT_TRUE(q.push(press(typed[i], 100u * i)));
  EXPECT_EQ(q.size(), 5u);
  Press out;
  for (int i = 0; typed[i]; ++i) {
    ASSERT_TRUE(q.pop(out));
    EXPECT_EQ(out.value, typed[i]);
    EXPECT_EQ(out.atMs, 100u * i);
  }
  EXPECT_TRUE(q.empty());
}

TEST(KeyPressQueue, AFullQueueDropsTheNewPressAndKeepsTheOthers) {
  KeyPressQueue<Press, 3> q;
  EXPECT_TRUE(q.push(press('a')));
  EXPECT_TRUE(q.push(press('b')));
  EXPECT_TRUE(q.push(press('c')));
  EXPECT_FALSE(q.push(press('d')));
  EXPECT_EQ(q.size(), 3u);
  Press out;
  ASSERT_TRUE(q.pop(out));
  EXPECT_EQ(out.value, 'a');
  ASSERT_TRUE(q.pop(out));
  EXPECT_EQ(out.value, 'b');
  ASSERT_TRUE(q.pop(out));
  EXPECT_EQ(out.value, 'c');
  EXPECT_FALSE(q.pop(out));
}

TEST(KeyPressQueue, KeepsOrderAcrossTheWrap) {
  // Several refreshes' worth of presses through a small ring: pushes and pops interleave past the end.
  KeyPressQueue<Press, 3> q;
  int16_t next = 0;
  int16_t expected = 0;
  Press out;
  for (int round = 0; round < 20; ++round) {
    const int burst = 1 + round % 3;
    for (int i = 0; i < burst; ++i) ASSERT_TRUE(q.push(press(next++)));
    while (q.pop(out)) EXPECT_EQ(out.value, expected++);
  }
  EXPECT_EQ(expected, next);
}

TEST(KeyPressQueue, ClearDropsWaitingPresses) {
  // Done: the presses after it have no screen to land on.
  KeyPressQueue<Press, 4> q;
  q.push(press('x'));
  q.push(press(13));
  q.push(press('y'));
  q.clear();
  EXPECT_TRUE(q.empty());
  Press out;
  EXPECT_FALSE(q.pop(out));
  EXPECT_TRUE(q.push(press('z')));
  ASSERT_TRUE(q.pop(out));
  EXPECT_EQ(out.value, 'z');
}

TEST(KeyFlashRestore, WaitsForThePause) {
  EXPECT_FALSE(keyFlashRestoreDue(true, 1000, 1000, 1500, false, false));
  EXPECT_FALSE(keyFlashRestoreDue(true, 1000, 2499, 1500, false, false));
  EXPECT_TRUE(keyFlashRestoreDue(true, 1000, 2500, 1500, false, false));
  EXPECT_TRUE(keyFlashRestoreDue(true, 1000, 9000, 1500, false, false));
}

TEST(KeyFlashRestore, NothingToRestoreWithoutAPressedKeyOnScreen) {
  EXPECT_FALSE(keyFlashRestoreDue(false, 1000, 9000, 1500, false, false));
}

TEST(KeyFlashRestore, LeavesItToTheNextPress) {
  // A finger or button down, or a press waiting: that press's own frame puts the key back, no refresh of its own.
  EXPECT_FALSE(keyFlashRestoreDue(true, 1000, 9000, 1500, true, false));
  EXPECT_FALSE(keyFlashRestoreDue(true, 1000, 9000, 1500, false, true));
}

TEST(KeyFlashRestore, MillisWrappingAround) {
  const uint32_t shown = 0xFFFFFF00u;
  EXPECT_FALSE(keyFlashRestoreDue(true, shown, shown + 1000u, 1500, false, false));  // wrapped, 1000 ms on
  EXPECT_TRUE(keyFlashRestoreDue(true, shown, shown + 1500u, 1500, false, false));   // wrapped, 1500 ms on
}

// --- The area feedback's glass (KeyGlass) ---------------------------------------------------------------------------

namespace {
// A 480 x 800 portrait keyboard as the CrossFade look lays it out, near enough: the field at the top, keys 43 x 46
// on rows 52 px apart from y 536, ten to a row, 47 px apart.
constexpr GlassRect kField{28, 128, 424, 52};
constexpr long kMaxArea = 480L * 800 / 8;

bool keyAt(const int16_t key, GlassRect& r) {
  if (key < 0 || key >= 50) return false;  // only keys 0..49 are on the layer shown
  r = GlassRect{6 + (key % 10) * 47, 536 + (key / 10) * 52, 43, 46};
  return true;
}

// As the activity sizes a refresh: the rectangle with room for the 8-pixel alignment, at most 1/8 of the screen.
bool fits(const GlassRect& r) { return static_cast<long>(r.w + 16) * (r.h + 16) <= kMaxArea; }

bool planNext(KeyGlass& g, KeyGlass::Plan& p) { return g.plan(keyAt, kField, fits, p); }

// Plan and show refreshes until nothing is due; how many it took.
int settle(KeyGlass& g, const int limit = 20) {
  int refreshes = 0;
  KeyGlass::Plan p;
  while (refreshes < limit && planNext(g, p)) {
    g.shown(p);
    ++refreshes;
  }
  return refreshes;
}
}  // namespace

TEST(KeyGlass, NothingDueAtRest) {
  KeyGlass g;
  g.frameShown(KeyGlass::NONE);
  KeyGlass::Plan p;
  EXPECT_FALSE(g.pending());
  EXPECT_FALSE(planNext(g, p));
}

TEST(KeyGlass, FingerDownShowsThatKeyAlone) {
  KeyGlass g;
  g.frameShown(KeyGlass::NONE);
  g.fingerDown(12);
  ASSERT_TRUE(g.pending());
  KeyGlass::Plan p;
  ASSERT_TRUE(planNext(g, p));
  ASSERT_EQ(p.count, 1u);
  EXPECT_EQ(p.items[0].kind, KeyGlass::Kind::Press);
  EXPECT_EQ(p.items[0].key, 12);
  GlassRect key;
  keyAt(12, key);
  EXPECT_EQ(p.bounds.x, key.x);
  EXPECT_EQ(p.bounds.y, key.y);
  EXPECT_EQ(p.bounds.w, key.w);
  EXPECT_EQ(p.bounds.h, key.h);
  g.shown(p);
  EXPECT_TRUE(g.shownInverted(12));
  EXPECT_FALSE(g.pending());  // held and shown: nothing more until the lift
}

TEST(KeyGlass, LiftShowsTheLetterFirstThenPutsTheKeyBack) {
  KeyGlass g;
  g.frameShown(KeyGlass::NONE);
  g.fingerDown(12);
  EXPECT_EQ(settle(g), 1);
  g.fingerUp();
  g.textChanged();
  KeyGlass::Plan p;
  ASSERT_TRUE(planNext(g, p));
  // The field and a key far below it do not share one small refresh: the letter goes first.
  ASSERT_EQ(p.count, 1u);
  EXPECT_EQ(p.items[0].kind, KeyGlass::Kind::Field);
  g.shown(p);
  EXPECT_FALSE(g.fieldStale());
  ASSERT_TRUE(planNext(g, p));
  ASSERT_EQ(p.count, 1u);
  EXPECT_EQ(p.items[0].kind, KeyGlass::Kind::Restore);
  EXPECT_EQ(p.items[0].key, 12);
  g.shown(p);
  EXPECT_FALSE(g.pending());
  EXPECT_EQ(g.shownCount(), 0u);
}

TEST(KeyGlass, NextKeyDownTakesTheLastKeyBackWithItWhenNear) {
  KeyGlass g;
  g.frameShown(KeyGlass::NONE);
  g.fingerDown(11);
  settle(g, 1);
  g.fingerUp();
  g.textChanged();
  KeyGlass::Plan p;
  ASSERT_TRUE(planNext(g, p));  // the letter
  g.shown(p);
  g.fingerDown(13);  // the next key, same row, before key 11 went back
  ASSERT_TRUE(planNext(g, p));
  ASSERT_EQ(p.count, 2u);
  EXPECT_EQ(p.items[0].kind, KeyGlass::Kind::Press);
  EXPECT_EQ(p.items[0].key, 13);
  EXPECT_EQ(p.items[1].kind, KeyGlass::Kind::Restore);
  EXPECT_EQ(p.items[1].key, 11);
  g.shown(p);
  EXPECT_TRUE(g.shownInverted(13));
  EXPECT_FALSE(g.shownInverted(11));
  EXPECT_FALSE(g.pending());
}

TEST(KeyGlass, TheKeyUnderTheFingerComesBeforeTheField) {
  KeyGlass g;
  g.frameShown(KeyGlass::NONE);
  g.textChanged();
  g.fingerDown(5);
  KeyGlass::Plan p;
  ASSERT_TRUE(planNext(g, p));
  EXPECT_EQ(p.items[0].kind, KeyGlass::Kind::Press);
  EXPECT_FALSE(p.has(KeyGlass::Kind::Field));
}

TEST(KeyGlass, KeysToGoBackWaitForTheLettersAndTheNextKey) {
  KeyGlass g;
  g.frameShown(KeyGlass::NONE);
  g.fingerDown(0);  // top-left
  settle(g, 1);
  g.fingerUp();
  g.textChanged();
  g.fingerDown(49);  // the next key, far away (bottom right), already down
  KeyGlass::Plan p;
  ASSERT_TRUE(planNext(g, p));
  EXPECT_EQ(p.items[0].kind, KeyGlass::Kind::Press);
  EXPECT_EQ(p.items[0].key, 49);
  EXPECT_FALSE(p.has(KeyGlass::Kind::Restore));  // key 0 is too far to ride along
  g.shown(p);
  ASSERT_TRUE(planNext(g, p));
  EXPECT_EQ(p.items[0].kind, KeyGlass::Kind::Field);
  g.shown(p);
  ASSERT_TRUE(planNext(g, p));
  EXPECT_EQ(p.items[0].kind, KeyGlass::Kind::Restore);
  EXPECT_EQ(p.items[0].key, 0);
}

TEST(KeyGlass, ARunOfFingerDownsNeverKeepsTheLettersOff) {
  KeyGlass g;
  g.frameShown(KeyGlass::NONE);
  g.textChanged();
  KeyGlass::Plan p;
  // Every refresh finds a new key under the finger (the last one typed meanwhile).
  int16_t key = 0;
  for (int i = 0; i < KeyGlass::FIELD_PATIENCE; ++i) {
    g.fingerDown(key);
    key = static_cast<int16_t>(key + 23);
    ASSERT_TRUE(planNext(g, p));
    EXPECT_EQ(p.items[0].kind, KeyGlass::Kind::Press);
    EXPECT_FALSE(p.has(KeyGlass::Kind::Field));
    g.shown(p);
    g.fingerUp();
  }
  g.fingerDown(key);
  ASSERT_TRUE(planNext(g, p));
  EXPECT_EQ(p.items[0].kind, KeyGlass::Kind::Field);  // the letters have waited long enough
  g.shown(p);
  EXPECT_FALSE(g.fieldStale());
}

TEST(KeyGlass, FastTypingStaysOneRefreshBehindAndEveryKeyGoesBack) {
  // Ten taps, two presses (down, lift) arriving during each refresh: the state merges them, nothing queues.
  KeyGlass g;
  g.frameShown(KeyGlass::NONE);
  int refreshes = 0;
  KeyGlass::Plan p;
  for (int16_t key = 20; key < 30; ++key) {
    g.fingerDown(key);
    g.fingerUp();
    g.textChanged();
    if (planNext(g, p)) {
      // Whatever the plan, a key that was never shown is never drawn just to be put back.
      for (size_t i = 0; i < p.count; ++i) EXPECT_NE(p.items[i].kind, KeyGlass::Kind::Press);
      g.shown(p);
      ++refreshes;
    }
    EXPECT_FALSE(g.fieldStale());  // every refresh carried all the letters so far
  }
  EXPECT_EQ(refreshes, 10);
  EXPECT_FALSE(g.pending());
}

TEST(KeyGlass, EveryKeyShownGoesBackAndNoneIsLost) {
  // Down on a key, its refresh, the lift with the next down already waiting: keys across the whole keyboard.
  KeyGlass g;
  g.frameShown(KeyGlass::NONE);
  KeyGlass::Plan p;
  const int16_t keys[] = {0, 49, 9, 40, 25, 3, 47, 12, 38, 21};
  for (const int16_t key : keys) {
    g.fingerDown(key);
    ASSERT_TRUE(planNext(g, p));
    EXPECT_EQ(p.items[0].kind, KeyGlass::Kind::Press);
    EXPECT_EQ(p.items[0].key, key);
    g.shown(p);
    EXPECT_LE(g.shownCount(), KeyGlass::MAX_SHOWN);
    g.fingerUp();
    g.textChanged();
    ASSERT_TRUE(planNext(g, p));
    g.shown(p);
    EXPECT_LE(g.shownCount(), KeyGlass::MAX_SHOWN);
  }
  EXPECT_LE(settle(g), static_cast<int>(KeyGlass::MAX_SHOWN) + 1);
  EXPECT_FALSE(g.pending());
  EXPECT_EQ(g.shownCount(), 0u);
}

TEST(KeyGlass, AFullSetMakesRoomBeforeTheNextKey) {
  KeyGlass g;
  g.frameShown(KeyGlass::NONE);
  KeyGlass::Plan p;
  // Four keys far apart left inverted (each shown, none put back yet).
  const int16_t keys[] = {0, 49, 9, 40};
  for (const int16_t key : keys) {
    g.fingerDown(key);
    ASSERT_TRUE(planNext(g, p));
    g.shown(p);
  }
  // Patience ran out for some on the way; still at most four on the glass.
  EXPECT_LE(g.shownCount(), KeyGlass::MAX_SHOWN);
  g.fingerDown(25);
  int guard = 0;
  while (!g.shownInverted(25) && guard++ < 6) {
    ASSERT_TRUE(planNext(g, p));
    g.shown(p);
    EXPECT_LE(g.shownCount(), KeyGlass::MAX_SHOWN);
  }
  EXPECT_TRUE(g.shownInverted(25));
}

TEST(KeyGlass, NeverAKeyInvertedWithoutRoomToPutItBack) {
  // Four keys inverted far apart, letters waiting long enough to go first, and a new key under the finger: no plan may
  // show the new key unless a key goes back in the same refresh.
  KeyGlass g;
  g.frameShown(KeyGlass::NONE);
  KeyGlass::Plan p;
  // Refreshes that merge nothing fill the set: each new key goes black alone.
  const auto alone = [](const GlassRect&) { return false; };
  const int16_t keys[] = {0, 49, 9, 40};
  for (const int16_t key : keys) {
    g.fingerDown(key);
    ASSERT_TRUE(g.plan(keyAt, kField, alone, p));
    ASSERT_EQ(p.items[0].kind, KeyGlass::Kind::Press);
    g.shown(p);
  }
  g.fingerUp();
  ASSERT_EQ(g.shownCount(), KeyGlass::MAX_SHOWN);
  g.textChanged();
  for (int i = 0; i < 3; ++i) {
    g.fingerDown(static_cast<int16_t>(20 + i));  // a key keeps coming under the finger
    ASSERT_TRUE(planNext(g, p));
    size_t restores = 0;
    bool press = false;
    for (size_t k = 0; k < p.count; ++k) {
      restores += p.items[k].kind == KeyGlass::Kind::Restore;
      press |= p.items[k].kind == KeyGlass::Kind::Press;
    }
    EXPECT_LE(g.shownCount() + (press ? 1u : 0u), KeyGlass::MAX_SHOWN + restores);
    g.shown(p);
    EXPECT_LE(g.shownCount(), KeyGlass::MAX_SHOWN);
    g.fingerUp();
  }
  EXPECT_LE(settle(g), 8);
  EXPECT_FALSE(g.pending());
  EXPECT_EQ(g.shownCount(), 0u);
}

TEST(KeyGlass, AKeyNotOnTheLayerIsDropped) {
  KeyGlass g;
  g.frameShown(KeyGlass::NONE);
  g.fingerDown(77);  // a key of the layer before a layer change
  KeyGlass::Plan p;
  EXPECT_FALSE(planNext(g, p));
  EXPECT_EQ(g.held(), KeyGlass::NONE);
  EXPECT_FALSE(g.pending());
}

TEST(KeyGlass, AFullFrameStartsAfresh) {
  KeyGlass g;
  g.frameShown(KeyGlass::NONE);
  g.fingerDown(3);
  settle(g);
  g.textChanged();
  g.frameShown(3);  // a full frame drew the held key pressed and the field as it stands
  EXPECT_FALSE(g.fieldStale());
  EXPECT_TRUE(g.shownInverted(3));
  EXPECT_FALSE(g.pending());
  g.fingerUp();
  KeyGlass::Plan p;
  ASSERT_TRUE(planNext(g, p));
  EXPECT_EQ(p.items[0].kind, KeyGlass::Kind::Restore);
}

TEST(KeyGlass, HeldAgainBeforeItWentBack) {
  // The same key tapped twice quickly: no restore of a key that is under the finger again.
  KeyGlass g;
  g.frameShown(KeyGlass::NONE);
  g.fingerDown(7);
  settle(g, 1);
  g.fingerUp();
  g.textChanged();
  g.fingerDown(7);
  KeyGlass::Plan p;
  ASSERT_TRUE(planNext(g, p));
  EXPECT_EQ(p.items[0].kind, KeyGlass::Kind::Field);
  EXPECT_FALSE(p.has(KeyGlass::Kind::Restore));
  g.shown(p);
  EXPECT_FALSE(g.pending());
}

TEST(KeyGlass, UnionCoversBoth) {
  const GlassRect u = glassUnion(GlassRect{10, 20, 5, 5}, GlassRect{40, 2, 10, 4});
  EXPECT_EQ(u.x, 10);
  EXPECT_EQ(u.y, 2);
  EXPECT_EQ(u.w, 40);
  EXPECT_EQ(u.h, 23);
  const GlassRect e = glassUnion(GlassRect{}, GlassRect{1, 2, 3, 4});
  EXPECT_EQ(e.x, 1);
  EXPECT_EQ(e.w, 3);
}

TEST(GlassClean, AfterThePauseOnceEnoughRegionsRan) {
  EXPECT_FALSE(glassCleanDue(30, 30, 5000, 1000, 2000, false, false));  // not more than N yet
  EXPECT_TRUE(glassCleanDue(31, 30, 5000, 1000, 2000, false, false));
  EXPECT_FALSE(glassCleanDue(31, 30, 2999, 1000, 2000, false, false));  // the pause is not over
  EXPECT_TRUE(glassCleanDue(31, 30, 3000, 1000, 2000, false, false));
}

TEST(GlassClean, NeverUnderAFingerOrWithWorkWaiting) {
  EXPECT_FALSE(glassCleanDue(99, 30, 90000, 1000, 2000, true, false));
  EXPECT_FALSE(glassCleanDue(99, 30, 90000, 1000, 2000, false, true));
}

TEST(GlassClean, MillisWrappingAround) {
  const uint32_t last = 0xFFFFFF00u;
  EXPECT_FALSE(glassCleanDue(40, 30, last + 1000u, last, 2000, false, false));
  EXPECT_TRUE(glassCleanDue(40, 30, last + 2000u, last, 2000, false, false));
}
