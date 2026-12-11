// 6h: the earbud link-quality line for /audio-link.txt (src/leaudio/link_log_pure.h).
#include <cstdio>
#include <cstring>

#include "../../src/leaudio/link_log_pure.h"

using namespace leaudio;

static int g_checks = 0, g_fail = 0;
#define CHECK(c)                                                    \
  do {                                                              \
    g_checks++;                                                     \
    if (!(c)) {                                                     \
      g_fail++;                                                     \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);           \
    }                                                               \
  } while (0)
#define CHECK_STR(a, b)                                             \
  do {                                                              \
    g_checks++;                                                     \
    if (strcmp((a), (b)) != 0) {                                    \
      g_fail++;                                                     \
      printf("FAIL %s:%d:\n  got  \"%s\"\n  want \"%s\"\n", __FILE__, __LINE__, (a), (b)); \
    }                                                               \
  } while (0)

int main() {
  char buf[400];

  // An empty window: nothing streamed on either side.
  LinkWindow w;
  w.clear();
  CHECK(!link_window_full(w));
  link_window_text(buf, sizeof(buf), w);
  CHECK_STR(buf, "L - || R -");

  // Ten clean seconds on both sides: 100 payloads a second, all acknowledged first time.
  for (int s = 0; s < kLinkLogWindowS; s++) {
    CHECK(!link_window_full(w));
    link_add(w.lane[0], 100, 100, 0, 0, 0, 100, 0, 0, -50 * 100, 100, -52);
    link_add(w.lane[1], 100, 100, 0, 0, 0, 100, 0, 0, -60 * 100, 100, -63);
  }
  CHECK(link_window_full(w));
  link_window_text(buf, sizeof(buf), w);
  CHECK_STR(buf, "L sent 1000 first 1000 resent 0 lost 0 late 0 | replies 1000 bad 0 none 0 | rssi -50 min -52 || "
                 "R sent 1000 first 1000 resent 0 lost 0 late 0 | replies 1000 bad 0 none 0 | rssi -60 min -63");

  // A poor window: repeats, losses, missed replies; the weakest reply is kept across seconds, the average is of all.
  w.clear();
  link_add(w.lane[0], 100, 60, 30, 10, 2, 150, 20, 40, -80 * 150, 150, -88);
  link_add(w.lane[0], 100, 90, 10, 0, 0, 110, 0, 5, -70 * 110, 110, -75);
  link_window_text(buf, sizeof(buf), w);
  CHECK_STR(buf, "L sent 200 first 150 resent 40 lost 10 in 1 s worst 10 late 2 | replies 260 bad 20 none 45 | rssi -75 min -88 || R -");
  CHECK(!link_window_full(w));

  // One side only, and it becomes full on its own (one earbud playing).
  w.clear();
  for (int s = 0; s < kLinkLogWindowS; s++) link_add(w.lane[1], 100, 99, 1, 0, 0, 101, 0, 0, -40 * 101, 101, -44);
  CHECK(link_window_full(w));
  link_window_text(buf, sizeof(buf), w);
  CHECK_STR(buf, "L - || R sent 1000 first 990 resent 10 lost 0 late 0 | replies 1010 bad 0 none 0 | rssi -40 min -44");

  // A second with no reply heard at all: no signal figure, and the caller's rssi_min is not taken.
  w.clear();
  link_add(w.lane[0], 100, 0, 0, 100, 0, 0, 0, 600, 0, 0, 0);
  CHECK(w.lane[0].rssi_min == 127);
  link_window_text(buf, sizeof(buf), w);
  CHECK_STR(buf, "L sent 100 first 0 resent 0 lost 100 in 1 s worst 100 late 0 | replies 0 bad 0 none 600 | rssi - || R -");

  // Transmit power levels in dBm (esp_power_level_t).
  CHECK(link_txpwr_dbm(0) == -24);
  CHECK(link_txpwr_dbm(8) == 0);
  CHECK(link_txpwr_dbm(11) == 9);
  CHECK(link_txpwr_dbm(14) == 18);
  CHECK(link_txpwr_dbm(15) == 20);
  CHECK(link_txpwr_dbm(40) == 20);
  CHECK(link_txpwr_dbm(-3) == -24);

  // The date and time ahead of a line: 20 bytes when the clock is set, nothing when it is not, never overrun.
  char stamp[kLinkStampBytes + 4];
  CHECK(link_stamp(stamp, sizeof(stamp), true, 2026, 12, 6, 9, 5, 7) == kLinkStampBytes);
  CHECK_STR(stamp, "2026-12-06 09:05:07 ");
  CHECK(link_stamp(stamp, sizeof(stamp), false, 2026, 12, 6, 9, 5, 7) == 0);
  CHECK_STR(stamp, "");
  char tiny[8];
  CHECK(link_stamp(tiny, sizeof(tiny), true, 2026, 12, 6, 9, 5, 7) == 7);
  CHECK(strlen(tiny) == 7);

  // The longest line fits the log's 320-byte link line with its prefix ("[LINK] 4294967.295 " is 19 bytes, and the
  // date and time 20 more).
  w.clear();
  for (int s = 0; s < kLinkLogWindowS; s++) {
    link_add(w.lane[0], 100, 100, 100, 100, 100, 600, 600, 600, -100 * 600, 600, -128);
    link_add(w.lane[1], 100, 100, 100, 100, 100, 600, 600, 600, -100 * 600, 600, -128);
  }
  int n = link_window_text(buf, sizeof(buf), w);
  CHECK(n == (int)strlen(buf));
  CHECK(n + 19 + kLinkStampBytes + 1 < 320);

  // A small buffer: cut short, terminated, never overrun.
  char small[24];
  memset(small, 'x', sizeof(small));
  n = link_window_text(small, 16, w);
  CHECK(n <= 15);
  CHECK(strlen(small) <= 15);
  CHECK(small[16] == 'x');

  // The card file starts afresh only when the next line would pass the limit.
  CHECK(!link_log_rotates(0, 180));
  CHECK(!link_log_rotates(kLinkLogMaxBytes - 180, 180));
  CHECK(link_log_rotates(kLinkLogMaxBytes - 179, 180));
  CHECK(link_log_rotates(kLinkLogMaxBytes + 5000, 1));

  printf("link_log_test: %d checks, %d failed\n", g_checks, g_fail);
  return g_fail ? 1 : 0;
}
