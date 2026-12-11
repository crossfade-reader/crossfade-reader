// Reader (c.9.6, L6): host tests of the device list and the PACS-driven configuration (src/leaudio/lea_select.h).
#include <cstdio>

#include "../../src/leaudio/lea_select.h"

static int g_fail = 0, g_pass = 0;
#define CHECK(c)                                          \
  do {                                                    \
    if (c) {                                              \
      g_pass++;                                           \
    } else {                                              \
      g_fail++;                                           \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
    }                                                     \
  } while (0)

static lsel::Dev dev(uint8_t last, uint32_t lea, bool rsi, bool conn, int8_t rssi, const char* name) {
  lsel::Dev d;
  memset(&d, 0, sizeof(d));
  d.addr[0] = last;
  d.lea = lea;
  d.rsi = rsi;
  d.connectable = conn;
  d.rssi = rssi;
  snprintf(d.name, sizeof(d.name), "%s", name);
  return d;
}

static PacRecord pac(uint16_t freqs, bool hasFreq, uint8_t durs, bool hasDur, uint16_t omin, uint16_t omax, bool hasOct,
                     uint8_t codec = 0x06) {
  PacRecord r;
  memset(&r, 0, sizeof(r));
  r.codec[0] = codec;
  r.cc.has_freq = hasFreq;
  r.cc.freqs = freqs;
  r.cc.has_dur = hasDur;
  r.cc.durs = durs;
  r.cc.has_oct = hasOct;
  r.cc.oct_min = omin;
  r.cc.oct_max = omax;
  return r;
}

int main() {
  // ---- device list ----
  {
    const lsel::Dev devs[] = {
        dev(1, LEA_ASCS | LEA_PACS | LEA_CAS | LEA_CSIS, true, true, -70, "Zen Air Plus-LEA"),  // left bud
        dev(2, LEA_ASCS | LEA_PACS | LEA_CAS | LEA_CSIS, true, true, -50, "Zen Air Plus-LEA"),  // right bud, stronger
        dev(3, LEA_PACS, false, true, -40, "Old speaker"),                                      // PACS only
        dev(4, LEA_CAS, false, true, -80, "Hearing aid"),                                       // CAS
        dev(5, LEA_BASS, false, true, -30, "Broadcast sink"),                                   // not a unicast sink
        dev(6, LEA_ASCS, false, false, -20, "Not connectable"),                                 // advertising only
        dev(7, 0, false, true, -10, "Keyboard"),                                                // not LE Audio
        dev(8, LEA_ASCS | LEA_PACS, false, true, -60, "Speaker"),                               // single device
    };
    lsel::Entry e[8];
    const int n = lsel::build_list(devs, 8, e, 8);
    CHECK(n == 4);  // the pair (once), the speaker, the hearing aid, the old speaker
    CHECK(e[0].rank == 3 && e[0].pair && devs[e[0].dev].addr[0] == 2);  // the pair, by its stronger member
    CHECK(e[1].rank == 3 && !e[1].pair && devs[e[1].dev].addr[0] == 8);
    CHECK(e[2].rank == 2 && devs[e[2].dev].addr[0] == 4);
    CHECK(e[3].rank == 1 && devs[e[3].dev].addr[0] == 3);
    // the list is capped
    CHECK(lsel::build_list(devs, 8, e, 2) == 2);
    // set members only merge under the same name; a member without a name stays its own entry
    const lsel::Dev two[] = {dev(1, LEA_ASCS, true, true, -50, "A"), dev(2, LEA_ASCS, true, true, -40, "B"),
                             dev(3, LEA_ASCS, true, true, -45, "")};
    CHECK(lsel::build_list(two, 3, e, 8) == 3);
    CHECK(lsel::dev_rank(devs[4]) == 0 && lsel::dev_rank(devs[5]) == 0 && lsel::dev_rank(devs[6]) == 0);
  }
  // ---- PACS-driven configuration ----
  {
    // the Zen Air Plus: LC3, 16/24/32/48 kHz, 7.5/10 ms, 26..155 octets
    PacRecord zen = pac((1u << 2) | (1u << 4) | (1u << 5) | (1u << 7), true, 0x03, true, 26, 155, true);
    lsel::CfgChoice c = lsel::choose_config(&zen, 1, 100);
    CHECK(c.why == lsel::CfgWhy::Ok && c.record == 0 && c.oct_min == 26 && c.oct_max == 155);
    CHECK(lsel::choose_config(&zen, 1, 155).why == lsel::CfgWhy::Ok);
    // 16 / 24 kHz only: refused, not guessed
    PacRecord low = pac((1u << 2) | (1u << 4), true, 0x02, true, 30, 60, true);
    CHECK(lsel::choose_config(&low, 1, 100).why == lsel::CfgWhy::No48k);
    // 48 kHz but 7.5 ms only
    PacRecord d75 = pac(1u << 7, true, 0x01, true, 75, 120, true);
    CHECK(lsel::choose_config(&d75, 1, 100).why == lsel::CfgWhy::No10ms);
    // 48 kHz / 10 ms but 90..100 octets: 100 fits, 120 does not
    PacRecord narrow = pac(1u << 7, true, 0x02, true, 90, 100, true);
    CHECK(lsel::choose_config(&narrow, 1, 100).why == lsel::CfgWhy::Ok);
    c = lsel::choose_config(&narrow, 1, 120);
    CHECK(c.why == lsel::CfgWhy::Octets && c.oct_min == 90 && c.oct_max == 100);
    // no duration / no octet LTVs: taken as 10 ms and any size
    PacRecord bare = pac(1u << 7, true, 0, false, 0, 0, false);
    CHECK(lsel::choose_config(&bare, 1, 155).why == lsel::CfgWhy::Ok);
    // no frequency LTV: no 48 kHz promised -> refused
    PacRecord nofreq = pac(0, false, 0x02, true, 0, 0, false);
    CHECK(lsel::choose_config(&nofreq, 1, 100).why == lsel::CfgWhy::No48k);
    // a vendor codec only, or nothing at all
    PacRecord vendor = pac(1u << 7, true, 0x02, true, 0, 0, false, 0xFF);
    CHECK(lsel::choose_config(&vendor, 1, 100).why == lsel::CfgWhy::NoLc3);
    CHECK(lsel::choose_config(nullptr, 0, 100).why == lsel::CfgWhy::NoLc3);
    // several records: the one that fits is used, whatever its place
    PacRecord several[3] = {low, d75, zen};
    c = lsel::choose_config(several, 3, 120);
    CHECK(c.why == lsel::CfgWhy::Ok && c.record == 2);
    // the reason is the furthest any record got
    PacRecord two[2] = {low, d75};
    CHECK(lsel::choose_config(two, 2, 100).why == lsel::CfgWhy::No10ms);
  }
  printf("select_test: %d passed, %d failed\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
