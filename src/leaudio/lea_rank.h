// Which advertiser a search connects to: the rank of one advertiser seen by the extended scan (extscan.cpp
// xscan_best_right). Pure code, host-tested (test/leaudio_radio/rank_test.cpp).
#pragma once

#include <cstdint>
#include <cstring>

#include "lea_decode.h"
#include "lea_quirks.h"

namespace lrank {

// One advertiser as the scan table holds it.
struct Seen {
  bool connectable;
  bool preferred;    // one of the addresses the search was told to take first (the device's stored addresses)
  bool has_rsi;      // a CSIS Resolvable Set Identifier in its adverts
  bool rsi_match;    // ... that resolves with the SIRK the search holds
  bool directed;     // it advertises directed (a bonded device calling its central back: no data, no name)
  bool vendor_uuid;  // a quirk entry's vendor 128-bit UUID in its adverts
  uint32_t lea;      // LEA_* bits from its adverts
  const uint8_t* addr;  // 6 octets, least significant first
  const char* name;
};

// Build 6: what is being looked for. The remembered device's quirk entry (lea_quirks.h; nullptr for every device
// without one) and its advertised name. Until build 6 this was a "generic" flag and the Zen Air Plus's address
// block, vendor name and vendor UUID applied to every search.
struct Policy {
  bool lea_only;               // LE Audio identities only (rank >= 3): the reader's own flow
  const lquirk::Quirk* quirk;  // the remembered device's entry, nullptr: none
  const char* name;            // the remembered device's advertised name ("" none)
};

// 0: not taken.
// 5  a stored address of the device
// 4  its RSI resolves with the SIRK the search holds (read from the set's first member, or a quirk entry's)
// 3  LE Audio data and the remembered device's name (a device without a quirk entry whose private address changes);
//    or, for a quirk entry that says so, LE Audio data from its address block or a directed advert from it
// 2  a quirk entry's vendor identity by name          } never taken by the reader's flow (lea_only):
// 1  its vendor UUID, or its address block alone      } the console's diagnostics
inline int rank(const Seen& d, const Policy& p) {
  if (!d.connectable) return 0;
  const uint32_t sink = LEA_ASCS | LEA_CAS | LEA_PACS;
  const char* name = d.name ? d.name : "";
  const lquirk::Quirk* q = p.quirk;
  const bool block = q && q->rank_by_oui && lquirk::addr_in_block(*q, d.addr);
  int r = 0;
  if (d.preferred) r = 5;
  else if (d.has_rsi && d.rsi_match) r = 4;
  else if (block && (d.lea & sink)) r = 3;
  else if (d.directed && block) r = 3;
  else if (!q && p.name && p.name[0] && (d.lea & sink) && strncmp(name, p.name, 32) == 0) r = 3;
  else if (q && q->vendor_name[0] && name[0] && strstr(name, q->vendor_name)) r = 2;
  else if (q && ((q->has_vendor_uuid && d.vendor_uuid) || block)) r = 1;
  if (p.lea_only && r < 3) return 0;
  return r;
}

}  // namespace lrank
