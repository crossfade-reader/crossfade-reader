// Host test for the Build A + Build B pure parts (src/cis_pure.h). Build + run: hosttest/run.sh
//  * Channel Selection Algorithm #2: Core 5.3 Vol 6 Part C section 3, sample data 1 (37 channels) and 2 (9 channels),
//    access address 0x8E89BED6 (channelIdentifier 0x305F), event and sub-event channels.
//  * LL_CIS_REQ / LL_CIS_RSP / LL_CIS_IND byte layouts (Vol 6 Part B 2.4.2.29-31) for the Build A parameters.
//  * Access address rules (Vol 6 Part B 2.1.2), timing plan, CIS offset choice.
#include <stdio.h>
#include <string.h>

#include "../../src/leaudio/cis_pure.h"

static int g_fail = 0, g_pass = 0;
#define CHECK(c)                                                         \
  do {                                                                   \
    if (c) g_pass++;                                                     \
    else { g_fail++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } \
  } while (0)

static CisParams buildA_params(uint8_t phy) {
  CisParams p;
  memset(&p, 0, sizeof(p));
  p.cig_id = 1; p.cis_id = 1; p.phy_c2p = p.phy_p2c = phy;
  p.max_sdu_c2p = 100; p.max_sdu_p2c = 0; p.framed = 0;
  p.sdu_itvl_c2p = 10000; p.sdu_itvl_p2c = 10000;
  p.max_pdu_c2p = 100; p.max_pdu_p2c = 0;
  p.nse = 3; p.sub_itvl_us = phy == 0x02 ? 1300 : 1600;
  p.bn_c2p = 1; p.bn_p2c = 0; p.ft_c2p = 1; p.ft_p2c = 1;
  p.iso_itvl_125 = 8; p.off_min_us = 3000; p.off_max_us = 5000;
  return p;
}

