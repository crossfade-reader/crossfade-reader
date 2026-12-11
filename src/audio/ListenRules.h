#pragma once

// Pure rules of the Audiobooks and Podcasts players and the screen sleep (no Arduino, no I/O): speed steps, wheel
// scrubbing through long files, chapter-relative progress, "time left" lines, where an episode resumes, when it
// counts as played, what the sleep screen must redraw and when the screen sleep ends. Host-tested in
// test/audio_core/ListenRulesTest.cpp.
#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace audio::rules {

// --- Speed ------------------------------------------------------------------

// The Speed button's steps (x100). A tap moves to the next one, 2.0x wraps to 0.8x.
constexpr uint16_t kSpeedSteps[] = {80, 100, 120, 150, 175, 200};
constexpr int kSpeedStepCount = sizeof(kSpeedSteps) / sizeof(kSpeedSteps[0]);

// The step after `x100`. A speed between steps (an older file's 1.3x) goes to the next larger step.
inline uint16_t nextSpeed(const uint16_t x100) {
  for (int i = 0; i < kSpeedStepCount; i++) {
    if (kSpeedSteps[i] > x100) return kSpeedSteps[i];
  }
  return kSpeedSteps[0];
}

// The step nearest to `x100` (for the list in MENU).
inline int speedIndex(const uint16_t x100) {
  int best = 1;
  int diff = 1000;
  for (int i = 0; i < kSpeedStepCount; i++) {
    const int d = kSpeedSteps[i] > x100 ? kSpeedSteps[i] - x100 : x100 - kSpeedSteps[i];
    if (d < diff) {
      diff = d;
      best = i;
    }
  }
  return best;
}

// The engine's range is 0.5x..3x; anything else (a damaged file) is 1.0x.
inline uint16_t validSpeed(const uint16_t x100) { return x100 >= 50 && x100 <= 300 ? x100 : 100; }

// "1.0×", "1.2×", "1.75×" (U+00D7).
inline void speedLabel(const uint16_t x100, char* out, const size_t cap) {
  if (x100 % 10 != 0) {
    snprintf(out, cap, "%u.%02u\xC3\x97", static_cast<unsigned>(x100 / 100), static_cast<unsigned>(x100 % 100));
  } else {
    snprintf(out, cap, "%u.%u\xC3\x97", static_cast<unsigned>(x100 / 100), static_cast<unsigned>(x100 % 100 / 10));
  }
}

// --- Scrubbing a long file with the wheel ------------------------------------

// One 30-degree step of the ring in the Audiobooks and Podcasts players. The step grows the further one drag has
// turned (counted as net steps from where the drag began): 30 s for the first half turn, then 1 min, 2 min and
// 5 min. One turn moves 9 minutes, two turns 33 minutes, every turn after that an hour; a 4-step nudge is 2 minutes.
inline uint32_t scrubStepSizeMs(const int stepNumber) {  // stepNumber: 1 for the first step of the drag
  if (stepNumber <= 6) return 30000;
  if (stepNumber <= 12) return 60000;
  if (stepNumber <= 24) return 120000;
  return 300000;
}

// How far `netSteps` steps from the drag's start move (negative: back).
inline int64_t scrubOffsetMs(const int netSteps) {
  const int n = netSteps < 0 ? -netSteps : netSteps;
  int64_t sum = 0;
  for (int i = 1; i <= n; i++) sum += scrubStepSizeMs(i);
  return netSteps < 0 ? -sum : sum;
}

// Where the drag lands, from the position when it began, kept inside [0, total - 1 s].
inline uint32_t scrubLanding(const uint32_t startMs, const int netSteps, const uint32_t totalMs) {
  const int64_t last = totalMs > 1000 ? static_cast<int64_t>(totalMs) - 1000 : 0;
  int64_t t = static_cast<int64_t>(startMs) + scrubOffsetMs(netSteps);
  if (t < 0) t = 0;
  if (t > last) t = last;
  return static_cast<uint32_t>(t);
}

