// Reader c.9.4 host test: LC3 octets per frame (LEA OCT 100 | 120 | 155) against the CIG timing and the EM layout in
// src/leaudio/cis_pure.h. 100 must reproduce c.9.3's figures exactly (the c3.log run: Sub_Interval 1300, end of frame
// 679 us, reservation 735 us, d 2600..4800, CIG_Sync_Delay 6754, EM 0x16F4 / 0x1758 / LLCP 0x17F0).
#include <stdio.h>
#include <string.h>

#include <initializer_list>

#include "../../src/leaudio/cis_pure.h"

static int g_fail = 0, g_pass = 0;
#define CHECK(c)                                                         \
  do {                                                                   \
    if (c) g_pass++;                                                     \
    else { g_fail++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } \
  } while (0)

// As the firmware's make_params (cis.cpp) for a given octet count, LE 2M, sequential CIG.
static CisParams fw_params(int octets, uint8_t cis_id) {
  CisParams p;
  memset(&p, 0, sizeof(p));
  p.cig_id = 1; p.cis_id = cis_id; p.phy_c2p = p.phy_p2c = 0x02;
  p.max_sdu_c2p = (uint16_t)octets; p.max_sdu_p2c = 0; p.framed = 0;
  p.sdu_itvl_c2p = 10000; p.sdu_itvl_p2c = 10000;
  p.max_pdu_c2p = (uint16_t)octets; p.max_pdu_p2c = 0;
  p.nse = 2; p.sub_itvl_us = oct_sub_itvl(octets, 0x02);
  p.bn_c2p = 1; p.bn_p2c = 0; p.ft_c2p = 6; p.ft_p2c = 1;
  p.iso_itvl_125 = 8; p.off_min_us = 3000; p.off_max_us = 4000;
  return p;
}