int main() {
  // ---- CSA#2 sample data 1: 37 used channels ----
  {
    const uint32_t aa = 0x8E89BED6u;
    uint16_t cid = csa2_chan_id(aa);
    CHECK(cid == 0x305F);
    uint8_t map[5] = {0xFF, 0xFF, 0xFF, 0xFF, 0x1F}, remap[37];
    uint8_t n = csa2_remap_table(map, remap);
    CHECK(n == 37);
    CHECK(csa2_d(37) == 11);
    const uint16_t prn_e[4] = {56857, 1685, 38301, 27475};
    const uint8_t unm[4] = {25, 20, 6, 21};
    const uint16_t se2[4] = {11710, 20925, 6541, 40400}, se3[4] = {16649, 11081, 14597, 30015}, se4[4] = {38198, 48920, 62982, 49818};
    const uint8_t ch[4][4] = {{25, 1, 16, 36}, {20, 36, 12, 34}, {6, 18, 32, 21}, {21, 4, 22, 8}};
    for (int c = 0; c < 4; c++) {
      Csa2Event e = csa2_event((uint16_t)c, cid, map, remap, n);
      CHECK(e.prn_e == prn_e[c]);
      CHECK(e.unmapped == unm[c]);
      uint8_t out[4];
      uint16_t prn_se[4] = {0, 0, 0, 0};
      csa2_cis_channels((uint16_t)c, cid, map, remap, n, 4, out, prn_se, nullptr);
      CHECK(prn_se[1] == se2[c] && prn_se[2] == se3[c] && prn_se[3] == se4[c]);
      for (int k = 0; k < 4; k++) CHECK(out[k] == ch[c][k]);
    }
  }
  // ---- CSA#2 sample data 2: 9 used channels ----
  {
    const uint32_t aa = 0x8E89BED6u;
    uint16_t cid = csa2_chan_id(aa);
    // Channel map [36:0] = 0b11110_00000000_11100000_00000110_00000000
    uint8_t map[5] = {0x00, 0x06, 0xE0, 0x00, 0x1E}, remap[37];
    uint8_t n = csa2_remap_table(map, remap);
    CHECK(n == 9);
    const uint8_t want_remap[9] = {9, 10, 21, 22, 23, 33, 34, 35, 36};
    CHECK(memcmp(remap, want_remap, 9) == 0);
    CHECK(csa2_d(9) == 3);
    const uint16_t prn_e[3] = {10975, 5490, 46970};
    const uint8_t unm[3] = {23, 14, 17};
    const uint8_t rlu[3] = {4, 0, 6};
    const uint16_t se2[3] = {14383, 4108, 7196}, se3[3] = {28946, 45462, 33054}, se4[3] = {61038, 64381, 42590};
    const uint8_t idx2[3] = {7, 3, 0}, idx3[3] = {2, 8, 5}, idx4[3] = {8, 5, 1};
    const uint8_t ch[3][4] = {{23, 35, 21, 36}, {9, 22, 36, 33}, {34, 9, 33, 10}};
    for (int i = 0; i < 3; i++) {
      uint16_t c = (uint16_t)(6 + i);
      Csa2Event e = csa2_event(c, cid, map, remap, n);
      CHECK(e.prn_e == prn_e[i]);
      CHECK(e.unmapped == unm[i]);
      CHECK(e.remap_idx == rlu[i]);
      uint8_t out[4], idx[4];
      uint16_t prn_se[4] = {0, 0, 0, 0};
      csa2_cis_channels(c, cid, map, remap, n, 4, out, prn_se, idx);
      CHECK(prn_se[1] == se2[i] && prn_se[2] == se3[i] && prn_se[3] == se4[i]);
      CHECK(idx[1] == idx2[i] && idx[2] == idx3[i] && idx[3] == idx4[i]);
      for (int k = 0; k < 4; k++) CHECK(out[k] == ch[i][k]);
    }
  }
  // ---- d for other channel counts (4.5.8.3.6) ----
  CHECK(csa2_d(2) == 1 && csa2_d(5) == 1 && csa2_d(8) == 3 && csa2_d(20) == 5 && csa2_d(32) == 11);

  // ---- access address rules ----
  {
    const uint32_t acl = 0x50654DE0u;
    CHECK(!cis_aa_valid(0x8E89BED6u, acl, nullptr, nullptr));        // advertising AA
    CHECK(!cis_aa_valid(0x8E89BED7u, acl, nullptr, nullptr));        // one bit from it
    CHECK(!cis_aa_valid(0x55555555u, acl, nullptr, nullptr));        // four equal octets / too many transitions
    CHECK(!cis_aa_valid(0x0F80F0F0u, acl, nullptr, nullptr));        // run of 7+ zeros
    CHECK(!cis_aa_valid(acl, acl, nullptr, nullptr));                // same as the ACL
    CHECK(!cis_aa_valid(acl ^ 0x00010000u, acl, nullptr, nullptr));  // one bit from the ACL
    int mr = 0, tr = 0;
    CHECK(cis_aa_valid(0x71A3C59Eu, acl, &mr, &tr));                 // E2E3's on-air AA
    CHECK(mr <= 6 && tr <= 24);
    CHECK(!cis_aa_valid(0xFC000000u | 0x0123456u, acl, nullptr, nullptr));  // MSB six bits 111111: no transition
  }

  // ---- LL_CIS_REQ layout (Figure 2.47) for Build A at 2M, connEventCount 0x1234 ----
  {
    CisParams p = buildA_params(0x02);
    uint8_t b[36];
    CHECK(build_cis_req(p, 0x1234, b) == 36);
    const uint8_t want[36] = {
        0x1F,                    // opcode LL_CIS_REQ
        0x01, 0x01,              // CIG_ID, CIS_ID
        0x02, 0x02,              // PHY_C_To_P, PHY_P_To_C = LE 2M
        0x64, 0x00,              // Max_SDU_C_To_P 100 | RFU | Framed 0
        0x00, 0x00,              // Max_SDU_P_To_C 0
        0x10, 0x27, 0x00,        // SDU_Interval_C_To_P 10000 us
        0x10, 0x27, 0x00,        // SDU_Interval_P_To_C 10000 us
        0x64, 0x00,              // Max_PDU_C_To_P 100
        0x00, 0x00,              // Max_PDU_P_To_C 0
        0x03,                    // NSE 3
        0x14, 0x05, 0x00,        // Sub_Interval 1300 us
        0x01,                    // BN_C_To_P 1 | BN_P_To_C 0
        0x01, 0x01,              // FT_C_To_P, FT_P_To_C
        0x08, 0x00,              // ISO_Interval 8 x 1.25 ms
        0xB8, 0x0B, 0x00,        // CIS_Offset_Min 3000 us
        0x88, 0x13, 0x00,        // CIS_Offset_Max 5000 us
        0x34, 0x12};             // connEventCount
    CHECK(memcmp(b, want, 36) == 0);
    if (memcmp(b, want, 36)) {
      for (int i = 0; i < 36; i++) printf("%02x ", b[i]);
      printf("\n");
    }
    CisParams f = p;
    f.framed = 1;
    build_cis_req(f, 0, b);
    CHECK(b[5] == 0x64 && b[6] == 0x80);  // Framed is the top bit of the 16-bit field
  }
  // ---- LL_CIS_RSP parse (Figure 2.48) ----
  {
    const uint8_t rsp[9] = {0x20, 0xB8, 0x0B, 0x00, 0x88, 0x13, 0x00, 0x3A, 0x01};
    CisRsp r;
    CHECK(parse_cis_rsp(rsp, 9, &r));
    CHECK(r.off_min_us == 3000 && r.off_max_us == 5000 && r.conn_event_count == 0x013A);
    CHECK(!parse_cis_rsp(rsp, 8, &r));
  }
  // ---- LL_CIS_IND layout (Figure 2.49) ----
  {
    uint8_t b[16];
    CHECK(build_cis_ind(0x9C3A5B17u, 3000, 3254, 3254, 0x0142, b) == 16);
    const uint8_t want[16] = {0x21, 0x17, 0x5B, 0x3A, 0x9C, 0xB8, 0x0B, 0x00, 0xB6, 0x0C, 0x00, 0xB6, 0x0C, 0x00, 0x42, 0x01};
    CHECK(memcmp(b, want, 16) == 0);
    uint8_t t[4], rj[3], ca[2];
    build_cis_terminate(1, 1, 0x13, t);
    CHECK(t[0] == 0x22 && t[1] == 1 && t[2] == 1 && t[3] == 0x13);
    build_reject_ext(0x20, 0x20, rj);
    CHECK(rj[0] == 0x11 && rj[1] == 0x20 && rj[2] == 0x20);
    build_clock_accuracy_rsp(0, ca);
    CHECK(ca[0] == 0x1E && ca[1] == 0);
  }
  // ---- timing plan ----
  {
    CisParams p = buildA_params(0x02);
    CisPlan t = cis_plan(p, true);
    printf("2M: MPT_C %u MPT_P %u SE_Length %u CIG_Sync_Delay %u eofA %u eofA_ext %u eofB %u gap %u lw %u reserve %u hus last_eof %u -> %s\n",
           t.mpt_c, t.mpt_p, t.se_length, t.cig_sync_delay, t.eof_buildA, t.eof_buildA_ext, t.eof_buildB, t.gap_after_eof,
           t.late_write_margin, t.reserve_hus, t.last_eof_in_iso, t.why);
    CHECK(t.mpt_c == 460 && t.mpt_p == 44 && t.se_length == 804 && t.cig_sync_delay == 3254);
    CHECK(t.eof_buildA == 279 && t.eof_buildB == 695);
    CHECK(t.gap_after_eof >= 200 && t.late_write_margin >= 250);
    CHECK(t.reserve_hus >= 625 && t.reserve_hus <= 400625);
    CHECK(t.ok);
    CisParams q = buildA_params(0x01);
    CisPlan u = cis_plan(q, true);
    printf("1M: MPT_C %u MPT_P %u SE_Length %u CIG_Sync_Delay %u eofA %u eofA_ext %u eofB %u gap %u lw %u reserve %u hus last_eof %u -> %s\n",
           u.mpt_c, u.mpt_p, u.se_length, u.cig_sync_delay, u.eof_buildA, u.eof_buildA_ext, u.eof_buildB, u.gap_after_eof,
           u.late_write_margin, u.reserve_hus, u.last_eof_in_iso, u.why);
    CHECK(u.mpt_c == 912 && u.mpt_p == 80 && u.se_length == 1292 && u.ok);
    CisParams bad = p;
    bad.sub_itvl_us = 700;  // below SE_Length
    CHECK(!cis_plan(bad, true).ok);
    bad = p;
    bad.off_max_us = 7000;  // CIS event would run into the next ACL anchor
    CHECK(!cis_plan(bad, true).ok);
  }
  // ---- CIS offset choice ----
  {
    CisParams p = buildA_params(0x02);
    CisRsp r = {3500, 4000, 10};
    uint32_t off = 0;
    const char *why = "";
    CHECK(pick_cis_offset(p, r, 50000, &off, &why) && off == 3500);
    r = {13000, 15000, 10};  // equivalent window one ISO interval later
    CHECK(pick_cis_offset(p, r, 50000, &off, &why) && off == 13000);
    r = {1000, 2000, 10};    // outside ours
    CHECK(!pick_cis_offset(p, r, 50000, &off, &why));
    r = {3000, 4000, 10};
    CHECK(!pick_cis_offset(p, r, 7500, &off, &why));  // ACL interval not a multiple of 10 ms
  }

  // ================= Build B =================
  // ---- AES-128 (FIPS-197 Appendix C.1) ----
  {
    uint8_t k[16], pt[16], ct[16];
    for (int i = 0; i < 16; i++) { k[i] = (uint8_t)i; pt[i] = (uint8_t)(i * 0x11); }
    aes128_encrypt(k, pt, ct);
    const uint8_t want[16] = {0x69, 0xc4, 0xe0, 0xd8, 0x6a, 0x7b, 0x04, 0x30, 0xd8, 0xcd, 0xb7, 0x80, 0x70, 0xb4, 0xc5, 0x5a};
    CHECK(memcmp(ct, want, 16) == 0);
  }
  // ---- CSIS sih sample data (CSIS 1.0.1 Appendix A.1) and RSI resolution ----
  {
    const uint8_t sirk_mso[16] = {0x45, 0x7d, 0x7d, 0x09, 0x21, 0xa1, 0xfd, 0x22, 0xce, 0xcd, 0x8c, 0x86, 0xdd, 0x72, 0xcc, 0xcd};
    uint8_t sirk_le[16];
    for (int i = 0; i < 16; i++) sirk_le[i] = sirk_mso[15 - i];
    CHECK(csis_sih(sirk_le, 0x69f563) == 0x1948da);
    const uint8_t rsi[6] = {0xda, 0x48, 0x19, 0x63, 0xf5, 0x69};
    CHECK(csis_rsi_resolves(sirk_le, rsi));
    uint8_t bad[6];
    memcpy(bad, rsi, 6);
    bad[0] ^= 1;
    CHECK(!csis_rsi_resolves(sirk_le, bad));
  }
  // ---- ASCS Enable / VCS control point ----
  {
    uint8_t e[8], v[3], u[2];
    CHECK(build_ascs_enable(1, 0x0004, e) == 8);
    const uint8_t we[8] = {0x03, 0x01, 0x01, 0x04, 0x03, 0x02, 0x04, 0x00};
    CHECK(memcmp(e, we, 8) == 0);
    build_vcs_set_abs(0x2a, 40, v);
    CHECK(v[0] == 0x04 && v[1] == 0x2a && v[2] == 40);
    build_vcs_unmute(7, u);
    CHECK(u[0] == 0x05 && u[1] == 7);
  }
  // ---- CIG plan: 2 CISes sequential, NSE 2, Sub_Interval 1300 us, FT 6, LE 2M ----
  {
    CisParams p = buildA_params(0x02);
    p.nse = 2; p.ft_c2p = 6; p.ft_p2c = 6;
    CigPlan c = cig_plan(p, 2, true);
    printf("CIG: anchors %u/%u, CIG_Sync_Delay %u, CIS_Sync_Delay %u/%u, span %u, eof %u, gap %u, lw %u, reserve %u hus, TL %u -> %s\n",
           c.anchor_off[0], c.anchor_off[1], c.cig_sync_delay, c.cis_sync_delay[0], c.cis_sync_delay[1], c.span, c.eof_payload,
           c.gap_after_eof, c.late_write_margin, c.reserve_hus, c.transport_latency, c.why);
    CHECK(c.anchor_off[1] == 2600 && c.cig_sync_delay == 4554 && c.cis_sync_delay[0] == 4554 && c.cis_sync_delay[1] == 1954);
    CHECK(c.eof_payload == 679 && c.span == 4579 && c.transport_latency == 54554 && c.ok);
    // the 36-octet request for this plan: NSE 2, FT 6/6
    uint8_t b[36];
    build_cis_req(p, 0x0010, b);
    CHECK(b[19] == 0x02 && b[24] == 0x06 && b[25] == 0x06);
    CisParams q = p;
    q.ft_c2p = 11;  // CIG_Sync_Delay + 11 x 10 ms - 10 ms > 100 ms
    CHECK(!cig_plan(q, 2, true).ok);
  }
  // ---- Build B CIG: CIS 1 at CIS_Offset 3000 us after ACL 1, CIS 2 flexible up to d_max ----
  {
    CisParams p = buildA_params(0x02);
    p.nse = 2; p.ft_c2p = 6; p.ft_p2c = 1;  // as the firmware's make_params
    CHECK(cis_event_us(p, true) == 1954 && eof_payload_us(p) == 679 && lane_span_us(p) == 1979);
    uint32_t dmax = cig_d_max(p, 3000, 10000, 200);
    CHECK(dmax == 4820);                       // 3000 + 4820 + 1979 + 200 = 9999 <= 10000
    CHECK(cig_d_max(p, 5300, 10000, 200) == 0);  // 5300 + 2600 + 1979 + 200 > 10000: no room for CIS 2
    uint32_t csd = dmax + cis_event_us(p, true);
    CisParams pp = p;
    pp.off_min_us = pp.off_max_us = 3000;
    CigPlan c = cig_plan(pp, 2, true, dmax, csd);
    printf("CIG (announced): d_max %u, CIG_Sync_Delay %u, CIS_Sync_Delay %u/%u, span %u, TL %u -> %s\n", dmax, c.cig_sync_delay,
           c.cis_sync_delay[0], c.cis_sync_delay[1], c.span, c.transport_latency, c.why);
    CHECK(c.ok && c.cig_sync_delay == 6774 && c.cis_sync_delay[0] == 6774 && c.cis_sync_delay[1] == 1954 && c.transport_latency == 56774);
    // CIS 2 at d = 2600 under the same announced CIG_Sync_Delay: CIS_Sync_Delay 2 = 4174
    CigPlan c2 = cig_plan(pp, 2, true, 2600, csd);
    CHECK(c2.ok && c2.cig_sync_delay == 6774 && c2.cis_sync_delay[1] == 4174);
    CHECK(!cig_plan(pp, 2, true, 2000, csd).ok);  // CIS 2 inside CIS 1's sub-events
    uint8_t b[36];
    build_cis_req(p, 0x0010, b);
    CHECK(b[19] == 0x02 && b[24] == 0x06 && b[25] == 0x01);  // NSE 2, FT_C 6, FT_P 1
    // the firmware's CIS 1 window limit: CIS 1 + CIS 2 back to back + guard before the next ACL anchor
    CigPlan tight = cig_plan(p, 2, true);
    CHECK(10000 - tight.span - 200 == 5221);
    // CIS 2 placement: grid phase 0 = a CIS 1 anchor; ACL 1 47000 (CIS_Offset 3000), 2550 us long
    const char *why = "";
    uint32_t lo = 0, hi = 0;
    CHECK(cis2_d_range(1979, 10000, 50000, 47000, 2550, 25500, 2550, 2600, dmax, 200, &lo, &hi, &why) && lo == 2600 && hi == 3320);
    CHECK(!cis2_d_range(1979, 10000, 50000, 47000, 2550, 21000, 2550, 2600, dmax, 200, &lo, &hi, &why));  // ACL 2 over CIS 1
    CHECK(!cis2_d_range(1979, 10000, 50000, 47000, 2550, 47500, 2550, 2600, dmax, 200, &lo, &hi, &why));  // ACL 2 over ACL 1
    CHECK(cis2_d_range(1979, 10000, 50000, 47000, 2550, 13000, 1000, 2600, dmax, 200, &lo, &hi, &why) && lo == 4200 && hi == 4820);
    // ACL 2 3.0..5.55 ms after a CIS 1 anchor: CIS 2 can neither precede nor follow it before ACL 1's slot
    CHECK(!cis2_d_range(1979, 10000, 50000, 47000, 2550, 33000, 2550, 2600, dmax, 200, &lo, &hi, &why));
    // every feasible d really is collision-free, and the CIS_Offset for it lands the anchor on d
    int bad = 0, feasible = 0;
    for (uint32_t a2 = 0; a2 < 50000; a2 += 250) {
      if (!cis2_d_range(1979, 10000, 50000, 47000, 2550, a2, 1500, 2600, dmax, 200, &lo, &hi, &why)) continue;
      feasible++;
      for (uint32_t d = lo; d <= hi; d += 10) {
        for (uint32_t t = 0; t < 50000; t += 10000) {
          if (circle_overlap(t + d, 1979, a2, 1500, 50000, 200) || circle_overlap(t + d, 1979, 47000, 2550, 50000, 200) ||
              circle_overlap(t, 1979, t + d, 1979, 50000, 200 - 1))  // CIS 1 vs CIS 2 (guard >= 2600 - 1979 = 621)
            bad++;
        }
        uint32_t v = cis_offset_for(d, a2, 10000, 3000);
        if (v < 3000 || v >= 13000 || (a2 + v) % 10000 != d % 10000) bad++;
      }
    }
    printf("CIS 2 placement sweep (ACL 2 1.5 ms long): feasible for %d of 200 ACL 2 phases, %d violations\n", feasible, bad);
    CHECK(bad == 0 && feasible > 0);
    // B3 r3 device geometry: ACL 1 3000 us before CIS 1, ACL 2 always 1250 us after ACL 1 (stock placement)
    CHECK(!cis2_d_range(1979, 10000, 50000, 47000, 2550, 48250, 2550, 2600, dmax, 200, &lo, &hi, &why, false));  // ACL 2 unshrunk: over CIS 1 se1
    CHECK(strcmp(why, "ACL 2's reservation overlaps CIS 1") == 0);
    CHECK(!cis2_d_range(1979, 10000, 50000, 47000, 2550, 48250, 1458, 2600, dmax, 200, &lo, &hi, &why, true));   // r3 rule: ACL pair
    CHECK(cis2_d_range(1979, 10000, 50000, 47000, 2550, 48250, 1458, 2600, dmax, 200, &lo, &hi, &why, false) && lo == 2600 && hi == 4820);
    CHECK(cis_offset_for(2600, 48250 % 10000, 10000, 1758) == 4350 && cis_offset_for(4820, 48250 % 10000, 10000, 1758) == 6570);
    // interleaved: CIS 1 and CIS 2 at Sub_Interval 2600, CIS 2 880..1720 us after CIS 1 -> CIS_Offset on ACL 2 2630..3470 us
    {
      CisParams pi = p;
      pi.sub_itvl_us = 2600;
      uint32_t ilo = 0, ihi = 0;
      CHECK(cig_interleaved_range(pi, 3000, 10000, 200, &ilo, &ihi) && ilo == 880 && ihi == 1720);
      CHECK(lane_span_us(pi) == 3279 && cis_event_us(pi, true) == 3254);
      CHECK(cis_offset_for(880, 8250, 10000, 1758) == 2630 && cis_offset_for(1720, 8250, 10000, 1758) == 3470);
      CHECK(cis2_d_range(lane_span_us(pi), 10000, 50000, 47000, 2550, 48250, 1458, ilo, ihi, 200, &lo, &hi, &why, false) && lo == 880);
      CHECK(!cig_interleaved_range(p, 3000, 10000, 200, &ilo, &ihi));  // Sub_Interval 1300 has no room between
    }
    CHECK(cis_offset_for(2600, 25500, 10000, 3000) == 7100);
    CHECK(cis_offset_for(2600, 9600, 10000, 3000) == 3000);
    CHECK(cis_offset_for(2600, 9700, 10000, 3000) == 12900);
    // ---- CrossFade 4d: a CIS joining next to the one that plays (cis_join_d_range) ----
    // 1. With the playing CIS at the CIG anchor it is cis2_d_range (CIS 2 joining CIS 1), for every ACL 2 phase and length
    {
      int differ = 0, cases = 0;
      const uint32_t lens[] = {1000, 1458, 2550};
      for (uint32_t a2 = 0; a2 < 50000; a2 += 250)
        for (uint32_t l2 : lens) {
          uint32_t lo1 = 0, hi1 = 0, lo2 = 0, hi2 = 0;
          const char *w1 = "", *w2 = "";
          bool r1 = cis2_d_range(1979 + 16, 10000, 50000, 47000, 2550, a2, l2, 2600, dmax, 200, &lo1, &hi1, &w1, false);
          bool r2 = cis_join_d_range(1979 + 16, 10000, 50000, 0, 47000, 2550, a2, l2, 2600, dmax, 200, &lo2, &hi2, &w2);
          cases++;
          if (r1 != r2 || (r1 && (lo1 != lo2 || hi1 != hi2))) differ++;
        }
      printf("4d join range vs cis2_d_range with CIS 1 at the anchor: %d of %d cases differ\n", differ, cases);
      CHECK(differ == 0);
    }
    // 2. The 4c.2 hardware geometry, 155 octets at 2M: CIS lane 2409 us (+16 MIC), CIS 2 at d 3020, d_max 4370,
    //    ACL 2 (right) at grid phase 38250, 1458 us (shrunk). The left bud comes back: where can CIS 1 go?
    {
      const uint32_t span = 2409 + 16, d2 = 3020, dmx = 4370;
      // its new ACL where the old one was (37000, 2550 us): CIS 1 fits again before CIS 2 (10..395 us)
      CHECK(cis_join_d_range(span, 10000, 50000, d2, 38250, 1458, 37000, 2550, 10, d2, 200, &lo, &hi, &why) && lo == 10 && hi == 390);
      // ... the window the firmware offers for it: CIS_Offset on the new ACL past its reservation
      CHECK(cis_offset_for(10, 37000, 10000, 2550 + 300) == 3010);
      // its new ACL 1250 us after ACL 2 (the stock controller put every second ACL 1250 us after the first, 104 of 104
      // times; with ACL 2 the only one left that is the likely place): no room for CIS 1 before CIS 2
      CHECK(!cis_join_d_range(span, 10000, 50000, d2, 38250, 1458, 39500, 1458, 10, d2, 200, &lo, &hi, &why));
      CHECK(strcmp(why, "every position collides with the CIS that plays or an ACL") == 0);
      CHECK(!cis_join_d_range(span, 10000, 50000, d2, 38250, 1458, 39500, 2550, 10, d2, 200, &lo, &hi, &why));
      // ... but with CIS 2 at the last of its room (LEA JOINAT LAST: d 4170..4370) and the new ACL shrunk, it fits
      CHECK(cis_join_d_range(span, 10000, 50000, 4370, 38250, 1458, 39500, 1458, 10, 4370, 200, &lo, &hi, &why) && lo == 1160 &&
            hi == 1740);
      CHECK(cis_join_d_range(span, 10000, 50000, 4170, 38250, 1458, 39500, 1458, 10, 4170, 200, &lo, &hi, &why) && lo == 1160 &&
            hi == 1540);
      // a new ACL on top of the playing CIS 2: refused outright (it would take radio time from the bud that plays)
      CHECK(!cis_join_d_range(span, 10000, 50000, d2, 38250, 1458, 43500, 1458, 10, d2, 200, &lo, &hi, &why));
      CHECK(strcmp(why, "the returning bud's ACL reservation overlaps the CIS that plays") == 0);
      // no room at all on its side: refused
      CHECK(!cis_join_d_range(span, 10000, 50000, 2000, 38250, 1458, 37000, 2550, 10, 2000, 200, &lo, &hi, &why));
      // the right bud back next to a CIS 1 that came back at 1160 us (CIS 2's new range starts after it)
      CHECK(cis_join_d_range(span, 10000, 50000, 1160, 39500, 1458, 40750, 1458, 1160, dmx, 200, &lo, &hi, &why) == false);
      CHECK(cis_join_d_range(span, 10000, 50000, 1160, 39500, 1458, 38250, 1458, 1160, dmx, 200, &lo, &hi, &why) && lo == 3790 &&
            hi == 4370);
    }
    // 3. Every position it offers really is clear of both ACLs and of the playing CIS (with guard), for many geometries
    {
      int bad = 0, feasible = 0;
      const uint32_t span = 2425;
      for (uint32_t drun = 2600; drun <= 4400; drun += 300)
        for (uint32_t aj = 0; aj < 50000; aj += 500)
          for (uint32_t ar = 35000; ar < 40000; ar += 1250) {
            if (!cis_join_d_range(span, 10000, 50000, drun, ar, 1458, aj, 1458, 10, drun, 200, &lo, &hi, &why)) continue;
            feasible++;
            if (hi > drun) bad++;
            for (uint32_t d = lo; d <= hi; d += 10) {
              if (circle_overlap(d, span, drun, span, 10000, 200)) bad++;
              for (uint32_t t = 0; t < 50000; t += 10000)
                if (circle_overlap(t + d, span, ar, 1458, 50000, 200) || circle_overlap(t + d, span, aj, 1458, 50000, 200) ||
                    circle_overlap(t + drun, span, aj, 1458, 50000, 200))
                  bad++;
            }
          }
      printf("4d join placement sweep: feasible in %d geometries, %d violations\n", feasible, bad);
      CHECK(bad == 0 && feasible > 0);
    }
  }
  // ---- LE AES-CCM against Core 5.3 Vol 6 Part C 1.2 (SK, IV, packet counters, MICs), then the CIS keying rule ----
  {
    const uint8_t sk[16] = {0x99, 0xAD, 0x1B, 0x52, 0x26, 0xA3, 0x7E, 0x3E, 0x05, 0x8E, 0x3B, 0x8E, 0x27, 0xC2, 0xC6, 0x66};
    const uint8_t iv[8] = {0x24, 0xAB, 0xDC, 0xBA, 0xBE, 0xBA, 0xAF, 0xDE};  // nonce order, from B0 = 49 ... 24ABDCBABEBAAFDE ..
    uint8_t nonce[13], out[64];
    // 1. LL_START_ENC_RSP1, packet 0, Central -> Peripheral: header 0x0F & 0xE3 = 0x03, payload 06 -> 9F, MIC CDA7F448
    le_nonce(0, 1, iv, nonce);
    const uint8_t n1[13] = {0x00, 0x00, 0x00, 0x00, 0x80, 0x24, 0xAB, 0xDC, 0xBA, 0xBE, 0xBA, 0xAF, 0xDE};
    CHECK(memcmp(nonce, n1, 13) == 0);
    const uint8_t p1[1] = {0x06};
    le_ccm_encrypt(sk, nonce, 0x03, p1, 1, out);
    const uint8_t e1[5] = {0x9F, 0xCD, 0xA7, 0xF4, 0x48};
    CHECK(memcmp(out, e1, 5) == 0);
    // 2. LL_START_ENC_RSP2, packet 0, Peripheral -> Central: A3, MIC 4C13A415
    le_nonce(0, 0, iv, nonce);
    le_ccm_encrypt(sk, nonce, 0x03, p1, 1, out);
    const uint8_t e2[5] = {0xA3, 0x4C, 0x13, 0xA4, 0x15};
    CHECK(memcmp(out, e2, 5) == 0);
    // 3. Data packet 1, Central -> Peripheral: header 0x0E & 0xE3 = 0x02, 27 octets -> ciphertext + MIC F75A6D33
    le_nonce(1, 1, iv, nonce);
    const uint8_t p3[27] = {0x17, 0x00, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x6b, 0x6c, 0x6d, 0x6e,
                            0x6f, 0x70, 0x71, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x30};
    const uint8_t e3[31] = {0x7A, 0x70, 0xD6, 0x64, 0x15, 0x22, 0x6D, 0xF2, 0x6B, 0x17, 0x83, 0x9A, 0x06, 0x04, 0x05, 0x59,
                            0x6B, 0xD6, 0x56, 0x4F, 0x79, 0x6B, 0x5B, 0x9C, 0xE6, 0xFF, 0x32, 0xF7, 0x5A, 0x6D, 0x33};
    le_ccm_encrypt(sk, nonce, 0x02, p3, 27, out);
    CHECK(memcmp(out, e3, 31) == 0);
    // 4. Data packet 2, Peripheral -> Central, packet 1: ciphertext f3 88 81 e7 .. MIC 89B96088
    le_nonce(1, 0, iv, nonce);
    const uint8_t p4[27] = {0x17, 0x00, 0x37, 0x36, 0x35, 0x34, 0x33, 0x32, 0x31, 0x30, 0x41, 0x42, 0x43, 0x44,
                            0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x4b, 0x4c, 0x4d, 0x4e, 0x4f, 0x50, 0x51};
    const uint8_t e4[31] = {0xf3, 0x88, 0x81, 0xe7, 0xbd, 0x94, 0xc9, 0xc3, 0x69, 0xb9, 0xa6, 0x68, 0x46, 0xdd, 0x47, 0x86,
                            0xaa, 0x8c, 0x39, 0xce, 0x54, 0x0d, 0x0d, 0xae, 0x3a, 0xdc, 0xdf, 0x89, 0xb9, 0x60, 0x88};
    le_ccm_encrypt(sk, nonce, 0x02, p4, 27, out);
    CHECK(memcmp(out, e4, 31) == 0);
    // CIS rule: IV[31:0] ^= AA (LSO first), IV[63:32] kept; nonce counter = cisPayloadCounter, direction 1 (Central)
    uint8_t civ[8];
    cis_iv(iv, 0x9C3A5B17u, civ);
    const uint8_t want_iv[8] = {0x24 ^ 0x17, 0xAB ^ 0x5B, 0xDC ^ 0x3A, 0xBA ^ 0x9C, 0xBE, 0xBA, 0xAF, 0xDE};
    CHECK(memcmp(civ, want_iv, 8) == 0);
    // the firmware's word form (lane_crypto): iv_w[0] ^= AA[15:0], iv_w[1] ^= AA[31:16] on little-endian CS words
    uint16_t w[4];
    for (int i = 0; i < 4; i++) w[i] = (uint16_t)(iv[2 * i] | (iv[2 * i + 1] << 8));
    w[0] = (uint16_t)(w[0] ^ (uint16_t)0x9C3A5B17u);
    w[1] = (uint16_t)(w[1] ^ (uint16_t)(0x9C3A5B17u >> 16));
    bool same = true;
    for (int i = 0; i < 4; i++) same &= w[i] == (uint16_t)(civ[2 * i] | (civ[2 * i + 1] << 8));
    CHECK(same);
    le_nonce(12345, 1, civ, nonce);
    CHECK(nonce[0] == 0x39 && nonce[1] == 0x30 && nonce[4] == 0x80 && nonce[5] == civ[0]);
    // a 100-octet LC3 payload: 104 octets on air, the MIC changes with the counter (no nonce reuse across payloads)
    uint8_t pl[100], c0[104], c1[104];
    for (int i = 0; i < 100; i++) pl[i] = (uint8_t)(i * 7 + 3);
    le_nonce(7, 1, civ, nonce);
    le_ccm_encrypt(sk, nonce, 0x00, pl, 100, c0);
    le_nonce(8, 1, civ, nonce);
    le_ccm_encrypt(sk, nonce, 0x00, pl, 100, c1);
    CHECK(memcmp(c0, c1, 104) != 0);
    CHECK(pkt_us(0x02, 104) == 460 && pkt_us(0x02, 104) + 150 + pkt_us(0x02, 0) + 41 == 695);  // EOF with MIC
    CHECK(2 * (695 + 40) == 1470 && 1300 - 695 - 30 >= 250 && 1300 - 735 >= 200);                // reservation / margins
  }
  // ---- ACL / CIG layout on the 50 ms circle ----
  {
    const char *why = "";
    // CIG anchor 3000 us after ACL1's anchor: ACL1 phase = 50000 - 3000
    CHECK(acl_cig_layout_ok(4579, 10000, 50000, 47000, 2550, 0, 0, &why));
    CHECK(acl_cig_layout_ok(4579, 10000, 50000, 47000, 2550, 37000, 2550, &why));   // ACL2 10 ms before ACL1, same gap
    CHECK(!acl_cig_layout_ok(4579, 10000, 50000, 47000, 2550, 2000, 2550, &why));   // ACL2 inside the CIG
    CHECK(!acl_cig_layout_ok(4579, 10000, 50000, 47000, 2550, 48000, 2550, &why));  // ACL2 on top of ACL1
    CHECK(!acl_cig_layout_ok(4579, 10000, 50000, 48500, 2550, 0, 0, &why));         // ACL1 only 1.5 ms before the CIG
  }
  // ---- FT > 1 transmit scheduling against the spec receiver model ----
  {
    const int NSE = 2;
    uint32_t seed = 12345;
    auto rnd = [&]() { seed = seed * 1103515245u + 12345u; return (seed >> 16) & 0x7fff; };
    for (int scenario = 0; scenario < 4; scenario++) {
      TxSched tx = {0, 6};
      RxModel rx = {0, 0, 6};
      int bad_number = 0, early = 0, late = 0, delivered = 0, dup = 0, flushed = 0;
      static bool got[20000];
      memset(got, 0, sizeof(got));
      const int EVENTS = 12000;
      for (uint32_t e = 0; e < (uint32_t)EVENTS; e++) {
        flushed += (int)txs_event_start(tx, e);
        rxm_event_start(rx, e);
        bool event_lost = (scenario >= 1 && e % 12 == 11) || (scenario == 3 && (e / 7) % 50 == 3);  // + 7-event bursts
        for (int k = 0; k < NSE; k++) {
          if (!txs_pending(tx, e)) break;
          uint32_t sent = tx.pn;
          if (sent > e) early++;
          if (sent + tx.ft - 1 < e) late++;
          bool pdu_lost = event_lost || (scenario >= 2 && rnd() % 100 < 8);
          if (pdu_lost) continue;
          int64_t g = rxm_receive(rx, txs_sn(sent));
          if (g >= 0) {
            if ((uint32_t)g != sent) bad_number++;
            if (g < 20000) { if (got[g]) dup++; got[g] = true; }
            delivered++;
          }
          bool reply_lost = scenario >= 2 && rnd() % 100 < 5;
          if (reply_lost) continue;
          bool ack = rx.nesn != txs_sn(sent);
          if (ack) txs_ack(tx, sent);
        }
      }
      printf("FT 6 NSE 2 scenario %d: delivered %d of %d, flushed %d, misnumbered %d, early %d, late %d, dup %d\n", scenario, delivered,
             EVENTS, flushed, bad_number, early, late, dup);
      CHECK(bad_number == 0 && early == 0 && late == 0 && dup == 0);
      if (scenario <= 1) CHECK(delivered >= EVENTS - 6 && flushed == 0);  // every 12th event lost: all recovered
      if (scenario >= 2) CHECK(delivered + flushed + 6 >= EVENTS);
    }
    // FT 1 reproduces Build A: a whole lost event = a flushed payload
    TxSched t1 = {0, 1};
    uint32_t f1 = 0;
    for (uint32_t e = 0; e < 120; e++) {
      f1 += txs_event_start(t1, e);
      if (e % 12 != 11) txs_ack(t1, t1.pn);
    }
    CHECK(f1 == 9);  // events 11, 23, ..., 107 (the payload of event 119 is still inside its event)
  }
  printf("%d passed, %d failed\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
