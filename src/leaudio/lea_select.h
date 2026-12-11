// Reader (c.9.6, L6): choosing an LE Audio device by what it advertises, and its codec configuration by its own PACS.
// Pure code, host-tested (test/leaudio_radio/select_test.cpp).
//  - build_list(): the device list for Settings > Audio from extended-scan results. A unicast LE Audio sink is known by
//    its service data / UUIDs (ASCS, CAS, PACS), never by a vendor's name, address prefix or SIRK. Two members of a
//    coordinated set (CSIS RSI in their adverts) with the same name are one entry, marked "pair".
//  - choose_config(): 48 kHz / 10 ms LC3 at the octets the reader sends (LEA OCT), or a reason to refuse.
#pragma once

#include <cstdint>
#include <cstring>

#include "lea_decode.h"

namespace lsel {

struct Dev {
  uint8_t addr[6];
  uint8_t addr_type;
  uint32_t lea;  // LEA_* flags from its adverts (lea_decode.h)
  bool rsi;      // a CSIS Resolvable Set Identifier: a member of a coordinated set
  bool connectable;
  int8_t rssi;
  char name[32];
};

struct Entry {
  int dev;    // index into the Dev array
  int rank;   // 3 ASCS (announces audio sinks), 2 CAS, 1 PACS only
  bool pair;  // two set members seen under one name
};

// 0: not a unicast LE Audio sink (or not connectable).
inline int dev_rank(const Dev& d) {
  if (!d.connectable) return 0;
  if (d.lea & LEA_ASCS) return 3;
  if (d.lea & LEA_CAS) return 2;
  if (d.lea & LEA_PACS) return 1;
  return 0;
}

// The list, best first (rank, then signal); at most max entries. Returns the count.
inline int build_list(const Dev* devs, int n, Entry* out, int max) {
  int k = 0;
  for (int i = 0; i < n; i++) {
    const int r = dev_rank(devs[i]);
    if (!r) continue;
    // a second member of a set already listed under the same name: one entry, the stronger signal
    int same = -1;
    if (devs[i].rsi && devs[i].name[0]) {
      for (int j = 0; j < k; j++) {
        const Dev& o = devs[out[j].dev];
        if (o.rsi && strncmp(o.name, devs[i].name, sizeof(o.name)) == 0) {
          same = j;
          break;
        }
      }
    }
    if (same >= 0) {
      out[same].pair = true;
      if (devs[i].rssi > devs[out[same].dev].rssi) out[same].dev = i;
      if (r > out[same].rank) out[same].rank = r;
      continue;
    }
    if (k < max) out[k++] = Entry{i, r, false};
  }
  // insertion sort: rank desc, then rssi desc
  for (int a = 1; a < k; a++) {
    Entry e = out[a];
    int b = a - 1;
    while (b >= 0 && (out[b].rank < e.rank || (out[b].rank == e.rank && devs[out[b].dev].rssi < devs[e.dev].rssi))) {
      out[b + 1] = out[b];
      b--;
    }
    out[b + 1] = e;
  }
  return k;
}

enum class CfgWhy : uint8_t { Ok, NoLc3, No48k, No10ms, Octets };

inline const char* cfg_why_text(CfgWhy w) {
  switch (w) {
    case CfgWhy::Ok:
      return "ok";
    case CfgWhy::NoLc3:
      return "it offers no LC3 sink configuration";
    case CfgWhy::No48k:
      return "it does not take 48 kHz";
    case CfgWhy::No10ms:
      return "it does not take 10 ms frames";
    case CfgWhy::Octets:
      return "it does not take this frame size (LEA OCT)";
  }
  return "?";
}

struct CfgChoice {
  CfgWhy why;
  int record;                 // the PAC record used (Ok), -1 otherwise
  uint16_t oct_min, oct_max;  // the closest record's octet range (0 when not given)
};

// The reader sends 48 kHz LC3 in 10 ms frames of want_octets octets. A record must list 48 kHz and 10 ms (a record
// without a frame-duration LTV counts as 10 ms) and, when it gives one, an octet range containing want_octets.
// The reason given is the furthest any record got.
inline CfgChoice choose_config(const PacRecord* recs, int n, int want_octets) {
  CfgChoice c{CfgWhy::NoLc3, -1, 0, 0};
  int best = 0;  // 1 LC3, 2 + 48 kHz, 3 + 10 ms
  for (int i = 0; i < n; i++) {
    const PacRecord& r = recs[i];
    if (r.codec[0] != 0x06) continue;
    int got = 1;
    if (r.cc.has_freq && (r.cc.freqs & (1u << 7))) got = 2;
    if (got == 2 && (!r.cc.has_dur || (r.cc.durs & 0x02))) got = 3;
    const bool octOk = !r.cc.has_oct || (want_octets >= r.cc.oct_min && want_octets <= r.cc.oct_max);
    if (got == 3 && octOk)
      return CfgChoice{CfgWhy::Ok, i, r.cc.has_oct ? r.cc.oct_min : (uint16_t)0,
                       r.cc.has_oct ? r.cc.oct_max : (uint16_t)0};
    if (got > best || (got == 3 && best == 3)) {
      best = got;
      c.why = got == 1 ? CfgWhy::No48k : got == 2 ? CfgWhy::No10ms : CfgWhy::Octets;
      c.oct_min = r.cc.has_oct ? r.cc.oct_min : 0;
      c.oct_max = r.cc.has_oct ? r.cc.oct_max : 0;
    }
  }
  return c;
}

}  // namespace lsel
