// Build 6: what the link does differently for one product, and only for it. Everything else comes from what a device
// reports (its adverts, PACS, ASCS, CSIS, VCS). An entry is added when a hardware log proves the need, keyed by
// something the device itself reports before it is connected: the company block of its public address (the IEEE
// assignment, the first three octets) or the start of its advertised name. Pure code, host-tested
// (test/leaudio_radio/rank_test.cpp, capabilities_test.cpp).
//
// The one entry is the Creative Zen Air Plus, the pair every hardware run so far used. Its values are what the code
// did for it before build 6; they are kept so that pair is sent exactly what it was sent then.
#pragma once

#include <cstdint>
#include <cstring>

namespace lquirk {

struct Quirk {
  uint8_t id;         // stored with the remembered device (NVS); never reuse a number
  const char* label;  // for the log; on the screen only until the device's own advertised name has been stored
  // --- keys (either matches) ---
  bool has_oui;
  uint8_t oui[3];           // most significant octet first, as written: 00:02:3c
  const char* name_prefix;  // "" none
  // --- finding it ---
  // Any advertiser in its address block counts as this product: with LE Audio data, or advertising directed, it is
  // an LE Audio identity of the pair (the search's rank 3); without, a low-rank candidate for the console.
  bool rank_by_oui;
  const char* vendor_name;  // a substring of the name of its other, non-LE-Audio identity ("" none): console only
  bool has_vendor_uuid;
  uint8_t vendor_uuid[16];  // that identity's 128-bit service UUID, as in the advert
  // No SIRK is built in: a set's SIRK is its own secret. It is read from the first member once the link is encrypted
  // and kept with the remembered device (lea_known.h); until then its members are found by the keys above.
  // --- connecting it ---
  uint8_t first_rank;   // the set member connected first and given CIS 1 (1: the left one); 0: whichever answers
  bool always_pair;     // its partner is looked for even when its CSIS rank could not be read
  bool legacy_identity_unsecured;  // a connection made through legacy advertising is its vendor identity: never paired
  bool config_without_pac;         // LC3 48 kHz / 10 ms is asked for even when no PAC record offering it was read
};

inline constexpr Quirk kTable[] = {
    {1,
     "Zen Air Plus",
     true,
     {0x00, 0x02, 0x3c},
     "",
     true,
     "EF1100",
     true,
     {0x19, 0xfe, 0x1b, 0x3d, 0x4c, 0x5b, 0x36, 0xb8, 0x40, 0x43, 0xc0, 0x9d, 0xdc, 0x76, 0x09, 0x9e},
     1,
     true,
     true,
     true},
};
inline constexpr int kCount = sizeof(kTable) / sizeof(kTable[0]);
inline constexpr uint8_t kZenAirPlus = 1;

inline const Quirk* by_id(uint8_t id) {
  for (const Quirk& q : kTable)
    if (q.id == id) return &q;
  return nullptr;
}

// addr: 6 octets, least significant first (as NimBLE and the scan table hold it).
inline bool addr_in_block(const Quirk& q, const uint8_t* addr) {
  return q.has_oui && addr && addr[5] == q.oui[0] && addr[4] == q.oui[1] && addr[3] == q.oui[2];
}

// The entry for an advertiser, nullptr for none (every other device).
inline const Quirk* by_advert(const uint8_t* addr, const char* name) {
  for (const Quirk& q : kTable) {
    if (addr_in_block(q, addr)) return &q;
    if (q.name_prefix[0] && name && strncmp(name, q.name_prefix, strlen(q.name_prefix)) == 0) return &q;
  }
  return nullptr;
}

}  // namespace lquirk
