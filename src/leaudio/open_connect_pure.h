#pragma once

// 6f: the earbuds connected when an audio player opens (Music, Audiobooks, Podcasts), so a play finds them connected,
// encrypted and set up. 6e hardware run: play to both ears took 3.1 s after Connect in Settings > Audio, 14.4 s
// without it. Pure (no clock, no radio): manager.cpp tells it what happens and asks what to do;
// test/leaudio_radio/open_connect_test.cpp runs it on a made-up clock.
//
//   * A player screen opening asks for it. It starts kStartDelayMs later if a player is still open, so the player
//     draws its first screen before the radio starts, and a player only passed through starts nothing.
//   * Only for a remembered device on the Bluetooth LE output, with Wi-Fi off and the link not in use (openWhy());
//     manager.cpp also checks, once the stack is up, that the device has a stored bond.
//   * It is the connect-and-prepare of Connect in Settings > Audio, with a search of kSearchMs. Nothing found: the
//     radio goes off again. The screen shows only the status words a Connect shows.
//   * A play while it runs joins it; no second connect is started. While nothing is connected yet, the search goes
//     on until the play's own search would have ended. When the connect is done the play goes on from what it
//     connected. It searches again only if its own search time is not used up (playSearchesAgain()).
//   * Connected and no play: the radio goes off kLeftOffMs after the player screen was left.
//   * A play, a Connect, a choice or a console command takes the link over (takenOver()): from then on the link's
//     usual rules apply (the 10-minute idle switch-off and the rest).
//
// Times are milliseconds on a 32-bit clock that may wrap (millis()).

#include <cstdint>

namespace leaudio {

// What decides whether an opened player connects the earbuds.
struct OpenAsk {
  bool earbudsOutput = false;  // the chosen output is the Bluetooth LE one (not the wired USB-C one)
  bool remembered = false;     // a device is chosen and has been reached before (an address stored; not one found
                               // to have no bond)
  bool wifi = false;           // Wi-Fi is on: the radio is Wi-Fi's ("Off while Wi-Fi is on")
  bool refused = false;        // the radio refused to start for good in this start-up (its self-checks)
  bool linkInUse = false;      // the link holds the radio: up, starting, connecting, searching or streaming
  bool asked = false;          // a Connect, a play, a choice, a search or a stop is asked and not picked up yet
};

enum class OpenWhy : uint8_t { Go, NotEarbuds, NotRemembered, Wifi, Refused, InUse, Asked };

inline OpenWhy openWhy(const OpenAsk& a) {
  if (!a.earbudsOutput) return OpenWhy::NotEarbuds;
  if (!a.remembered) return OpenWhy::NotRemembered;
  if (a.wifi) return OpenWhy::Wifi;
  if (a.refused) return OpenWhy::Refused;
  if (a.linkInUse) return OpenWhy::InUse;
  if (a.asked) return OpenWhy::Asked;
  return OpenWhy::Go;
}

// For the log only.
inline const char* openWhyText(const OpenWhy w) {
  switch (w) {
    case OpenWhy::Go:
      return "connecting";
    case OpenWhy::NotEarbuds:
      return "the wired output is chosen";
    case OpenWhy::NotRemembered:
      return "no remembered device with a bond";
    case OpenWhy::Wifi:
      return "Wi-Fi is on";
    case OpenWhy::Refused:
      return "the radio refused to start in this start-up";
    case OpenWhy::InUse:
      return "the link is in use already";
    case OpenWhy::Asked:
      return "a Connect, a play, a search or a stop is asked already";
  }
  return "?";
}

class OpenConnect {
 public:
  static constexpr uint32_t kStartDelayMs = 1500;  // the player's first screen (about 0.5 s draw + 0.4 s refresh)
  static constexpr uint32_t kSearchMs = 20000;     // as one reconnect try (the 6e run found both buds in 0.3 s)
  static constexpr uint32_t kLeftOffMs = 60000;    // a player left without a play: the radio goes off this long after

  enum class After : uint8_t {
    Keep,  // something is connected, or another ask takes the link over now
    Off,   // nothing connected and nothing asked: the radio goes off
    Play,  // a play is waiting: it goes on from what the connect did
  };

