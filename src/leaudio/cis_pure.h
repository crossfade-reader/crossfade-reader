// Build A pure parts (no Arduino / controller dependencies): compiled into the firmware and into hosttest.
//   * Channel Selection Algorithm #2 for CIS events and sub-events (Core 5.3 Vol 6 Part B 4.5.8.3), checked against
//     the sample data in Vol 6 Part C section 3 by hosttest.
//   * CIS access address rules (Vol 6 Part B 2.1.2).
//   * LL_CIS_REQ / LL_CIS_RSP / LL_CIS_IND / LL_CIS_TERMINATE_IND / LL_REJECT_EXT_IND / LL_CLOCK_ACCURACY_RSP layouts
//     (Vol 6 Part B 2.4.2.29-2.4.2.32, 2.4.2.18, 2.4.2.28); all multi-octet fields little-endian.
//   * The CIS timing plan (Vol 6 Part B 4.5.13.1, 4.5.14.1) plus the controller's measured limits.
// Everything used from controller ISR context is always_inline (it lands in the caller's IRAM) and touches no
// const tables (they would live in flash).
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define CIS_HOT static inline __attribute__((always_inline))

// ---------------------------------------------------------------------------------------------
// Channel Selection Algorithm #2
// ---------------------------------------------------------------------------------------------
CIS_HOT uint16_t csa2_perm(uint16_t in) {
  // bit-reverse the lower and the upper octet separately (Figure 4.49)
  uint16_t out = 0;
  for (int i = 0; i < 8; i++) {
    out |= (uint16_t)(((in >> i) & 1u) << (7 - i));
    out |= (uint16_t)(((in >> (i + 8)) & 1u) << (15 - i));
  }
  return out;
}
CIS_HOT uint16_t csa2_mam(uint16_t a, uint16_t b) { return (uint16_t)((17u * a + b) & 0xFFFFu); }
CIS_HOT uint16_t csa2_chan_id(uint32_t aa) { return (uint16_t)((aa >> 16) ^ (aa & 0xFFFFu)); }

// Used-channel table of a 37-bit channel map (bit n = channel n), ascending. Returns N.
CIS_HOT uint8_t csa2_remap_table(const uint8_t chmap[5], uint8_t remap[37]) {
  uint8_t n = 0;
  for (int ch = 0; ch < 37; ch++)
    if (chmap[ch >> 3] & (1u << (ch & 7))) remap[n++] = (uint8_t)ch;
  return n;
}

struct Csa2Event {
  uint16_t prn_e, prn_s;
  uint8_t unmapped;       // prn_e mod 37
  uint8_t remap_idx;      // remappingIndexOfLastUsedChannel
  uint8_t ch;             // channel of the event / sub-event 1
};
// Event channel (Figure 4.51 / 4.53). counter = 16 LSBs of the event counter.
CIS_HOT Csa2Event csa2_event(uint16_t counter, uint16_t chan_id, const uint8_t chmap[5], const uint8_t remap[37], uint8_t n) {
  Csa2Event e;
  uint16_t x = (uint16_t)(counter ^ chan_id);
  x = csa2_mam(csa2_perm(x), chan_id);
  x = csa2_mam(csa2_perm(x), chan_id);
  x = csa2_mam(csa2_perm(x), chan_id);
  e.prn_s = x;
  e.prn_e = (uint16_t)(x ^ chan_id);
  e.unmapped = (uint8_t)(e.prn_e % 37);
  if (chmap[e.unmapped >> 3] & (1u << (e.unmapped & 7))) {
    e.ch = e.unmapped;
    uint8_t idx = 0;
    for (uint8_t i = 0; i < n; i++)
      if (remap[i] == e.unmapped) idx = i;
    e.remap_idx = idx;
  } else {
    e.remap_idx = (uint8_t)(((uint32_t)n * e.prn_e) >> 16);
    e.ch = remap[e.remap_idx];
  }
  return e;
}
// Minimum distance d between consecutive sub-event channel indices (4.5.8.3.6)
CIS_HOT int csa2_d(int n) {
  int a = n - 5 < 3 ? n - 5 : 3;
  int b = (n - 10) / 2;  // C truncation; floor is identical where it matters (b only wins when n >= 16)
  if (n - 10 < 0) b = -((10 - n + 1) / 2);
  if (b > 11) b = 11;
  int m = a > b ? a : b;
  return m > 1 ? m : 1;
}
// Channels of sub-events 1..nse of one CIS event. out_prn_se (optional) receives prnSubEvent_se for se 2..nse.
CIS_HOT void csa2_cis_channels(uint16_t counter, uint16_t chan_id, const uint8_t chmap[5], const uint8_t remap[37],
                               uint8_t n, uint8_t nse, uint8_t *out, uint16_t *out_prn_se, uint8_t *out_idx) {
  Csa2Event e = csa2_event(counter, chan_id, chmap, remap, n);
  out[0] = e.ch;
  if (out_idx) out_idx[0] = e.remap_idx;
  uint16_t lu = e.prn_s;            // lastUsedprn for se_n = 1 is prn_s
  int idx = e.remap_idx;            // indexOfLastUsedChannel
  int d = csa2_d(n);
  for (uint8_t k = 1; k < nse; k++) {
    lu = csa2_mam(csa2_perm(lu), chan_id);       // prnSubEvent_lu
    uint16_t se = (uint16_t)(lu ^ chan_id);      // prnSubEvent_se
    if (out_prn_se) out_prn_se[k] = se;
    idx = (int)((idx + d + (((uint32_t)se * (uint32_t)(n - 2 * d + 1)) >> 16)) % n);
    out[k] = remap[idx];
    if (out_idx) out_idx[k] = (uint8_t)idx;
  }
}

// ---------------------------------------------------------------------------------------------
// Access address (Vol 6 Part B 2.1.2). other = an access address already used on this device (the ACL's).
// ---------------------------------------------------------------------------------------------
static inline bool cis_aa_valid(uint32_t aa, uint32_t other, int *maxrun_out, int *trans_out) {
  const uint32_t ADV_AA = 0x8E89BED6u;
  int maxrun = 1, run = 1, trans = 0;
  for (int i = 1; i < 32; i++) {
    if (((aa >> i) & 1) == ((aa >> (i - 1)) & 1)) {
      if (++run > maxrun) maxrun = run;
    } else {
      run = 1;
      trans++;
    }
  }
  int t6 = 0;  // transitions inside the six most significant bits (26..31)
  for (int i = 27; i < 32; i++) t6 += ((aa >> i) & 1) != ((aa >> (i - 1)) & 1);
  if (maxrun_out) *maxrun_out = maxrun;
  if (trans_out) *trans_out = trans;
  uint8_t b0 = aa, b1 = aa >> 8, b2 = aa >> 16, b3 = aa >> 24;
  if (aa == ADV_AA || __builtin_popcount(aa ^ ADV_AA) == 1) return false;
  if (b0 == b1 && b1 == b2 && b2 == b3) return false;
  if (maxrun > 6 || trans > 24 || t6 < 2) return false;
  if (__builtin_popcount(aa ^ other) <= 1) return false;  // new CIS: differ by more than one bit from any other AA
  return true;
}

