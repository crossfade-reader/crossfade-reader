#pragma once

// What Settings > Audio's saved-device card says, worked out from the earbud link's status (pure; host-tested in
// test/crossfade_ui). The words come from LeStatusLine.h's classification (leStatusLine, leBudWord, leRowAction),
// regrouped for the card: one status for the pair beside the device name (under it where both do not fit), the left
// and right earbud each a dot and its side, the dot filled while that earbud is connected (6q: no word of its own,
// so nothing on the line can be cut), and the card's one button.

#include <cstddef>
#include <cstdint>

#include "audio/LeStatusLine.h"

namespace cf::settings {

enum class CardStatus : uint8_t {
  Connected,     // both, or a single device
  OneSide,       // only one earbud: the sides say which
  Looking,       // looking for them (Connect pressed, or a play found none)
  Connecting,
  Reconnecting,  // they dropped off and are being looked for
  NotConnected,
  NotFound,      // the reconnect gave up
  Failed,
  WifiOff,       // the link is off while Wi-Fi runs
  Unavailable,   // no Bluetooth in this start (memory, a restart needed)
};

enum class CardButton : uint8_t {
  Connect,
  Cancel,
  Disconnect,
  None,
  Find,  // nothing is chosen yet: open the list of LE Audio devices
};

// 6q: with one earbud of a pair connected, what the other one is doing, for the card's status ("Connected ·
// Connecting...", "Connected · Right not found", "Connected · Could not connect"). None: nothing to add (it is not
// being tried, and the link said nothing about it).
enum class OtherBud : uint8_t { None, Connecting, NotFound, Failed };

struct EarbudsCard {
  CardStatus status = CardStatus::NotConnected;
  CardButton button = CardButton::Connect;
  bool showSides = false;  // the Left / Right row (not for a single device, or while nothing happens)
  audio::LeBudWord left = audio::LeBudWord::NotConnected;
  audio::LeBudWord right = audio::LeBudWord::NotConnected;
  bool leftDot = false;  // filled: that earbud is connected (set up, or playing)
  bool rightDot = false;
  OtherBud other = OtherBud::None;  // OneSide only: the earbud that is not connected
  bool otherIsRight = false;        // which side that is
  bool forgettable = true;  // Forget is offered (not while Wi-Fi holds the radio)
  // The chosen device cannot be used, in a few words under its name ("Not supported: needs 48 kHz"). None: nothing.
  audio::LeRefusal refusal = audio::LeRefusal::None;
  // 6c: the wired output is the chosen one. The card is drawn greyed with one line instead of its status, sides and
  // button: nothing on it connects (the link refuses that too). Forget still works.
  bool wired = false;
};

inline EarbudsCard describeEarbuds(const audio::LeLinkStatus& st, const bool wiredChosen = false) {
  EarbudsCard c;
  const audio::LeLine line = audio::leStatusLine(st);
  switch (line) {
    case audio::LeLine::Connected:
      c.status = CardStatus::Connected;
      break;
    case audio::LeLine::ConnectedLeft:
    case audio::LeLine::ConnectedRight:
      c.status = CardStatus::OneSide;
      break;
    case audio::LeLine::Looking:
      c.status = CardStatus::Looking;
      break;
    case audio::LeLine::Connecting:
      c.status = CardStatus::Connecting;
      break;
    case audio::LeLine::Reconnecting:
      c.status = CardStatus::Reconnecting;
      break;
    case audio::LeLine::Lost:
      c.status = CardStatus::NotFound;
      break;
    case audio::LeLine::Failed:
      c.status = CardStatus::Failed;
      break;
    case audio::LeLine::WifiOff:
      c.status = CardStatus::WifiOff;
      break;
    case audio::LeLine::Unavailable:
      c.status = CardStatus::Unavailable;
      break;
    case audio::LeLine::NotConnected:
      c.status = CardStatus::NotConnected;
      break;
  }
  switch (audio::leRowAction(line)) {
    case audio::LeRowAction::Connect:
      c.button = CardButton::Connect;
      break;
    case audio::LeRowAction::Cancel:
      c.button = CardButton::Cancel;
      break;
    case audio::LeRowAction::Disconnect:
      c.button = CardButton::Disconnect;
      break;
  }
  // Wi-Fi holds the radio right now: nothing to press. A radio that would not start keeps Connect (it tries again;
  // the card shows the link's own reason).
  if (line == audio::LeLine::WifiOff) {
    c.button = CardButton::None;
    c.forgettable = false;
  }
  // Nothing chosen: the card is the way to the list.
  if (!st.saved && c.button == CardButton::Connect) c.button = CardButton::Find;
  if (!st.saved) c.forgettable = false;
  // Why the chosen device could not be used, while nothing of it is connected or being tried.
  if (st.saved && (c.status == CardStatus::Failed || c.status == CardStatus::NotConnected || c.status == CardStatus::NotFound))
    c.refusal = st.refusal;
  c.showSides = !st.single && audio::leStatusHint(st, line) == audio::LeHint::Sides;
  c.left = audio::leBudWord(st, audio::leLeftLane(st));
  c.right = audio::leBudWord(st, audio::leRightLane(st));
  const auto lit = [](const audio::LeBudWord w) {
    return w == audio::LeBudWord::Playing || w == audio::LeBudWord::Connected;
  };
  c.leftDot = lit(c.left);
  c.rightDot = lit(c.right);
  if (c.status == CardStatus::OneSide) {
    c.otherIsRight = c.leftDot;
    const audio::LeBudWord w = c.otherIsRight ? c.right : c.left;
    const audio::LeBudStatus& b = st.bud[c.otherIsRight ? audio::leRightLane(st) : audio::leLeftLane(st)];
    switch (w) {
      case audio::LeBudWord::Searching:
      case audio::LeBudWord::Connecting:
        c.other = OtherBud::Connecting;
        break;
      case audio::LeBudWord::NotFound:
        c.other = OtherBud::NotFound;
        break;
      case audio::LeBudWord::Failed:
        c.other = audio::leBudNotSeen(b) ? OtherBud::NotFound : OtherBud::Failed;
        break;
      default:
        break;
    }
  }
  if (wiredChosen) {
    c.wired = true;
    c.button = CardButton::None;
    c.showSides = false;
    c.refusal = audio::LeRefusal::None;
  }
  return c;
}

// One row of the LE Audio device list: what stands beside the device's own name.
enum class DeviceTag : uint8_t {
  None,
  Selected,  // the chosen device
  Saved,     // remembered, not the chosen one
  Earbuds,   // not remembered; a pair
};

inline DeviceTag deviceTag(const audio::LeDevice& d) {
  if (d.chosen) return DeviceTag::Selected;
  if (d.saved) return DeviceTag::Saved;
  return d.pair ? DeviceTag::Earbuds : DeviceTag::None;
}

// The list comes remembered devices first: how many of its n rows are remembered.
inline int savedRows(const audio::LeDevice* list, const int n) {
  int k = 0;
  while (k < n && (list[k].saved || list[k].chosen)) k++;
  return k;
}

// The Settings root's grey line under Audio, as a kind (the screen picks the words).
enum class AudioSummary : uint8_t { Wired, EarbudsConnected, EarbudsLooking, EarbudsNotConnected, EarbudsOff };

inline AudioSummary summarizeAudio(const bool earbudsRoute, const audio::LeLinkStatus* st) {
  if (!earbudsRoute || !st) return AudioSummary::Wired;
  switch (describeEarbuds(*st).status) {
    case CardStatus::Connected:
    case CardStatus::OneSide:
      return AudioSummary::EarbudsConnected;
    case CardStatus::Looking:
    case CardStatus::Connecting:
    case CardStatus::Reconnecting:
      return AudioSummary::EarbudsLooking;
    case CardStatus::WifiOff:
    case CardStatus::Unavailable:
      return AudioSummary::EarbudsOff;
    default:
      return AudioSummary::EarbudsNotConnected;
  }
}

// How the screens name the chosen LE Audio device: a left / right pair as earbuds, a single device (a speaker, one
// earbud on its own) by its own name, nothing chosen or known as LE Audio. The Settings root's line, the players'
// note and the audio sleep screen all go by this (6p).
enum class LeNaming : uint8_t { LeAudio, Pair, Device };

inline LeNaming leNaming(const audio::LeLinkStatus& st) {
  if (!st.name[0]) return LeNaming::LeAudio;
  return st.single ? LeNaming::Device : LeNaming::Pair;
}

#if !defined(CF_HOST_TEST)
// The grey line itself ("Earbuds connected · Zen Air Plus", "Wired USB-C"), for the Settings root.
void audioSummary(char* out, size_t cap);
// The LE Audio output not connected, in the device's words: "Earbuds not connected", "Zen Air not connected" or
// "LE Audio not connected" (the players' note). Returns out.
const char* leNotConnectedNote(char* out, size_t cap);
// The LE Audio output's name: "Earbuds", the device's own name, or "Bluetooth LE Audio" (the audio sleep screen's
// foot line). Returns out.
const char* leOutputName(char* out, size_t cap);
#endif

}  // namespace cf::settings
