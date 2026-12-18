#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>

// 7a-18: the pure parts of a download to the card (radio/CardDownload.h): which settings its connection gets (fast
// with Bluetooth off, as before beside it), what it does when that changes or a play is asked for, the row that turns
// Bluetooth off for speed, and the time left at the speed measured. No clock, no network, no card. Host tests:
// test/radio_handoff (DownloadRulesTest).
namespace radio::dl {

// ---- Which settings a download's connection gets ----
// Measured on the Picco with the same archive.org file at -50 dBm (7a-18): beside the earbud link the reader takes in
// about 30 KB/s whatever is set (the radio's share of the antenna). With Bluetooth's controller off, Wi-Fi's power
// saving off and a 64 KB TCP window (a 64-segment mailbox) the same file came at 377 KB/s over https. The wide window
// asks lwIP to hold up to 64 KB in flight, which internal RAM has room for only with Bluetooth off (about 80 KB free
// then, about 10 KB beside the link): so the fast settings are for Bluetooth off only.
enum class Mode : uint8_t { Fast, BesideBluetooth };

// controllerOn: Bluetooth's controller is enabled (the earbud link's, or the page turner's); linkClaimed: the earbud
// link holds or wants the radio (it is starting, or about to). Either one: beside Bluetooth.
inline Mode modeFor(const bool controllerOn, const bool linkClaimed) {
  return controllerOn || linkClaimed ? Mode::BesideBluetooth : Mode::Fast;
}

inline const char* modeName(const Mode m) { return m == Mode::Fast ? "fast" : "beside Bluetooth"; }

// What a download in progress does at its next piece. connection: the settings its connection was opened with; now:
// what the state asks for now. stop: the caller's own reason (its X, the queue paused, a play asked for: play wins).
enum class Step : uint8_t { GoOn, Reopen, Stop };
inline Step atPiece(const Mode connection, const Mode now, const bool stop) {
  if (stop) return Step::Stop;
  // Bluetooth went off (the row below) or came on (a play started the earbuds): the connection closes, its part is
  // kept, and the rest is asked for again with the settings that fit now.
  return connection != now ? Step::Reopen : Step::GoOn;
}

// ---- Earbuds before a download (7a-19) ----
// The earbud link settles: it holds or wants the radio (claimed) and its controller is not up yet, or it looks for the
// earbuds or connects them (linkBusy). Measured in 7a-18b: a download that began during the 30 s search that opening
// Audiobooks starts joined Wi-Fi beside it in 11 s, then took in 30 KB/s, and went fast only once the search had found
// nothing and the radio had gone off again.
inline bool earbudsSettling(const bool claimed, const bool controllerOn, const bool linkBusy) {
  return claimed && (!controllerOn || linkBusy);
}

// Whether downloads on the download task wait before they open a connection (and before the radio joins Wi-Fi for
// them): while the link settles, and from the moment a download let Wi-Fi go for the earbuds' radio (steppedAside())
// until the link has taken the radio. Main task, every pass (update()); the downloads read the answer. They go on once
// the link has been calm (not settling) for kCalmMs: fast when the radio went off again (no earbuds found), beside
// Bluetooth when the earbuds are connected. Bounded: past kSettleMaxMs (a search of 20 + 10 s and a connection) they
// go on whatever the link does, and not again until it has been calm once; a link that never took the radio after a
// step aside (its start refused) frees them after kClaimMs.
class EarbudsGate {
 public:
  static constexpr uint32_t kCalmMs = 1000;
  static constexpr uint32_t kClaimMs = 3000;
  static constexpr uint32_t kSettleMaxMs = 45000;

  enum class End : uint8_t { None, Calm, NotClaimed, TooLong };

  void steppedAside(const uint32_t nowMs) {
    stepped_ = true;
    steppedMs_ = nowMs;
    begin(nowMs);
  }

  // True: downloads wait now. ended() says once why a wait just ended.
  bool update(const uint32_t nowMs, const bool settling, const bool claimed) {
    bool raw = settling;
    if (stepped_) {
      if (claimed) {
        stepped_ = false;  // the link has the radio: `settling` follows it from here
      } else if (nowMs - steppedMs_ >= kClaimMs) {
        stepped_ = false;  // never claimed: its start was refused (or not made)
        if (active_ && !settling) {
          active_ = false;
          end_ = End::NotClaimed;
          return false;
        }
      } else {
        raw = true;
      }
    }
    if (capped_) {
      if (!raw) capped_ = false;
      return false;
    }
    if (raw) {
      calm_ = false;
      if (!active_) begin(nowMs);
    } else if (active_ && !calm_) {
      calm_ = true;  // calm from the first look that finds it so
      calmSinceMs_ = nowMs;
    }
    if (!active_) return false;
    if (!raw && nowMs - calmSinceMs_ >= kCalmMs) {
      active_ = false;
      end_ = End::Calm;
    } else if (nowMs - sinceMs_ >= kSettleMaxMs) {
      active_ = false;
      capped_ = raw;
      stepped_ = false;
      end_ = End::TooLong;
    }
    return active_;
  }
  bool waiting() const { return active_; }
  uint32_t sinceMs() const { return sinceMs_; }
  End ended() {
    const End e = end_;
    end_ = End::None;
    return e;
  }