// ---------------------------------------------------------------------------------------------
// LL Control PDUs
// ---------------------------------------------------------------------------------------------
enum : uint8_t {
  LL_UNKNOWN_RSP = 0x07, LL_FEATURE_REQ = 0x08, LL_FEATURE_RSP = 0x09, LL_VERSION_IND = 0x0C, LL_REJECT_IND = 0x0D,
  LL_PERIPHERAL_FEATURE_REQ = 0x0E, LL_REJECT_EXT_IND = 0x11, LL_LENGTH_REQ = 0x14, LL_LENGTH_RSP = 0x15,
  LL_PHY_REQ = 0x16, LL_PHY_RSP = 0x17, LL_PHY_UPDATE_IND = 0x18, LL_CLOCK_ACCURACY_REQ = 0x1D,
  LL_CLOCK_ACCURACY_RSP = 0x1E, LL_CIS_REQ = 0x1F, LL_CIS_RSP = 0x20, LL_CIS_IND = 0x21, LL_CIS_TERMINATE_IND = 0x22,
};
static const int LL_CIS_REQ_LEN = 36, LL_CIS_RSP_LEN = 9, LL_CIS_IND_LEN = 16, LL_CIS_TERM_LEN = 4;

static inline void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static inline void put24(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); }
static inline void put32(uint8_t *p, uint32_t v) { put16(p, v); put16(p + 2, v >> 16); }
static inline uint32_t get16(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8); }
static inline uint32_t get24(const uint8_t *p) { return get16(p) | ((uint32_t)p[2] << 16); }
static inline uint32_t get32(const uint8_t *p) { return get16(p) | (get16(p + 2) << 16); }

// CIS parameters as sent in LL_CIS_REQ (one CIS, one direction carrying data).
struct CisParams {
  uint8_t cig_id, cis_id;
  uint8_t phy_c2p, phy_p2c;            // PHY bit field: 0x01 1M, 0x02 2M (exactly one bit)
  uint16_t max_sdu_c2p, max_sdu_p2c;   // 12 bit
  uint8_t framed;
  uint32_t sdu_itvl_c2p, sdu_itvl_p2c; // 20 bit, us
  uint16_t max_pdu_c2p, max_pdu_p2c;
  uint8_t nse;
  uint32_t sub_itvl_us;                // 24 bit
  uint8_t bn_c2p, bn_p2c, ft_c2p, ft_p2c;
  uint16_t iso_itvl_125;               // 1.25 ms units
  uint32_t off_min_us, off_max_us;     // 24 bit
};
// Figure 2.47. Returns 36 (opcode + 35 octets of CtrData).
static inline int build_cis_req(const CisParams &p, uint16_t conn_event_count, uint8_t out[36]) {
  out[0] = LL_CIS_REQ;
  uint8_t *c = out + 1;
  c[0] = p.cig_id;
  c[1] = p.cis_id;
  c[2] = p.phy_c2p;
  c[3] = p.phy_p2c;
  put16(c + 4, (p.max_sdu_c2p & 0x0FFFu) | ((uint32_t)(p.framed & 1) << 15));  // 12 bit, RFU 3 bit, Framed
  put16(c + 6, p.max_sdu_p2c & 0x0FFFu);                                       // 12 bit, RFU 4 bit
  put24(c + 8, p.sdu_itvl_c2p & 0x0FFFFFu);                                    // 20 bit, RFU 4 bit
  put24(c + 11, p.sdu_itvl_p2c & 0x0FFFFFu);
  put16(c + 14, p.max_pdu_c2p);
  put16(c + 16, p.max_pdu_p2c);
  c[18] = p.nse;
  put24(c + 19, p.sub_itvl_us);
  c[22] = (uint8_t)((p.bn_c2p & 0x0F) | ((p.bn_p2c & 0x0F) << 4));
  c[23] = p.ft_c2p;
  c[24] = p.ft_p2c;
  put16(c + 25, p.iso_itvl_125);
  put24(c + 27, p.off_min_us);
  put24(c + 30, p.off_max_us);
  put16(c + 33, conn_event_count);
  return 36;
}
struct CisRsp {
  uint32_t off_min_us, off_max_us;
  uint16_t conn_event_count;
};
// Figure 2.48. pdu = opcode + 8 octets.
static inline bool parse_cis_rsp(const uint8_t *pdu, int len, CisRsp *r) {
  if (len < LL_CIS_RSP_LEN || pdu[0] != LL_CIS_RSP) return false;
  r->off_min_us = get24(pdu + 1);
  r->off_max_us = get24(pdu + 4);
  r->conn_event_count = (uint16_t)get16(pdu + 7);
  return true;
}
// Figure 2.49. Returns 16.
static inline int build_cis_ind(uint32_t aa, uint32_t cis_offset_us, uint32_t cig_sync_delay_us, uint32_t cis_sync_delay_us,
                                uint16_t conn_event_count, uint8_t out[16]) {
  out[0] = LL_CIS_IND;
  put32(out + 1, aa);
  put24(out + 5, cis_offset_us);
  put24(out + 8, cig_sync_delay_us);
  put24(out + 11, cis_sync_delay_us);
  put16(out + 14, conn_event_count);
  return 16;
}
static inline int build_cis_terminate(uint8_t cig, uint8_t cis, uint8_t err, uint8_t out[4]) {
  out[0] = LL_CIS_TERMINATE_IND; out[1] = cig; out[2] = cis; out[3] = err;
  return 4;
}
static inline int build_reject_ext(uint8_t reject_opcode, uint8_t err, uint8_t out[3]) {
  out[0] = LL_REJECT_EXT_IND; out[1] = reject_opcode; out[2] = err;
  return 3;
}
static inline int build_clock_accuracy_rsp(uint8_t sca, uint8_t out[2]) {
  out[0] = LL_CLOCK_ACCURACY_RSP; out[1] = (uint8_t)(sca & 7);
  return 2;
}

