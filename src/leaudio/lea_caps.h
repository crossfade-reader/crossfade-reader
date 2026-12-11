// Build 6: what the link does with a device, decided from what the device reports instead of from what the one test
// pair happened to be. Pure code, host-tested (test/leaudio_radio/capabilities_test.cpp).
//   - which stereo channel a device plays: its Sink Audio Locations (PACS), not its place in the set
//   - volume without a Volume Control Service: a software gain that starts low
//   - the Audio_Channel_Allocation a Config Codec carries
//   - a coordinated-set member's partner: how it is looked for, or why it plays alone
//   - why a pairing failed (Just Works is the only method the reader has)
//   - the one-line verdict the first-contact log ends with
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>

#include "lea_decode.h"

namespace lcaps {

// ---------------------------------------------------------------------------------------------
// Audio Location bits (Bluetooth Assigned Numbers, Generic Audio): the ones on the listener's left and right.
constexpr uint32_t kLeftLocations = 0x05451451u;   // FL BL FLC SL TFL TBL TSL BFL FLW LS
constexpr uint32_t kRightLocations = 0x0A8A28A2u;  // FR BR FRC SR TFR TBR TSR BFR FRW RS

// 1 left, 2 right, 0 neither or both. The device's own Sink Audio Locations decide; only when they were not read, or
// name no side, does the CSIS Set Member Rank stand in (1 left, 2 right: what the Zen Air Plus does, not a rule).
inline int side_of(uint32_t sink_loc, bool loc_known, int rank) {
  if (loc_known) {
    const bool l = sink_loc & kLeftLocations, r = sink_loc & kRightLocations;
    if (l && !r) return 1;
    if (r && !l) return 2;
    if (l && r) return 0;  // one device with both sides: it takes whatever one stream it is given
  }
  return rank == 1 ? 1 : rank == 2 ? 2 : 0;
}
// The stereo channel for audio::LeLaneView: 0 left, 1 right, -1 the lane's own.
inline int channel_of(uint32_t sink_loc, bool loc_known, int rank) { return side_of(sink_loc, loc_known, rank) - 1; }
// Both a left and a right location on one device: headphones, a stereo speaker.
inline bool both_sides(uint32_t sink_loc, bool loc_known) {
  return loc_known && (sink_loc & kLeftLocations) && (sink_loc & kRightLocations);
}

// ---------------------------------------------------------------------------------------------
// Volume in software, for a device without a Volume Control Service. The player's volume arrives as it would be
// written to VCS (0..255); the PCM is scaled by (v / 255)^2 before it is encoded. 255 is unity, and the first value a
// connection gets (40 at most, audio::le::kFirstVolumeMax) is 32 dB down: nothing reaches such a device at full level
// before the listener has turned it up.
inline int32_t soft_gain_q15(int vcs) {
  const int32_t v = vcs < 0 ? 0 : vcs > 255 ? 255 : vcs;
  return (v * v * 32768 + 32512) / 65025;
}

// ---------------------------------------------------------------------------------------------
// Config Codec's Audio_Channel_Allocation for the one stream a device gets.
struct AllocPlan {
  bool send;          // false: no allocation LTV (BAP: a single channel with no location, the device renders it itself)
  uint32_t alloc;     // when sent
  bool has_fallback;  // refused: once more with fallback_alloc
  uint32_t fallback_alloc;
};
// A device on one side (an earbud) is given its own location, as the Zen Air Plus always was. A device with both
// sides or none (headphones, a speaker) gets the one mono stream without a location, so it is not played into one ear
// only; if it refuses that, its first location.
inline AllocPlan alloc_plan(uint32_t sink_loc, bool loc_known) {
  const uint32_t first = choose_alloc(0, sink_loc, loc_known);
  if (loc_known && (sink_loc == 0 || both_sides(sink_loc, true))) return AllocPlan{false, 0, true, first};
  return AllocPlan{true, first, false, 0};
}

// ---------------------------------------------------------------------------------------------
// A coordinated-set member's partner.
enum class Partner : uint8_t {
  None,     // not a set member: one device
  ByRsi,    // the SIRK is known: the partner's RSI resolves with it
  ByName,   // no usable SIRK: the same advertised name with LE Audio data
  Unknown,  // no SIRK and no name: it cannot be identified, the member plays alone
};
enum class Sirk : uint8_t {
  Absent,      // no SIRK characteristic, or not readable
  Plain,       // read as plain text
  Decrypted,   // read encrypted, decrypted with the link's key (lea_csis.h)
  NoKey,       // read encrypted, and no link key to decrypt it with (the link is not paired)
};
struct PartnerIn {
  bool set_member;  // a CSIS Set Member Rank was read, or its quirk entry says it is one of a pair
  Sirk sirk;
  bool sirk_known;  // a key is held (read now, from the cache, or a quirk entry's)
  bool name_known;  // the device's advertised name is known
};
inline Partner partner_plan(const PartnerIn& in) {
  if (!in.set_member) return Partner::None;
  if (in.sirk_known) return Partner::ByRsi;
  return in.name_known ? Partner::ByName : Partner::Unknown;
}
// The log's words for it.
inline const char* partner_text(const PartnerIn& in) {
  switch (partner_plan(in)) {
    case Partner::None:
      return "not a member of a coordinated set: it plays as one device";
    case Partner::ByRsi:
      return in.sirk == Sirk::Decrypted ? "a set member: its partner is found by its RSI (SIRK read encrypted, decrypted with the link's key)"
                                        : "a set member: its partner is found by its RSI";
    case Partner::ByName:
      return in.sirk == Sirk::NoKey ? "a set member, but its SIRK is encrypted and there is no link key to decrypt it with: its partner is "
                                      "looked for by the same name instead"
                                    : "a set member, but no SIRK could be read: its partner is looked for by the same name instead";
    case Partner::Unknown:
      break;
  }
  return in.sirk == Sirk::NoKey ? "a set member, but its SIRK is encrypted with no link key to decrypt it and it has no name: its partner "
                                  "cannot be identified, it plays alone"
                                : "a set member, but it has no readable SIRK and no name: its partner cannot be identified, it plays alone";
}

// ---------------------------------------------------------------------------------------------
// Why a pairing failed. status: the host's pairing-complete status (0 ok, 0x400 + an SMP reason of ours, 0x500 + one
// the device sent). The reader pairs with Just Works only: it has no keys to type a passkey with and shows none.
enum class PairFail : uint8_t { None, Passkey, NotPairable, Other };
inline PairFail pair_fail(int status) {
  if (status == 0) return PairFail::None;
  const int reason = status >= 0x500 && status < 0x600 ? status - 0x500 : status >= 0x400 && status < 0x500 ? status - 0x400 : -1;
  switch (reason) {
    case 0x01:  // Passkey Entry Failed
    case 0x02:  // OOB Not Available
    case 0x03:  // Authentication Requirements (it wants more than Just Works gives)
      return PairFail::Passkey;
    case 0x05:  // Pairing Not Supported (not in pairing mode)
      return PairFail::NotPairable;
    default:
      return PairFail::Other;
  }
}

// ---------------------------------------------------------------------------------------------
// The line a first full probe ends with: how this device will be played, or why not.
struct VerdictIn {
  int sink_ases;       // Sink ASEs found
  bool has_cp;         // ASE Control Point found
  int cfg_why;         // lsel::CfgWhy as a number (0: a PAC record offers 48 kHz / 10 ms at this frame size)
  const char* cfg_why_text;
  bool lenient;        // its quirk entry configures it even without such a record
  uint32_t sink_loc;
  bool loc_known;
  int rank;            // CSIS Set Member Rank, 0 none
  int set_size;        // CSIS Coordinated Set Size, 0 not read
  bool has_vcs;
};
inline void verdict(char* out, size_t cap, const VerdictIn& v) {
  if (!v.sink_ases || !v.has_cp) {
    snprintf(out, cap, "cannot play: no LE Audio sink over GATT (%s)", !v.sink_ases ? "no Sink ASE" : "no ASE Control Point");
    return;
  }
  if (v.cfg_why && !v.lenient) {
    snprintf(out, cap, "refused: %s (the reader sends LC3 at 48 kHz in 10 ms frames only)", v.cfg_why_text ? v.cfg_why_text : "?");
    return;
  }
  const int side = side_of(v.sink_loc, v.loc_known, v.rank);
  const char* vol = v.has_vcs ? "volume through its Volume Control Service" : "no Volume Control Service: volume in software, starting low";
  if (v.rank >= 1)
    snprintf(out, cap, "will play as: the %s of a set of %d (stereo once its partner has joined, the mono mix until then)%s; %s",
             side == 1 ? "left member" : side == 2 ? "right member" : "member with no side",
             v.set_size ? v.set_size : 2, v.set_size > 2 ? " - only two members are played" : "", vol);
  else
    snprintf(out, cap, "will play as: one device, mono mix%s; %s",
             both_sides(v.sink_loc, v.loc_known) ? " (it has a left and a right side: stereo on one connection is not built)" : "", vol);
}

}  // namespace lcaps
