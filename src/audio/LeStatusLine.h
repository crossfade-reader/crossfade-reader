#pragma once

// Settings › Audio (c.9.6): the one line that says what the Bluetooth LE output is doing. Pure, host-tested
// (test/audio_engine/LeAudioTest.cpp); the screen maps it to its words. The steps and reasons go to serial only.

#include <atomic>
#include <cstdint>

#include "LeAudioLink.h"

namespace audio {

// 7a-20: a play refused for memory is first answered by the reader itself (radio/RadioDevice.cpp: what can be freed is
// freed, then the play is asked again once); meanwhile the refusal is not shown. Main task.
inline std::atomic<bool> g_leRefusalRetry{false};

enum class LeLine : uint8_t {
  Unavailable,     // "Bluetooth is not available" (the radio refused to start, or no radio in this build)
  NotConnected,    // "Not connected"
  Looking,         // "Looking for the earbuds..." (searching, nothing connected yet)
  Connecting,      // "Connecting..." (connecting, securing, setting up, starting)
  Connected,       // "Connected" (both earbuds, or a single device)
  ConnectedLeft,   // "Connected (left earbud)" (only the left one plays)
  ConnectedRight,  // "Connected (right earbud)" (only the right one plays)
  Failed,          // "Could not connect" (the last attempt failed; nothing connected or being tried)
  // 4c:
  WifiOff,       // "Off while Wi-Fi is on"
  Reconnecting,  // "Reconnecting..." (the earbuds dropped off on their own and are being looked for; none is back)
  Lost,          // "Not found" (the reconnect stopped at its limit; nothing connected)
};

// Connected (set up, no stream) or Streaming. Starting is still "Connecting...".
inline bool leLinePresent(const LeBudState s) { return s == LeBudState::Connected || s == LeBudState::Streaming; }

inline bool leLineBusy(const LeBudState s) {
  return s == LeBudState::Searching || s == LeBudState::Connecting || s == LeBudState::Securing ||
         s == LeBudState::Configuring || s == LeBudState::Starting;
}

// Which side a lane's bud is: what its own Sink Audio Locations say (build 6); else its CSIS rank when known (the
// left slot may hold the right bud); else the lane's own.
inline bool leLaneIsRight(const LeLinkStatus& st, const int lane) {
  const int8_t side = st.bud[lane].side;
  if (side == 1 || side == 2) return side == 2;
  const int8_t r = st.bud[lane].rank;
  return r == 2 ? true : r == 1 ? false : lane == 1;
}

// singleDevice: one device takes the stream (a speaker or a single earbud reached on its own), so "Connected" has no
// side to name. The link says so itself with st.single (c.9.6, L6: a chosen device that is not a set member).
inline LeLine leStatusLine(const LeLinkStatus& st, bool singleDevice = false) {
  singleDevice = singleDevice || st.single;
  if (st.wifi) return LeLine::WifiOff;
  if (!st.available) return LeLine::Unavailable;
  const bool p0 = leLinePresent(st.bud[0].state), p1 = leLinePresent(st.bud[1].state);
  if (p0 && p1) return LeLine::Connected;
  if (p0 || p1) {
    if (singleDevice) return LeLine::Connected;
    return leLaneIsRight(st, p0 ? 0 : 1) ? LeLine::ConnectedRight : LeLine::ConnectedLeft;
  }
  if (st.reconnect == LeReconnect::Looking) return LeLine::Reconnecting;
  const LeBudState s0 = st.bud[0].state, s1 = st.bud[1].state;
  if ((leLineBusy(s0) && s0 != LeBudState::Searching) || (leLineBusy(s1) && s1 != LeBudState::Searching))
    return LeLine::Connecting;
  if (s0 == LeBudState::Searching || s1 == LeBudState::Searching) return LeLine::Looking;
  if (st.reconnect == LeReconnect::GaveUp) return LeLine::Lost;
  if (s0 == LeBudState::Failed || s1 == LeBudState::Failed) return LeLine::Failed;
  return LeLine::NotConnected;
}

// c.9.7: the reason shown under the status line, so a Connect that cannot go ahead says why instead of looking dead
// (c.9.6 kept every reason on serial). Unavailable: why the radio refused (memory, Wi-Fi earlier in this start, a
// controller check). Failed: the failed bud's own reason ("not found: open the case, buds inside"). Not connected,
// looking or connecting: the link's note when it has one (Bluetooth busy, or not answering). Connected: none (""),
// unless the last play was refused for memory (4b).
inline const char* leStatusReason(const LeLinkStatus& st, const LeLine line) {
  switch (line) {
    case LeLine::Unavailable:
    case LeLine::WifiOff:
    case LeLine::NotConnected:
    case LeLine::Looking:
    case LeLine::Connecting:
    case LeLine::Reconnecting:
    case LeLine::Lost:
      return st.why;
    case LeLine::Failed:
      for (const auto& b : st.bud)
        if (b.state == LeBudState::Failed && b.detail[0]) return b.detail;
      return st.why;
    case LeLine::Connected:
    case LeLine::ConnectedLeft:
    case LeLine::ConnectedRight:
      // 4b: connected, but the last play was refused (too little internal RAM); else "". 7a-20: not while the reader
      // frees what it can and asks again.
      return g_leRefusalRetry.load() ? "" : st.startRefused;
    default:
      return "";
  }
}

// --- 4c: Settings > Audio's earbuds rows -----------------------------------------------------------------------
// The status row shows the line above in a word or two, and under it either each side's state or a short hint. The
// link's own reasons (`why`, the buds' `detail`) go to the log.

// Which lane holds the left bud and which the right one (a bud's rank decides when it is known).
inline int leRightLane(const LeLinkStatus& st) { return leLaneIsRight(st, 0) ? 0 : 1; }
inline int leLeftLane(const LeLinkStatus& st) { return 1 - leRightLane(st); }

enum class LeBudWord : uint8_t { NotConnected, Searching, Connecting, Connected, Playing, NotFound, Failed };

inline LeBudWord leBudWord(const LeLinkStatus& st, const int lane) {
  switch (st.bud[lane].state) {
    case LeBudState::Streaming:
      return LeBudWord::Playing;
    case LeBudState::Connected:
    case LeBudState::Stopping:
      return LeBudWord::Connected;
    case LeBudState::Connecting:
    case LeBudState::Securing:
    case LeBudState::Configuring:
    case LeBudState::Starting:
      return LeBudWord::Connecting;
    case LeBudState::Searching:
      return LeBudWord::Searching;
    case LeBudState::Failed:
      return st.reconnect == LeReconnect::Looking ? LeBudWord::Searching : LeBudWord::Failed;
    case LeBudState::Absent:
      break;
  }
  return st.reconnect == LeReconnect::Looking  ? LeBudWord::Searching
         : st.reconnect == LeReconnect::GaveUp ? LeBudWord::NotFound
                                               : LeBudWord::NotConnected;
}

// 6q: a bud the link looked for and never saw (its case shut, switched off, out of range), told from one it saw and
// then failed with (refused the pairing, the connection did not complete...): the link's own field (round 13; it
// sets it where the per-bud scan ends without a candidate, src/leaudio/manager.cpp). A reconnect that gave up
// (LeReconnect::GaveUp) is "not found" too (leBudWord: NotFound).
inline bool leBudNotSeen(const LeBudStatus& b) { return b.state == LeBudState::Failed && b.notSeen; }

enum class LeHint : uint8_t {
  None,
  Sides,        // "Left: playing. Right: searching."
  OpenCase,     // "Open the case with the earbuds inside, then tap Connect."
  WifiStopped,  // "Stopped because Wi-Fi was started."
  LowMemory,    // "Not enough memory to play. Close the open book or app."
  Stuck,        // "Bluetooth stopped answering. Restart the device."
};

inline LeHint leStatusHint(const LeLinkStatus& st, const LeLine line) {
  if (st.stuck) return LeHint::Stuck;
  switch (line) {
    case LeLine::Connected:
    case LeLine::ConnectedLeft:
    case LeLine::ConnectedRight:
      if (st.startRefused[0] && !g_leRefusalRetry.load()) return LeHint::LowMemory;
      return st.single ? LeHint::None : LeHint::Sides;
    case LeLine::Looking:
    case LeLine::Connecting:
    case LeLine::Reconnecting:
      return st.single ? LeHint::None : LeHint::Sides;
    case LeLine::Lost:
      return LeHint::OpenCase;
    case LeLine::Failed:
      return st.lowMemory ? LeHint::LowMemory : LeHint::OpenCase;
    case LeLine::NotConnected:
      return st.wifiStopped ? LeHint::WifiStopped : LeHint::None;
    case LeLine::Unavailable:
    case LeLine::WifiOff:
      break;
  }
  return LeHint::None;
}

// What the one Connect / Disconnect row does now.
enum class LeRowAction : uint8_t {
  Connect,     // nothing connected or being tried
  Cancel,      // looking or connecting, nothing connected yet: stop it
  Disconnect,  // an earbud is connected
};

inline LeRowAction leRowAction(const LeLine line) {
  switch (line) {
    case LeLine::Connected:
    case LeLine::ConnectedLeft:
    case LeLine::ConnectedRight:
      return LeRowAction::Disconnect;
    case LeLine::Looking:
    case LeLine::Connecting:
    case LeLine::Reconnecting:
      return LeRowAction::Cancel;
    default:
      return LeRowAction::Connect;
  }
}

}  // namespace audio