// ---------------------------------------------------------------------------------------------
// Timing plan
// ---------------------------------------------------------------------------------------------
// Air time of a whole packet (preamble, AA, header, payload incl. MIC, CRC) in us.
static inline uint32_t pkt_us(uint8_t phy_bit, uint32_t payload) {
  return phy_bit == 0x02 ? (2 + 4 + 2 + payload + 3) * 4 : (1 + 4 + 2 + payload + 3) * 8;
}
struct CisPlan {
  // spec quantities (4.5.13.1 / 4.5.14.1), us
  uint32_t mpt_c, mpt_p, se_length, cig_sync_delay, cis_sync_delay, iso_us, event_span;
  // controller estimates from the E2E3 measurements (one exchange = pkt(tx) + T_IFS + pkt(rx) + 41 us after the
  // programmed start; header bit 4 from the peer adds one empty exchange, +386 us), us
  uint32_t eof_buildA, eof_buildA_ext, eof_buildB;
  uint32_t gap_after_eof;     // Sub_Interval - worst Build A end of frame (needs >= 200 for the next event)
  uint32_t late_write_margin; // Sub_Interval - worst Build A end of frame - 30 us callback latency (needs >= 250)
  uint32_t reserve_hus;       // scheduler duration_min per sub-event (625..400625 half-us)
  uint32_t last_eof_in_iso;   // worst end of the CIS event inside the ISO interval, from the CIS anchor, us
  bool ok;
  const char *why;
};
static inline CisPlan cis_plan(const CisParams &p, bool include_mic) {
  CisPlan t;
  uint8_t phy = p.phy_c2p;
  t.mpt_c = pkt_us(phy, p.max_pdu_c2p + ((include_mic && p.max_pdu_c2p) ? 4 : 0));
  t.mpt_p = pkt_us(p.phy_p2c, p.max_pdu_p2c + ((include_mic && p.max_pdu_p2c) ? 4 : 0));
  t.se_length = t.mpt_c + 150 + t.mpt_p + 150;
  t.cig_sync_delay = (uint32_t)(p.nse - 1) * p.sub_itvl_us + t.mpt_c + 150 + t.mpt_p;
  t.cis_sync_delay = t.cig_sync_delay;  // single (first) CIS of the CIG
  t.iso_us = (uint32_t)p.iso_itvl_125 * 1250u;
  t.event_span = (uint32_t)p.nse * p.sub_itvl_us;
  uint32_t empty_c = pkt_us(phy, 0), empty_p = pkt_us(p.phy_p2c, 0);
  t.eof_buildA = empty_c + 150 + empty_p + 41;
  t.eof_buildA_ext = t.eof_buildA + 150 + empty_c + 150 + empty_p - 2;  // = +386 us at 2M as measured in E2E3 A5
  t.eof_buildB = t.mpt_c + 150 + empty_p + 41;
  t.gap_after_eof = p.sub_itvl_us > t.eof_buildA_ext ? p.sub_itvl_us - t.eof_buildA_ext : 0;
  t.late_write_margin = p.sub_itvl_us > t.eof_buildA_ext + 30 ? p.sub_itvl_us - t.eof_buildA_ext - 30 : 0;
  uint32_t res_us = t.eof_buildA_ext + 40;
  t.reserve_hus = 2 * res_us;
  uint32_t worst_eof = t.eof_buildB > t.eof_buildA_ext ? t.eof_buildB : t.eof_buildA_ext;
  t.last_eof_in_iso = (uint32_t)(p.nse - 1) * p.sub_itvl_us + worst_eof;
  t.ok = true;
  t.why = "ok";
  if (p.nse > 1 && p.sub_itvl_us < t.se_length) { t.ok = false; t.why = "Sub_Interval < SE_Length"; }
  else if (p.nse > 1 && p.sub_itvl_us < 400) { t.ok = false; t.why = "Sub_Interval < 400 us"; }
  else if (t.event_span > t.iso_us) { t.ok = false; t.why = "NSE x Sub_Interval > ISO_Interval"; }
  else if (t.gap_after_eof < 200) { t.ok = false; t.why = "less than 200 us between a sub-event's end and the next start"; }
  else if (t.late_write_margin < 250) { t.ok = false; t.why = "late content write margin < 250 us"; }
  else if (t.reserve_hus < 625 || t.reserve_hus > 400625) { t.ok = false; t.why = "duration_min outside 625..400625"; }
  else if (p.off_max_us + t.last_eof_in_iso + 200 > t.iso_us) { t.ok = false; t.why = "CIS_Offset_Max + CIS event runs into the next ACL anchor"; }
  return t;
}

// The CIS offset the Central picks inside the Peripheral's window: the lowest value of the window. Valid only when
// the ACL interval is a whole number of ISO intervals (then every reference event gives an equivalent window).
static inline bool pick_cis_offset(const CisParams &p, const CisRsp &r, uint32_t acl_itvl_us, uint32_t *off, const char **why) {
  uint32_t iso = (uint32_t)p.iso_itvl_125 * 1250u;
  if (acl_itvl_us % iso) { *why = "ACL interval is not a multiple of ISO_Interval"; return false; }
  if (r.off_min_us > r.off_max_us) { *why = "CIS_Offset_Min > CIS_Offset_Max in LL_CIS_RSP"; return false; }
  if (r.off_min_us < 500) { *why = "CIS_Offset_Min < 500 us in LL_CIS_RSP"; return false; }
  uint32_t o = r.off_min_us, m = o % iso, lo = p.off_min_us % iso, hi = p.off_max_us % iso;
  *off = o;
  if (m < lo || m > hi) { *why = "earbud window lies outside the window we proposed (mod ISO_Interval)"; return false; }
  *why = "ok";
  return true;
}

// =============================================================================================
// Build B additions
// =============================================================================================

// ---------------------------------------------------------------------------------------------
// Transmit scheduling for BN = 1, FT >= 1 (Core 5.3 Vol 6 Part B 4.5.13.3, 4.5.13.5, 4.5.9)
//   * Payload n (cisPayloadCounter) belongs to CIS event n (BN 1: burst of event E = payload E).
//   * It may be sent in events n .. n+FT-1, never earlier; its flush point is after U = NSE sub-events of event
//     n+FT-1 (U = NSE - floor(NSE/BN) x (BN - 1 - n mod BN) = NSE for BN 1), i.e. the end of that event.
//   * Payload n+1 is not sent until n is acknowledged or flushed.
//   * transmitSeqNum = n & 1 for the PDU carrying payload n (both sides act as if every payload was
//     acknowledged at its flush point at the latest).
// ---------------------------------------------------------------------------------------------
struct TxSched {
  uint32_t pn;  // oldest payload neither acknowledged nor flushed
  uint8_t ft;
};
// At the start of CIS event e: drop payloads whose flush point has passed. Returns how many were flushed.
CIS_HOT uint32_t txs_event_start(TxSched &s, uint32_t e) {
  uint32_t n = 0;
  while (s.pn + s.ft - 1 < e) {
    s.pn++;
    n++;
  }
  return n;
}
CIS_HOT bool txs_pending(const TxSched &s, uint32_t e) { return s.pn <= e; }  // a payload may go out in event e
CIS_HOT uint8_t txs_sn(uint32_t pn) { return (uint8_t)(pn & 1); }
// The PDU carrying payload sent_pn was acknowledged.
CIS_HOT bool txs_ack(TxSched &s, uint32_t sent_pn) {
  if (sent_pn != s.pn) return false;  // a stale (already acknowledged) payload sent again
  s.pn++;
  return true;
}