// A jump of `seconds` (podcast -15 / +30, kept inside the file the same way).
inline uint32_t jumpLanding(const uint32_t positionMs, const int seconds, const uint32_t totalMs) {
  const int64_t last = totalMs > 1000 ? static_cast<int64_t>(totalMs) - 1000 : 0;
  int64_t t = static_cast<int64_t>(positionMs) + static_cast<int64_t>(seconds) * 1000;
  if (t < 0) t = 0;
  if (totalMs > 0 && t > last) t = last;
  return static_cast<uint32_t>(t);
}

// --- Chapter-relative progress -------------------------------------------------

// The Audiobooks player's bar and times are for the chapter playing; `bookMs` is the position in the whole book.
struct ChapterProgress {
  uint32_t inChapterMs = 0;  // left time
  uint32_t leftMs = 0;       // right time ("-18:05")
  int permille = 0;          // bar
};

inline ChapterProgress chapterProgress(const uint32_t bookMs, const uint32_t chapterStartMs,
                                       const uint32_t chapterDurationMs) {
  ChapterProgress p;
  p.inChapterMs = bookMs > chapterStartMs ? bookMs - chapterStartMs : 0;
  if (p.inChapterMs > chapterDurationMs) p.inChapterMs = chapterDurationMs;
  p.leftMs = chapterDurationMs - p.inChapterMs;
  p.permille =
      chapterDurationMs ? static_cast<int>(static_cast<uint64_t>(p.inChapterMs) * 1000 / chapterDurationMs) : 0;
  return p;
}

// Listening time left at a speed: what the listener will spend (1 h of book at 2.0x is 30 min).
inline uint32_t listeningLeftMs(const uint32_t positionMs, const uint32_t totalMs, const uint16_t speedX100) {
  if (positionMs >= totalMs) return 0;
  const uint64_t left = totalMs - positionMs;
  const uint16_t s = validSpeed(speedX100);
  return static_cast<uint32_t>(left * 100 / s);
}

// The words a duration is written in: English unless the caller passes its language's (6p: the apps pass the UI
// language's, apps::audioui::durationWords(); the formats take ints, "%d min", "%d h %d min", and a string, "%s left").
struct DurationWords {
  const char* minutes = "%d min";
  const char* hoursMinutes = "%d h %d min";
  const char* left = "%s left";
};

// "1 h 39 min", "48 min".
inline void durationLabel(const uint32_t minutes, char* out, const size_t cap, const DurationWords& w) {
  if (minutes >= 60) {
    snprintf(out, cap, w.hoursMinutes, static_cast<int>(minutes / 60), static_cast<int>(minutes % 60));
  } else {
    snprintf(out, cap, w.minutes, static_cast<int>(minutes));
  }
}

// "3 h 10 min left", "12 min left", "1 min left" (under a minute counts as one; nothing left: "").
inline void timeLeftLabel(const uint32_t leftMs, char* out, const size_t cap, const DurationWords& w = {}) {
  if (leftMs == 0) {
    if (cap) out[0] = '\0';
    return;
  }
  char d[48];
  durationLabel((leftMs + 59999) / 60000, d, sizeof(d), w);
  snprintf(out, cap, w.left, d);
}

// An episode's length on its row: "48 min", "1 h 39 min" (unknown: "").
inline void lengthLabel(const uint32_t seconds, char* out, const size_t cap, const DurationWords& w = {}) {
  if (seconds == 0) {
    if (cap) out[0] = '\0';
    return;
  }
  const uint32_t minutes = (seconds + 30) / 60;
  durationLabel(minutes ? minutes : 1, out, cap, w);
}

// --- Library rows ------------------------------------------------------------------

enum class BookBadge : uint8_t { New, Percent, Finished };

