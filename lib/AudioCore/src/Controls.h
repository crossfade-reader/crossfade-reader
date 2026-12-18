#pragma once

// Pure control arithmetic for the player screens (no I/O): volume steps and
// the Music wheel's scrubbing. Host-tested in test/audio_core/ControlsTest.cpp.
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace audio {

// The volume after one press: steps of |delta| percent on a grid of |delta|
// (so 23 % goes up to 25 %, down to 20 %), clamped to 0..100. delta 0: the
// current volume, clamped.
inline int steppedVolume(const int current, const int delta) {
  int v = current < 0 ? 0 : current > 100 ? 100 : current;
  if (delta == 0) return v;
  const int step = delta < 0 ? -delta : delta;
  if (delta > 0) {
    v = (v / step + 1) * step;
  } else {
    v = ((v + step - 1) / step - 1) * step;
  }
  return v < 0 ? 0 : v > 100 ? 100 : v;
}

// Music wheel scrubbing: one 30-degree step of the ring moves this far
// through a song: a 48th of it, at least 5 s (a 4-minute song: 5 s a step,
// a minute a full turn).
inline uint32_t scrubStepMs(const uint32_t durationMs) {
  const uint32_t step = durationMs / 48;
  return step < 5000 ? 5000 : step;
}

// Where `steps` steps (negative: back) from positionMs land, kept inside the
// song (never past its last second, so the seek does not end it at once).
inline uint32_t scrubTarget(const uint32_t positionMs, const int steps, const uint32_t durationMs) {
  const int64_t last = durationMs > 1000 ? static_cast<int64_t>(durationMs) - 1000 : 0;
  int64_t t = static_cast<int64_t>(positionMs) + static_cast<int64_t>(steps) * scrubStepMs(durationMs);
  if (t < 0) t = 0;
  if (t > last) t = last;
  return static_cast<uint32_t>(t);
}

// Screen updates that follow key presses without making the keys wait:
// every key calls note() (any task, never blocks); the screen side calls
// take() only when it is free to draw, and gets true once for all the notes
// since its last draw, so a burst of keys costs one refresh showing the
// latest value.
class RedrawCoalescer {
 public:
  void note() { wanted_.fetch_add(1, std::memory_order_relaxed); }
  bool pending() const { return wanted_.load(std::memory_order_relaxed) != shown_; }
  bool take() {
    const uint32_t w = wanted_.load(std::memory_order_relaxed);
    if (w == shown_) return false;
    shown_ = w;
    return true;
  }

 private:
  std::atomic<uint32_t> wanted_{0};
  uint32_t shown_ = 0;  // screen side only
};

// c.9.9: Now Playing's times and bar advance on their own while a song plays: a redraw (a fast, differential
// refresh: only the changed pixels) each time the position enters a new `everyMs` step. Until c.9.9 only a new
// minute redrew them, so the bar and the seconds stood still between presses.
inline bool timesDue(const uint32_t drawnMs, const uint32_t nowMs, const uint32_t everyMs) {
  return everyMs != 0 && nowMs / everyMs != drawnMs / everyMs;
}

// c.9.9: the Music wheel's steps on screen. Until c.9.9 a step was drawn only once the finger had rested 280 ms on
// a pass with no touch event, so a turning wheel stood still on screen until it stopped. Now a step asks for a frame
// at once unless one is already asked for and not yet drawn (that frame draws the latest cursor anyway), so frames
// follow each other while the wheel turns. For the log: the time from the first step a frame shows to the end of
// that frame (draw and refresh), and how much of it was spent waiting for the frame to start.
class WheelFrames {
 public:
  // A step at nowMs. True: ask for a frame now.
  bool step(const uint32_t nowMs) {
    if (!stepWaiting_) {
      stepWaiting_ = true;
      stepAtMs_ = nowMs;
    }
    if (frameAsked_) return false;
    frameAsked_ = true;
    return true;
  }
  // A frame started drawing (any frame shows every step so far).
  void drawn(const uint32_t nowMs) {
    frameAsked_ = false;
    if (!stepWaiting_) return;
    stepWaiting_ = false;
    shownStepAtMs_ = stepAtMs_;
    drawAtMs_ = nowMs;
    measuring_ = true;
  }
  // The screen is free again (that frame's draw and refresh are done). True once per frame that showed a step.
  bool takeDone(const uint32_t nowMs, uint32_t& stepToDoneMs, uint32_t& waitedMs) {
    if (!measuring_) return false;
    measuring_ = false;
    stepToDoneMs = nowMs - shownStepAtMs_;
    waitedMs = drawAtMs_ - shownStepAtMs_;
    return true;
  }
  bool frameAsked() const { return frameAsked_; }

 private:
  bool stepWaiting_ = false;  // a step no frame has drawn yet
  bool frameAsked_ = false;
  bool measuring_ = false;
  uint32_t stepAtMs_ = 0;
  uint32_t shownStepAtMs_ = 0;
  uint32_t drawAtMs_ = 0;
};

// c.9.10: Power while the screen sleeps with sound on. The sleep usually begins while Power is still down (the hold
// that asked for it fires at the long-press time), so until c.9.10 the release of that same press woke the screen at
// once. Now nothing counts until Power has been seen up once after the sleep began (the frame that shows it up may
// carry the old press's release edge: ignored too). After that a short press is play / pause, on its release, and a
// hold of the long-press time wakes, while still down. Pure: the caller passes the button and the clock.
// hwHeldMs is the button capture's own measure of the hold (frames are read late after a stalled loop, so the loop's
// clock alone would call a long hold short); the longer of the two counts.
class SleepPower {
 public:
  enum class Event : uint8_t { None, PlayPause, Wake };

  // The screen goes to sleep now.
  void begin() {
    armed_ = false;
    down_ = false;
    heldMs_ = 0;
  }
  // Power has been up since the sleep began: presses count.
  bool armed() const { return armed_; }
  // The hold of the press the last event came from.
  uint32_t heldMs() const { return heldMs_; }

  Event update(const bool pressed, const bool released, const uint32_t hwHeldMs, const uint32_t nowMs,
               const uint32_t longMs) {
    if (!armed_) {
      if (!pressed) armed_ = true;
      return Event::None;
    }
    if (pressed) {
      if (!down_) {
        down_ = true;
        downAtMs_ = nowMs;
      }
      heldMs_ = hwHeldMs > nowMs - downAtMs_ ? hwHeldMs : nowMs - downAtMs_;
      if (heldMs_ < longMs) return Event::None;
      armed_ = false;  // this hold's release is nothing, here or to whoever starts the next sleep
      down_ = false;
      return Event::Wake;
    }
    if (!released) {
      down_ = false;
      return Event::None;
    }
    const uint32_t seen = down_ ? nowMs - downAtMs_ : 0;
    down_ = false;
    heldMs_ = hwHeldMs > seen ? hwHeldMs : seen;
    return heldMs_ >= longMs ? Event::Wake : Event::PlayPause;
  }

 private:
  bool armed_ = false;
  bool down_ = false;
  uint32_t downAtMs_ = 0;
  uint32_t heldMs_ = 0;
};

// c.9.10.1: the side buttons while the screen sleeps with sound on. A press is a volume step, at once; a second
// press of the same button within kDoubleMs of the first (press to press, on the clock of the button samples) is a
// double press: the caller takes that one volume step back and skips a song or chapter instead. A hold is never a
// double press: once a held button has repeated, its press no longer counts as a first press, and the repeats of
// a hold that began as the second press of a double do nothing (the skip is all that press does). Up then Down is
// two single presses. A third quick press starts again as a single one. Pure: the caller feeds what KeyRepeat
// gave for each button in each frame.
class SleepSideKeys {
 public:
  static constexpr uint32_t kDoubleMs = 400;

  enum class Action : uint8_t { None, Volume, VolumeRepeat, UndoAndSkip };

  // The screen goes to sleep now.
  void begin() {
    last_ = -1;
    swallow_ = -1;
  }

  // button: 0 = Up, 1 = Down. press: it went down in this sample; repeat: a held button's auto-repeat step.
  Action update(const int button, const bool press, const bool repeat, const uint32_t sampleMs) {
    if (press) {
      swallow_ = -1;
      if (last_ == button && static_cast<uint32_t>(sampleMs - lastMs_) <= kDoubleMs) {
        last_ = -1;
        swallow_ = button;
        return Action::UndoAndSkip;
      }
      last_ = button;
      lastMs_ = sampleMs;
      return Action::Volume;
    }
    if (repeat) {
      if (last_ == button) last_ = -1;
      return swallow_ == button ? Action::None : Action::VolumeRepeat;
    }
    return Action::None;
  }

 private:
  int last_ = -1;     // the button whose single press may still become a double
  int swallow_ = -1;  // the button held on after its double press
  uint32_t lastMs_ = 0;
};

// c.9.10.2: when a cover thumbnail may use the SD card while sound plays. Making one writes to the card on the main
// task, and one write call can hold the card for seconds (c10.log: 3578 ms in a single "file write" of at most
// 8 KB, then 1.2 s and 0.6 s more), while the decoder waits for it and the ring runs down. Until c.9.10.2 the ring
// had to hold half its size (4 s of 8) once, when the job began; that job then made hundreds of small writes. Now
// every step that writes to the card begins only with the ring three quarters full (6 s of 8), so a stall as long
// as the one seen is survived and the ring refills before the next write. A step waits up to kMaxWaitMs for that;
// then the cover is put off (not marked as failed) rather than risking a gap.
struct CoverGate {
  static constexpr uint32_t kMaxWaitMs = 6000;
  enum class Decision : uint8_t { Go, Wait, PutOff };

  static uint32_t gateBytes(const uint32_t ringCapacity) { return ringCapacity / 4 * 3; }
  // The `playing` the gate takes: sound read from the card. A radio station plays from a buffer in memory that a task
  // of its own fills from the network: card work cannot starve it, and waiting on the ring could not make it refill.
  static bool guards(const bool playing, const bool radio) { return playing && !radio; }
  // Nothing to protect when no sound plays.
  static bool open(const bool playing, const uint32_t ringBytes, const uint32_t ringCapacity) {
    return !playing || ringBytes >= gateBytes(ringCapacity);
  }
  static Decision decide(const bool playing, const uint32_t ringBytes, const uint32_t ringCapacity,
                         const uint32_t waitedMs) {
    if (open(playing, ringBytes, ringCapacity)) return Decision::Go;
    return waitedMs < kMaxWaitMs ? Decision::Wait : Decision::PutOff;
  }
};

// 6q: whether a cover thumbnail on the card is whole: its size against the rows its BMP header promises (`head`:
// the file's first `got` bytes, at least the 30 that hold the offset, width, height and bits per pixel). Until 6q
// the simulator's decoder stand-in left every scaled cover as its 62-byte header alone, and such a file was taken
// as made for good; one that is not whole is made again.
inline bool thumbnailWhole(const uint8_t* head, const size_t got, const uint64_t fileSize) {
  if (!head || got < 30 || head[0] != 'B' || head[1] != 'M') return false;
  const auto le32 = [head](const int at) {
    return static_cast<uint32_t>(head[at]) | (static_cast<uint32_t>(head[at + 1]) << 8) |
           (static_cast<uint32_t>(head[at + 2]) << 16) | (static_cast<uint32_t>(head[at + 3]) << 24);
  };
  const uint32_t offset = le32(10);
  const int32_t width = static_cast<int32_t>(le32(18));
  const int32_t height = static_cast<int32_t>(le32(22));
  const uint32_t bits = static_cast<uint32_t>(head[28]) | (static_cast<uint32_t>(head[29]) << 8);
  if (width <= 0 || height == 0 || height == INT32_MIN || bits == 0) return false;
  const uint64_t row = (static_cast<uint64_t>(width) * bits + 31) / 32 * 4;
  const uint64_t rows = static_cast<uint64_t>(height < 0 ? -static_cast<int64_t>(height) : height);
  return fileSize >= offset + row * rows;
}

// c.9.10.2: the two lines at the foot of the sleep screen (which button does what) are shown on the first
// kSleepHintTimes screen sleeps with sound on, ever (counted in the audio settings file), then no more.
constexpr uint8_t kSleepHintTimes = 3;
inline bool sleepHintsDue(const uint8_t shownTimes) { return shownTimes < kSleepHintTimes; }
// The count after a sleep that showed them (it stops at kSleepHintTimes: nothing more to save).
inline uint8_t sleepHintsCounted(const uint8_t shownTimes) {
  return shownTimes < kSleepHintTimes ? static_cast<uint8_t>(shownTimes + 1) : kSleepHintTimes;
}

// c.9.10: what the sleep screen shows of the player, to decide a redraw: one refresh when the song or chapter
// changes or play turns to pause or back, none for the position or the volume.
struct SleepShown {
  uint8_t source = 0;  // audio::Source
  bool playing = false;
  int index = -1;     // queue position or chapter
  uint32_t item = 0;  // hash of the texts drawn
  bool operator==(const SleepShown& o) const {
    return source == o.source && playing == o.playing && index == o.index && item == o.item;
  }
};

enum class SleepChange : uint8_t { None, Item, Paused, Playing };

// The item (song, chapter, book) wins over play / pause: its redraw shows both.
inline SleepChange sleepChange(const SleepShown& shown, const SleepShown& now) {
  if (shown.source != now.source || shown.index != now.index || shown.item != now.item) return SleepChange::Item;
  if (shown.playing != now.playing) return now.playing ? SleepChange::Playing : SleepChange::Paused;
  return SleepChange::None;
}

}  // namespace audio