// Receiver model of the Peripheral for the same rules (used by hosttest to check the transmitter).
struct RxModel {
  uint32_t re;   // payload number expected next
  uint8_t nesn;  // nextExpectedSeqNum
  uint8_t ft;
};
// At the start of CIS event e: payloads whose flush point passed count as received (nesn advances).
static inline void rxm_event_start(RxModel &r, uint32_t e) {
  while (r.re + r.ft - 1 < e) {
    r.re++;
    r.nesn ^= 1;
  }
}
// A CIS Data PDU with sequence number sn arrived (CRC ok). Returns the payload number delivered as new, or -1.
static inline int64_t rxm_receive(RxModel &r, uint8_t sn) {
  if (sn != r.nesn) return -1;  // resent PDU: ignored, acknowledged again
  int64_t got = r.re;
  r.re++;
  r.nesn ^= 1;
  return got;
}

// ---------------------------------------------------------------------------------------------
// CIG plan: up to two CISes arranged sequentially (Core 5.3 Vol 6 Part B 4.5.14.1, 4.5.14.2). CIS 1 (left bud) sits at
// the CIG anchor, CIS 2 (right bud) d us later (d >= NSE x Sub_Interval, so its sub-events follow CIS 1's). The CIG_Sync_Delay
// is announced once, in CIS 1's LL_CIS_IND, before CIS 2's position is known: it is an upper bound (4.5.14.1 allows that)
// sized for the latest d that still ends the CIG before the next ACL 1 anchor. CIS_Sync_Delay of CIS 2 = CIG_Sync_Delay - d.
// ---------------------------------------------------------------------------------------------
// Longest CIS event (one CIS): (NSE - 1) x Sub_Interval + MPT_C + T_IFS + MPT_P (4.5.14.1).
static inline uint32_t cis_event_us(const CisParams &p, bool include_mic) {
  uint32_t mpt_c = pkt_us(p.phy_c2p, p.max_pdu_c2p + ((include_mic && p.max_pdu_c2p) ? 4 : 0));
  uint32_t mpt_p = pkt_us(p.phy_p2c, p.max_pdu_p2c + ((include_mic && p.max_pdu_p2c) ? 4 : 0));
  return (uint32_t)(p.nse - 1) * p.sub_itvl_us + mpt_c + 150 + mpt_p;
}
// Controller end of frame of one exchange with a full payload (unencrypted: no MIC on air; E2E3: + 41 us after the reply).
static inline uint32_t eof_payload_us(const CisParams &p) { return pkt_us(p.phy_c2p, p.max_pdu_c2p) + 150 + pkt_us(p.phy_p2c, 0) + 41; }
// Air activity of one CIS event as the controller sees it: CIS anchor .. end of frame of the last sub-event.
static inline uint32_t lane_span_us(const CisParams &p) { return (uint32_t)(p.nse - 1) * p.sub_itvl_us + eof_payload_us(p); }
// Latest CIS 2 offset d that ends the CIG (plus guard) before the next ACL 1 anchor, for CIS 1 at cis_offset1 after it.
// 0 = no room for a second CIS at all.
static inline uint32_t cig_d_max(const CisParams &p, uint32_t cis_offset1, uint32_t iso_us, uint32_t guard) {
  uint32_t span = lane_span_us(p), dmin = (uint32_t)p.nse * p.sub_itvl_us;
  if (cis_offset1 + span + guard >= iso_us) return 0;
  uint32_t d = iso_us - guard - span - cis_offset1;
  d -= d % 10;
  return d >= dmin ? d : 0;
}

struct CigPlan {
  uint8_t ncis;
  uint32_t anchor_off[2];      // CIS anchor after the CIG anchor (CIS 1 anchor), us
  uint32_t cig_sync_delay;     // us (announced value: >= the real end of the CIG)
  uint32_t cis_sync_delay[2];  // us
  uint32_t span;               // CIG anchor .. worst end of frame of the last sub-event, us
  uint32_t eof_payload;        // controller end of frame for a 100-octet payload exchange, us
  uint32_t reserve_hus;        // scheduler reservation per sub-event
  uint32_t gap_after_eof, late_write_margin;
  uint32_t transport_latency;  // C->P, unframed: CIG_Sync_Delay + FT x ISO_Interval - SDU_Interval (us)
  bool ok;
  const char *why;
};
// d2: CIS 2 anchor offset (0 = right after CIS 1, NSE x Sub_Interval); csd_announced: CIG_Sync_Delay to announce
// (0 = the minimum for this layout).
static inline CigPlan cig_plan(const CisParams &p, uint8_t ncis, bool include_mic, uint32_t d2 = 0, uint32_t csd_announced = 0) {
  CigPlan c;
  memset(&c, 0, sizeof(c));
  c.ncis = ncis;
  uint8_t phy = p.phy_c2p;
  uint32_t mpt_c = pkt_us(phy, p.max_pdu_c2p + ((include_mic && p.max_pdu_c2p) ? 4 : 0));
  uint32_t mpt_p = pkt_us(p.phy_p2c, p.max_pdu_p2c + ((include_mic && p.max_pdu_p2c) ? 4 : 0));
  uint32_t cis_event = cis_event_us(p, include_mic);
  uint32_t dmin = (uint32_t)p.nse * p.sub_itvl_us;
  c.anchor_off[0] = 0;
  c.anchor_off[1] = ncis > 1 ? (d2 ? d2 : dmin) : 0;
  c.cig_sync_delay = c.anchor_off[ncis > 1 ? 1 : 0] + cis_event;
  if (csd_announced > c.cig_sync_delay) c.cig_sync_delay = csd_announced;
  for (uint8_t i = 0; i < ncis && i < 2; i++) c.cis_sync_delay[i] = c.cig_sync_delay - c.anchor_off[i];
  c.eof_payload = eof_payload_us(p);
  uint32_t eof_ext = c.eof_payload + 386;  // if the earbud's CIE made the controller add an exchange (E2E3 A5)
  c.reserve_hus = 2 * (c.eof_payload + 40);
  c.gap_after_eof = p.sub_itvl_us > eof_ext ? p.sub_itvl_us - eof_ext : 0;
  c.late_write_margin = p.sub_itvl_us > c.eof_payload + 30 ? p.sub_itvl_us - c.eof_payload - 30 : 0;
  c.span = c.anchor_off[ncis > 1 ? 1 : 0] + lane_span_us(p);
  c.transport_latency = c.cig_sync_delay + (uint32_t)p.ft_c2p * p.iso_itvl_125 * 1250u - p.sdu_itvl_c2p;
  uint32_t iso = (uint32_t)p.iso_itvl_125 * 1250u;
  c.ok = true;
  c.why = "ok";
  uint32_t se_length = mpt_c + 150 + mpt_p + 150;
  if (p.nse > 1 && p.sub_itvl_us < se_length) { c.ok = false; c.why = "Sub_Interval < SE_Length"; }
  else if (ncis > 1 && c.anchor_off[1] < dmin) { c.ok = false; c.why = "CIS 2 would start inside CIS 1's sub-events"; }
  else if (c.span + 200 > iso) { c.ok = false; c.why = "CIG event longer than ISO_Interval"; }
  else if (c.gap_after_eof < 200) { c.ok = false; c.why = "less than 200 us between a sub-event's end (with CIE extension) and the next start"; }
  else if (c.late_write_margin < 250) { c.ok = false; c.why = "late content write margin < 250 us"; }
  else if (c.reserve_hus < 625 || c.reserve_hus > 400625) { c.ok = false; c.why = "duration_min outside 625..400625"; }
  else if (p.off_max_us + c.span + 200 > iso) { c.ok = false; c.why = "CIS_Offset_Max + CIG event runs into the next ACL anchor"; }
  else if (c.transport_latency > 100000) { c.ok = false; c.why = "transport latency above the 100 ms the earbud accepted"; }
  return c;
}

