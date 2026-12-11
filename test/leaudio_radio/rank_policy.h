// rank_test.cpp's search policies. Kept apart from the test so the Zen expectations there stay untouched when the
// policy's shape changes (build 6: the "generic" flag became the remembered device's quirk entry).
#pragma once
#include <cstdint>

#include "../../src/leaudio/lea_rank.h"

namespace rank_policy {
// The search for a remembered Zen Air Plus pair.
inline lrank::Policy zen(bool lea_only) { return lrank::Policy{lea_only, lquirk::by_id(lquirk::kZenAirPlus), ""}; }

// Build 6: any other device. None of the Zen's entry applies to it.
inline void more(void (*eq)(const char*, int, int)) {
  static const uint8_t zenAddr[6] = {0x01, 0x00, 0x10, 0x3c, 0x02, 0x00};
  static const uint8_t other[6] = {0x11, 0x22, 0x33, 0x44, 0x55, 0xc6};
  const uint32_t lea = LEA_ASCS | LEA_PACS | LEA_CAS;
  const lrank::Policy any{true, nullptr, "Other Buds"};
  const lrank::Policy anyConsole{false, nullptr, "Other Buds"};
  eq("the quirk table finds the Zen by its address block", lquirk::by_advert(zenAddr, "whatever") == lquirk::by_id(1), 1);
  eq("... and no other device", lquirk::by_advert(other, "Zen-like name") == nullptr, 1);
  {
    lrank::Seen d{true, true, false, false, false, false, 0, other, ""};
    eq("other: its stored address -> 5", lrank::rank(d, any), 5);
  }
  {
    lrank::Seen d{true, false, true, true, false, false, lea, other, "Other Buds"};
    eq("other: RSI resolves with the SIRK read from the first member -> 4", lrank::rank(d, any), 4);
  }
  {
    lrank::Seen d{true, false, true, false, false, false, lea, other, "Other Buds"};
    eq("other: its name with LE Audio data -> 3", lrank::rank(d, any), 3);
    d.name = "Other Buds 2";
    eq("other: another name -> not taken", lrank::rank(d, any), 0);
    d.name = "Other Buds";
    d.lea = 0;
    eq("other: its name without LE Audio data -> not taken", lrank::rank(d, any), 0);
  }
  {
    // A Zen Air Plus nearby while another device is the remembered one: its address block, vendor name and vendor
    // UUID mean nothing to this search (until build 6 they did, and the Zen could be connected as the other's partner).
    lrank::Seen d{true, false, true, false, false, false, lea, zenAddr, "Zen Air Plus-LEA"};
    eq("other chosen: a Zen's LE Audio identity is not taken", lrank::rank(d, any), 0);
    lrank::Seen dir{true, false, false, false, true, false, 0, zenAddr, ""};
    eq("other chosen: a Zen's directed advert is not taken", lrank::rank(dir, any), 0);
    lrank::Seen v{true, false, false, false, false, true, 0, zenAddr, "BLE EF1100"};
    eq("other chosen: the Zen's vendor identity is nothing, also for the console", lrank::rank(v, anyConsole), 0);
  }
  {
    const lrank::Policy none{true, nullptr, ""};
    lrank::Seen d{true, false, true, false, false, false, lea, other, ""};
    eq("nothing remembered, no name: an LE Audio device is not taken by itself", lrank::rank(d, none), 0);
  }
}
}  // namespace rank_policy