int main() {
  const uint32_t MIC_2M = 16, GUARD = 200, CIE_EXT = 386;
  // ---- the layout table ----
  {
    OctLayout o;
    const char *why = "";
    CHECK(!oct_layout(99, &o) && !oct_layout(128, &o) && !oct_layout(160, &o));
    CHECK(oct_sub_itvl(120, 0x01) == 0 && oct_sub_itvl(155, 0x01) == 0 && oct_sub_itvl(100, 0x01) == 1820);
    // 100 = c.9.3 exactly
    CHECK(oct_layout(100, &o) && o.lane_buf[0] == 0x16F4 && o.lane_buf[1] == 0x1758 && o.llcp_buf == 0x17F0 &&
          o.sub_itvl_2m == 1300 && o.sub_itvl_1m == 1820);
    for (int oct : {100, 120, 155}) {
      CHECK(oct_layout(oct, &o) && oct_layout_valid(o, &why));
      printf("OCT %d: EM left 0x%04X right 0x%04X (stride %u, ends 0x%04X) LLCP 0x%04X..0x%04X, Sub_Interval %u us -> %s\n", oct,
             o.lane_buf[0], o.lane_buf[1], o.stride, o.lane_buf[1] + o.stride - 1, o.llcp_buf, o.llcp_buf + OCT_LLCP_BYTES - 1,
             o.sub_itvl_2m, why);
      // 120 and 155 stay inside E2E3's proven TM_BIG span (0x16F4..0x1867), LLCP buffer included
      if (oct != 100) {
        CHECK(o.lane_buf[1] + o.stride <= OCT_EM_TMBIG_HI && o.llcp_buf + OCT_LLCP_BYTES <= OCT_EM_TMBIG_HI);
      }
    }
    CHECK(oct_layout(120, &o) && o.lane_buf[1] == 0x1770 && o.llcp_buf == 0x17F0);  // E2E3 TM_BIG buffers 1 and 2
    CHECK(oct_layout(155, &o) && o.lane_buf[1] == 0x1794 && o.llcp_buf == 0x1834 && o.stride == 160);
    // a bad layout is caught
    OctLayout bad;
    oct_layout(155, &bad);
    bad.llcp_buf = 0x17F0;  // the c.9.3 LLCP buffer would sit inside the 155-octet right buffer
    CHECK(!oct_layout_valid(bad, &why));
    oct_layout(155, &bad);
    bad.lane_buf[1] = 0x1820;  // would run into TX descriptor 81
    CHECK(!oct_layout_valid(bad, &why));
    // c.9.4 review: no room for a MIC after a 155-octet payload (stride 156) is refused; 100 keeps c.9.3's stride 100
    oct_layout(155, &bad);
    bad.stride = 156;
    bad.lane_buf[1] = 0x1790;
    CHECK(!oct_layout_valid(bad, &why));
    oct_layout(100, &bad);
    CHECK(oct_layout_valid(bad, &why));
  }
  // ---- CIG timing per octet count ----
  const uint32_t want_eof[3] = {679, 759, 899}, want_res_us[3] = {735, 815, 955}, want_dmax[3] = {4800, 4620, 4370};
  const uint32_t want_lo[3] = {2600, 2800, 3020}, want_hi[3] = {4800, 4620, 4370};
  int i = 0;
  for (int oct : {100, 120, 155}) {
    CisParams p = fw_params(oct, 1);
    uint32_t eof = eof_payload_us(p);
    CHECK(eof == 279 + 4u * (uint32_t)oct && eof == want_eof[i]);  // T + 279 + 4L at 2M
    CHECK(pkt_us(0x02, (uint32_t)oct) == (11u + (uint32_t)oct) * 4u);
    CigPlan tight = cig_plan(p, 2, true);
    uint32_t res_hus = tight.reserve_hus + 2 * MIC_2M;  // the firmware's E.reserve
    CHECK(res_hus == 2 * want_res_us[i]);
    uint32_t gap_mic = p.sub_itvl_us - (eof + MIC_2M + CIE_EXT);
    CHECK(gap_mic >= GUARD && tight.late_write_margin >= 250 && tight.ok);
    // 155: the smallest 10 us step that keeps the gap; 120: 1400 us, the Sub_Interval E2E3 ran 124-byte payloads at
    if (oct == 155) CHECK(p.sub_itvl_us - 10 - (eof + MIC_2M + CIE_EXT) < GUARD);
    if (oct == 120) CHECK(p.sub_itvl_us == 1400);
    // CIS 1 at CIS_Offset 3000 + MIC (the firmware passes cis_offset + mic_us): latest CIS 2, announced CIG_Sync_Delay
    uint32_t dmax = cig_d_max(p, 3000 + MIC_2M, 10000, GUARD);
    uint32_t csd = dmax + cis_event_us(p, true);
    CHECK(dmax == want_dmax[i] && csd == 6754);
    CisParams pp = p;
    pp.off_min_us = pp.off_max_us = 3000;
    CigPlan c = cig_plan(pp, 2, true, dmax, csd);
    CHECK(c.ok && c.cig_sync_delay == 6754 && c.transport_latency == 56754);
    // the c3.log layout: ACL 1 at CIG phase 47000 (2550 us), ACL 2 at 48250 shrunk to 1458 us
    const char *why = "";
    uint32_t lo = 0, hi = 0;
    bool ok2 = cis2_d_range(lane_span_us(p), 10000, 50000, 47000, 2550, 48250, 1458, (uint32_t)p.nse * p.sub_itvl_us, dmax, GUARD,
                            &lo, &hi, &why, false);
    CHECK(ok2 && lo == want_lo[i] && hi == want_hi[i]);
    // the CIS_Offset window that d range means on ACL 2 (anchor at CIG phase 8250 of its ISO interval: offset = d + 1750)
    printf("OCT %d: end of frame %u us, reservation %u us, gap with MIC %u us, late-write margin %u us, CIS event %u us, lane %u us,"
           " d %u..%u (CIS 2 CIS_Offset %u..%u after ACL 2), CIG_Sync_Delay %u, transport latency %u us\n",
           oct, eof, res_hus / 2, gap_mic, tight.late_write_margin, cis_event_us(p, true), lane_span_us(p), lo, hi, lo + 1750, hi + 1750,
           csd, c.transport_latency);
    // the firmware's CIS 1 window (cis_acl_fits): an unshrunk 2550 us ACL needs 2850 us; window 3000..min(4000, limit)
    uint32_t limit = 10000 - tight.span - GUARD;
    CHECK(2550 + 300 <= limit && limit >= 4000);
    // CIS 1 as late as its window allows (CIS_Offset 4000) still leaves room for CIS 2
    CHECK(cig_d_max(p, 4000 + MIC_2M, 10000, GUARD) >= (uint32_t)p.nse * p.sub_itvl_us);
    // LL_CIS_REQ fields: Max_SDU / Max_PDU and Sub_Interval as the bud will read them
    uint8_t b[36];
    build_cis_req(p, 0x0010, b);
    // CIS_REQ CtrData: CIG_ID, CIS_ID, PHY_C, PHY_P, Max_SDU_C(2), Max_SDU_P(2), SDU_Int_C(3), SDU_Int_P(3), Max_PDU_C(2), Max_PDU_P(2),
    // NSE, Sub_Interval(3), ... (offsets after the opcode)
    CHECK((b[5] | (b[6] << 8)) == oct && (b[15] | (b[16] << 8)) == oct);
    CHECK((uint32_t)(b[20] | (b[21] << 8) | (b[22] << 16)) == p.sub_itvl_us);
    i++;
  }
  // ---- 5i: check_resources' pointer test (cs_scratch_ptr_hit) ----
  {
    uint16_t v = 0;
    // an encrypted ACL (MST_CONNECT / SLV_CONNECT): +0x34 is a session-key word, 0x1756 was the logged false refusal
    CHECK(cs_scratch_ptr_hit(0x02, 0x0000, 0x1756, &v) == 0);
    CHECK(cs_scratch_ptr_hit(0x03, 0x1400, 0x1756, &v) == 0);
    CHECK(cs_scratch_ptr_hit(0x02, 0x16F3, 0x9756, &v) == 0);  // just below the scratch; key word with the top bit
    // +0x1C is a pointer in a connection CS too
    CHECK(cs_scratch_ptr_hit(0x02, 0x1756, 0x0000, &v) == 0x1C && v == 0x1756);
    CHECK(cs_scratch_ptr_hit(0x03, 0x96F4, 0x0000, &v) == 0x1C && v == 0x16F4);  // bit 15 is not part of the pointer
    CHECK(cs_scratch_ptr_hit(0x02, 0x18EC, 0x0000, &v) == 0);                    // first word past the scratch
    // other formats (advertising, scanning ...) keep both tests
    CHECK(cs_scratch_ptr_hit(0x04, 0x0000, 0x1756, &v) == 0x34 && v == 0x1756);
    CHECK(cs_scratch_ptr_hit(0x08, 0x18EB, 0x0000, &v) == 0x1C && v == 0x18EB);
    CHECK(cs_scratch_ptr_hit(0x04, 0x1400, 0x18EC, &v) == 0);
  }
  printf("%d passed, %d failed\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