// Occupancy check on the 50 ms (= ACL interval) circle: CIG events [0, span] every ISO interval, ACL1 / ACL2
// reservations starting at their anchor phases. guard = idle time needed between activities. All in us.
struct Busy { uint32_t start, len; };
static inline bool circle_overlap(uint32_t a, uint32_t al, uint32_t b, uint32_t bl, uint32_t period, uint32_t guard) {
  // does [a, a+al+guard) intersect [b, b+bl+guard) modulo period?
  uint32_t d = (b + period - (a % period)) % period;  // b relative to a
  if (d < al + guard) return true;
  uint32_t e = (a + period - (b % period)) % period;  // a relative to b
  return e < bl + guard;
}
// phase values are relative to the CIG anchor grid; returns false and the reason when something collides.
static inline bool acl_cig_layout_ok(uint32_t cig_span, uint32_t iso_us, uint32_t acl_period, uint32_t acl1_phase,
                                     uint32_t acl1_len, uint32_t acl2_phase, uint32_t acl2_len, const char **why) {
  const uint32_t guard = 200;
  for (uint32_t t = 0; t < acl_period; t += iso_us) {
    if (circle_overlap(t, cig_span, acl1_phase, acl1_len, acl_period, guard)) { *why = "ACL 1 reservation overlaps the CIG"; return false; }
    if (acl2_len && circle_overlap(t, cig_span, acl2_phase, acl2_len, acl_period, guard)) { *why = "ACL 2 reservation overlaps the CIG"; return false; }
  }
  if (acl2_len && circle_overlap(acl1_phase, acl1_len, acl2_phase, acl2_len, acl_period, guard)) { *why = "the two ACL reservations overlap"; return false; }
  *why = "ok";
  return true;
}

// CIS 2 placement once the second ACL exists. Phases are in us on the CIG grid (0 = a CIS 1 anchor), modulo the ACL
// interval (period). Busy: CIS 1 [0, span] and CIS 2 [d, d + span] every iso; ACL 1 [a1, a1 + l1] and ACL 2 [a2, a2 + l2]
// every period; guard us of idle time between any two. Returns the first contiguous range [lo, hi] of feasible d
// (10 us steps) in [d_min, d_max].
// check_acl_pair: also refuse when the two ACL reservations overlap each other. Build B3 r4 passes false: the stock
// controller places a second ACL 1250 us after the first (both 2550 us reservations) and arbitrates its own two ACLs;
// only our CIS sub-events must stay clear of both.
static inline bool cis2_d_range(uint32_t span, uint32_t iso, uint32_t period, uint32_t a1, uint32_t l1, uint32_t a2, uint32_t l2,
                                uint32_t d_min, uint32_t d_max, uint32_t guard, uint32_t *lo, uint32_t *hi, const char **why,
                                bool check_acl_pair = true) {
  for (uint32_t t = 0; t < period; t += iso)
    if (circle_overlap(t, span, a2, l2, period, guard)) { *why = "ACL 2's reservation overlaps CIS 1"; return false; }
  if (check_acl_pair && circle_overlap(a1, l1, a2, l2, period, guard)) { *why = "the two ACL reservations overlap"; return false; }
  if (d_max < d_min) { *why = "no room for CIS 2 before the next ACL 1 anchor"; return false; }
  bool found = false;
  for (uint32_t d = d_min; d <= d_max; d += 10) {
    bool ok = true;
    for (uint32_t t = 0; t < period && ok; t += iso)
      if (circle_overlap(t + d, span, a1, l1, period, guard) || circle_overlap(t + d, span, a2, l2, period, guard)) ok = false;
    if (ok && !found) { found = true; *lo = d; *hi = d; }
    else if (ok) *hi = d;
    else if (found) break;
  }
  *why = found ? "ok" : "every CIS 2 position collides with ACL 1 or ACL 2";
  return found;
}
// CrossFade 4d: a CIS joining a running CIG next to the CIS that goes on playing, whichever of the two returns. Phases
// in us on the CIG grid (0 = the CIG anchor, where CIS 1 was created), modulo the ACL interval (period). Busy: the
// running CIS [d_run, d_run + span] and the joining one [d, d + span] every iso; the running bud's ACL [a_run, a_run +
// l_run] and the joining bud's [a_join, a_join + l_join] every period; guard us of idle time between any two. d is
// limited to [d_lo, d_hi]: the caller keeps the joining CIS's event before the CIG synchronization point the running
// bud was given (d + CIS event <= CIG_Sync_Delay, i.e. d <= the CIG's d_max) and on its own side of the running CIS
// (the schedule inserts sub-events in lane order, so lane 0's must come first in time). Refused outright when the
// joining bud's ACL overlaps the running CIS: the stock controller would take radio time from the bud that plays.
// Returns the first contiguous range [lo, hi] of feasible d (10 us steps). With d_run = 0 and d_lo = NSE x Sub_Interval
// it gives what cis2_d_range gives (check_acl_pair false): CIS 2 joining CIS 1 at the CIG anchor.
static inline bool cis_join_d_range(uint32_t span, uint32_t iso, uint32_t period, uint32_t d_run, uint32_t a_run,
                                    uint32_t l_run, uint32_t a_join, uint32_t l_join, uint32_t d_lo, uint32_t d_hi,
                                    uint32_t guard, uint32_t *lo, uint32_t *hi, const char **why) {
  for (uint32_t t = 0; t < period; t += iso)
    if (circle_overlap(t + d_run, span, a_join, l_join, period, guard)) {
      *why = "the returning bud's ACL reservation overlaps the CIS that plays";
      return false;
    }
  if (d_hi < d_lo) { *why = "no room for the returning CIS on its side of the one that plays"; return false; }
  bool found = false;
  for (uint32_t d = d_lo; d <= d_hi; d += 10) {
    bool ok = !circle_overlap(d, span, d_run, span, iso, guard);
    for (uint32_t t = 0; t < period && ok; t += iso)
      if (circle_overlap(t + d, span, a_run, l_run, period, guard) || circle_overlap(t + d, span, a_join, l_join, period, guard)) ok = false;
    if (ok && !found) { found = true; *lo = d; *hi = d; }
    else if (ok) *hi = d;
    else if (found) break;
  }
  *why = found ? "ok" : "every position collides with the CIS that plays or an ACL";
  return found;
}
// Interleaved arrangement (CIS 1 and CIS 2 sub-events alternate; each CIS has Sub_Interval = 2 x the sequential one):
// CIS 2's anchor d lies after CIS 1's first exchange and its first exchange ends before CIS 1's second sub-event:
// eof + guard <= d <= Sub_Interval - eof - guard; and CIS 2's last sub-event ends (with guard) before the next ACL 1 anchor.
static inline bool cig_interleaved_range(const CisParams &p, uint32_t cis_offset1, uint32_t iso, uint32_t guard, uint32_t *dlo,
                                         uint32_t *dhi) {
  uint32_t eof = eof_payload_us(p), span = lane_span_us(p);
  uint32_t lo = eof + guard;
  lo = (lo + 9) / 10 * 10;
  if (p.sub_itvl_us < 2 * eof + 2 * guard) return false;
  uint32_t hi = p.sub_itvl_us - eof - guard;
  if (cis_offset1 + span + guard < iso) {
    uint32_t hi2 = iso - guard - span - cis_offset1;
    if (hi2 < hi) hi = hi2;
  } else {
    return false;
  }
  hi -= hi % 10;
  if (hi < lo) return false;
  *dlo = lo;
  *dhi = hi;
  return true;
}

