// Build 6: what the link decides from a device's own report (src/leaudio/lea_caps.h, lea_csis.h, lea_known.h,
// lea_quirks.h). Pure code; the GATT side of the same decisions is in device_sequence_test.cpp.
#include <cstdio>
#include <cstring>

#include "../../src/leaudio/cis_pure.h"
#include "../../src/leaudio/lea_caps.h"
#include "../../src/leaudio/lea_csis.h"
#include "../../src/leaudio/lea_known.h"
#include "../../src/leaudio/lea_quirks.h"
#include "../../src/leaudio/lea_select.h"

static int s_pass = 0, s_fail = 0;
#define CHECK(c)                                        \
  do {                                                  \
    if (c) s_pass++;                                    \
    else {                                              \
      s_fail++;                                         \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
    }                                                   \
  } while (0)

static void hex(const char* h, uint8_t* out, size_t n) {
  for (size_t i = 0; i < n; i++) {
    unsigned v = 0;
    sscanf(h + 2 * i, "%2x", &v);
    out[i] = (uint8_t)v;
  }
}
static bool is(const uint8_t* got, const char* want_hex, size_t n) {
  uint8_t w[64];
  hex(want_hex, w, n);
  return memcmp(got, w, n) == 0;
}
static lknown::Addr addr(uint8_t last, uint8_t type = 0) { return lknown::Addr{type, {last, 0x22, 0x33, 0x44, 0x55, 0x66}}; }