// An audiobook row's right-hand label: "New" (never played), "62%" or "Finished". A book started but at 0 %
// shows "0%"; one past 99.5 % that the player has not marked finished shows "99%", never "100%".
inline BookBadge bookBadge(const bool started, const bool finished, const uint32_t positionMs, const uint32_t totalMs,
                           int& percent) {
  percent = 0;
  if (finished) return BookBadge::Finished;
  if (!started) return BookBadge::New;
  if (totalMs > 0) percent = static_cast<int>(static_cast<uint64_t>(positionMs) * 100 / totalMs);
  if (percent > 99) percent = 99;
  return BookBadge::Percent;
}

// --- Podcast episodes: where they resume, when they are played --------------------

// The last stretch of an episode (credits, the next show's trailer): stopping inside it counts as played.
constexpr uint32_t kPlayedTailMs = 30000;

// Where an episode starts when chosen: from the top when played, never started, or stopped in its last stretch;
// else where it was left.
inline uint32_t episodeResumeMs(const uint32_t savedMs, const uint32_t durationMs, const bool played) {
  if (played || savedMs < 1000) return 0;
  if (durationMs > kPlayedTailMs && savedMs >= durationMs - kPlayedTailMs) return 0;
  if (durationMs > 0 && savedMs >= durationMs) return 0;
  return savedMs;
}

// Whether an episode is played now: it ran to its end, or it was left in its last stretch.
inline bool episodePlayed(const bool ended, const uint32_t positionMs, const uint32_t durationMs) {
  if (ended) return true;
  return durationMs > kPlayedTailMs && positionMs >= durationMs - kPlayedTailMs;
}

// --- The screen sleep ----------------------------------------------------------------

// What the now-playing sleep screen shows, to decide its redraws.
struct SleepFace {
  uint8_t source = 0;  // audio::Source
  bool playing = false;
  int index = -1;     // chapter or queue position
  uint32_t item = 0;  // hash of the texts and the cover drawn
  bool shuffle = false;
  uint8_t repeat = 0;  // audio::Repeat
  bool dark = false;   // night mode
  int volume = 0;
  uint8_t output = 0;  // 0 wired, 1 earbuds
};

enum class SleepRedraw : uint8_t {
  None,
  Whole,  // another item, the shuffle / repeat signs or light / dark: the whole screen (half refresh)
  Tag,    // play turned to pause or back: the "Paused" tag at the top (fast refresh)
  Footer  // the volume or the output on the bottom line (fast refresh)
};

inline SleepRedraw sleepRedraw(const SleepFace& shown, const SleepFace& now) {
  if (shown.source != now.source || shown.index != now.index || shown.item != now.item ||
      shown.shuffle != now.shuffle || shown.repeat != now.repeat || shown.dark != now.dark) {
    return SleepRedraw::Whole;
  }
  if (shown.playing != now.playing) return SleepRedraw::Tag;
  if (shown.volume != now.volume || shown.output != now.output) return SleepRedraw::Footer;
  return SleepRedraw::None;
}

// Sound stopped for this long while the screen sleeps (a pause, the end of a book, earbuds gone and not back):
// the device goes to its full sleep. Long enough for earbuds that dropped out to be found again.
constexpr uint32_t kScreenSleepQuietMs = 5UL * 60UL * 1000UL;

// The screen sleep becomes a full sleep: the sleep timer ran out, or nothing has played for kScreenSleepQuietMs.
inline bool screenSleepEnds(const bool playing, const uint32_t quietMs, const bool sleepTimerEnded) {
  if (sleepTimerEnded) return true;
  return !playing && quietMs >= kScreenSleepQuietMs;
}

// A string hash (FNV-1a), for SleepFace::item and the podcast ids.
inline uint32_t hashText(const char* s, uint32_t h = 2166136261u) {
  for (; s && *s; s++) {
    h ^= static_cast<uint8_t>(*s);
    h *= 16777619u;
  }
  return h;
}

}  // namespace audio::rules