// CIS_Offset (us) that puts a CIS anchor at CIG-grid phase d when the ACL's anchors sit at grid phase a (valid when the
// ACL interval is a whole number of ISO intervals), as the smallest value >= lo_allowed.
static inline uint32_t cis_offset_for(uint32_t d, uint32_t a, uint32_t iso, uint32_t lo_allowed) {
  uint32_t v = (d % iso + iso - a % iso) % iso;
  while (v < lo_allowed) v += iso;
  return v;
}

// ---------------------------------------------------------------------------------------------
// GATT payloads
// ---------------------------------------------------------------------------------------------
// ASCS Enable (ASCS 1.0 Table 5.4) for one ASE with Streaming_Audio_Contexts metadata (BAP 4.3.2; LTV type 0x02).
static inline int build_ascs_enable(uint8_t ase_id, uint16_t contexts, uint8_t out[8]) {
  out[0] = 0x03;  // Enable
  out[1] = 1;     // Number_of_ASEs
  out[2] = ase_id;
  out[3] = 4;     // Metadata_Length
  out[4] = 3;     // LTV length
  out[5] = 0x02;  // Streaming_Audio_Contexts
  out[6] = (uint8_t)contexts;
  out[7] = (uint8_t)(contexts >> 8);
  return 8;
}
// VCS Volume Control Point (VCS 1.0 3.2.2): opcode, Change_Counter[, Volume_Setting]
static inline int build_vcs_set_abs(uint8_t change_counter, uint8_t volume, uint8_t out[3]) {
  out[0] = 0x04; out[1] = change_counter; out[2] = volume;
  return 3;
}
static inline int build_vcs_unmute(uint8_t change_counter, uint8_t out[2]) {
  out[0] = 0x05; out[1] = change_counter;
  return 2;
}

// ---------------------------------------------------------------------------------------------
// CSIS: Resolvable Set Identifier (CSIS 1.0.1 4.7-4.9). e() is AES-128 with the Core spec's MSO-first convention.
// ---------------------------------------------------------------------------------------------
static inline uint8_t aes_xt(uint8_t x) { return (uint8_t)((x << 1) ^ ((x & 0x80) ? 0x1B : 0)); }
static inline uint8_t aes_sbox(uint8_t x) {
  // computed S-box (multiplicative inverse in GF(2^8) + affine map): no table in flash
  uint8_t inv = 0;
  if (x) {
    uint8_t p = 1;  // find y with x*y = 1 by exponentiation x^254
    uint8_t b = x;
    for (int e = 254; e; e >>= 1) {
      if (e & 1) {
        uint8_t r = 0, aa = p, bb = b;
        while (bb) { if (bb & 1) r ^= aa; aa = aes_xt(aa); bb >>= 1; }
        p = r;
      }
      uint8_t r = 0, aa = b, bb = b;
      while (bb) { if (bb & 1) r ^= aa; aa = aes_xt(aa); bb >>= 1; }
      b = r;
    }
    inv = p;
  }
  uint8_t s = inv;
  for (int i = 1; i < 5; i++) s ^= (uint8_t)((inv << i) | (inv >> (8 - i)));
  return (uint8_t)(s ^ 0x63);
}
// FIPS-197 AES-128 encryption of one block (key, in, out in FIPS byte order).
static inline void aes128_encrypt(const uint8_t key[16], const uint8_t in[16], uint8_t out[16]) {
  uint8_t rk[176];
  for (int i = 0; i < 16; i++) rk[i] = key[i];
  uint8_t rcon = 1;
  for (int i = 16; i < 176; i += 4) {
    uint8_t t[4] = {rk[i - 4], rk[i - 3], rk[i - 2], rk[i - 1]};
    if (i % 16 == 0) {
      uint8_t u = t[0];
      t[0] = (uint8_t)(aes_sbox(t[1]) ^ rcon); t[1] = aes_sbox(t[2]); t[2] = aes_sbox(t[3]); t[3] = aes_sbox(u);
      rcon = aes_xt(rcon);
    }
    for (int j = 0; j < 4; j++) rk[i + j] = (uint8_t)(rk[i - 16 + j] ^ t[j]);
  }
  uint8_t s[16];
  for (int i = 0; i < 16; i++) s[i] = (uint8_t)(in[i] ^ rk[i]);
  for (int r = 1; r <= 10; r++) {
    uint8_t t[16];
    for (int i = 0; i < 16; i++) t[i] = aes_sbox(s[i]);
    // ShiftRows (column-major state)
    for (int c = 0; c < 4; c++)
      for (int row = 0; row < 4; row++) s[4 * c + row] = t[4 * ((c + row) % 4) + row];
    if (r != 10)
      for (int c = 0; c < 4; c++) {
        uint8_t *m = s + 4 * c;
        uint8_t a0 = m[0], a1 = m[1], a2 = m[2], a3 = m[3], x = (uint8_t)(a0 ^ a1 ^ a2 ^ a3);
        m[0] ^= (uint8_t)(x ^ aes_xt((uint8_t)(a0 ^ a1)));
        m[1] ^= (uint8_t)(x ^ aes_xt((uint8_t)(a1 ^ a2)));
        m[2] ^= (uint8_t)(x ^ aes_xt((uint8_t)(a2 ^ a3)));
        m[3] ^= (uint8_t)(x ^ aes_xt((uint8_t)(a3 ^ a0)));
      }
    for (int i = 0; i < 16; i++) s[i] ^= rk[16 * r + i];
  }
  for (int i = 0; i < 16; i++) out[i] = s[i];
}
// sih(k, r) = e(k, padding || r) mod 2^24. sirk_le: SIRK as read over GATT (least significant octet first).
static inline uint32_t csis_sih(const uint8_t sirk_le[16], uint32_t prand) {
  uint8_t k[16], m[16] = {0}, o[16];
  for (int i = 0; i < 16; i++) k[i] = sirk_le[15 - i];  // MSO first
  m[13] = (uint8_t)(prand >> 16); m[14] = (uint8_t)(prand >> 8); m[15] = (uint8_t)prand;
  aes128_encrypt(k, m, o);
  return ((uint32_t)o[13] << 16) | ((uint32_t)o[14] << 8) | o[15];
}
// rsi_le: the 6 octets of the RSI AD structure (LSO first: hash then prand).
static inline bool csis_rsi_resolves(const uint8_t sirk_le[16], const uint8_t rsi_le[6]) {
  uint32_t hash = rsi_le[0] | ((uint32_t)rsi_le[1] << 8) | ((uint32_t)rsi_le[2] << 16);
  uint32_t prand = rsi_le[3] | ((uint32_t)rsi_le[4] << 8) | ((uint32_t)rsi_le[5] << 16);
  return csis_sih(sirk_le, prand) == hash;
}