 private:
  void begin(const uint32_t nowMs) {
    if (!active_) sinceMs_ = nowMs;
    active_ = true;
    calm_ = false;
  }
  bool active_ = false;
  bool stepped_ = false;
  bool capped_ = false;
  uint32_t steppedMs_ = 0;
  uint32_t sinceMs_ = 0;
  bool calm_ = false;
  uint32_t calmSinceMs_ = 0;
  End end_ = End::None;
};

// "Download faster · disconnects Bluetooth": a row on a download's page while Bluetooth is on and nothing plays, and
// the page's download runs or is about to (queued). Not while audio plays: Bluetooth is what plays it, and downloads
// wait for the audio to pause then anyway.
inline bool fasterRowShown(const bool bluetoothOn, const bool audioPlaying, const bool downloadActive) {
  return bluetoothOn && !audioPlaying && downloadActive;
}

// ---- The speed measured, and the time left ----
// The bytes of the last kWindowMs (a sample a second at most), so a change of speed (Bluetooth off) shows within the
// window. Nothing is said until kKnownMs of data has come since the last restart(): the first seconds of a transfer
// (the handshake, the server's slow start) say little about the rest.
class RateMeter {
 public:
  static constexpr uint32_t kWindowMs = 20000;
  static constexpr uint32_t kKnownMs = 10000;
  static constexpr int kSamples = 24;  // a sample a second over the window, and a few to spare

  void restart(const uint32_t nowMs) {
    count_ = 0;
    head_ = 0;
    bytes_ = 0;
    startMs_ = nowMs;
    started_ = true;
    push(nowMs);
  }
  void stop() { started_ = false; }
  bool running() const { return started_; }

  void add(const uint64_t bytes, const uint32_t nowMs) {
    if (!started_) restart(nowMs);
    bytes_ += bytes;
    if (nowMs - msAt(newest()) >= 1000) push(nowMs);
  }

  // kKnownMs since the restart.
  bool known(const uint32_t nowMs) const { return started_ && nowMs - startMs_ >= kKnownMs; }

  // Over the oldest sample still in the window and now; 0 when no time has passed.
  uint32_t bytesPerSecond(const uint32_t nowMs) const {
    if (!started_ || count_ == 0) return 0;
    int oldest = newest();
    for (int k = 1; k < count_; k++) {
      const int i = (head_ - 1 - k + kSamples * 2) % kSamples;
      if (nowMs - ms_[i] > kWindowMs) break;
      oldest = i;
    }
    const uint32_t span = nowMs - ms_[oldest];
    if (span == 0) return 0;
    return static_cast<uint32_t>((bytes_ - total_[oldest]) * 1000ull / span);
  }

 private:
  int newest() const { return (head_ - 1 + kSamples) % kSamples; }
  uint32_t msAt(const int i) const { return ms_[i]; }
  void push(const uint32_t nowMs) {
    ms_[head_] = nowMs;
    total_[head_] = bytes_;
    head_ = (head_ + 1) % kSamples;
    if (count_ < kSamples) count_++;
  }

  uint32_t ms_[kSamples] = {};
  uint64_t total_[kSamples] = {};
  int head_ = 0;
  int count_ = 0;
  uint64_t bytes_ = 0;
  uint32_t startMs_ = 0;
  bool started_ = false;
};

constexpr uint32_t kUnknown = 0xFFFFFFFFu;

// Seconds for `bytesLeft` at `bytesPerSecond`; kUnknown when there is no speed to go by.
inline uint32_t secondsLeft(const uint64_t bytesLeft, const uint32_t bytesPerSecond) {
  if (bytesPerSecond == 0) return kUnknown;
  const uint64_t s = (bytesLeft + bytesPerSecond - 1) / bytesPerSecond;
  return s >= kUnknown ? kUnknown - 1 : static_cast<uint32_t>(s);
}

// The time left in the words a line has room for, rounded as a person would say it: to the minute under 10 minutes,
// to 5 minutes under an hour, to 10 minutes under 3 hours, to the hour above. "About 1 min" is the least it says.
struct Left {
  enum Kind : uint8_t { None, Minutes, Hours, HoursMinutes };
  Kind kind = None;
  int hours = 0;
  int minutes = 0;
};

inline Left leftOf(const uint32_t seconds) {
  Left l;
  if (seconds == kUnknown) return l;
  const uint32_t mins = (seconds + 30) / 60;
  if (mins < 2) {
    l.kind = Left::Minutes;
    l.minutes = 1;
  } else if (mins < 10) {
    l.kind = Left::Minutes;
    l.minutes = static_cast<int>(mins);
  } else if (mins < 58) {
    l.kind = Left::Minutes;
    l.minutes = static_cast<int>((mins + 2) / 5 * 5);
  } else if (mins < 175) {
    const uint32_t m10 = (mins + 5) / 10 * 10;
    l.hours = static_cast<int>(m10 / 60);
    l.minutes = static_cast<int>(m10 % 60);
    l.kind = l.minutes ? Left::HoursMinutes : Left::Hours;
  } else {
    l.kind = Left::Hours;
    const uint32_t h = (mins + 30) / 60;
    l.hours = static_cast<int>(h > 99 ? 99 : h);
  }
  return l;
}

// The line, from the interface's three formats ("About %d min left", "About %d h left", "About %d h %d min left").
// "" when nothing is known.
inline void leftText(const Left& l, const char* minutesFormat, const char* hoursFormat, const char* hoursMinutesFormat,
                     char* out, const size_t cap) {
  if (cap == 0) return;
  out[0] = '\0';
  switch (l.kind) {
    case Left::None:
      return;
    case Left::Minutes:
      snprintf(out, cap, minutesFormat, l.minutes);
      return;
    case Left::Hours:
      snprintf(out, cap, hoursFormat, l.hours);
      return;
    case Left::HoursMinutes:
      snprintf(out, cap, hoursMinutesFormat, l.hours, l.minutes);
      return;
  }
}

}  // namespace radio::dl