  // A player screen opened.
  void playerOpened(const uint32_t now) { askedAt_ = nonZero(now); }
  // Every pass: true once, when it is time to start (a player still open kStartDelayMs after the last opening).
  bool startDue(const uint32_t now, const bool playerOpen) {
    if (!askedAt_) return false;
    if (!playerOpen) {
      askedAt_ = 0;
      return false;
    }
    if (since(now, askedAt_) < static_cast<int32_t>(kStartDelayMs)) return false;
    askedAt_ = 0;
    return true;
  }

  // The connect starts.
  void begin() {
    running_ = true;
    owns_ = true;
    joined_ = false;
    leftAt_ = 0;
  }
  // A play is waiting while the connect runs: it joins (the first time counts).
  void playJoins(const uint32_t now) {
    if (!running_ || joined_) return;
    joined_ = true;
    joinAt_ = now;
  }
  // How long a search the connect runs may go on, in ms from searchStart. scanMs: its own window. otherConnected: a
  // bud is connected already (this search is for the second one). No play has joined, or a bud is connected already:
  // its own window. Otherwise until the joined play's own search (playScanMs from the play) would have ended, and
  // never shorter than its own window.
  uint32_t searchWindow(const uint32_t scanMs, const uint32_t searchStart, const uint32_t playScanMs,
                        const bool otherConnected) const {
    if (!running_ || !joined_ || otherConnected) return scanMs;
    const int32_t untilPlayEnds = since(joinAt_ + playScanMs, searchStart);
    return untilPlayEnds > static_cast<int32_t>(scanMs) ? static_cast<uint32_t>(untilPlayEnds) : scanMs;
  }
  // The connect has ended. otherAsked: a Connect, a choice or a search is waiting (it takes the link over now).
  After end(const uint32_t now, const bool anyConnected, const bool playWaiting, const bool otherAsked) {
    if (playWaiting) playJoins(now);
    running_ = false;
    if (playWaiting) return After::Play;
    if (otherAsked || anyConnected) return After::Keep;
    owns_ = false;
    return After::Off;
  }
  // The play that joined found nothing connected: does it search itself? Not once its own search time has gone by
  // since it joined (the connect searched for it). A play that did not join always does, as before 6f.
  bool playSearchesAgain(const uint32_t now, const uint32_t playScanMs) const {
    return !joined_ || since(now, joinAt_) < static_cast<int32_t>(playScanMs);
  }
  // A play, a Connect, a choice or a console command: the link follows its usual rules from now on.
  void takenOver() {
    owns_ = false;
    joined_ = false;
    askedAt_ = 0;
    leftAt_ = 0;
  }
  // Every pass: true when the radio should go off - the link is still this connect's (nothing has taken it over), it
  // is not running, nothing streams, and no player screen has been open for kLeftOffMs.
  bool leftOffDue(const uint32_t now, const bool playerOpen, const bool streaming) {
    if (!owns_ || running_ || playerOpen || streaming) {
      leftAt_ = 0;
      return false;
    }
    if (!leftAt_) {
      leftAt_ = nonZero(now);
      return false;
    }
    return since(now, leftAt_) >= static_cast<int32_t>(kLeftOffMs);
  }
  // The radio went off.
  void reset() { *this = OpenConnect{}; }

  bool running() const { return running_; }
  bool owns() const { return owns_; }
  bool joined() const { return joined_; }
  bool asked() const { return askedAt_ != 0; }

 private:
  static uint32_t nonZero(const uint32_t t) { return t ? t : 1; }
  static int32_t since(const uint32_t now, const uint32_t then) { return static_cast<int32_t>(now - then); }

  uint32_t askedAt_ = 0;  // a player opened at this time and the start is pending (0: none)
  uint32_t joinAt_ = 0;
  uint32_t leftAt_ = 0;   // no player screen open since (0: not counting)
  bool running_ = false;  // the connect is running
  bool owns_ = false;     // the link is up for this connect and nothing has taken it over
  bool joined_ = false;   // a play joined this connect
};

}  // namespace leaudio