// ---------------------------------------------------------------------------------------------
// LE AES-CCM (Core 5.3 Vol 6 Part E 2: M = 4, L = 2, 13-octet nonce, 1 octet of additional data). Host-test reference for
// the keying the firmware hands to the hardware CCM engine; not used on the device.
//   nonce = packetCounter[38:0] LSO first, directionBit in octet 4 bit 7, then IV (8 octets, IV[7:0] first).
//   For a CIS: packetCounter = cisPayloadCounter, IV[31:0] = ACL IV[31:0] XOR the CIS Access Address (Part E 2.1).
// ---------------------------------------------------------------------------------------------
static inline void le_nonce(uint64_t ctr, uint8_t dir, const uint8_t iv[8], uint8_t nonce[13]) {
  for (int i = 0; i < 4; i++) nonce[i] = (uint8_t)(ctr >> (8 * i));
  nonce[4] = (uint8_t)(((ctr >> 32) & 0x7F) | (dir ? 0x80 : 0));
  for (int i = 0; i < 8; i++) nonce[5 + i] = iv[i];
}
// CIS IV from the ACL's (both in nonce order, IV[7:0] first)
static inline void cis_iv(const uint8_t acl_iv[8], uint32_t cis_aa, uint8_t out[8]) {
  for (int i = 0; i < 8; i++) out[i] = acl_iv[i];
  for (int i = 0; i < 4; i++) out[i] ^= (uint8_t)(cis_aa >> (8 * i));
}
// key: AES key in FIPS order (the Core prints SK MSO first, which is this order); aad: first header octet already masked.
// out: len payload octets ciphertext, then the 4-octet MIC (MSO first, as sent on air).
static inline void le_ccm_encrypt(const uint8_t key[16], const uint8_t nonce[13], uint8_t aad, const uint8_t *in, int len, uint8_t *out) {
  uint8_t b[16], x[16], a[16], sblk[16];
  // CBC-MAC: B0, B1 (AAD), payload blocks
  b[0] = 0x49;
  memcpy(b + 1, nonce, 13);
  b[14] = (uint8_t)(len >> 8);
  b[15] = (uint8_t)len;
  aes128_encrypt(key, b, x);
  memset(b, 0, 16);
  b[0] = 0x00; b[1] = 0x01; b[2] = aad;
  for (int i = 0; i < 16; i++) b[i] ^= x[i];
  aes128_encrypt(key, b, x);
  for (int o = 0; o < len; o += 16) {
    memset(b, 0, 16);
    int c = len - o < 16 ? len - o : 16;
    memcpy(b, in + o, c);
    for (int i = 0; i < 16; i++) b[i] ^= x[i];
    aes128_encrypt(key, b, x);
  }
  // CTR: A_i = 0x01 | nonce | i (16 bit, MSO first); S0 encrypts the MIC
  a[0] = 0x01;
  memcpy(a + 1, nonce, 13);
  for (int blk = 0, o = 0; o < len; blk++, o += 16) {
    a[14] = (uint8_t)((blk + 1) >> 8);
    a[15] = (uint8_t)(blk + 1);
    aes128_encrypt(key, a, sblk);
    int c = len - o < 16 ? len - o : 16;
    for (int i = 0; i < c; i++) out[o + i] = (uint8_t)(in[o + i] ^ sblk[i]);
  }
  a[14] = 0; a[15] = 0;
  aes128_encrypt(key, a, sblk);
  for (int i = 0; i < 4; i++) out[len + i] = (uint8_t)(x[i] ^ sblk[i]);
}

