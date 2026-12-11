// Build 6: the LE Audio devices the reader remembers (several; until build 6 it was one), and the list Settings >
// Audio shows: the remembered ones first, then those heard nearby. Pure code, host-tested
// (test/leaudio_radio/capabilities_test.cpp); manager.cpp keeps the store in NVS (lea_buds/known).
#pragma once

#include <cstdint>
#include <cstring>

namespace lknown {

constexpr int kMax = 4;        // remembered devices
constexpr int kListMax = 12;   // rows of the list (remembered + nearby)
constexpr uint8_t kVersion = 1;

// A Bluetooth address as NimBLE holds it (ble_addr_t: the type, then 6 octets, least significant first).
struct Addr {
  uint8_t type;
  uint8_t val[6];
};
inline bool addr_set(const Addr& a) { return a.val[0] | a.val[1] | a.val[2] | a.val[3] | a.val[4] | a.val[5]; }
inline bool addr_same(const Addr& a, const Addr& b) { return addr_set(a) && memcmp(a.val, b.val, 6) == 0; }

// Everything kept about one device (for a pair: both earbuds).
struct Device {
  uint8_t used;
  uint8_t quirk;          // lea_quirks.h id, 0: none
  uint8_t pair;           // it was listed as a pair (two set members under one name); for the list's wording only
  uint8_t byRank;         // the stored addresses are by set rank and were confirmed by a read
  char name[32];          // its advertised name ("": never seen; a quirk entry's label stands in on the screen)
  Addr chosen;            // the advertiser picked from the list
  uint8_t haveAddr[2];
  Addr addr[2];           // the address each member had last time (index: rank - 1 when by rank)
  uint8_t haveSirk;
  uint8_t sirk[16];       // its set's SIRK once read (least significant octet first)
  uint32_t stamp;         // larger: chosen more recently
};

struct Store {
  uint8_t version;
  int8_t current;  // the chosen device (-1: none)
  uint8_t pad[2];
  Device dev[kMax];
};

inline void reset(Store& s) {
  memset(&s, 0, sizeof(s));
  s.version = kVersion;
  s.current = -1;
}
inline bool valid(const Store& s) {
  if (s.version != kVersion || s.current < -1 || s.current >= kMax) return false;
  return s.current < 0 || s.dev[s.current].used;
}
inline int count(const Store& s) {
  int n = 0;
  for (const Device& d : s.dev) n += d.used ? 1 : 0;
  return n;
}
inline uint32_t next_stamp(const Store& s) {
  uint32_t m = 0;
  for (const Device& d : s.dev)
    if (d.used && d.stamp > m) m = d.stamp;
  return m + 1;
}

// Is this advertiser a device already remembered? By any address it is known under; a device whose address changes
// (a resolvable private address) by its name. Two devices of one model with the same name and private addresses
// cannot be told apart here and count as one.
inline int find(const Store& s, uint8_t quirk, const Addr& a, const char* name) {
  for (int i = 0; i < kMax; i++) {
    const Device& d = s.dev[i];
    if (!d.used) continue;
    if (addr_same(d.chosen, a) || (d.haveAddr[0] && addr_same(d.addr[0], a)) || (d.haveAddr[1] && addr_same(d.addr[1], a)))
      return i;
  }
  for (int i = 0; i < kMax; i++) {
    const Device& d = s.dev[i];
    if (d.used && d.quirk == quirk && name && name[0] && strncmp(d.name, name, sizeof(d.name)) == 0) return i;
  }
  return -1;
}

// A place for a new device: a free one, else the one chosen longest ago that is not the current one. *evicted: that
// device was dropped to make room (its addresses are in *old, so its bonds can be deleted).
inline int place(Store& s, bool* evicted, Device* old) {
  if (evicted) *evicted = false;
  for (int i = 0; i < kMax; i++)
    if (!s.dev[i].used) return i;
  int v = -1;
  for (int i = 0; i < kMax; i++)
    if (i != s.current && (v < 0 || s.dev[i].stamp < s.dev[v].stamp)) v = i;
  if (v < 0) v = 0;
  if (evicted) *evicted = true;
  if (old) *old = s.dev[v];
  memset(&s.dev[v], 0, sizeof(Device));
  return v;
}

// Forget one device: only it goes. The current one forgotten leaves none chosen.
inline void remove(Store& s, int i) {
  if (i < 0 || i >= kMax) return;
  memset(&s.dev[i], 0, sizeof(Device));
  if (s.current == i) s.current = -1;
}

// Is this address one of a remembered device's (the bond store keeps their bonds when it has to drop one)?
inline bool owns(const Device& d, const Addr& a) {
  return d.used && (addr_same(d.chosen, a) || (d.haveAddr[0] && addr_same(d.addr[0], a)) || (d.haveAddr[1] && addr_same(d.addr[1], a)));
}
inline int owner(const Store& s, const Addr& a) {
  for (int i = 0; i < kMax; i++)
    if (owns(s.dev[i], a)) return i;
  return -1;
}

// Which bond the store gives up when it is full and a new device pairs: never one the caller protects (the current
// device's, the page turner's remotes), first one that belongs to no remembered device, then the remembered device
// chosen longest ago. -1: none may go (the caller falls back to the host's own choice).
// keep[i]: bond i is protected. Until build 6 the oldest bond went, whoever's it was.
inline int bond_to_drop(const Store& s, const Addr* bonds, const bool* keep, int n) {
  int best = -1;
  uint32_t bestStamp = 0;
  for (int i = 0; i < n; i++) {
    if (keep[i]) continue;
    const int o = owner(s, bonds[i]);
    if (o == s.current && o >= 0) continue;
    if (o < 0) return i;
    if (best < 0 || s.dev[o].stamp < bestStamp) {
      best = i;
      bestStamp = s.dev[o].stamp;
    }
  }
  return best;
}

// ---------------------------------------------------------------------------------------------
// The list for the screen and the console.
struct Nearby {
  Addr addr;
  char name[32];
  bool pair;
  uint8_t quirk;
};
struct Row {
  char name[32];
  bool pair;
  bool saved;   // remembered
  bool chosen;  // the current device
  bool nearby;  // heard in the last search
  int8_t known;   // index into the store, -1
  int8_t near;    // index into the nearby array, -1
};

// Remembered devices first (the chosen one on top, then the most recently chosen), each marked nearby when the last
// search heard it; then the others heard, in the order given (best first).
inline int build_rows(const Store& s, const Nearby* near, int n, Row* out, int max) {
  int k = 0;
  bool taken[kListMax * 4] = {};
  if (n > (int)sizeof(taken)) n = (int)sizeof(taken);
  int order[kMax], no = 0;
  for (int i = 0; i < kMax; i++)
    if (s.dev[i].used) order[no++] = i;
  for (int a = 1; a < no; a++) {
    const int e = order[a];
    int b = a - 1;
    const auto before = [&](int x, int y) {  // x goes before y
      if ((x == s.current) != (y == s.current)) return x == s.current;
      return s.dev[x].stamp > s.dev[y].stamp;
    };
    while (b >= 0 && before(e, order[b])) {
      order[b + 1] = order[b];
      b--;
    }
    order[b + 1] = e;
  }
  for (int a = 0; a < no && k < max; a++) {
    const Device& d = s.dev[order[a]];
    Row& r = out[k++];
    memset(&r, 0, sizeof(r));
    strncpy(r.name, d.name, sizeof(r.name) - 1);
    r.pair = d.pair;
    r.saved = true;
    r.chosen = order[a] == s.current;
    r.known = (int8_t)order[a];
    r.near = -1;
    for (int j = 0; j < n; j++) {
      if (taken[j]) continue;
      if (find(s, near[j].quirk, near[j].addr, near[j].name) != order[a]) continue;
      taken[j] = true;
      if (r.near < 0) r.near = (int8_t)j;
      r.nearby = true;
      if (near[j].pair) r.pair = true;
      if (!r.name[0]) strncpy(r.name, near[j].name, sizeof(r.name) - 1);
    }
  }
  for (int j = 0; j < n && k < max; j++) {
    if (taken[j]) continue;
    Row& r = out[k++];
    memset(&r, 0, sizeof(r));
    strncpy(r.name, near[j].name, sizeof(r.name) - 1);
    r.pair = near[j].pair;
    r.nearby = true;
    r.known = -1;
    r.near = (int8_t)j;
  }
  return k;
}

}  // namespace lknown
