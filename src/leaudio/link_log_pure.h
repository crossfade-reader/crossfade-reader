#pragma once
// 6h: the earbud link's quality, one line every kLinkLogWindowS seconds of streaming, for /audio-link.txt on the card
// (audio::log::link). Outdoors with the reader in a pocket the sound crackles without any earbud dropping, and the
// figures that show it (replies missed, payloads resent or given up, signal strength) only went to USB serial.
// This file only adds up what the stream's one-second summary (cis.cpp sum_lane) has already counted and words the
// line; it reads nothing from the radio and changes nothing that is sent. Pure: host-tested in test/leaudio_radio.
#include <cstdint>
#include <cstdio>

namespace leaudio {

constexpr int kLinkLogWindowS = 10;

// One earbud (one CIS), one window.
struct LinkLane {
  uint32_t secs;      // one-second summaries added
  uint32_t sent;      // LC3 payloads handed to the radio
  uint32_t first;     // ... acknowledged at the first try
  uint32_t resent;    // ... acknowledged only after one or more repeats
  uint32_t lost;      // ... given up (flushed): the earbud never acknowledged them, a gap in the sound
  uint32_t lost_secs; // 6j: one-second summaries with any lost payload (how the loss was spread over the window)
  uint32_t lost_worst;// 6j: the most payloads lost in one of those seconds (100 a second are sent)
  uint32_t missing;   // payloads the encoder did not have ready in time (the reader's side, not the radio)
  uint32_t rx_ok;     // earbud replies received
  uint32_t rx_bad;    // ... received damaged (CRC)
  uint32_t rx_none;   // ... not heard at all
  int32_t rssi_sum;   // of the replies received, as the radio reports it
  uint32_t rssi_n;
  int8_t rssi_min;    // weakest reply of the window
};

struct LinkWindow {
  LinkLane lane[2];
  void clear() {
    for (auto &l : lane) {
      l = LinkLane{};
      l.rssi_min = 127;
    }
  }
};

// One second of one lane. rssi_min is ignored when rssi_n is 0.
inline void link_add(LinkLane &l, uint32_t sent, uint32_t first, uint32_t resent, uint32_t lost, uint32_t missing,
                     uint32_t rx_ok, uint32_t rx_bad, uint32_t rx_none, int32_t rssi_sum, uint32_t rssi_n, int8_t rssi_min) {
  l.secs++;
  l.sent += sent;
  l.first += first;
  l.resent += resent;
  l.lost += lost;
  if (lost) {
    l.lost_secs++;
    if (lost > l.lost_worst) l.lost_worst = lost;
  }
  l.missing += missing;
  l.rx_ok += rx_ok;
  l.rx_bad += rx_bad;
  l.rx_none += rx_none;
  if (rssi_n) {
    l.rssi_sum += rssi_sum;
    l.rssi_n += rssi_n;
    if (rssi_min < l.rssi_min) l.rssi_min = rssi_min;
  }
}

// True once either lane has a full window.
inline bool link_window_full(const LinkWindow &w) {
  return w.lane[0].secs >= (uint32_t)kLinkLogWindowS || w.lane[1].secs >= (uint32_t)kLinkLogWindowS;
}

inline int link_lane_text(char *out, int cap, char side, const LinkLane &l) {
  if (cap <= 0) return 0;
  int n;
  // 6j: with loss, how it was spread: "lost 308 in 4 s worst 120" (seconds with any loss, the worst second's count).
  char spread[40] = "";
  if (l.lost) snprintf(spread, sizeof(spread), " in %lu s worst %lu", (unsigned long)l.lost_secs, (unsigned long)l.lost_worst);
  if (!l.secs) n = snprintf(out, cap, "%c -", side);
  else if (!l.rssi_n)
    n = snprintf(out, cap, "%c sent %lu first %lu resent %lu lost %lu%s late %lu | replies %lu bad %lu none %lu | rssi -", side,
                 (unsigned long)l.sent, (unsigned long)l.first, (unsigned long)l.resent, (unsigned long)l.lost, spread,
                 (unsigned long)l.missing, (unsigned long)l.rx_ok, (unsigned long)l.rx_bad, (unsigned long)l.rx_none);
  else
    n = snprintf(out, cap, "%c sent %lu first %lu resent %lu lost %lu%s late %lu | replies %lu bad %lu none %lu | rssi %ld min %d",
                 side, (unsigned long)l.sent, (unsigned long)l.first, (unsigned long)l.resent, (unsigned long)l.lost, spread,
                 (unsigned long)l.missing, (unsigned long)l.rx_ok, (unsigned long)l.rx_bad, (unsigned long)l.rx_none,
                 (long)(l.rssi_sum / (int32_t)l.rssi_n), (int)l.rssi_min);
  if (n < 0) n = 0;
  return n >= cap ? cap - 1 : n;
}

// "L ... || R ..." (no time, no newline: the log adds both). Returns the length written.
inline int link_window_text(char *out, int cap, const LinkWindow &w) {
  int n = link_lane_text(out, cap, 'L', w.lane[0]);
  if (n < cap - 4) {
    n += snprintf(out + n, cap - n, " || ");
    if (n > cap - 1) n = cap - 1;
  }
  n += link_lane_text(out + n, cap - n, 'R', w.lane[1]);
  return n;
}

// The controller's transmit power level (esp_power_level_t: 0 = -24 dBm, 3 dB a step, 15 = +20 dBm) in dBm.
inline int link_txpwr_dbm(int level) {
  if (level < 0) level = 0;
  if (level >= 15) return 20;
  return -24 + 3 * level;
}

// The wall clock ahead of a line, when the reader has the time: "2026-12-06 11:32:10 " (20 bytes), else nothing.
constexpr int kLinkStampBytes = 20;
inline int link_stamp(char *out, int cap, bool have, int year, int month, int day, int hour, int minute, int second) {
  if (cap <= 0) return 0;
  out[0] = 0;
  if (!have) return 0;
  const int n = snprintf(out, cap, "%04d-%02d-%02d %02d:%02d:%02d ", year, month, day, hour, minute, second);
  if (n < 0) return 0;
  return n >= cap ? cap - 1 : n;
}

// The card file: when the line about to be written must go to a fresh file (the full one becomes the ".1" copy).
constexpr uint32_t kLinkLogMaxBytes = 256 * 1024;
inline bool link_log_rotates(uint64_t file_bytes, uint32_t add_bytes) { return file_bytes + add_bytes > kLinkLogMaxBytes; }

}  // namespace leaudio