// =============================================================================================
// Reader c.9.4: LC3 octets per frame (LEA OCT 100 | 120 | 155)
// =============================================================================================
// 100 is Build B's size and every number below is c.9.3's for it (Sub_Interval, EM buffers, LLCP buffer). 120 and 155
// are the BAP 48_4 / 48_6 sizes; the Zen Air Plus's Sink PAC lists 0..155 octets per frame.
//
// EM (exchange memory) placement. Everything stays inside the TX-descriptor range c.9.3 already claims and checks
// (0x16F4..0x18EB = TX descriptors 54..89: zero at boot, no stock CS pointing into it, checked by check_scratch_boot /
// check_resources), outside our own four TX descriptors 81..84 (0x186E..0x18A5). Whether the hardware writes the CIS
// MIC into the buffer after the payload is not proven (E2E3 and c.9.3 rewrite every buffer before it is sent, which would
// hide it), so the new sizes leave 4 bytes after each (even-length) payload; 100 keeps c.9.3's layout, which ran on air.
//   100: 0x16F4 / 0x1758 (stride 100), LLCP 0x17F0..0x181F           - c.9.3, unchanged
//   120: 0x16F4 / 0x1770 (stride 124), LLCP 0x17F0..0x181F           - E2E3's TM_BIG buffers, which carried 124-byte
//        encrypted payloads on the Picco (trains M2 / M4)
//   155: 0x16F4 / 0x1794 (stride 160), LLCP 0x1834..0x1863           - the right buffer would cover 0x17F0, so the
//        LLCP injection buffer moves just past it; all of it inside E2E3's proven TM_BIG span 0x16F4..0x1867
// Sub_Interval at LE 2M keeps at least 200 us between an encrypted sub-event's worst end (end of frame + 16 us MIC +
// the 386 us header-bit-4 extension cig_plan assumes) and the next start: 100 -> 1300 (Build B, 219 us), 120 -> 1400
// (239 us; the Sub_Interval E2E3 ran 124-byte payloads at on the Picco), 155 -> 1510 (209 us, the smallest 10 us step;
// never run on air). LE 1M only for 100 (1820 since the 6j 1M test: 1600 left 63 us before the next sub-event once the MIC was added).
static const uint16_t OCT_EM_SCRATCH_LO = 0x16F4, OCT_EM_SCRATCH_HI = 0x18EC;  // = rw.h SCRATCH_LO / SCRATCH_HI
static const uint16_t OCT_EM_OUR_TXD_LO = 0x186E, OCT_EM_OUR_TXD_HI = 0x18A6;  // TX descriptors 81..84

// A stock control structure's descriptor pointers tested against the scratch area (check_resources). +0x1C is a
// pointer in every FORMAT. +0x34 is one only outside the connection formats: in MST_CONNECT (0x02) / SLV_CONNECT
// (0x03) +0x2C..+0x3B hold the 16-octet session key of an encrypted ACL, so its word there is random.
// Returns 0 when nothing points into the scratch, else the offending offset (0x1C or 0x34) with its value in *val.
static inline int cs_scratch_ptr_hit(int format, uint16_t w1c, uint16_t w34, uint16_t *val) {
  const bool connection = format == 0x02 || format == 0x03;
  const uint16_t p1c = w1c & 0x7FFF, p34 = w34 & 0x7FFF;
  if (p1c >= OCT_EM_SCRATCH_LO && p1c < OCT_EM_SCRATCH_HI) { *val = p1c; return 0x1C; }
  if (!connection && p34 >= OCT_EM_SCRATCH_LO && p34 < OCT_EM_SCRATCH_HI) { *val = p34; return 0x34; }
  return 0;
}
static const uint16_t OCT_EM_TMBIG_HI = 0x1868;                                // E2E3's TM_BIG buffers ended here
static const int OCT_LLCP_BYTES = 48;
static const int OCT_MAX = 155;
struct OctLayout {
  uint8_t octets;
  uint16_t lane_buf[2];   // EM payload buffer of CIS 1 (left) / CIS 2 (right)
  uint16_t stride;        // bytes reserved per buffer
  uint16_t llcp_buf;      // EM LLCP injection buffer (48 bytes)
  uint32_t sub_itvl_2m;   // Sub_Interval at LE 2M, us
  uint32_t sub_itvl_1m;   // at LE 1M (0 = not offered)
};
static inline bool oct_layout(int octets, OctLayout *o) {
  memset(o, 0, sizeof(*o));
  o->octets = (uint8_t)octets;
  switch (octets) {
    case 100: o->lane_buf[0] = 0x16F4; o->lane_buf[1] = 0x1758; o->stride = 100; o->llcp_buf = 0x17F0;
              o->sub_itvl_2m = 1300; o->sub_itvl_1m = 1820; return true;  // 1M: 1820 since the 6j test (1600 left 63 us with a MIC)
    case 120: o->lane_buf[0] = 0x16F4; o->lane_buf[1] = 0x1770; o->stride = 124; o->llcp_buf = 0x17F0;
              o->sub_itvl_2m = 1400; return true;
    case 155: o->lane_buf[0] = 0x16F4; o->lane_buf[1] = 0x1794; o->stride = 160; o->llcp_buf = 0x1834;
              o->sub_itvl_2m = 1510; return true;
    default: return false;
  }
}
static inline uint32_t oct_sub_itvl(int octets, uint8_t phy_bit) {
  OctLayout o;
  if (!oct_layout(octets, &o)) return 0;
  return phy_bit == 0x02 ? o.sub_itvl_2m : o.sub_itvl_1m;
}
// [a, a+al) and [b, b+bl) overlap
static inline bool oct_overlap(uint32_t a, uint32_t al, uint32_t b, uint32_t bl) { return a < b + bl && b < a + al; }
// The layout's EM promises (host-tested): inside the claimed scratch, clear of our TX descriptors and of each other,
// each buffer at least the payload, 4-byte aligned.
static inline bool oct_layout_valid(const OctLayout &o, const char **why) {
  for (int i = 0; i < 2; i++) {
    uint32_t b = o.lane_buf[i];
    if (o.stride < o.octets) { *why = "buffer smaller than the payload"; return false; }
    // room for a MIC after the (even-length) payload, except c.9.3's 100-octet layout, which ran on air
    if (o.octets != 100 && o.stride < ((o.octets + 1) & ~1) + 4) { *why = "no room for a MIC after the payload"; return false; }
    if (b & 3) { *why = "buffer not 4-byte aligned"; return false; }
    if (b < OCT_EM_SCRATCH_LO || b + o.stride > OCT_EM_SCRATCH_HI) { *why = "buffer outside the claimed scratch"; return false; }
    if (oct_overlap(b, o.stride, OCT_EM_OUR_TXD_LO, OCT_EM_OUR_TXD_HI - OCT_EM_OUR_TXD_LO)) { *why = "buffer over our TX descriptors"; return false; }
    if (oct_overlap(b, o.stride, o.llcp_buf, OCT_LLCP_BYTES)) { *why = "buffer over the LLCP buffer"; return false; }
  }
  if (oct_overlap(o.lane_buf[0], o.stride, o.lane_buf[1], o.stride)) { *why = "the two buffers overlap"; return false; }
  if (o.llcp_buf & 3) { *why = "LLCP buffer not 4-byte aligned"; return false; }
  if (o.llcp_buf < OCT_EM_SCRATCH_LO || o.llcp_buf + OCT_LLCP_BYTES > OCT_EM_SCRATCH_HI) { *why = "LLCP buffer outside the scratch"; return false; }
  if (oct_overlap(o.llcp_buf, OCT_LLCP_BYTES, OCT_EM_OUR_TXD_LO, OCT_EM_OUR_TXD_HI - OCT_EM_OUR_TXD_LO)) { *why = "LLCP buffer over our TX descriptors"; return false; }
  *why = "ok";
  return true;
}