int main() {
  // ---- AES-CMAC (RFC 4493 section 4 examples) ----
  {
    uint8_t k[16], m[64], mac[16];
    hex("2b7e151628aed2a6abf7158809cf4f3c", k, 16);
    lcsis::aes_cmac(k, m, 0, mac);
    CHECK(is(mac, "bb1d6929e95937287fa37d129b756746", 16));
    hex("6bc1bee22e409f96e93d7e117393172a", m, 16);
    lcsis::aes_cmac(k, m, 16, mac);
    CHECK(is(mac, "070a16b46b4d4144f79bdd9dd04a287c", 16));
    hex("6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e5130c81c46a35ce411", m, 40);
    lcsis::aes_cmac(k, m, 40, mac);
    CHECK(is(mac, "dfa66747de9ae63030ca32611497c827", 16));
    hex("6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e5130c81c46a35ce411e5fbc1191a0a52eff69f2445df4f9b17ad2b417be66c3710", m, 64);
    lcsis::aes_cmac(k, m, 64, mac);
    CHECK(is(mac, "51f0bebf7e3b9d92fc49741779363cfe", 16));
  }
  // ---- CSIS 1.0.1 Appendix A.2: the encrypted SIRK ----
  {
    uint8_t salt[16], ltk[16], mask[16], sirk[16], enc[16], back[16];
    lcsis::s1((const uint8_t*)"SIRKenc", 7, salt);
    CHECK(is(salt, "6901983f18149e823c7d133a7d774572", 16));
    hex("676e1b9bd448696f061ec6223ce5ced9", ltk, 16);
    lcsis::k1(ltk, salt, (const uint8_t*)"csis", 4, mask);
    CHECK(is(mask, "5277453cc094d982b0e8ee532f2d1f8b", 16));
    hex("457d7d0921a1fd22cecd8c86dd72cccd", sirk, 16);
    lcsis::sef_mso(ltk, sirk, enc);
    CHECK(is(enc, "170a3835e13524a07e2562d5f25fd346", 16));
    lcsis::sef_mso(ltk, enc, back);  // sdf is the same operation
    CHECK(memcmp(back, sirk, 16) == 0);
    // As the firmware holds them: least significant octet first (GATT value, the bond store's LTK)
    uint8_t ltk_le[16], enc_le[16], sirk_le[16];
    for (int i = 0; i < 16; i++) {
      ltk_le[i] = ltk[15 - i];
      enc_le[i] = enc[15 - i];
    }
    lcsis::sirk_decrypt_le(ltk_le, enc_le, sirk_le);
    for (int i = 0; i < 16; i++) CHECK(sirk_le[i] == sirk[15 - i]);
    // ... and the decrypted key resolves the set's RSI (Appendix A.1: prand 69f563 -> hash 1948da)
    const uint8_t rsi[6] = {0xda, 0x48, 0x19, 0x63, 0xf5, 0x69};
    CHECK(csis_rsi_resolves(sirk_le, rsi));
    CHECK(!csis_rsi_resolves(enc_le, rsi));  // the value as read, undecrypted, does not
    // A wrong link key gives a key that resolves nothing
    ltk_le[0] ^= 1;
    lcsis::sirk_decrypt_le(ltk_le, enc_le, sirk_le);
    CHECK(!csis_rsi_resolves(sirk_le, rsi));
  }

  // ---- left / right from the Sink Audio Locations ----
  {
    using lcaps::channel_of;
    using lcaps::side_of;
    CHECK(channel_of(0x1, true, 1) == 0);  // the Zen: FL, rank 1
    CHECK(channel_of(0x2, true, 2) == 1);  // the Zen: FR, rank 2
    // a set whose rank 1 is the right earbud: the location decides (until build 6 the rank did: swapped stereo)
    CHECK(channel_of(0x2, true, 1) == 1);
    CHECK(channel_of(0x1, true, 2) == 0);
    CHECK(side_of(0x2, true, 1) == 2);
    // other left / right locations (side, back, top)
    CHECK(channel_of(0x400, true, 0) == 0);  // SL
    CHECK(channel_of(0x800, true, 0) == 1);  // SR
    CHECK(channel_of(0x10, true, 2) == 0);   // BL
    // locations not read: the rank stands in
    CHECK(channel_of(0, false, 1) == 0);
    CHECK(channel_of(0, false, 2) == 1);
    CHECK(channel_of(0, false, 0) == -1);
    // read, but no side in them (mono, centre): the rank stands in
    CHECK(channel_of(0, true, 2) == 1);
    CHECK(channel_of(0x4, true, 1) == 0);
    CHECK(channel_of(0x4, true, 0) == -1);
    // both sides on one device (headphones): no side
    CHECK(channel_of(0x3, true, 0) == -1);
    CHECK(channel_of(0x3, true, 1) == -1);
    CHECK(lcaps::both_sides(0x3, true) && !lcaps::both_sides(0x1, true) && !lcaps::both_sides(0x3, false));
  }

  // ---- volume in software ----
  {
    using lcaps::soft_gain_q15;
    CHECK(soft_gain_q15(0) == 0);
    CHECK(soft_gain_q15(255) == 32768);  // unity
    CHECK(soft_gain_q15(300) == 32768 && soft_gain_q15(-5) == 0);
    CHECK(soft_gain_q15(40) <= 1036);    // the first volume of a connection: at least 30 dB down
    CHECK(soft_gain_q15(40) > 0);
    bool rising = true;
    for (int v = 1; v <= 255; v++) rising = rising && soft_gain_q15(v) >= soft_gain_q15(v - 1);
    CHECK(rising);
    CHECK(soft_gain_q15(128) > 8000 && soft_gain_q15(128) < 8500);  // half way: a quarter (-12 dB)
  }

  // ---- Config Codec's channel allocation ----
  {
    using lcaps::alloc_plan;
    lcaps::AllocPlan p = alloc_plan(0x1, true);  // the Zen's left earbud
    CHECK(p.send && p.alloc == 0x1 && !p.has_fallback);
    p = alloc_plan(0x2, true);  // its right one
    CHECK(p.send && p.alloc == 0x2 && !p.has_fallback);
    p = alloc_plan(0, false);  // not read: Front Left, as before
    CHECK(p.send && p.alloc == 0x1 && !p.has_fallback);
    p = alloc_plan(0x3, true);  // headphones: mono with no location, then Front Left if refused
    CHECK(!p.send && p.has_fallback && p.fallback_alloc == 0x1);
    p = alloc_plan(0, true);  // a mono speaker (no location)
    CHECK(!p.send && p.has_fallback && p.fallback_alloc == 0x1);
    p = alloc_plan(0xC00, true);  // side left + side right
    CHECK(!p.send && p.has_fallback && p.fallback_alloc == 0x400);
    p = alloc_plan(0x800, true);  // one side only, not a front location
    CHECK(p.send && p.alloc == 0x800);
  }

  // ---- a set member's partner ----
  {
    using lcaps::Partner;
    using lcaps::PartnerIn;
    using lcaps::Sirk;
    CHECK(lcaps::partner_plan(PartnerIn{false, Sirk::Absent, false, true}) == Partner::None);
    CHECK(lcaps::partner_plan(PartnerIn{true, Sirk::Plain, true, true}) == Partner::ByRsi);        // the Zen
    CHECK(lcaps::partner_plan(PartnerIn{true, Sirk::Decrypted, true, true}) == Partner::ByRsi);    // encrypted SIRK, paired link
    CHECK(lcaps::partner_plan(PartnerIn{true, Sirk::NoKey, false, true}) == Partner::ByName);      // ... no key: by name
    CHECK(lcaps::partner_plan(PartnerIn{true, Sirk::Absent, false, true}) == Partner::ByName);
    CHECK(lcaps::partner_plan(PartnerIn{true, Sirk::NoKey, false, false}) == Partner::Unknown);    // plays alone
    CHECK(lcaps::partner_plan(PartnerIn{true, Sirk::Absent, true, false}) == Partner::ByRsi);      // a quirk entry's / cached key
    // the log says why
    CHECK(strstr(lcaps::partner_text(PartnerIn{true, Sirk::NoKey, false, false}), "plays alone"));
    CHECK(strstr(lcaps::partner_text(PartnerIn{true, Sirk::NoKey, false, false}), "encrypted"));
    CHECK(strstr(lcaps::partner_text(PartnerIn{true, Sirk::Absent, false, false}), "plays alone"));
    CHECK(strstr(lcaps::partner_text(PartnerIn{true, Sirk::NoKey, false, true}), "by the same name"));
    CHECK(strstr(lcaps::partner_text(PartnerIn{true, Sirk::Decrypted, true, true}), "decrypted"));
    CHECK(strstr(lcaps::partner_text(PartnerIn{false, Sirk::Absent, false, true}), "one device"));
  }

  // ---- pairing: Just Works only ----
  {
    using lcaps::PairFail;
    CHECK(lcaps::pair_fail(0) == PairFail::None);
    CHECK(lcaps::pair_fail(0x500 + 0x03) == PairFail::Passkey);  // the device: Authentication Requirements
    CHECK(lcaps::pair_fail(0x400 + 0x03) == PairFail::Passkey);  // our side
    CHECK(lcaps::pair_fail(0x500 + 0x01) == PairFail::Passkey);  // Passkey Entry Failed
    CHECK(lcaps::pair_fail(0x500 + 0x02) == PairFail::Passkey);  // OOB Not Available
    CHECK(lcaps::pair_fail(0x500 + 0x05) == PairFail::NotPairable);
    CHECK(lcaps::pair_fail(0x500 + 0x08) == PairFail::Other);
    CHECK(lcaps::pair_fail(13) == PairFail::Other);  // a timeout
  }

  // ---- the codec setting from the device's PAC records ----
  {
    // The Zen Air Plus's Sink PAC (as read on hardware): 48 kHz, 10 ms, up to 155 octets
    static const uint8_t zen[35] = {0x01, 0x06, 0x00, 0x00, 0x00, 0x00, 0x13, 0x03, 0x01, 0xb5, 0x00, 0x02,
                                    0x02, 0x23, 0x02, 0x03, 0x03, 0x05, 0x04, 0x00, 0x00, 0x9b, 0x00, 0x02,
                                    0x05, 0x01, 0x08, 0x03, 0x01, 0x27, 0x00, 0x03, 0x02, 0x27, 0x00};
    PacRecord r[4];
    int declared = 0;
    bool bad = false;
    int n = parse_pac(zen, sizeof(zen), r, 4, &declared, &bad);
    CHECK(n == 1 && !bad);
    CHECK(lsel::choose_config(r, n, 155).why == lsel::CfgWhy::Ok);
    CHECK(lsel::choose_config(r, n, 120).why == lsel::CfgWhy::Ok);
    CHECK(lsel::choose_config(r, n, 100).why == lsel::CfgWhy::Ok);
    // 16 + 24 + 32 kHz only (frequencies 0x0034)
    uint8_t low[35];
    memcpy(low, zen, sizeof(low));
    low[9] = 0x34;
    n = parse_pac(low, sizeof(low), r, 4, &declared, &bad);
    CHECK(lsel::choose_config(r, n, 155).why == lsel::CfgWhy::No48k);
    // 48 kHz, 7.5 ms only
    uint8_t fast[35];
    memcpy(fast, zen, sizeof(fast));
    fast[13] = 0x01;
    n = parse_pac(fast, sizeof(fast), r, 4, &declared, &bad);
    CHECK(lsel::choose_config(r, n, 155).why == lsel::CfgWhy::No10ms);
    // 48 kHz, 10 ms, at most 100 octets (the 48_2 setting): refused at 155, taken at 100 (the session's fallback)
    uint8_t small[35];
    memcpy(small, zen, sizeof(small));
    small[21] = 100;
    n = parse_pac(small, sizeof(small), r, 4, &declared, &bad);
    CHECK(lsel::choose_config(r, n, 155).why == lsel::CfgWhy::Octets);
    CHECK(lsel::choose_config(r, n, 100).why == lsel::CfgWhy::Ok);
    // no record at all
    CHECK(lsel::choose_config(r, 0, 155).why == lsel::CfgWhy::NoLc3);
  }

  // ---- the first-contact verdict ----
  {
    char v[240];
    lcaps::VerdictIn in{2, true, 0, "", true, 0x1, true, 1, 2, true};  // the Zen's left earbud
    lcaps::verdict(v, sizeof(v), in);
    CHECK(strstr(v, "will play as: the left member of a set of 2") && strstr(v, "Volume Control Service"));
    in = lcaps::VerdictIn{1, true, 0, "", false, 0x3, true, 0, 0, false};  // headphones without VCS
    lcaps::verdict(v, sizeof(v), in);
    CHECK(strstr(v, "one device, mono mix") && strstr(v, "stereo on one connection is not built") && strstr(v, "volume in software"));
    in = lcaps::VerdictIn{1, true, (int)lsel::CfgWhy::No48k, lsel::cfg_why_text(lsel::CfgWhy::No48k), false, 0x1, true, 0, 0, true};
    lcaps::verdict(v, sizeof(v), in);
    CHECK(strstr(v, "refused: it does not take 48 kHz"));
    in = lcaps::VerdictIn{0, false, 0, "", false, 0, false, 0, 0, false};  // connectable, but no LE Audio over GATT
    lcaps::verdict(v, sizeof(v), in);
    CHECK(strstr(v, "cannot play: no LE Audio sink"));
    in = lcaps::VerdictIn{1, true, 0, "", false, 0x2, true, 1, 4, true};  // rank 1 is the right one, set of 4
    lcaps::verdict(v, sizeof(v), in);
    CHECK(strstr(v, "the right member of a set of 4") && strstr(v, "only two members"));
  }

  // ---- the quirk table: one entry, used for that product only ----
  {
    CHECK(lquirk::kCount == 1);
    const lquirk::Quirk* z = lquirk::by_id(lquirk::kZenAirPlus);
    CHECK(z && z->first_rank == 1 && z->always_pair && z->legacy_identity_unsecured && z->config_without_pac);
    CHECK(lquirk::by_id(0) == nullptr && lquirk::by_id(2) == nullptr);
    const uint8_t zenL[6] = {0x01, 0x00, 0x10, 0x3c, 0x02, 0x00}, other[6] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06};
    CHECK(lquirk::by_advert(zenL, "Zen Air Plus-LEA") == z);
    CHECK(lquirk::by_advert(zenL, "") == z);
    CHECK(lquirk::by_advert(other, "Zen Air Plus-LEA") == nullptr);  // the key is what the device is, not what it calls itself
    CHECK(lquirk::by_advert(other, "JBL Something") == nullptr);
  }

  // ---- several remembered devices ----
  {
    using namespace lknown;
    Store s;
    reset(s);
    CHECK(valid(s) && count(s) == 0 && s.current == -1);
    auto add = [&](const char* name, uint8_t quirk, uint8_t a) {
      bool ev = false;
      Device old{};
      const int i = place(s, &ev, &old);
      Device& d = s.dev[i];
      d.used = 1;
      d.quirk = quirk;
      strncpy(d.name, name, sizeof(d.name) - 1);
      d.chosen = addr(a);
      d.stamp = next_stamp(s);
      s.current = (int8_t)i;
      return i;
    };
    const int zen = add("Zen Air Plus-LEA", 1, 0x10);
    s.dev[zen].haveAddr[0] = s.dev[zen].haveAddr[1] = 1;
    s.dev[zen].addr[0] = addr(0x10);
    s.dev[zen].addr[1] = addr(0x11);
    const int hp = add("Headphones", 0, 0x20);
    CHECK(count(s) == 2 && s.current == hp);
    // found again by any of its addresses (the pair's other earbud too), or by name when its address changed
    CHECK(find(s, 1, addr(0x11), "") == zen);
    CHECK(find(s, 1, addr(0x10), "whatever") == zen);
    CHECK(find(s, 0, addr(0x99, 1), "Headphones") == hp);
    CHECK(find(s, 0, addr(0x99), "Other") == -1);
    CHECK(find(s, 1, addr(0x99), "Headphones") == -1);  // same name, another product
    // Forget takes only that device
    remove(s, hp);
    CHECK(count(s) == 1 && s.current == -1 && s.dev[zen].used && find(s, 1, addr(0x11), "") == zen);
    CHECK(valid(s));
    // a full store gives up the device chosen longest ago, never the current one
    s.current = (int8_t)zen;
    const int b = add("B", 0, 0x30), c = add("C", 0, 0x40), d = add("D", 0, 0x50);
    CHECK(count(s) == 4 && s.current == d);
    (void)b;
    (void)c;
    s.current = (int8_t)zen;  // the Zen chosen again: it is the oldest by stamp, and the current one
    bool ev = false;
    Device old{};
    const int e = place(s, &ev, &old);
    CHECK(ev && e != zen && strcmp(old.name, "B") == 0);  // B, the oldest of the others, went
    CHECK(s.dev[zen].used);
    s.dev[e].used = 1;
    strcpy(s.dev[e].name, "E");
    s.dev[e].chosen = addr(0x60);
    s.dev[e].stamp = next_stamp(s);

    // which bond goes when the bond store is full: a stranger's first, then the device chosen longest ago; never
    // the current device's, never a protected one (the page turner's)
    {
      const Addr bonds[4] = {addr(0x10), addr(0x11), addr(0x77), addr(0x40)};  // Zen L, Zen R, page turner, C
      bool keep[4] = {false, false, true, false};
      CHECK(bond_to_drop(s, bonds, keep, 4) == 3);  // C's (the Zen is current, 0x77 is protected)
      const Addr bonds2[4] = {addr(0x10), addr(0x11), addr(0x88), addr(0x40)};  // ... and a bond nobody remembers
      bool keep2[4] = {false, false, false, false};
      CHECK(bond_to_drop(s, bonds2, keep2, 4) == 2);
      const Addr bonds3[2] = {addr(0x10), addr(0x11)};
      bool keep3[2] = {false, false};
      CHECK(bond_to_drop(s, bonds3, keep3, 2) == -1);  // only the current device's: none may go
    }

    // the list: the chosen device on top, then remembered ones by how recently they were chosen, then others nearby
    {
      Nearby near[3];
      memset(near, 0, sizeof(near));
      near[0].addr = addr(0x91);
      strcpy(near[0].name, "New Buds");
      near[0].pair = true;
      near[1].addr = addr(0x11);  // the Zen's right earbud
      strcpy(near[1].name, "Zen Air Plus-LEA");
      near[1].pair = true;
      near[1].quirk = 1;
      near[2].addr = addr(0x92);
      strcpy(near[2].name, "Speaker");
      Row rows[kListMax];
      const int n = build_rows(s, near, 3, rows, kListMax);
      CHECK(n == 6);  // Zen, E, D, C remembered; New Buds, Speaker nearby
      CHECK(rows[0].chosen && rows[0].saved && rows[0].nearby && rows[0].known == zen && rows[0].near == 1 && rows[0].pair);
      CHECK(strcmp(rows[1].name, "E") == 0 && rows[1].saved && !rows[1].chosen && !rows[1].nearby);
      CHECK(strcmp(rows[2].name, "D") == 0 && strcmp(rows[3].name, "C") == 0);
      CHECK(strcmp(rows[4].name, "New Buds") == 0 && !rows[4].saved && rows[4].nearby && rows[4].pair && rows[4].near == 0 && rows[4].known == -1);
      CHECK(strcmp(rows[5].name, "Speaker") == 0 && !rows[5].pair);
      // nothing heard: the remembered ones only
      CHECK(build_rows(s, nullptr, 0, rows, kListMax) == 4);
      // a remembered device with no stored name takes the name it advertises
      s.dev[zen].name[0] = 0;
      build_rows(s, near, 3, rows, kListMax);
      CHECK(strcmp(rows[0].name, "Zen Air Plus-LEA") == 0);
    }
  }

  printf("capabilities_test: %d passed, %d failed\n", s_pass, s_fail);
  return s_fail ? 1 : 0;
}
