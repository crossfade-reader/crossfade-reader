// Build B: CIS manager - one CIG with up to two CISes (lane 0 = CIS 1 on the left bud's ACL, lane 1 = CIS 2 on the
// right bud's ACL), LC3 payloads, Flush Timeout 6.
//
// 1. Procedure per lane (task on core 0, priority 2, below the controller task), as Build A: checks -> LL_CIS_REQ
//    (injected on that lane's ACL) -> LL_CIS_RSP / LL_REJECT_EXT_IND / LL_UNKNOWN_RSP -> LL_CIS_IND -> schedule ->
//    supervision; LL_CIS_TERMINATE_IND on request. LL_CLOCK_ACCURACY_REQ is answered on the link it came from.
// 2. CIG layout (cis_pure.h cig_plan / cis2_d_range): CIS 1 at the CIG anchor (= ACL 1 anchor + CIS_Offset, Build A),
//    CIS 2 d us later (2600 <= d <= d_max) wherever the right bud's ACL leaves room; CIG_Sync_Delay announced in CIS 1's
//    LL_CIS_IND is the upper bound d_max + CIS event; CIS 2's CIS_Sync_Delay = CIG_Sync_Delay - d. CIS 2's CIS_Offset
//    window is computed from where ACL 2's anchors sit on the CIG grid.
// 3. Schedule: four CIG slots per 10 ms ISO interval (CIS 1 se1/se2, CIS 2 se1/se2), each its own event through the
//    stock arbiter, exactly Build A's / E2E3's machinery (r_sch_arb_insert at a fixed time, prio 20, cb_start writes
//    CS 6+slot and TX descriptor 81+slot and calls r_sch_prog_push, end-of-frame callback reads TXDONE / RX descriptor).
//    Slots of a lane that is not running are never inserted.
// 4. Content per sub-event (Core 5.3 Vol 6 Part B 4.5.13.3 / 4.5.13.5 / 4.5.9, BN 1, FT 6): payload n = the SDU of CIS
//    event n; sent in events n..n+5 until acknowledged, flushed at the end of event n+5; payload n+1 only after n is
//    acknowledged or flushed; SN = n & 1. Unframed CIS Data PDU, LLID 00, 100 octets of LC3 (the lane's ASE is
//    Streaming and the encoder delivered that frame) or 0 octets (a zero-length SDU: before Streaming, or frame missing).
//    The content of a payload is fixed at its first transmission. After an acknowledgement or a reply with CIE the
//    lane's event ends: an already pushed next sub-event is late-written to a CIS Null PDU (Build A); with a backlog
//    (acknowledged, no CIE, the next payload already due) it is late-written to that payload instead.
//    CS per sub-event: CIS access address, the lane's ACL CRC init, 2M, FH off + CSA#2 channel of the lane's ACL map,
//    MAXEVTIME 1 (E2E3 A5e: no CIE extension once the exchange exceeds 625 us, which a 100-octet exchange always does),
//    RXMAXBUF 16 (the earbud sends no payloads; Build A run 3's 786/850 us overruns were replies with a corrupted length).
// 5. CrossFade 4d: either lane may end on its own. The CIG clock (E.t0, E.iso_hs, E.next_seq) is set once, when CIS 1
//    creates the group, and after that depends on no ACL: every sub-event's time is E.t0 + event x ISO_Interval + the
//    lane's own off_hus + k x Sub_Interval (seq_time). A lane whose bud goes stops alone (lane_stop: its waiting
//    sub-events removed, its running one waited for, its two CS slots cleared) while the other lane's CIS is up; the
//    other lane's times, payload numbers, keys and channels do not change. The returning bud's CIS joins the running
//    group the way CIS 2 always has (begin_join / build_and_queue_ind_join), into its own lane, on its own side of the
//    other. With no CIS left up, everything stops as before 4d (stop_all).
//
// ISR-side code: IRAM only, DRAM data only, no printing, no switch tables.
#include "../audio/AudioConfig.h"

#if CROSSFADE_AUDIO && CROSSFADE_AUDIO_LE

#include "app.h"
#include "cis_pure.h"
#include "link_log_pure.h"
#include "../audio/AudioLog.h"
#include "esp_memory_utils.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/idf_additions.h"
#include "llcp.h"
#include "rw.h"

#ifndef BUILDB_CIS_PHY
#define BUILDB_CIS_PHY 2
#endif
#ifndef BUILDB_FT
#define BUILDB_FT 6
#endif

namespace {
// ---------------------------------------------------------------------------------------------
// Configuration
// ---------------------------------------------------------------------------------------------
const uint8_t NSE = 2;             // sub-events per CIS event
const int NLANE = 2;
const int NT = NLANE * NSE;        // CIG slots per ISO interval = our CS / TX descriptor count
const uint32_t GUARD_US = 200;     // idle time between any two scheduled activities
const uint32_t INVALID = 0xFFFFFFFFu;
const int RING_N = 16;             // LC3 frames per lane (power of two)

struct Cfg {
  volatile uint8_t phy_bit;   // 0x02 2M, 0x01 1M
  volatile int32_t adj_hus;
  uint8_t lead;               // ACL events from "now" to connEventCount of LL_CIS_IND
  uint8_t req_lead;           // ... to connEventCount of LL_CIS_REQ (window reference)
  uint8_t sca;                // SCA we report in LL_CLOCK_ACCURACY_RSP (0 = 251..500 ppm, the safe side)
  volatile int verbose;
  uint8_t ft;
  volatile uint8_t arr;                  // CIG arrangement for the next CIS 1: 0 sequential, 1 interleaved
  volatile uint32_t ofs2_min, ofs2_max;  // CIS 2 CIS_Offset window override (us), 0 = computed from the layout
  volatile bool force2;                  // next CIS 2: proceed even if the layout check says collides / not decidable
  volatile uint8_t octets;               // Reader c.9.4: LC3 octets per frame for the next CIG (LEA OCT 100|120|155)
  // CrossFade 4d: a joining CIS at the first (0) or last (1) room offered. 4d.2: last is the default. Hardware (4d.1,
  // Zen Air Plus): with CIS 2 at the first room a returning left bud never fits and the group restarts (12 s of
  // silence); with it at the last 200 us the left bud rejoined in place, a right bud returning first did too, and both
  // earbuds played clean stereo there.
  volatile uint8_t join_at;
};
Cfg g_cfg = {BUILDB_CIS_PHY == 1 ? (uint8_t)0x01 : (uint8_t)0x02, 0, 8, 6, 0, 0, BUILDB_FT, 0, 0, 0, false, 100, 1};  // join_at 1 since 4d.2: see below

// The parameters both buds accepted in Config QoS (E4 / Build A), mapped to the link layer: CIG 1, CIS 1 (left) /
// CIS 2 (right), SDU interval 10000 us, unframed, max SDU 100 -> BN_C_To_P 1, Max_PDU 100; nothing from the earbud
// (BN_P_To_C 0, Max_PDU 0, FT_P_To_C 1 as in Build A). NSE 2 at 1300 us and FT 6: see BUILDB-NOTES.md (timing).
CisParams make_params(uint8_t phy, uint8_t cis_id) {
  CisParams p;
  memset(&p, 0, sizeof(p));
  p.cig_id = 1;
  p.cis_id = cis_id;
  p.phy_c2p = p.phy_p2c = phy;
  p.max_sdu_c2p = g_cfg.octets;  // Reader c.9.4: 100 (Build B) unless LEA OCT chose 120 / 155
  p.max_sdu_p2c = 0;
  p.framed = 0;
  p.sdu_itvl_c2p = 10000;
  p.sdu_itvl_p2c = 10000;
  p.max_pdu_c2p = g_cfg.octets;
  p.max_pdu_p2c = 0;
  p.nse = NSE;
  // sequential: CIS 1's two sub-events back to back, CIS 2 after them; interleaved: twice the Sub_Interval, CIS 2's
  // sub-events in the gaps (CIG_Sync_Delay / CIS 2 position follow, see the LL_CIS_RSP handling)
  // Reader c.9.4: 1300 / 1600 at 100 octets as Build B; 1400 / 1510 at 120 / 155 (2M only; cis_pure.h oct_layout)
  p.sub_itvl_us = oct_sub_itvl(g_cfg.octets, phy) * (g_cfg.arr ? 2 : 1);
  p.bn_c2p = 1;
  p.bn_p2c = 0;
  p.ft_c2p = g_cfg.ft;
  p.ft_p2c = 1;
  p.iso_itvl_125 = 8;
  p.off_min_us = 3000;
  // 6j 1M test: at 1M the two lanes span 6.6 ms, so the latest start that still ends before the next ACL anchor is
  // just after 3.1 ms (the window sent to the earbud is computed from the ACL reservation below, as before).
  p.off_max_us = phy == 0x01 ? 3100 : 4000;
  return p;
}

// ---------------------------------------------------------------------------------------------
// Engine (ISR side)
// ---------------------------------------------------------------------------------------------
const int POOL = 8;
const int K_AHEAD = 3;
// Reader (c.9): 256 (Build B 512) to fit the reader's internal RAM: 640 ms of records (4 per 10 ms) for the CIS task,
// which takes up to 128 per pass; a record it misses only costs statistics ("records lost" in [SUM+]).
const int LOGN = 256;  // sub-event records, power of two
const uint8_t PRIO = 20;
const uint32_t DUMMY_MAGIC = 0xB1B00000u;
const int32_t LW_MIN_HUS = 500;  // no late write closer than 250 us to the sub-event start

enum : uint32_t {
  F_INSERTED = 1u << 0, F_REJECTED = 1u << 1, F_STARTED = 1u << 2, F_PUSHED = 1u << 3, F_DONE = 1u << 4, F_CANCEL = 1u << 5,
  F_SLOTBUSY = 1u << 6, F_STOPPED = 1u << 7, F_NOET = 1u << 8, F_RXREC = 1u << 9, F_FOREIGN = 1u << 10,
  F_SKIPPED = 1u << 11,  // not pushed: the lane's event was already over (acknowledged / CIE / nothing due)
  F_LATEW = 1u << 12,    // late-written to a Null PDU after it had been pushed
  F_TOOLATE = 1u << 13,  // should have been late-written but was inside 250 us of its start
  F_ACK = 1u << 14,      // this sub-event's PDU was acknowledged
  F_NULL = 1u << 15,     // went on air as a CIS Null PDU
  F_IDLE = 1u << 16,     // slot of a lane that is not running: never inserted
  F_LATEP = 1u << 17,    // late-written to the next payload (backlog)
  F_DATA = 1u << 18,     // carried 100 octets of LC3
  F_FIRSTTX = 1u << 19,  // first transmission of that payload
  F_STALE = 1u << 20,    // acknowledged a payload that was already acknowledged
  F_MISSING = 1u << 21,  // the lane was streaming but the encoder had no frame for this payload (sent zero-length)
};
struct EvRec {
  volatile uint32_t seq;
  uint32_t req_hs;
  uint16_t req_hus;
  volatile uint32_t flags;
  int16_t start_lead, eof_lag, lw_margin;
  uint16_t trc_set, trc_eof, txd_eof, phce, rx_stat, rx_hdr, rx_fcnt;
  uint32_t rx_clkn;
  uint32_t pn;  // lane-local payload number carried (INVALID: Null PDU)
  int8_t rssi, et_idx;
  uint8_t ch, eof_irq, rx_descs, ins_rc;
  uint32_t et_raw;
};
// CrossFade 4b: the records and the frame rings (19.5 KB) are no longer static: they are taken from internal RAM when
// the earbud link starts the radio (cis_mem_alloc, before the controller takes its share) and given back once it
// is down (cis_mem_free), so a start that never uses the earbuds does not pay for them. Internal RAM by name: the
// controller's interrupts read and write both, also while the flash cache is off. The pointers themselves are .bss.
EvRec *g_rec = nullptr;

enum { E_FREE = 0, E_INSERTED, E_STARTED, E_REMOVING };
struct MyElt {
  sch_arb_elt_t e;
  volatile uint8_t state;
  uint8_t k;
  uint32_t seq;
};
DRAM_ATTR MyElt g_pool[POOL];

// Reader c.9.4: frames hold up to 155 octets (LEA OCT); the octets a running CIG carries are E.octets.
const int FRAME_MAX = 156;
// cis_pure.h's layout table describes rw.h's EM claims: keep them in step.
static_assert(OCT_EM_SCRATCH_LO == SCRATCH_LO && OCT_EM_SCRATCH_HI == SCRATCH_HI, "EM scratch bounds");
static_assert(OCT_EM_OUR_TXD_LO == EM_TXD + 81 * TXD_SIZE && OCT_EM_OUR_TXD_HI == EM_TXD + 85 * TXD_SIZE, "our TX descriptors");
static_assert(LLCP_INJ_BUF == 0x17F0 && LLCP_INJ_BUF_155 == 0x1834, "LLCP injection buffers");
static_assert(FRAME_MAX >= OCT_MAX, "frame buffers must hold the largest LEA OCT size");
uint32_t mic_us(const CisParams &p) { return p.phy_c2p == 0x02 ? 16 : 32; }  // 4 octets on air
struct Frame {
  volatile uint32_t pn;
  uint8_t d[FRAME_MAX];
};
Frame (*g_ring)[RING_N] = nullptr;  // [NLANE][RING_N], see g_rec

struct LaneEv {          // one CIS event of one lane (ring of 4 by engine event)
  volatile uint32_t ev;  // engine event number
  uint8_t ch[NSE];
  volatile uint8_t end_k;  // 0xFF: event still open; else nothing is sent after this sub-event
  volatile uint8_t ack_k;  // 0xFF: no acknowledgement yet in this event
};
struct Lane {
  volatile bool on;            // sub-events of this lane are scheduled
  volatile uint32_t base;      // engine event of this CIS's event 0 (cisEventCounter = engine event - base)
  uint32_t off_hus;            // anchor offset from the CIG anchor (half-us)
  uint32_t aa, crcinit;
  uint16_t chan_id;
  uint8_t chmap[5], remap[37], nused;
  volatile bool map_pending;
  uint8_t chmap_n[5], remap_n[37], nused_n;
  uint32_t map_hs;
  uint16_t map_hus;
  volatile uint32_t map_switch_ev;
  TxSched tx;                  // payload numbers are lane-local (= cisEventCounter of their own event)
  volatile uint32_t tx_pn_pub; // tx.pn for the encoder task
  volatile uint32_t last_begun;  // lane event whose start bookkeeping (flush) ran
  volatile uint32_t last_tx_pn;  // payload put on air most recently
  volatile bool last_tx_data;    // ... and whether it carried a frame (content fixed at the first transmission)
  volatile bool audio;           // the ASE is Streaming: payloads carry LC3 frames
  volatile uint32_t audio_from;  // first payload number that should carry a frame
  uint16_t buf;                  // EM payload buffer
  // Encrypted CIS (Core Vol 6 Part B 4.5.13.7, Part E 2.1): same session key as the lane's ACL, IV = ACL IV with the CIS
  // access address XORed into IV[31:0], packetCounter = cisPayloadCounter, direction bit 1 (the hardware's, as Central).
  // Only PDUs with a non-zero payload are encrypted (+4-octet MIC); empty / Null PDUs go out as they are.
  bool enc;
  uint16_t sk_w[8], iv_w[4];     // CS words as the hardware takes them (FIPS key order / nonce order)
  uint8_t cur_pl[FRAME_MAX];     // plaintext of the payload on air (rewritten into the EM buffer before each encrypted send)
  volatile uint32_t first_data_ev;  // engine event of the first LC3 payload (the first PDU that carries a MIC when encrypted)
  volatile uint32_t buf_pn;      // payload whose frame the EM buffer holds
  LaneEv evs[4];
  volatile bool established;
  volatile uint32_t est_ev, last_ok_ev;  // engine events
  // counters since the lane started (the task takes per-window differences)
  volatile uint32_t ok_total, sent_data, sent_zero, missing, ack1_se1, ack1_se2, ack_later, flushed, flushed_unsent, data_tx,
      zero_tx, null_tx, late_payload, late_null, toolate, ack_hw, ack_sw, ack_disagree, stale_ack,
      cie_backlog,  // the earbud closed the event (CIE) although the next payload was already due
      pl_refresh, pl_refresh_late, rx_mic;  // encrypted: plaintext rewrites at an end of frame, too late for one, MIC errors
};
struct Eng {
  volatile bool active;
  uint8_t octets;        // Reader c.9.4: LC3 octets per payload of this CIG (latched at CIS 1's start; 0 = 100)
  uint16_t lane_buf[2];  // ... and the EM payload buffers that size takes (0 = rw.h LANE_BUF, the 100-octet ones)
  uint8_t txpwr;
  uint16_t ratecntl, rxwin;
  uint32_t sub_hus, iso_hs, reserve;
  uint32_t t0_hs;
  uint16_t t0_hus;
  uint32_t old_aa[NLANE];  // per lane: a previous access address that may still sit in one of its slots (4d: both lanes)
  volatile uint32_t next_seq, resolved;
  volatile uint8_t inflight;
  Lane ln[NLANE];
  volatile uint32_t unknown_irq, bad_dummy, foreign, stray_cancel, rx_irqs, skip_push, skip_insert;
  volatile int64_t last_eof_us;
};
DRAM_ATTR Eng E;
// 6j: the level set by cis_set_txpwr (0: none, the stream copies the level of the link it rides on, as before).
DRAM_ATTR volatile uint8_t g_txpwr_set = 0;

void cb_start(sch_arb_elt_t *e);
void cb_cancel(sch_arb_elt_t *e);
void frm_cbk(uint32_t ts, uint32_t dummy, uint8_t irq);

RW_INLINE uint32_t seq_ev(uint32_t s) { return s / NT; }
RW_INLINE int seq_j(uint32_t s) { return (int)(s % NT); }
RW_INLINE int j_lane(int j) { return j / NSE; }
RW_INLINE int j_k(int j) { return j % NSE; }
RW_INLINE int16_t clamp16(int32_t v) { return (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v); }

RW_INLINE bool slot_writable(int cs) {
  int f = cs_format(cs);
  if (f == 0) return true;
  if (f != FMT_MST_CONNECT) return false;
  uint32_t a = cs_aa(cs);
  return (E.ln[0].aa && a == E.ln[0].aa) || (E.ln[1].aa && a == E.ln[1].aa) || (E.old_aa[0] && a == E.old_aa[0]) ||
         (E.old_aa[1] && a == E.old_aa[1]);
}

RW_IRAM void free_elt(MyElt *m) {
  m->state = E_FREE;
  if (E.inflight) E.inflight = E.inflight - 1;
}

RW_IRAM void advance_resolved() {
  uint32_t r = E.resolved;
  while (r < E.next_seq) {
    EvRec &L = g_rec[r & (LOGN - 1)];
    if (L.seq != r || !(L.flags & F_DONE)) break;
    r++;
  }
  E.resolved = r;
}

RW_IRAM void seq_time(uint32_t seq, uint32_t *hs, uint32_t *hus) {
  uint32_t ev = seq_ev(seq);
  int j = seq_j(seq);
  uint32_t t = E.t0_hus + E.ln[j_lane(j)].off_hus + (uint32_t)j_k(j) * E.sub_hus;
  *hs = (E.t0_hs + ev * E.iso_hs + t / HUS_PER_HS) & HS_MASK;
  *hus = t % HUS_PER_HS;
}

RW_INLINE bool lane_runs(const Lane &l, uint32_t ev) { return l.on && (int32_t)(ev - l.base) >= 0; }

// Channels of one CIS event of a lane (CSA#2, counter = 16 LSBs of that CIS's cisEventCounter); adopts a pending
// channel map of the lane's ACL for the first CIS event that starts after the ACL instant.
RW_IRAM void lane_event_channels(Lane &l, uint32_t ev, uint32_t hs, uint32_t hus) {
  if (l.map_pending && time_diff(hs, hus, l.map_hs, l.map_hus) > 0) {
    for (int i = 0; i < 5; i++) l.chmap[i] = l.chmap_n[i];
    for (int i = 0; i < 37; i++) l.remap[i] = l.remap_n[i];
    l.nused = l.nused_n;
    l.map_pending = false;
    l.map_switch_ev = ev - l.base;
  }
  LaneEv &S = l.evs[ev & 3];
  csa2_cis_channels((uint16_t)(ev - l.base), l.chan_id, l.chmap, l.remap, l.nused, NSE, S.ch, nullptr, nullptr);
  S.ev = ev;
  S.end_k = 0xFF;
  S.ack_k = 0xFF;
}

// Start of lane event e, run once from the first sub-event of that event that reaches cb_start (by then every earlier
// sub-event of the lane has ended): payloads whose flush point has passed are dropped.
RW_IRAM void lane_begin(Lane &l, uint32_t e) {
  if (l.last_begun != INVALID && (int32_t)(e - l.last_begun) <= 0) return;
  l.last_begun = e;
  uint32_t before = l.tx.pn;
  uint32_t n = txs_event_start(l.tx, e);
  if (n) {
    l.flushed = l.flushed + n;
    for (uint32_t p = before; p < before + n; p++)
      if (l.last_tx_pn == INVALID || (int32_t)(p - l.last_tx_pn) > 0) l.flushed_unsent = l.flushed_unsent + 1;
    l.tx_pn_pub = l.tx.pn;
  }
}

RW_INLINE uint16_t null_phce() { return phce_word(0, 0, 0, 2); }  // CIS Null PDU: NPI (bit 6), length 0
RW_INLINE uint16_t data_phce(int len) { return phce_word(len, 0, 0, 0); }  // unframed CIS Data PDU, LLID 00

// The PDU for payload pn of a lane: puts the frame into the lane's EM buffer when needed. The content of a payload
// number is decided at its first transmission and kept for its retransmissions.
// buf_idle: no sub-event of this lane is on air with the EM buffer right now (an encrypted lane then rewrites the
// plaintext: whether the CCM engine leaves the buffer untouched is not known, so it is never trusted to).
RW_IRAM uint16_t lane_pdu(int lane, uint32_t pn, uint32_t *fl, bool buf_idle) {
  Lane &l = E.ln[lane];
  bool first = l.last_tx_pn == INVALID || pn != l.last_tx_pn;
  bool data;
  if (!first) {
    data = l.last_tx_data && l.buf_pn == pn;
    if (data && l.enc && buf_idle) em_put(l.buf, l.cur_pl, E.octets);
  } else {
    data = false;
    if (l.audio && (int32_t)(pn - l.audio_from) >= 0) {
      Frame &f = g_ring[lane][pn & (RING_N - 1)];
      if (f.pn == pn) {
        const int n = E.octets;
        for (int i = 0; i < n; i++) l.cur_pl[i] = f.d[i];
        if (f.pn == pn) {  // not overwritten meanwhile (the encoder works RING_N - 6 frames ahead at most)
          em_put(l.buf, l.cur_pl, n);
          l.buf_pn = pn;
          data = true;
        }
      }
      if (!data) {
        *fl |= F_MISSING;
        l.missing = l.missing + 1;
      }
    }
    l.last_tx_pn = pn;
    l.last_tx_data = data;
    *fl |= F_FIRSTTX;
    if (data) l.sent_data = l.sent_data + 1;
    else l.sent_zero = l.sent_zero + 1;
  }
  if (data) {
    *fl |= F_DATA;
    l.data_tx = l.data_tx + 1;
    return data_phce(E.octets + (l.enc ? 4 : 0));  // TXLEN includes the MIC the hardware appends (E2E3 B2)
  }
  l.zero_tx = l.zero_tx + 1;
  return data_phce(0);
}

RW_IRAM void refill() {
  int budget = 16;  // bounded work per call (ISR context); a stalled arbiter is caught by the task's stall check
  while (E.active && E.inflight < K_AHEAD && budget-- > 0) {
    uint32_t seq = E.next_seq;
    uint32_t ev = seq_ev(seq);
    int j = seq_j(seq);
    int lane = j_lane(j);
    uint8_t k = (uint8_t)j_k(j);
    Lane &l = E.ln[lane];
    EvRec &L = g_rec[seq & (LOGN - 1)];
    L.seq = seq;
    E.next_seq = seq + 1;
    if (!lane_runs(l, ev)) {
      L.flags = F_IDLE | F_DONE;
      continue;
    }
    uint32_t hs, hus;
    seq_time(seq, &hs, &hus);
    if (k == 0) lane_event_channels(l, ev, hs, hus);
    LaneEv &S = l.evs[ev & 3];
    L.flags = 0;
    L.req_hs = hs;
    L.req_hus = (uint16_t)hus;
    L.start_lead = L.eof_lag = L.lw_margin = 0;
    L.trc_set = L.trc_eof = L.txd_eof = L.phce = L.rx_stat = L.rx_hdr = L.rx_fcnt = 0;
    L.rx_clkn = 0;
    L.pn = INVALID;
    L.rssi = 0;
    L.et_idx = -1;
    L.ch = S.ev == ev ? S.ch[k] : 0;
    L.eof_irq = 0xFF;
    L.rx_descs = 0;
    L.ins_rc = 0xFF;
    L.et_raw = 0;
    if (k > 0 && S.ev == ev && S.end_k != 0xFF && S.end_k < k) {  // never inserted
      L.flags = F_SKIPPED | F_DONE;
      E.skip_insert = E.skip_insert + 1;
      continue;
    }
    int idx = -1;
    for (int i = 0; i < POOL; i++)
      if (g_pool[i].state == E_FREE) { idx = i; break; }
    if (idx < 0) { E.next_seq = seq; return; }
    MyElt &m = g_pool[idx];
    m.e.next = nullptr;
    m.e.time.hs = hs;
    m.e.time.hus = hus;
    m.e.asap_limit = 0;
    m.e.duration_min = E.reserve;
    m.e.asap_settings = 0;
    m.e.current_prio = PRIO;
    m.e.stop_latency = 0;
    m.e.cb_start = cb_start;
    m.e.cb_stop = nullptr;
    m.e.cb_cancel = cb_cancel;
    m.k = (uint8_t)idx;
    m.seq = seq;
    m.state = E_INSERTED;
    bool sane = m.e.duration_min >= 625 && m.e.duration_min <= 400625 && m.e.time.hus <= 624;
    uint8_t rc = sane ? arb_insert(&m.e) : 0xEE;
    L.ins_rc = rc;
    if (rc == 0) {
      E.inflight = E.inflight + 1;
      L.flags |= F_INSERTED;
    } else {
      m.state = E_FREE;
      L.flags |= F_REJECTED | F_DONE;
    }
  }
}

RW_IRAM void take_rx(EvRec &L, uint8_t cs) {
  RxInfo r;
  for (int g = 0; g < RXD_COUNT + 2 && rx_take(cs, &r); g++) {
    if (L.rx_descs < 255) L.rx_descs++;
    bool keep = !(L.flags & F_RXREC) || ((L.rx_stat & RXS_SYNC) && !(r.stat & RXS_SYNC));
    if (!keep) continue;
    L.flags |= F_RXREC;
    L.rx_stat = r.stat;
    L.rx_hdr = r.hdr;
    L.rx_clkn = r.clkn;
    L.rx_fcnt = r.fcnt;
    L.rssi = (int8_t)(r.chass & 0xFF);
  }
}

// The next sub-event of the same lane event is already pushed but must change: to a Null PDU (event over) or to the
// next payload (backlog). Only if it starts 250 us or more from now.
RW_IRAM void late_write(uint32_t seq, bool to_null) {
  EvRec &L = g_rec[seq & (LOGN - 1)];
  if (L.seq != seq || !(L.flags & F_PUSHED) || (L.flags & (F_DONE | F_LATEW | F_LATEP | F_TOOLATE | F_NULL))) return;
  int j = seq_j(seq);
  int lane = j_lane(j);
  Lane &l = E.ln[lane];
  rw_time_t now = time_now();
  int32_t margin = time_diff(L.req_hs, L.req_hus, now.hs, now.hus);
  L.lw_margin = clamp16(margin);
  if (margin < LW_MIN_HUS) {
    L.flags |= F_TOOLATE;
    l.toolate = l.toolate + 1;
    return;
  }
  if (to_null) {
    txd_write(OUR_TXD[j], l.buf, null_phce(), 0);
    cs_patch_trc(j, E.txpwr);
    L.phce = null_phce();
    L.trc_set = E.txpwr;
    L.pn = INVALID;
    L.flags |= F_LATEW | F_NULL;
    l.late_null = l.late_null + 1;
  } else {
    uint32_t pn = l.tx.pn;
    uint32_t fl = 0;
    uint16_t phce = lane_pdu(lane, pn, &fl, true);  // the previous sub-event of this lane has ended
    uint16_t trc = (uint16_t)(E.txpwr | (txs_sn(pn) ? TRC_SN : 0));
    txd_write(OUR_TXD[j], l.buf, phce, 0);
    if (l.enc) cs_patch_txctr(j, pn);
    cs_patch_trc(j, trc);
    L.phce = phce;
    L.trc_set = trc;
    L.pn = pn;
    L.flags |= F_LATEP | fl;
    l.late_payload = l.late_payload + 1;
    if ((fl & F_DATA) && l.first_data_ev == INVALID) l.first_data_ev = seq_ev(seq);
  }
}

RW_IRAM void cb_start(sch_arb_elt_t *e) {
  MyElt *m = (MyElt *)e;
  uint32_t seq = m->seq;
  EvRec &L = g_rec[seq & (LOGN - 1)];
  rw_time_t now = time_now();
  L.flags |= F_STARTED;
  L.start_lead = clamp16(time_diff(e->time.hs, e->time.hus, now.hs, now.hus));
  int j = seq_j(seq);
  int cs = OUR_CS[j];
  int lane = j_lane(j);
  Lane &l = E.ln[lane];
  uint32_t ev = seq_ev(seq);
  uint8_t k = (uint8_t)j_k(j);
  LaneEv &S = l.evs[ev & 3];
  // The CS slot is shared with the same slot one ISO interval earlier: it must have ended.
  bool busy = false;
  if (seq >= (uint32_t)NT) {
    const EvRec &P4 = g_rec[(seq - NT) & (LOGN - 1)];
    if (P4.seq == seq - NT && (P4.flags & F_PUSHED) && !(P4.flags & F_DONE)) {
      busy = true;
      if (P4.et_idx >= 0) {
        volatile uint16_t *t = em16(et_off(P4.et_idx));
        uint8_t st = (t[0] >> 3) & 7;
        if (et_raw(t) == P4.et_raw && st >= ET_TERM_NORMAL && st <= ET_SKIPPED) busy = false;
      }
    }
  }
  if (busy || !E.active || !lane_runs(l, ev)) {
    L.flags |= (busy ? F_SLOTBUSY : F_STOPPED) | F_DONE;
    arb_remove(e, true);
    free_elt(m);
    advance_resolved();
    refill();
    return;
  }
  if (!slot_writable(cs)) {  // last line of defence: never write a control structure that is not free or ours
    L.flags |= F_FOREIGN | F_DONE;
    E.foreign = E.foreign + 1;
    E.active = false;
    arb_remove(e, true);
    free_elt(m);
    advance_resolved();
    return;
  }
  uint32_t le = ev - l.base;
  if (S.ev == ev) lane_begin(l, le);
  if (S.ev != ev || (S.end_k != 0xFF && S.end_k < k) || !txs_pending(l.tx, le)) {
    L.flags |= F_SKIPPED | F_DONE;
    E.skip_push = E.skip_push + 1;
    arb_remove(e, true);
    free_elt(m);
    advance_resolved();
    refill();
    return;
  }
  uint32_t pn = l.tx.pn;
  uint32_t fl = 0;
  // the lane's previous sub-event (k-1, the slot before) may still be on air with the same buffer
  bool buf_idle = true;
  if (k > 0) {
    const EvRec &Pk = g_rec[(seq - 1) & (LOGN - 1)];
    if (Pk.seq == seq - 1 && (Pk.flags & F_PUSHED) && !(Pk.flags & F_DONE)) buf_idle = false;
  }
  uint16_t phce = lane_pdu(lane, pn, &fl, buf_idle);
  // SN = cisPayloadCounter & 1 of the payload carried; NESN 0: the earbud sends no payloads (BN_P_To_C 0), so
  // nextExpectedSeqNum never moves (Build A, accepted by the earbud for 12 000 events).
  uint16_t trc = (uint16_t)(E.txpwr | (txs_sn(pn) ? TRC_SN : 0));
  CsCfg c;
  c.aa = l.aa;
  c.crcinit = l.crcinit;
  c.ratecntl = E.ratecntl;
  c.ch = L.ch;
  c.link = 0;  // NULLRXLLIDFLT off: every reply, Null PDUs included, lands in an RX descriptor
  c.trc = trc;
  c.rxwin = E.rxwin;
  c.txdptr = (uint16_t)txd_off(OUR_TXD[j]);
  c.evtcnt = (uint16_t)le;
  c.minevt = 0;
  c.maxevt = 1;  // E2E3 A5e: no header-bit-4 (CIE) extension once the exchange is longer than 625 us
  c.rxmaxbuf = CIS_RXMAXBUF;
  c.skw = l.sk_w;
  c.ivw = l.iv_w;
  c.txctr = pn;  // packetCounter = cisPayloadCounter of the payload carried (Core Vol 6 Part E 2.1)
  if (l.enc) c.link = LC_TXCRYPT_EN | LC_RXCRYPT_EN;
  write_cs(j, c);
  txd_write(OUR_TXD[j], l.buf, phce, 0);
  L.trc_set = trc;
  L.phce = phce;
  L.pn = pn;
  L.flags |= fl;
  if ((fl & F_DATA) && l.first_data_ev == INVALID) l.first_data_ev = ev;
  sch_prog_params_t p;
  uint8_t *pp = (uint8_t *)&p;
  for (unsigned i = 0; i < sizeof(p); i++) pp[i] = 0;
  p.frm_cbk = frm_cbk;
  p.time = e->time;
  p.bandwidth = e->duration_min;
  p.dummy = DUMMY_MAGIC | m->k;
  p.prio_1 = e->current_prio;
  p.pti_prio = 15;  // RW_BLE_PTI_PRIO_AUTO, as the stock connection driver
  p.cs_idx = (uint8_t)cs;
  p.mode = 0;
  m->state = E_STARTED;
  prog_push(&p);
  L.flags |= F_PUSHED;
  uint16_t want = csptr_of(cs);
  for (int i = 0; i < ET_COUNT; i++) {
    volatile uint16_t *t = em16(et_off(i));
    if ((t[4] & 0x7FFF) == want && et_raw(t) == e->time.hs) {
      L.et_idx = (int8_t)i;
      L.et_raw = et_raw(t);
      break;
    }
  }
  if (L.et_idx < 0) L.flags |= F_NOET;
}

RW_IRAM void cb_cancel(sch_arb_elt_t *e) {
  MyElt *m = (MyElt *)e;
  if (m->state != E_INSERTED) {
    E.stray_cancel = E.stray_cancel + 1;
    return;
  }
  EvRec &L = g_rec[m->seq & (LOGN - 1)];
  L.flags |= F_CANCEL | F_DONE;
  free_elt(m);
  advance_resolved();
  refill();
}

RW_IRAM void frm_cbk(uint32_t ts, uint32_t dummy, uint8_t irq) {
  (void)ts;
  if ((dummy & 0xFFFF0000u) != DUMMY_MAGIC || (dummy & 0xFF) >= POOL) {
    E.bad_dummy = E.bad_dummy + 1;
    return;
  }
  MyElt *m = &g_pool[dummy & 0xFF];
  if (m->state != E_STARTED) {
    E.unknown_irq = E.unknown_irq + 1;
    return;
  }
  uint32_t seq = m->seq;
  EvRec &L = g_rec[seq & (LOGN - 1)];
  int j = seq_j(seq);
  uint8_t cs = OUR_CS[j];
  if (irq == IRQ_RX) {
    E.rx_irqs = E.rx_irqs + 1;
    take_rx(L, cs);
    return;
  }
  if (irq == IRQ_TX) return;
  if (!(irq == IRQ_EOF || irq == IRQ_EOF_ABORT || irq == IRQ_ABORT_AFTER_PRIO || irq == IRQ_SKIP)) {
    E.unknown_irq = E.unknown_irq + 1;
    return;
  }
  rw_time_t now = time_now();
  L.eof_lag = clamp16(time_diff(now.hs, now.hus, L.req_hs, L.req_hus));
  L.eof_irq = irq;
  volatile uint16_t *c = em16(cs_off(cs));
  volatile uint16_t *t = em16(txd_off(OUR_TXD[j]));
  L.trc_eof = c[0x18 / 2];
  L.txd_eof = t[0];
  take_rx(L, cs);
  int lane = j_lane(j);
  Lane &l = E.ln[lane];
  uint32_t ev = seq_ev(seq);
  uint8_t k = (uint8_t)j_k(j);
  LaneEv &S = l.evs[ev & 3];
  uint32_t le = ev - l.base;
  bool acked = false;
  if (irq == IRQ_EOF && S.ev == ev) {
    bool rx_ok = (L.flags & F_RXREC) && !(L.rx_stat & (RXS_SYNC | RXS_CRC | RXS_LEN));
    if ((L.flags & F_RXREC) && (L.rx_stat & RXS_MIC)) l.rx_mic = l.rx_mic + 1;
    bool closed = false;
    if (rx_ok) {
      l.last_ok_ev = ev;
      l.ok_total = l.ok_total + 1;
      if (!l.established) {
        l.established = true;
        l.est_ev = ev;
      }
      closed = (L.rx_hdr & 0x10) != 0;  // CIE: the earbud closes this CIS event
    }
    // Acknowledged: the hardware's TXDONE (proven in E2E3 / Build A) or, per Core 4.5.9, the NESN of a CRC-valid reply
    // differing from the SN we sent. Disagreements are counted.
    if (!(L.flags & F_NULL) && L.pn != INVALID) {
      bool hw = (L.txd_eof & 0x8000) != 0;
      bool sw = rx_ok && (((L.rx_hdr >> 2) & 1) != ((L.trc_set >> 13) & 1));
      if (hw != sw && rx_ok) l.ack_disagree = l.ack_disagree + 1;
      if (hw) l.ack_hw = l.ack_hw + 1;
      if (sw) l.ack_sw = l.ack_sw + 1;
      if (hw || sw) {
        L.flags |= F_ACK;
        if (txs_ack(l.tx, L.pn)) {
          acked = true;
          l.tx_pn_pub = l.tx.pn;
          if (le == L.pn) {
            if (k == 0) l.ack1_se1 = l.ack1_se1 + 1;
            else l.ack1_se2 = l.ack1_se2 + 1;
          } else {
            l.ack_later = l.ack_later + 1;
          }
          if (S.ack_k == 0xFF) S.ack_k = k;
        } else {
          L.flags |= F_STALE;
          l.stale_ack = l.stale_ack + 1;
        }
      }
    }
    if (closed && acked && txs_pending(l.tx, le)) l.cie_backlog = l.cie_backlog + 1;  // caught up one, closed before the next
    if (closed || (acked && !txs_pending(l.tx, le))) {
      if (S.end_k == 0xFF || k < S.end_k) S.end_k = k;
    }
  }
  E.last_eof_us = esp_timer_get_time();
  arb_remove(&m->e, true);
  L.flags |= F_DONE;
  free_elt(m);
  if (k + 1 < NSE && S.ev == ev) {
    if (S.end_k == k) late_write(seq + 1, true);
    else if (acked && txs_pending(l.tx, le)) late_write(seq + 1, false);
    else if (l.enc && (L.flags & F_DATA)) {
      // encrypted resend of the same payload in the next, already pushed sub-event: put the plaintext back now that
      // this sub-event no longer uses the buffer
      EvRec &N = g_rec[(seq + 1) & (LOGN - 1)];
      if (N.seq == seq + 1 && (N.flags & F_PUSHED) && !(N.flags & F_DONE) && N.pn == L.pn) {
        rw_time_t tn = time_now();
        if (time_diff(N.req_hs, N.req_hus, tn.hs, tn.hus) >= LW_MIN_HUS) {
          em_put(l.buf, l.cur_pl, E.octets);
          l.pl_refresh = l.pl_refresh + 1;
        } else {
          l.pl_refresh_late = l.pl_refresh_late + 1;
        }
      }
    }
  }
  advance_resolved();
  refill();
}

// ---------------------------------------------------------------------------------------------
// Task side
// ---------------------------------------------------------------------------------------------
enum Phase : uint8_t { PH_IDLE = 0, PH_REQ_SEND, PH_REQ_SENT, PH_IND_SEND, PH_IND_SENT, PH_RUN, PH_TERM_SEND, PH_TERM_SENT };
const char *phase_name(uint8_t p) {
  static const char *const n[] = {"idle", "sending LL_CIS_REQ", "waiting for LL_CIS_RSP", "sending LL_CIS_IND",
                                  "LL_CIS_IND queued, waiting for the CIS anchor", "CIS running", "sending LL_CIS_TERMINATE_IND",
                                  "waiting for the LL_CIS_TERMINATE_IND acknowledgement"};
  return p < 8 ? n[p] : "?";
}

struct Proc {
  volatile uint8_t phase;
  int slot, link;
  CisParams p;
  uint32_t acl_aa, crcinit;
  uint16_t acl_itvl_125, acl_timeout_10ms;
  uint32_t acl_itvl_hs;
  uint8_t chmap[5], remap[37], nused;
  uint8_t req_pdu[36], ind_pdu[16];
  uint16_t req_count, ind_count;      // connEventCount of LL_CIS_REQ / LL_CIS_IND
  CisRsp rsp;
  uint32_t cis_offset, aa;
  int64_t t_phase;
  uint32_t inj_seq;                   // g_inj.n_injected right after our last injection
  uint16_t ref_cnt;                   // ACL reference for the anchor projection
  uint32_t ref_hs;
  uint16_t ref_hus;
  uint32_t anchor_ind_hs;             // predicted ACL anchor of connEventCount (LL_CIS_IND)
  uint16_t anchor_ind_hus;
  bool anchor_checked, ind_acked_logged, req_acked_logged, ind_late_logged, est_logged;
  uint32_t est_deadline_ev;           // engine event: CIS lost if not established by then
  uint32_t last_chmap_seq;
  uint32_t d_lo, d_hi, v_lo, v_hi, d; // a joining lane (CIS 2; 4d: or CIS 1 back): its placement (us after the CIG anchor)
  bool d_known;                       // joining: d follows from a measured ACL phase (else taken from the anchor at LL_CIS_IND)
  uint32_t a2_iso;                    // joining: this lane's ACL anchor phase on the CIG grid mod 10 ms (incl. ADJ), when d_known
  bool forced;                        // lane 1: started with the layout check overridden
  bool enc;                           // the ACL is encrypted: this CIS is encrypted with its session key (4.5.13.7)
  uint16_t sk_w[8], ivbase_w[4];      // the ACL CS's SK / IV words (r_lld_con_enc_key_load layout)
  uint16_t acl_linkcntl;              // the ACL CS's LINKCNTL (TXCRYPT / RXCRYPT bits)
  bool enc_diag50, enc_diag300;       // encrypted-CIS diagnosis lines printed
  volatile uint8_t reject_code;       // last LL_REJECT_EXT_IND ErrorCode for LL_CIS_REQ (0 none, 0xFF LL_UNKNOWN_RSP)
  int64_t t_up;
  volatile bool failed;
  volatile bool failed_local;         // 5i: the failure was our own check before anything was asked of the bud
  volatile bool req_start, req_stop;
  bool join;                          // CrossFade 4d: this CIS joins a running CIG (CIS 2 always; CIS 1 when it returns)
};
Proc Q[NLANE];

volatile bool g_acl_down[2] = {false, false};
volatile bool g_sca_pending[LL_LINKS];
volatile uint8_t g_reject_err[LL_LINKS];  // LL_REJECT_EXT_IND (RejectOpcode LL_CIS_RSP) owed on that link (Core 5.1.15)

struct Glob {
  CisParams p;           // CrossFade 4d: the CIG's CIS parameters (CIS 1's at creation; a joining CIS uses the same)
  CigPlan plan;          // the CIG as announced: d = d_max, CIG_Sync_Delay = csd
  uint32_t d_min, d_max, csd;  // us: where CIS 2 may sit after CIS 1, the CIG_Sync_Delay announced
  uint8_t arr;           // arrangement CIS 1 was created with
  int32_t adj_hus;
  uint32_t rd_seq, lost_records;
  uint32_t foreign_seen;  // CrossFade 4d: E.foreign as last handled (the ISR clears E.active when it counts one)
  int64_t t_engine_start, t_last_sum, t_last_detail;
  uint32_t anomaly_lines;
} G;

// layout question from the loop task (answered by the CIS task: snapshots need core 0 with interrupts off)
// One question at a time, numbered: an answer counts only for the request with the same number.
volatile int g_lay_link = -1;
volatile int g_lay_lane = 1;  // CrossFade 4d: the lane that would join (lane 1 until 4d)
volatile uint32_t g_lay_dur = 0;
volatile uint32_t g_lay_req = 0, g_lay_ans = 0;
volatile int g_lay_res = 1;
char g_lay_why[200];

struct Stats {  // per lane, since the last summary / since the lane started
  uint32_t se_pushed, se_ran, se_skipped, se_rejected, se_cancel, se_slotbusy, se_abort, se_noet;
  uint32_t rx_ok, rx_crc, rx_none, ev_total, ev_noreply, cie, overrun;
  int32_t lead_min, lead_max, lag_min, lag_max, dt_min, dt_max;
  long rssi_sum;
  uint32_t rssi_n;
  int8_t rssi_min;  // 6h: the weakest reply (the link log)
  uint16_t hdr_v[4];
  uint32_t hdr_c[4], hdr_other;
  void clear() {
    memset(this, 0, sizeof(*this));
    lead_min = lag_min = dt_min = INT32_MAX;
    lead_max = lag_max = dt_max = INT32_MIN;
    rssi_min = 127;
  }
  void hdr_add(uint16_t h) {
    uint16_t v = h & 0xFF5F;
    for (int i = 0; i < 4; i++)
      if (hdr_c[i] && hdr_v[i] == v) { hdr_c[i]++; return; }
    for (int i = 0; i < 4; i++)
      if (!hdr_c[i]) { hdr_v[i] = v; hdr_c[i] = 1; return; }
    hdr_other++;
  }
};
Stats S1[NLANE], ST[NLANE];

struct Cnt {
  uint32_t ok, sent_data, sent_zero, missing, a1s1, a1s2, alater, flushed, unsent, data_tx, zero_tx, late_p, late_n, toolate, hw, sw,
      dis, stale, cie_backlog;
};
Cnt cnt_of(const Lane &l) {
  Cnt c;
  c.ok = l.ok_total; c.sent_data = l.sent_data; c.sent_zero = l.sent_zero; c.missing = l.missing; c.a1s1 = l.ack1_se1;
  c.a1s2 = l.ack1_se2; c.alater = l.ack_later; c.flushed = l.flushed; c.unsent = l.flushed_unsent; c.data_tx = l.data_tx;
  c.zero_tx = l.zero_tx; c.late_p = l.late_payload; c.late_n = l.late_null; c.toolate = l.toolate; c.hw = l.ack_hw;
  c.sw = l.ack_sw; c.dis = l.ack_disagree; c.stale = l.stale_ack; c.cie_backlog = l.cie_backlog;
  return c;
}
Cnt cnt_sub(const Cnt &a, const Cnt &b) {
  Cnt d;
  const uint32_t *pa = (const uint32_t *)&a, *pb = (const uint32_t *)&b;
  uint32_t *pd = (uint32_t *)&d;
  for (unsigned i = 0; i < sizeof(Cnt) / 4; i++) pd[i] = pa[i] - pb[i];
  return d;
}
Cnt g_prev[NLANE];
// 6h: the link log (link_log_pure.h): the one-second figures below, added up and written to the card every ten seconds.
// Only this task touches it.
leaudio::LinkWindow g_linkwin = [] { leaudio::LinkWindow w; w.clear(); return w; }();

struct EvAcc {  // per lane: the CIS event being accumulated while records are consumed in order
  uint32_t ev;
  bool any;
  uint8_t n_rx_ok, n_ran;
  uint16_t last_hdr;
  char seline[NSE][34];
} A[NLANE];

void lane_failed(int lane, bool failed) {
  Q[lane].failed = failed;
  Q[lane].phase = PH_IDLE;
}

void phase(int lane, uint8_t p) {
  Q[lane].phase = p;
  Q[lane].t_phase = esp_timer_get_time();
}

void rec_stats(Stats &s, const EvRec &L) {
  if (L.flags & F_SKIPPED) { s.se_skipped++; return; }
  if (L.flags & F_REJECTED) { s.se_rejected++; return; }
  if (L.flags & F_CANCEL) { s.se_cancel++; return; }
  if (L.flags & F_SLOTBUSY) { s.se_slotbusy++; return; }
  if (!(L.flags & F_PUSHED)) return;
  s.se_pushed++;
  if (L.flags & F_NOET) s.se_noet++;
  if (L.start_lead < s.lead_min) s.lead_min = L.start_lead;
  if (L.start_lead > s.lead_max) s.lead_max = L.start_lead;
  if (L.eof_irq != IRQ_EOF) { s.se_abort++; return; }
  s.se_ran++;
  if (L.eof_lag < s.lag_min) s.lag_min = L.eof_lag;
  if (L.eof_lag > s.lag_max) s.lag_max = L.eof_lag;
  if (L.eof_lag > (int32_t)E.reserve) s.overrun++;
  if (L.flags & F_NULL) {
    // Null PDU after the event closed: the earbud does not listen any more (no reply expected)
    return;
  }
  if (!(L.flags & F_RXREC) || (L.rx_stat & RXS_SYNC)) { s.rx_none++; return; }
  if (L.rx_stat & (RXS_CRC | RXS_LEN)) { s.rx_crc++; return; }
  s.rx_ok++;
  s.hdr_add(L.rx_hdr);
  if (L.rx_hdr & 0x10) s.cie++;
  int32_t dt = time_diff(L.rx_clkn, 624 - L.rx_fcnt, L.req_hs, L.req_hus);
  if (dt < s.dt_min) s.dt_min = dt;
  if (dt > s.dt_max) s.dt_max = dt;
  s.rssi_sum += L.rssi;
  s.rssi_n++;
  if (L.rssi < s.rssi_min) s.rssi_min = L.rssi;
}

void print_rec(uint32_t seq, const EvRec &L, const char *why) {
  int j = seq_j(seq);
  int lane = j_lane(j);
  uint32_t le = seq_ev(seq) - E.ln[lane].base;
  char rx[96];
  if (!(L.flags & F_RXREC)) snprintf(rx, sizeof(rx), "no RX descriptor");
  else if (L.rx_stat & RXS_SYNC) snprintf(rx, sizeof(rx), "no reply");
  else {
    int32_t dt = time_diff(L.rx_clkn, 624 - L.rx_fcnt, L.req_hs, L.req_hus);
    uint16_t h = L.rx_hdr;
    snprintf(rx, sizeof(rx), "reply %s %04x (len %u nesn %u sn %u cie %u npi %u) +%.1f us rssi %d", (L.rx_stat & (RXS_CRC | RXS_LEN)) ? "CRC-ERR" : "ok",
             h, h >> 8, (h >> 2) & 1, (h >> 3) & 1, (h >> 4) & 1, (h >> 6) & 1, dt / 2.0, L.rssi);
  }
  char what[48];
  if (L.flags & F_STOPPED) snprintf(what, sizeof(what), "stopped (not sent)");
  else if (L.flags & F_SKIPPED) snprintf(what, sizeof(what), "not sent (event over)");
  else if (L.flags & F_REJECTED) snprintf(what, sizeof(what), "arbiter REJECTED");
  else if (L.flags & F_CANCEL) snprintf(what, sizeof(what), "CANCELLED by arbiter");
  else if (L.flags & F_SLOTBUSY) snprintf(what, sizeof(what), "SLOT BUSY");
  else if (!(L.flags & F_PUSHED)) snprintf(what, sizeof(what), "not pushed");
  else if (L.flags & F_NULL) snprintf(what, sizeof(what), "Null PDU%s", (L.flags & F_LATEW) ? " (late)" : "");
  else
    snprintf(what, sizeof(what), "%s pn %lu SN%u%s%s%s", (L.flags & F_DATA) ? "LC3" : "0-octet", (unsigned long)L.pn, (L.trc_set >> 13) & 1,
             (L.flags & F_FIRSTTX) ? "" : " resend", (L.flags & F_LATEP) ? " (late)" : "", (L.flags & F_MISSING) ? " MISSING" : "");
  ev_log_wait("[CIS-SE] %s ev %lu se%d ch %u | %s | lead %.1f | %s %.1f us TXDONE %u | %s%s%s%s%s", slot_tag(lane), (unsigned long)le,
              j_k(j) + 1, L.ch, what, L.start_lead / 2.0, irq_name(L.eof_irq), L.eof_lag / 2.0, L.txd_eof >> 15,
              (L.flags & F_PUSHED) && !(L.flags & F_NULL) ? rx : (L.flags & F_PUSHED) ? "(no reply expected)" : "-",
              (L.flags & F_ACK) ? " ACKED" : "", (L.flags & F_TOOLATE) ? " TOO-LATE" : "", why ? " <- " : "", why ? why : "");
}

void ev_flush_line(int lane) {
  EvAcc &a = A[lane];
  if (!a.any) return;
  ST[lane].ev_total++;
  S1[lane].ev_total++;
  if (!a.n_rx_ok) { ST[lane].ev_noreply++; S1[lane].ev_noreply++; }
  if (g_cfg.verbose >= 1) {
    const Lane &l = E.ln[lane];
    const LaneEv &S = l.evs[a.ev & 3];
    ev_log_wait("[CIS-EV] %s ev %lu ch %u/%u | %s %s | replies ok %u of %u", slot_tag(lane), (unsigned long)(a.ev - l.base),
                S.ev == a.ev ? S.ch[0] : 0, S.ev == a.ev ? S.ch[1] : 0, a.seline[0], a.seline[1], a.n_rx_ok, a.n_ran);
  }
  memset(&a, 0, sizeof(a));
}

// Consume finished sub-event records in order.
void consume_records() {
  uint32_t upto = E.resolved;
  int budget = 128;  // keep the task loop short: ACL-down, STOP and LL events are handled between passes
  while (G.rd_seq < upto && budget-- > 0) {
    uint32_t seq = G.rd_seq;
    EvRec L = g_rec[seq & (LOGN - 1)];  // copy
    G.rd_seq++;
    if (L.seq != seq) { G.lost_records++; continue; }
    if (L.flags & F_IDLE) continue;
    int j = seq_j(seq);
    int lane = j_lane(j), k = j_k(j);
    uint32_t ev = seq_ev(seq);
    EvAcc &a = A[lane];
    if (!a.any || a.ev != ev) {
      ev_flush_line(lane);
      a.any = true;
      a.ev = ev;
    }
    rec_stats(S1[lane], L);
    rec_stats(ST[lane], L);
    bool ran = (L.flags & F_PUSHED) && L.eof_irq == IRQ_EOF;
    bool rxok = ran && (L.flags & F_RXREC) && !(L.rx_stat & (RXS_SYNC | RXS_CRC | RXS_LEN));
    if (ran && !(L.flags & F_NULL)) a.n_ran++;
    if (rxok) { a.n_rx_ok++; a.last_hdr = L.rx_hdr; }
    snprintf(a.seline[k], sizeof(a.seline[k]), "se%d:%s%s%s", k + 1,
             (L.flags & F_STOPPED) ? "stopped" : (L.flags & F_SKIPPED) ? "skip" : !ran ? "LOST" : (L.flags & F_NULL) ? "null"
             : (L.flags & F_DATA) ? "lc3" : "zero",
             rxok ? ((L.rx_hdr & 0x10) ? "+cie" : "+rx") : (ran && !(L.flags & F_NULL)) ? "-norx" : "", (L.flags & F_ACK) ? "+ACK" : "");
    bool anomaly = (L.flags & (F_REJECTED | F_CANCEL | F_SLOTBUSY | F_NOET | F_FOREIGN | F_TOOLATE | F_STALE)) ||
                   ((L.flags & F_PUSHED) && L.eof_irq != IRQ_EOF) || (ran && L.eof_lag > (int32_t)E.reserve);
    bool early = ev - E.ln[lane].base < 4;  // the first CIS events of each lane in full
    if (g_cfg.verbose >= 2 || early) {
      print_rec(seq, L, nullptr);
    } else if (anomaly && G.anomaly_lines < 40) {
      print_rec(seq, L, "anomaly");
      G.anomaly_lines++;
    }
  }
}

// ---- ACL anchor capture (core 0, interrupts off) ----
struct AclSnap {
  bool ok;
  uint16_t cnt;
  uint32_t hs;
  uint16_t hus;
  int n_et;
  int32_t until_hus;  // newest entry minus now
  char why[96];
};
bool acl_snapshot(int link, uint32_t itvl_hs, AclSnap &s) {
  memset(&s, 0, sizeof(s));
  uint32_t hs[ET_COUNT];
  uint16_t hus[ET_COUNT];
  uint16_t cnt_env = 0, cnt_cs = 0;
  uint8_t cs = 0xFF;
  int fmt = -1;
  rw_time_t now;
  crit_enter();
  if (link >= 0 && link < RW_LINKS && lld_con_env[link]) {
    cs = lld_con_env[link][142];
    cnt_env = *(volatile uint16_t *)(lld_con_env[link] + 124);
    if (cs < CS_COUNT) {
      fmt = cs_format(cs);
      cnt_cs = em16(cs_off(cs))[0x50 / 2];
      uint16_t csp = csptr_of(cs);
      for (int j = 0; j < ET_COUNT; j++) {
        volatile uint16_t *t = em16(et_off(j));
        uint16_t p = t[4] & 0x7FFF, fine = t[3] & 0x3FF;
        uint32_t r = et_raw(t);
        if (p != csp || fine > 624 || r != et_raw(t)) continue;
        hs[s.n_et] = r;
        hus[s.n_et] = (uint16_t)(624 - fine);
        s.n_et++;
      }
    }
  }
  now = time_now();
  crit_exit();
  if (cs >= CS_COUNT) { snprintf(s.why, sizeof(s.why), "no stock connection environment / CS index %u", cs); return false; }
  if (fmt != FMT_MST_CONNECT) { snprintf(s.why, sizeof(s.why), "ACL CS%u has FORMAT 0x%02x, not MST_CONNECT", cs, fmt); return false; }
  if (cnt_env != cnt_cs) { snprintf(s.why, sizeof(s.why), "event counter env %u != CS EVTCNT %u", cnt_env, cnt_cs); return false; }
  if (s.n_et < 1) { snprintf(s.why, sizeof(s.why), "no event-table entry of the ACL CS%u", cs); return false; }
  int newest = 0;
  for (int i = 1; i < s.n_et; i++)
    if (time_diff(hs[i], hus[i], hs[newest], hus[newest]) > 0) newest = i;
  int32_t per = (int32_t)itvl_hs * (int32_t)HUS_PER_HS;
  for (int i = 0; i < s.n_et; i++) {
    int32_t d = time_diff(hs[newest], hus[newest], hs[i], hus[i]);
    int32_t m = per ? d % per : 0;
    if (m > 4 && m < per - 4) { snprintf(s.why, sizeof(s.why), "ACL entries are not on one interval grid (off by %ld half-us)", (long)m); return false; }
  }
  s.until_hus = time_diff(hs[newest], hus[newest], now.hs, now.hus);
  if (s.until_hus <= -per || s.until_hus > 10000) {
    snprintf(s.why, sizeof(s.why), "newest ACL entry is %.1f us from now - not the event of counter %u", s.until_hus / 2.0, cnt_env);
    return false;
  }
  s.cnt = cnt_env;
  s.hs = hs[newest];
  s.hus = hus[newest];
  s.ok = true;
  snprintf(s.why, sizeof(s.why), "ok");
  return true;
}
void acl_anchor_of(uint16_t ref_cnt, uint32_t ref_hs, uint16_t ref_hus, uint32_t itvl_hs, uint16_t cnt, uint32_t *hs, uint16_t *hus) {
  int32_t d = (int16_t)(uint16_t)(cnt - ref_cnt);
  *hs = (uint32_t)(ref_hs + (uint32_t)(d * (int32_t)itvl_hs)) & HS_MASK;
  *hus = ref_hus;
}

// A CIS 1 anchor of the running CIG near now: engine event ev and its time (includes ADJ, as the schedule does).
void cig_ref(uint32_t *ev, uint32_t *hs, uint32_t *hus) {
  *ev = E.next_seq / NT;
  uint32_t t = E.t0_hus;
  *hs = (E.t0_hs + *ev * E.iso_hs + t / HUS_PER_HS) & HS_MASK;
  *hus = t % HUS_PER_HS;
}
// Last successful anchor capture per controller link: a later phase can be projected from it in whole intervals when the
// event table no longer holds that ACL's entry (exact while the connection keeps its interval).
struct AclRef {
  bool ok;
  uint32_t itvl_hs, hs;
  uint16_t hus;
  int64_t t_us;
};
AclRef g_aref[RW_LINKS];
bool acl_phase_proj(int link, uint32_t itvl_hs, uint32_t rhs, uint32_t rhus, uint32_t *phase_us, uint32_t *age_ms) {
  if (link < 0 || link >= RW_LINKS || !g_aref[link].ok || g_aref[link].itvl_hs != itvl_hs || !itvl_hs) return false;
  const AclRef &r = g_aref[link];
  uint32_t dhs = (rhs - r.hs) & HS_MASK;
  uint32_t ahs = (r.hs + (dhs / itvl_hs) * itvl_hs) & HS_MASK;
  int32_t d = time_diff(ahs, r.hus, rhs, rhus);
  int32_t per = (int32_t)itvl_hs * (int32_t)HUS_PER_HS;
  int32_t m = d % per;
  if (m < 0) m += per;
  *phase_us = (uint32_t)m / 2;
  if (age_ms) *age_ms = (uint32_t)((esp_timer_get_time() - r.t_us) / 1000);
  return true;
}
// Phase (us) of an ACL's anchors on the CIG grid, modulo its interval, against the CIS 1 anchor (rhs, rhus). Phases of
// two ACLs that are compared with each other must use the same reference.
bool acl_phase(int link, uint32_t itvl_hs, uint32_t rhs, uint32_t rhus, uint32_t *phase_us, char *why, size_t n) {
  AclSnap s;
  if (!acl_snapshot(link, itvl_hs, s)) { snprintf(why, n, "ACL capture on link %d: %s", link, s.why); return false; }
  if (link >= 0 && link < RW_LINKS) {
    g_aref[link].ok = true;
    g_aref[link].itvl_hs = itvl_hs;
    g_aref[link].hs = s.hs;
    g_aref[link].hus = s.hus;
    g_aref[link].t_us = esp_timer_get_time();
  }
  int32_t d = time_diff(s.hs, s.hus, rhs, rhus);
  int32_t per = (int32_t)itvl_hs * (int32_t)HUS_PER_HS;
  int32_t m = d % per;
  if (m < 0) m += per;
  *phase_us = (uint32_t)m / 2;
  return true;
}
// The event table has 16 entries; with CIS 1 (10 sub-events per 50 ms), a second ACL and scanning, an ACL's entry is
// recycled long before its next event is programmed, so one capture often finds none (B3 r2: "no event-table entry of the
// ACL CS1"). Retry every tick for up to max_ms (two ACL intervals catch at least one fresh entry).
bool acl_phase_retry(int link, uint32_t itvl_hs, uint32_t rhs, uint32_t rhus, uint32_t *phase_us, char *why, size_t n, uint32_t max_ms,
                     uint32_t *took_ms) {
  int64_t t0 = esp_timer_get_time();
  for (;;) {
    if (acl_phase(link, itvl_hs, rhs, rhus, phase_us, why, n)) {
      if (took_ms) *took_ms = (uint32_t)((esp_timer_get_time() - t0) / 1000);
      return true;
    }
    if (esp_timer_get_time() - t0 > (int64_t)max_ms * 1000) return false;
    vTaskDelay(1);
  }
}
// A lane's ACL phase from the reference captured when its CIS was created (moved forward in whole ACL intervals): exact as
// long as the connection keeps its interval, which Build B enforces while a CIS runs. (4d: either lane's; was ACL 1's.)
bool acl_phase_from_ref(int lane, uint32_t rhs, uint32_t rhus, uint32_t *phase_us) {
  const Proc &q = Q[lane];
  if (!q.acl_itvl_hs) return false;
  uint32_t dhs = (rhs - q.ref_hs) & HS_MASK;
  uint32_t ahs = (q.ref_hs + (dhs / q.acl_itvl_hs) * q.acl_itvl_hs) & HS_MASK;
  int32_t d = time_diff(ahs, q.ref_hus, rhs, rhus);
  int32_t per = (int32_t)q.acl_itvl_hs * (int32_t)HUS_PER_HS;
  int32_t m = d % per;
  if (m < 0) m += per;
  *phase_us = (uint32_t)m / 2;
  return true;
}
uint32_t acl_len_us(int link) {
  uint32_t d = llcp_acl_duration_min(link);
  bool plausible = d >= 600 && d <= 20000;  // 0.3 .. 10 ms; otherwise the field is not what we think
  return plausible ? d / 2 : 2600;          // implausible: assume Build A's measured 1M / 251-octet value
}

// ---- helpers ----
void feat_str(char *out, size_t n, const uint8_t f[8]) {
  snprintf(out, n, "%02x %02x %02x %02x %02x %02x %02x %02x", f[0], f[1], f[2], f[3], f[4], f[5], f[6], f[7]);
}
inline bool fbit(const uint8_t f[8], int b) { return (f[b >> 3] >> (b & 7)) & 1; }
void hex_str(char *out, size_t n, const uint8_t *p, int len) {
  size_t o = 0;
  out[0] = 0;
  for (int i = 0; i < len && o + 4 < n; i++) o += snprintf(out + o, n - o, "%02x%s", p[i], i + 1 < len ? " " : "");
}
int lane_of_link(int link) {
  for (int i = 0; i < NLANE; i++)
    if (Q[i].phase != PH_IDLE && Q[i].link == link) return i;
  return -1;
}
const char *link_who(int link) {
  if (g_conns[0].up && g_conns[0].link == link) return "left";
  if (g_conns[1].up && g_conns[1].link == link) return "right";
  return "?";
}

void log_ll_event(const LlEvent &e) {
  char hx[96];
  int show = e.len ? (e.len > 27 ? 27 : e.len) : 12;
  hex_str(hx, sizeof(hx), e.b, show);
  const char *dir = e.kind == LE_RX ? "RX" : "TX (stock)";
  char extra[150] = "";
  const uint8_t *b = e.b;
  switch (e.opcode) {
    case LL_FEATURE_REQ: case LL_FEATURE_RSP: case LL_PERIPHERAL_FEATURE_REQ:
      snprintf(extra, sizeof(extra), " | CIS Central %u, CIS Peripheral %u, CIS Host %u, SCA Upd %u, CSA#2 %u, 2M %u", fbit(b + 1, 28),
               fbit(b + 1, 29), fbit(b + 1, 32), fbit(b + 1, 26), fbit(b + 1, 14), fbit(b + 1, 8));
      break;
    case LL_UNKNOWN_RSP: snprintf(extra, sizeof(extra), " | UnknownType 0x%02x %s", b[1], ll_opcode_name(b[1])); break;
    case LL_REJECT_EXT_IND:
      snprintf(extra, sizeof(extra), " | RejectOpcode 0x%02x %s, ErrorCode 0x%02x %s", b[1], ll_opcode_name(b[1]), b[2], hci_err_name(b[2]));
      break;
    case LL_REJECT_IND: snprintf(extra, sizeof(extra), " | ErrorCode 0x%02x %s", b[1], hci_err_name(b[1])); break;
    case LL_VERSION_IND:
      snprintf(extra, sizeof(extra), " | VersNr 0x%02x CompId 0x%04x SubVersNr 0x%04x", b[1], b[2] | (b[3] << 8), b[4] | (b[5] << 8));
      break;
    case LL_LENGTH_REQ: case LL_LENGTH_RSP:
      snprintf(extra, sizeof(extra), " | MaxRx %u/%u us MaxTx %u/%u us", b[2] | (b[3] << 8), b[4] | (b[5] << 8), b[6] | (b[7] << 8),
               b[8] | (b[9] << 8));
      break;
    case LL_PHY_REQ: case LL_PHY_RSP: snprintf(extra, sizeof(extra), " | TX_PHYS 0x%02x RX_PHYS 0x%02x", b[1], b[2]); break;
    case 0x01:
      snprintf(extra, sizeof(extra), " | ChM %02x%02x%02x%02x%02x Instant %u", b[5], b[4], b[3], b[2], b[1], b[6] | (b[7] << 8));
      break;
    case LL_CIS_RSP: {
      CisRsp r;
      if (parse_cis_rsp(b, 9, &r))
        snprintf(extra, sizeof(extra), " | CIS_Offset %lu..%lu us, connEventCount %u", (unsigned long)r.off_min_us,
                 (unsigned long)r.off_max_us, r.conn_event_count);
      break;
    }
    case LL_CIS_TERMINATE_IND:
      snprintf(extra, sizeof(extra), " | CIG_ID %u CIS_ID %u ErrorCode 0x%02x %s", b[1], b[2], b[3], hci_err_name(b[3]));
      break;
    case LL_CLOCK_ACCURACY_REQ: snprintf(extra, sizeof(extra), " | SCA %u", b[1]); break;
  }
  ev_log_wait("[LL] %s link %u (%s) ACL event %u: 0x%02x %s (%u)%s: %s%s", dir, e.link, link_who(e.link), e.evt, e.opcode,
              ll_opcode_name(e.opcode), e.len, e.consumed ? " [ours]" : "", hx, extra);
}

// Crypto material of a lane from its procedure (call after the CIS access address is chosen).
void lane_crypto(Lane &l, const Proc &q) {
  l.enc = q.enc;
  if (!q.enc) return;
  for (int w = 0; w < 8; w++) l.sk_w[w] = q.sk_w[w];
  l.iv_w[0] = (uint16_t)(q.ivbase_w[0] ^ (uint16_t)q.aa);          // IV[15:0]  ^ AA[15:0]
  l.iv_w[1] = (uint16_t)(q.ivbase_w[1] ^ (uint16_t)(q.aa >> 16));  // IV[31:16] ^ AA[31:16]
  l.iv_w[2] = q.ivbase_w[2];                                       // IV[63:32] unchanged
  l.iv_w[3] = q.ivbase_w[3];
}

void lane_reset(Lane &l, int lane) {
  memset((void *)&l, 0, sizeof(Lane));
  l.base = INVALID;
  l.tx.pn = 0;
  l.tx.ft = g_cfg.ft;
  l.tx_pn_pub = 0;
  l.last_begun = INVALID;
  l.last_tx_pn = INVALID;
  l.audio_from = INVALID;
  l.buf = E.lane_buf[lane] ? E.lane_buf[lane] : LANE_BUF[lane];  // Reader c.9.4: the CIG's octet layout
  l.buf_pn = INVALID;
  l.first_data_ev = INVALID;
  l.map_switch_ev = INVALID;
  for (int i = 0; i < 4; i++) l.evs[i].ev = INVALID;
  S1[lane].clear();
  ST[lane].clear();
  memset(&g_prev[lane], 0, sizeof(Cnt));
  memset(&A[lane], 0, sizeof(EvAcc));
}

void engine_stop(const char *why) {
  bool was = E.active;
  E.active = false;
  crit_enter();
  for (int i = 0; i < POOL; i++) {
    MyElt &m = g_pool[i];
    if (m.state == E_INSERTED) {
      m.state = E_REMOVING;
      arb_remove(&m.e, false);
      g_rec[m.seq & (LOGN - 1)].flags |= F_STOPPED | F_DONE;
      m.state = E_FREE;
      if (E.inflight) E.inflight = E.inflight - 1;
    }
  }
  crit_exit();
  int64_t t0 = esp_timer_get_time();
  bool started = true;
  while (started && esp_timer_get_time() - t0 < 50000) {
    started = false;
    for (int i = 0; i < POOL; i++) started |= g_pool[i].state == E_STARTED;
    if (started) vTaskDelay(1);
  }
  advance_resolved();
  consume_records();
  for (int i = 0; i < NLANE; i++) ev_flush_line(i);
  if (started) {
    ev_log_wait("[CIS] STALLED: a pushed sub-event never reported its end; CS slots left as they are (reboot before the next CIS)");
  } else {
    // every access address either lane used (4d: a lane that stopped alone and joined again has an old one too)
    const uint32_t aa[4] = {E.ln[0].aa, E.ln[1].aa, E.old_aa[0], E.old_aa[1]};
    for (int i = 0; i < 4; i += 2)
      if (aa[i] || aa[i + 1]) clear_our_cs(aa[i] ? aa[i] : aa[i + 1], aa[i + 1] ? aa[i + 1] : aa[i]);
  }
  for (int i = 0; i < NLANE; i++) {
    E.ln[i].on = false;
    E.ln[i].audio = false;
  }
  if (was) ev_log_wait("[CIS] schedule stopped: %s", why);
}

// Stop one lane alone: its waiting sub-events are removed, the running one ends, its slots are cleared. (Build B: lane 1
// only. CrossFade 4d: either lane; the other lane's sub-events, which keep their times, are untouched.)
void lane_stop(int lane, const char *why) {
  Lane &l = E.ln[lane];
  if (!l.on) return;
  crit_enter();
  l.on = false;
  l.audio = false;
  for (int i = 0; i < POOL; i++) {
    MyElt &m = g_pool[i];
    if (m.state == E_INSERTED && j_lane(seq_j(m.seq)) == lane) {
      m.state = E_REMOVING;
      arb_remove(&m.e, false);
      g_rec[m.seq & (LOGN - 1)].flags |= F_STOPPED | F_DONE;
      m.state = E_FREE;
      if (E.inflight) E.inflight = E.inflight - 1;
    }
  }
  advance_resolved();
  refill();
  crit_exit();
  int64_t t0 = esp_timer_get_time();
  bool started = true;
  while (started && esp_timer_get_time() - t0 < 50000) {
    started = false;
    for (int i = 0; i < POOL; i++) started |= g_pool[i].state == E_STARTED && j_lane(seq_j(g_pool[i].seq)) == lane;
    if (started) vTaskDelay(1);
  }
  if (!started) {
    crit_enter();
    for (int j = lane * NSE; j < lane * NSE + NSE; j++) {
      int cs = OUR_CS[j];
      if (cs_format(cs) == FMT_MST_CONNECT && cs_aa(cs) == l.aa) em16(cs_off(cs))[0] = 0;
    }
    crit_exit();
  } else {
    E.old_aa[lane] = l.aa;
    ev_log_wait("[CIS] %s: a sub-event of CIS %d did not report its end within 50 ms: its slots stay as they are (this lane"
                " cannot start again until the link is restarted)", slot_tag(lane), lane + 1);
  }
  ev_flush_line(lane);
  if (lane == 1) ev_log_wait("[CIS] R: CIS 2 schedule stopped: %s (CIS 1 continues)", why);
  else ev_log_wait("[CIS] L: CIS 1 schedule stopped: %s (CIS 2 continues on the same schedule, its times unchanged)", why);
}

void sum_lane(int lane, bool detail, int64_t now) {
  Proc &q = Q[lane];
  Lane &l = E.ln[lane];
  Cnt c = cnt_of(l);
  Cnt d = cnt_sub(c, g_prev[lane]);
  g_prev[lane] = c;
  Stats &s = S1[lane];
  AudioStats as;
  audio_stats_take(lane, &as);
  uint32_t cur_ev = E.next_seq / NT;
  uint32_t since_ok = l.established ? (cur_ev > l.last_ok_ev ? (cur_ev - l.last_ok_ev) * 10 : 0) : 0;
  int st = ascs_sink_state(lane);
  ev_log_wait("[SUM-%s] %.1f s | CIS%s %s %.1f s | ASE %s | payloads: enc %lu sent %lu+%lu zero, acked %lu/%lu own event (se1/se2) %lu later,"
              " flushed %lu, missing %lu | rx ok %lu crc %lu none %lu cie %lu | rssi %ld | enc %.2f/%.2f ms | last reply %lu ms",
              slot_tag(lane), now / 1e6, l.enc ? " (encrypted)" : "", l.established ? "up" : "NOT established",
              l.established ? (now - q.t_up) / 1e6 : 0.0,
              ase_state_short(st), (unsigned long)as.encoded, (unsigned long)d.sent_data, (unsigned long)d.sent_zero, (unsigned long)d.a1s1,
              (unsigned long)d.a1s2, (unsigned long)d.alater, (unsigned long)d.flushed, (unsigned long)d.missing, (unsigned long)s.rx_ok,
              (unsigned long)s.rx_crc, (unsigned long)s.rx_none, (unsigned long)s.cie, s.rssi_n ? s.rssi_sum / (long)s.rssi_n : 0L,
              as.t_n ? as.t_sum_us / 1000.0 / as.t_n : 0.0, as.t_max_us / 1000.0, (unsigned long)since_ok);
  if (detail) {
    const Stats &t = ST[lane];
    ev_log_wait("[SUM+%s] since start: payloads LC3 %lu zero %lu missing %lu | acked own event se1 %lu se2 %lu, later event %lu,"
                " flushed %lu (never sent %lu), stale acks %lu, CIE with backlog %lu", slot_tag(lane), (unsigned long)c.sent_data,
                (unsigned long)c.sent_zero, (unsigned long)c.missing, (unsigned long)c.a1s1, (unsigned long)c.a1s2, (unsigned long)c.alater,
                (unsigned long)c.flushed, (unsigned long)c.unsent, (unsigned long)c.stale, (unsigned long)c.cie_backlog);
    ev_log_wait("[SUM+%s] PDUs LC3 (%u octets) %lu zero %lu | late writes Null %lu payload %lu too late %lu | acks TXDONE %lu NESN %lu"
                " disagree %lu%s", slot_tag(lane), (unsigned)(E.octets ? E.octets : 100), (unsigned long)c.data_tx, (unsigned long)c.zero_tx, (unsigned long)c.late_n, (unsigned long)c.late_p,
                (unsigned long)c.toolate, (unsigned long)c.hw, (unsigned long)c.sw, (unsigned long)c.dis, l.enc ? " | ENCRYPTED" : "");
    if (l.enc)
      ev_log_wait("[SUM+%s] encryption: plaintext rewritten at an end of frame %lu (too late %lu), MIC errors in replies %lu, first LC3"
                  " payload at CIS event %ld", slot_tag(lane), (unsigned long)l.pl_refresh, (unsigned long)l.pl_refresh_late,
                  (unsigned long)l.rx_mic, l.first_data_ev == INVALID ? -1L : (long)(l.first_data_ev - l.base));
    ev_log_wait("[SUM+%s] sub-events pushed %lu ran %lu skipped %lu rejected %lu cancelled %lu slot-busy %lu aborted %lu no-ET %lu"
                " past-reservation %lu | CIS events %lu no reply %lu | lead %.1f..%.1f EOF %.1f..%.1f reply sync %.1f..%.1f us | map switch ev %ld",
                slot_tag(lane), (unsigned long)t.se_pushed, (unsigned long)t.se_ran, (unsigned long)t.se_skipped, (unsigned long)t.se_rejected,
                (unsigned long)t.se_cancel, (unsigned long)t.se_slotbusy, (unsigned long)t.se_abort, (unsigned long)t.se_noet,
                (unsigned long)t.overrun, (unsigned long)t.ev_total, (unsigned long)t.ev_noreply,
                t.lead_min == INT32_MAX ? 0 : t.lead_min / 2.0, t.lead_max == INT32_MIN ? 0 : t.lead_max / 2.0,
                t.lag_min == INT32_MAX ? 0 : t.lag_min / 2.0, t.lag_max == INT32_MIN ? 0 : t.lag_max / 2.0,
                t.dt_min == INT32_MAX ? 0 : t.dt_min / 2.0, t.dt_max == INT32_MIN ? 0 : t.dt_max / 2.0,
                l.map_switch_ev == INVALID ? -1L : (long)l.map_switch_ev);
    // where this lane's ACL sits: its anchor + CIS_Offset should be one of the lane's CIS anchors
    uint32_t ph = 0;
    char w[100];
    uint32_t rev, rhs, rhus;
    cig_ref(&rev, &rhs, &rhus);
    if (g_conns[q.slot].up && acl_phase_retry(q.link, q.acl_itvl_hs, rhs, rhus, &ph, w, sizeof(w), 110, nullptr)) {
      uint32_t iso = (uint32_t)E.iso_hs * HUS_PER_HS / 2;
      int32_t got = (int32_t)((ph + q.cis_offset) % iso);
      int32_t isoh = (int32_t)(2 * iso);
      int32_t err2 = (int32_t)(l.off_hus) - 2 * got - G.adj_hus;  // half-us; ADJ shifts the whole CIG on purpose
      err2 = ((err2 % isoh) + isoh + isoh / 2) % isoh - isoh / 2;
      ev_log_wait("[SUM+%s] ACL link %d anchor at CIG phase %lu us, reservation %lu us; ACL anchor + CIS_Offset vs this CIS's anchors:"
                  " %+.1f us%s", slot_tag(lane), q.link, (unsigned long)ph, (unsigned long)acl_len_us(q.link), err2 / 2.0,
                  (err2 > 4 || err2 < -4) ? "  <== MOVED: the CIS is not where the earbud expects it" : " (ok)");
    }
  }
  if (l.established)
    leaudio::link_add(g_linkwin.lane[lane], d.sent_data, d.a1s1, d.a1s2 + d.alater, d.flushed, d.missing, s.rx_ok, s.rx_crc,
                      s.rx_none, (int32_t)s.rssi_sum, s.rssi_n, s.rssi_min);
  s.clear();
}

void sum_line(bool detail) {
  int64_t now = esp_timer_get_time();
  for (int i = 0; i < NLANE; i++)
    if (Q[i].phase >= PH_IND_SENT && E.ln[i].on) sum_lane(i, detail, now);
  if (leaudio::link_window_full(g_linkwin)) {  // 6h: /audio-link.txt, only while sound is being sent
    if (g_linkwin.lane[0].sent || g_linkwin.lane[1].sent) {
      char t[300];
      leaudio::link_window_text(t, sizeof(t), g_linkwin);
      audio::log::link(t);
    }
    g_linkwin.clear();
  }
  if (detail) {
    ev_log_wait("[SUM+] isr: rx irqs %lu unknown %lu bad dummy %lu stray cancel %lu foreign %lu skip insert %lu skip push %lu |"
                " records lost %lu, LL events dropped %lu | inflight %u",
                (unsigned long)E.rx_irqs, (unsigned long)E.unknown_irq, (unsigned long)E.bad_dummy, (unsigned long)E.stray_cancel,
                (unsigned long)E.foreign, (unsigned long)E.skip_insert, (unsigned long)E.skip_push, (unsigned long)G.lost_records,
                (unsigned long)llcp_event_drops(), E.inflight);
    audio_status();
  }
}

bool slot_checks(int lane, char *why, size_t n) {
  Proc &q = Q[lane];
  int slot = lane;  // lane 0 = left bud's connection, lane 1 = right bud's
  Conn &c = g_conns[slot];
  q.slot = slot;
  if (!llcp_hooks_installed()) { snprintf(why, n, "controller hooks not installed (see boot log)"); return false; }
  if (!c.up) { snprintf(why, n, "no ACL to the %s bud", slot_name(slot)); return false; }
  q.link = c.link;
  if (q.link < 0 || !llcp_link_present(q.link)) { snprintf(why, n, "controller link of the %s bud unknown (%d)", slot_name(slot), q.link); return false; }
  uint16_t fl = llcp_llc_flags(q.link);
  if (!(fl & 1)) { snprintf(why, n, "controller says we are not the Central on link %d (flags %04x)", q.link, fl); return false; }
  struct ble_gap_conn_desc d;
  if (ble_gap_conn_find(c.handle, &d) != 0) { snprintf(why, n, "ble_gap_conn_find failed"); return false; }
  q.acl_itvl_125 = d.conn_itvl;
  q.acl_timeout_10ms = d.supervision_timeout;
  q.enc = d.sec_state.encrypted;
  q.acl_itvl_hs = (uint32_t)q.acl_itvl_125 * 4;
  if (((uint32_t)q.acl_itvl_125 * 1250u) % 10000u) {
    snprintf(why, n, "ACL interval %.2f ms is not a multiple of the 10 ms ISO interval (reconnect: Build B asks for 50 ms)", q.acl_itvl_125 * 1.25);
    return false;
  }
  if (10000u * 2 >= (uint32_t)q.acl_timeout_10ms * 10000u) { snprintf(why, n, "ISO_Interval must be below half the supervision timeout"); return false; }
  char w[120];
  if (!tables_ok(w, sizeof(w))) { snprintf(why, n, "table check: %s", w); return false; }
  // a joining CIS: the slots holding the other lane's running CIS are ours (4d: either lane may be the running one)
  if (!check_resources(w, sizeof(w), q.join ? E.ln[lane ^ 1].aa : 0)) { snprintf(why, n, "resource check: %s", w); return false; }
  // the ACL's radio parameters from the stock connection's control structure
  uint8_t cs = llcp_acl_cs(q.link);
  if (cs >= CS_COUNT || cs_format(cs) != FMT_MST_CONNECT) { snprintf(why, n, "ACL control structure index %u unusable", cs); return false; }
  volatile uint16_t *cc = em16(cs_off(cs));
  q.acl_aa = ((uint32_t)cc[0x0E / 2] << 16) | cc[0x0C / 2];
  q.crcinit = (uint32_t)cc[0x10 / 2] | ((uint32_t)(cc[0x12 / 2] & 0xFF) << 16);
  q.acl_linkcntl = cc[0x02 / 2];
  if (q.enc) {
    // The encrypted ACL's session key and IV, as r_lld_con_enc_key_load put them into its control structure; the CIS
    // uses the same key, and IV[31:0] XOR its access address (Core Vol 6 Part E 2.1) once that is chosen.
    crit_enter();
    for (int w = 0; w < 8; w++) q.sk_w[w] = cc[CS_SK / 2 + w];
    for (int w = 0; w < 4; w++) q.ivbase_w[w] = cc[CS_IV / 2 + w];
    crit_exit();
    uint16_t ksum = 0, kor = 0, ivor = 0;
    for (int w = 0; w < 8; w++) {
      ksum = (uint16_t)(ksum * 31 + q.sk_w[w]);
      kor |= q.sk_w[w];
    }
    for (int w = 0; w < 4; w++) ivor |= q.ivbase_w[w];
    if (!(q.acl_linkcntl & (LC_TXCRYPT_EN | LC_RXCRYPT_EN)) || !kor || !ivor) {
      snprintf(why, n, "the %s ACL is encrypted, but its CS%u shows LINKCNTL %04x / %s key / %s IV - not starting an encrypted CIS",
               slot_name(slot), cs, q.acl_linkcntl, kor ? "a" : "NO", ivor ? "an" : "NO");
      return false;
    }
    ev_log_wait("[CIS] %s: the ACL is encrypted (key size %u): CIS %u will be encrypted with its session key; ACL CS%u LINKCNTL %04x, key"
                " fingerprint %04x, IV base %04x%04x%04x%04x (nonce order, words)", slot_tag(lane), d.sec_state.key_size, q.p.cis_id, cs,
                q.acl_linkcntl, ksum, q.ivbase_w[3], q.ivbase_w[2], q.ivbase_w[1], q.ivbase_w[0]);
  }
  q.enc_diag50 = q.enc_diag300 = false;
  uint16_t m0 = cc[0x22 / 2], m1 = cc[0x24 / 2], m2 = cc[0x26 / 2];
  q.chmap[0] = (uint8_t)m0; q.chmap[1] = (uint8_t)(m0 >> 8); q.chmap[2] = (uint8_t)m1; q.chmap[3] = (uint8_t)(m1 >> 8);
  q.chmap[4] = (uint8_t)(m2 & 0x1F);
  q.nused = csa2_remap_table(q.chmap, q.remap);
  if (q.nused < 2) { snprintf(why, n, "ACL channel map has %u used channels", q.nused); return false; }
  ChmapUpdate u;
  llcp_chmap_get(q.link, &u);
  q.last_chmap_seq = u.seq;
  // an LL_CHANNEL_MAP_IND whose instant is still ahead: the CS holds the old map, so let PH_RUN apply it at the instant
  uint16_t cnow = llcp_acl_event_counter(q.link);
  if (q.last_chmap_seq && (int16_t)(uint16_t)(u.instant - cnow) > 0) q.last_chmap_seq = q.last_chmap_seq - 1;
  uint8_t peer[8], st[8], ours[8];
  bool have_peer = llcp_peer_features(q.link, peer);
  llcp_local_features(st, ours);
  char fp[40];
  feat_str(fp, sizeof(fp), peer);
  ev_log_wait("[CIS] %s: link %d, ACL interval %.2f ms, supervision %u ms, %s, CS%u AA 0x%08lx CRCInit 0x%06lx map"
              " %02x%02x%02x%02x%02x (%u used) | earbud FeatureSet %s%s: CIS Peripheral %u",
              slot_tag(lane), q.link, q.acl_itvl_125 * 1.25, q.acl_timeout_10ms * 10, q.enc ? "ENCRYPTED" : "unencrypted", cs,
              (unsigned long)q.acl_aa, (unsigned long)q.crcinit,
              q.chmap[4], q.chmap[3], q.chmap[2], q.chmap[1], q.chmap[0], q.nused, fp, have_peer ? "" : " (no feature exchange)",
              fbit(peer, 29));
  if (!ascs_qos_configured(slot, 1, q.p.cis_id))
    ev_log_wait("[CIS] %s: WARNING: the Sink ASE is not QoS Configured / Enabling for CIG 1 CIS %u (CFG + QOS first); the earbud may reject",
                slot_tag(lane), q.p.cis_id);
  return true;
}

uint32_t pick_aa(uint32_t o1, uint32_t o2, uint32_t o3, int *tries) {
  uint32_t aa = 0;
  int t = 0, mr = 0, tr = 0;
  do {
    aa = esp_random();
    t++;
  } while (!(cis_aa_valid(aa, o1, &mr, &tr) && (!o2 || cis_aa_valid(aa, o2, nullptr, nullptr)) &&
             (!o3 || cis_aa_valid(aa, o3, nullptr, nullptr))) && t < 1000);
  *tries = t;
  return aa;
}

void begin_join(int lane);
void begin_lane0() {
  Proc &q = Q[0];
  char why[200];
  if (E.active || Q[1].phase != PH_IDLE) {
    // CrossFade 4d: the group runs on CIS 2 alone (the left slot's bud went): this bud's CIS joins it. The engine is
    // never reset under a running schedule, nor while CIS 2 still has a procedure or a state of its own (its slots and
    // access address live in E).
    if (E.active && Q[1].phase == PH_RUN && E.ln[1].on && E.ln[1].established) {
      begin_join(0);
      return;
    }
    ev_log_wait("[CIS] L: FAIL: CIS 2 is %s and the schedule %s: neither a new group nor a join now (try again once CIS 2 is idle)",
                phase_name(Q[1].phase), E.active ? "still runs" : "is stopped");
    lane_failed(0, true);
    return;
  }
  q.join = false;
  q.p = make_params(g_cfg.phy_bit, 1);
  G.p = q.p;  // CrossFade 4d: the CIG's parameters, for every CIS that joins it later
  G.foreign_seen = 0;  // E (and its foreign count) is reset below
  CigPlan tight = cig_plan(q.p, 2, true);  // CIS 2 right after CIS 1 (sequential)
  if (g_cfg.arr) tight = cig_plan(q.p, 1, true);
  uint32_t span = lane_span_us(q.p);
  if (g_cfg.arr) tight.span = 880 + span;  // interleaved: CIS 2's last exchange ends about eof + guard after CIS 1's
  ev_log_wait("[CIS] ---- Build B: CIS 1 (left bud) on its ACL: CIG 1 CIS 1, %s, NSE %u, Sub_Interval %lu us, BN 1, FT %u, Max_PDU %u,"
              " unframed ----", g_cfg.phy_bit == 2 ? "LE 2M" : "LE 1M", NSE, (unsigned long)q.p.sub_itvl_us, q.p.ft_c2p, q.p.max_pdu_c2p);
  ev_log_wait("[CIS] plan: CIS event (MPT_C+150+MPT_P+(NSE-1)xSub) %lu us, controller end of frame with %u octets %lu us (gap %lu us to"
              " the next sub-event, late-write margin %lu us), reservation %lu half-us, one lane %lu us, two lanes back to back %lu us -> %s",
              (unsigned long)cis_event_us(q.p, true), q.p.max_pdu_c2p, (unsigned long)tight.eof_payload, (unsigned long)tight.gap_after_eof,
              (unsigned long)tight.late_write_margin, (unsigned long)tight.reserve_hus, (unsigned long)span, (unsigned long)tight.span,
              tight.ok ? "OK" : tight.why);
  if (!tight.ok) { ev_log_wait("[CIS] FAIL: timing plan not valid: %s", tight.why); lane_failed(0, true); return; }
  if (!slot_checks(0, why, sizeof(why))) { ev_log_wait("[CIS] FAIL: %s", why); Q[0].failed_local = true; lane_failed(0, true); return; }
  if (scan_active()) {
    scan_stop_quiet();
    ev_log_wait("[CIS] scanning stopped (it competes with the CIS for the radio; RIGHT starts it again)");
  }
  // CIS_Offset window: after the ACL's scheduler reservation, and early enough that both CISes end before the next
  // ACL anchor (CIS 1 + CIS 2 back to back + guard).
  {
    uint32_t dur_hus = llcp_acl_duration_min(q.link);
    uint32_t need = 0, limit = 0;
    cis_acl_fits(dur_hus, &need, &limit);
    if (!need) ev_log_wait("[CIS] WARNING: lld_con_env+92 reads %lu - not a plausible ACL reservation, ignoring it", (unsigned long)dur_hus);
    q.p.off_min_us = need > 3000 ? need : 3000;
    q.p.off_max_us = q.p.off_min_us + 1000 < limit ? q.p.off_min_us + 1000 : limit;
    ev_log_wait("[CIS] ACL reservation %.1f us -> CIS_Offset window %lu..%lu us (latest that leaves room for CIS 2 before the next ACL"
                " anchor: %lu us)", dur_hus / 2.0, (unsigned long)q.p.off_min_us, (unsigned long)q.p.off_max_us, (unsigned long)limit);
    if (q.p.off_min_us > limit) {
      ev_log_wait("[CIS] FAIL: the ACL reservation leaves no room for the CIG before the next ACL anchor: run ACLFIT, then CIS");
      lane_failed(0, true);
      return;
    }
  }
  int tries = 0;
  q.aa = pick_aa(q.acl_aa, 0, 0, &tries);
  ev_log_wait("[CIS] L: CIS 1 AA 0x%08lx (random, %d draw%s, %d bits from the ACL AA) channelIdentifier 0x%04x", (unsigned long)q.aa, tries,
              tries == 1 ? "" : "s", __builtin_popcount(q.aa ^ q.acl_aa), csa2_chan_id(q.aa));
  // engine (not active yet)
  memset((void *)&E, 0, sizeof(E));
  {
    // Reader c.9.4: the octet count and its EM payload buffers for this CIG (100: rw.h LANE_BUF, as c.9.3), from the
    // parameters just made, so the CIS parameters and the payloads always agree
    OctLayout lay;
    if (!oct_layout(q.p.max_pdu_c2p, &lay)) oct_layout(100, &lay);
    E.octets = lay.octets;
    E.lane_buf[0] = lay.lane_buf[0];
    E.lane_buf[1] = lay.lane_buf[1];
  }
  E.sub_hus = q.p.sub_itvl_us * 2;
  E.iso_hs = (uint32_t)q.p.iso_itvl_125 * 4;
  E.reserve = tight.reserve_hus + 2 * mic_us(q.p);  // room for a 4-octet MIC on an encrypted lane (735 us at 2M)
  E.ratecntl = q.p.phy_c2p == 2 ? 0x1105 : 0x1100;
  E.rxwin = stock_rxwin();
  E.txpwr = g_txpwr_set ? g_txpwr_set : pick_txpwr();
  for (int i = 0; i < NLANE; i++) lane_reset(E.ln[i], i);
  Lane &l = E.ln[0];
  l.aa = q.aa;
  l.crcinit = q.crcinit;
  lane_crypto(l, q);
  l.chan_id = csa2_chan_id(q.aa);
  memcpy(l.chmap, q.chmap, 5);
  memcpy(l.remap, q.remap, 37);
  l.nused = q.nused;
  l.base = 0;
  l.off_hus = 0;
  memset(g_rec, 0, LOGN * sizeof(EvRec));
  for (int i = 0; i < LOGN; i++) g_rec[i].seq = INVALID;
  for (int i = 0; i < POOL; i++) g_pool[i].state = E_FREE;
  for (int i = 0; i < NLANE; i++)
    for (int f = 0; f < RING_N; f++) g_ring[i][f].pn = INVALID;
  q.req_acked_logged = q.ind_acked_logged = q.ind_late_logged = q.anchor_checked = q.est_logged = false;
  q.est_deadline_ev = INVALID;
  G.rd_seq = 0;
  G.lost_records = G.anomaly_lines = 0;
  q.failed = false;
  phase(0, PH_REQ_SEND);
}

// A joining lane needs to know where its ACL sits against the running CIG (Build B: lane 1, CIS 2 next to CIS 1; CrossFade
// 4d: either lane, next to the other one's running CIS). Fills the feasible range of d; false + why if none. measured:
// both ACL phases were had (a false return is then a real collision, not a capture that failed).
bool join_range(int lane, int link_j, uint32_t itvl_j_hs, uint32_t lj_min, uint32_t *lo, uint32_t *hi, uint32_t *aj_out,
                uint32_t *lj_out, bool *measured, char *why, size_t n) {
  const int r = lane ^ 1;  // the lane that plays
  if (measured) *measured = false;
  if (!E.active || Q[r].phase != PH_RUN || !E.ln[r].on || !E.ln[r].established) {
    snprintf(why, n, "CIS %d (%s) is not running", r + 1, slot_name(r));
    return false;
  }
  if (!G.d_max || G.d_max < G.d_min) {
    snprintf(why, n, "CIS 1 was created with no room for a second CIS (CIS_Offset %lu us)", (unsigned long)Q[0].cis_offset);
    return false;
  }
  if (lane == 0 && G.arr) { snprintf(why, n, "CIS 1 rejoins only a sequential CIG (LEA CIG SEQ)"); return false; }
  if (itvl_j_hs != Q[r].acl_itvl_hs) { snprintf(why, n, "the two ACLs have different intervals"); return false; }
  uint32_t ar = 0, aj = 0;
  uint32_t rev, rhs, rhus;
  cig_ref(&rev, &rhs, &rhus);  // one reference for both ACLs (their relative position matters too)
  uint32_t tr = 0, tj = 0, arref = 0;
  bool have_ref = acl_phase_from_ref(r, rhs, rhus, &arref);
  const char *arsrc = "captured";
  if (!acl_phase_retry(Q[r].link, Q[r].acl_itvl_hs, rhs, rhus, &ar, why, n, 110, &tr)) {
    if (!have_ref) return false;
    ar = arref;  // capture kept missing: the reference from that CIS's creation is exact
    arsrc = r == 0 ? "from CIS 1's reference" : "from CIS 2's reference";
  } else if (have_ref && ar != arref) {
    ev_log_wait("[CIS] %s: ACL %d phase captured %lu us vs %lu us from CIS %d's reference", slot_tag(lane), r + 1, (unsigned long)ar,
                (unsigned long)arref, r + 1);
  }
  const char *ajsrc = "captured";
  uint32_t agej = 0;
  if (!acl_phase_retry(link_j, itvl_j_hs, rhs, rhus, &aj, why, n, 220, &tj)) {
    if (!acl_phase_proj(link_j, itvl_j_hs, rhs, rhus, &aj, &agej)) return false;  // never captured yet: not decidable
    ajsrc = "projected from an earlier capture";
    tj = agej;
  }
  if (measured) *measured = true;
  // ACL 1 is the left slot's (lane 0), ACL 2 the right slot's (lane 1), whichever of the two joins
  const uint32_t a1 = lane == 1 ? ar : aj, a2 = lane == 1 ? aj : ar;
  ev_log_wait("[CIS] %s: ACL phases: ACL 1 %lu us (%s, %lu ms), ACL 2 %lu us (%s, %lu ms); ACL 2 - ACL 1 = %ld us", slot_tag(lane),
              (unsigned long)a1, lane == 1 ? arsrc : ajsrc, (unsigned long)(lane == 1 ? tr : tj), (unsigned long)a2,
              lane == 1 ? ajsrc : arsrc, (unsigned long)(lane == 1 ? tj : tr), (long)(((int32_t)a2 - (int32_t)a1 + 75000) % 50000 - 25000));
  uint32_t lr = acl_len_us(Q[r].link), lj = acl_len_us(link_j);
  if (lj < lj_min) lj = lj_min;
  uint32_t period = itvl_j_hs * HUS_PER_HS / 2;
  const char *w = "";
  // our CIS sub-events must stay clear of both ACL reservations; the two ACLs' own overlap is the stock controller's
  // (it puts ACL 2 1250 us after ACL 1 with 2550 us reservations each and serves both)
  uint32_t span = lane_span_us(G.p) + mic_us(G.p);  // with a MIC on an encrypted lane
  const uint32_t d_run = E.ln[r].off_hus / 2;
  bool ok;
  if (lane == 1 && E.ln[0].off_hus == 0) {
    // CIS 1 where it was created (the CIG anchor): Build B's placement, unchanged
    ok = cis2_d_range(span, 10000, period, ar, lr, aj, lj, G.d_min, G.d_max, GUARD_US, lo, hi, &w, false);
  } else {
    // 4d: next to a CIS elsewhere on the grid; lane 0 before lane 1 in time (the schedule inserts in lane order), the
    // joining CIS's event ending before the CIG synchronization point the playing bud was given (d <= d_max). 10 us
    // at least, so a returning CIS 1 never sits a hair before the grid point its event number counts from.
    const uint32_t d_lo = lane == 0 ? 10 : d_run, d_hi = lane == 0 ? (d_run < G.d_max ? d_run : G.d_max) : G.d_max;
    ok = cis_join_d_range(span, 10000, period, d_run, ar, lr, aj, lj, d_lo, d_hi, GUARD_US, lo, hi, &w);
  }
  if (aj_out) *aj_out = aj;
  if (lj_out) *lj_out = lj;
  if (lane == 1 && E.ln[0].off_hus == 0) {
    snprintf(why, n, "%s CIG: ACL 1 at CIG phase %lu us (%lu us), ACL 2 at %lu us (%lu us), CIS lane %lu us, d %lu..%lu: %s",
             G.arr ? "interleaved" : "sequential", (unsigned long)ar, (unsigned long)lr, (unsigned long)aj, (unsigned long)lj,
             (unsigned long)lane_span_us(G.p), (unsigned long)G.d_min, (unsigned long)G.d_max, ok ? "fits" : w);
  } else {
    snprintf(why, n, "sequential CIG, CIS %d rejoining: ACL %d (new) at CIG phase %lu us (%lu us), ACL %d at %lu us (%lu us), CIS %d at"
             " d %lu us, CIS lane %lu us, d_max %lu: %s", lane + 1, lane + 1, (unsigned long)aj, (unsigned long)lj, r + 1,
             (unsigned long)ar, (unsigned long)lr, r + 1, (unsigned long)d_run, (unsigned long)lane_span_us(G.p),
             (unsigned long)G.d_max, ok ? "fits" : w);
  }
  if (ok) {
    size_t o = strlen(why);
    snprintf(why + o, n - o, " -> CIS %d at d = %lu..%lu us", lane + 1, (unsigned long)*lo, (unsigned long)*hi);
  }
  return ok;
}

// A CIS into the running CIG next to the other lane's (Build B: CIS 2 next to CIS 1; CrossFade 4d: either, so a left
// slot's bud that dropped and came back joins next to CIS 2 the same way). The console overrides (RIGHT FORCE, OFS2) are
// CIS 2's only.
void begin_join(int lane) {
  const int r = lane ^ 1;  // the lane that plays
  const char *tag = slot_tag(lane);
  Proc &q = Q[lane];
  char why[300];
  q.p = make_params(g_cfg.phy_bit, (uint8_t)(lane + 1));
  q.failed = false;
  q.join = true;
  if (lane == 1) ev_log_wait("[CIS] ---- Build B: CIS 2 (right bud) on its ACL, into the running CIG (CIG 1 CIS 2) ----");
  else ev_log_wait("[CIS] ---- CrossFade 4d: CIS 1 (left slot's bud, back) on its ACL, into the CIG CIS 2 keeps running (CIG 1 CIS 1) ----");
  if (!E.active || Q[r].phase != PH_RUN || !E.ln[r].on || !E.ln[r].established) {
    ev_log_wait("[CIS] %s: FAIL: CIS %d (%s) is not running", tag, r + 1, slot_name(r));
    lane_failed(lane, true);
    return;
  }
  if (!slot_checks(lane, why, sizeof(why))) { ev_log_wait("[CIS] %s: FAIL: %s", tag, why); Q[lane].failed_local = true; lane_failed(lane, true); return; }
  if (q.link == Q[r].link) {
    ev_log_wait("[CIS] %s: FAIL: the %s bud has the same controller link as the %s (%d)", tag, slot_name(lane), slot_name(r), q.link);
    lane_failed(lane, true);
    return;
  }
  uint32_t aj = 0, lj = 0;
  bool measured = false;
  q.forced = lane == 1 && g_cfg.force2;
  if (lane == 1) g_cfg.force2 = false;
  bool fits = join_range(lane, q.link, q.acl_itvl_hs, 0, &q.d_lo, &q.d_hi, &aj, &lj, &measured, why, sizeof(why));
  bool aj_known = fits || measured;  // the phases were measured, only the check failed
  if (!fits && !q.forced) {
    ev_log_wait("[CIS] %s: FAIL: layout: %s", tag, why);
    lane_failed(lane, true);
    return;
  }
  ev_log_wait("[CIS] %s: layout: %s%s", tag, why, fits ? "" : "  <== OVERRIDDEN (RIGHT FORCE): CIS 1 / CIS 2 / ACL events may collide");
  if (!fits) {  // forced: CIS 2 at the planned positions regardless of the collision
    q.d_lo = G.d_min;
    q.d_hi = G.d_max;
  }
  // 4d (LEA JOINAT LAST): the last 200 us of the room instead of the first, which leaves more of it on the other side
  if (fits && g_cfg.join_at && q.d_hi > q.d_lo + 200) {
    ev_log_wait("[CIS] %s: JOINAT LAST: CIS %d at d %lu..%lu us instead of from %lu us", tag, lane + 1, (unsigned long)(q.d_hi - 200),
                (unsigned long)q.d_hi, (unsigned long)q.d_lo);
    q.d_lo = q.d_hi - 200;
  }
  uint32_t itvl_us = (uint32_t)q.acl_itvl_125 * 1250u;
  q.d_known = aj_known;
  if (aj_known) {
    // CIS_Offset window on this ACL that maps onto d_lo..d_hi on the CIG grid (ACL interval = 5 ISO intervals, so any
    // reference event gives the same window), the smallest such values past the ACL's own reservation
    uint32_t lo_allowed = lj + 300 > 500 ? lj + 300 : 500;
    uint32_t a_iso = (aj + G.adj_hus / 2 + 10000) % 10000;  // the CIG grid includes ADJ; the earbud's does not
    q.a2_iso = a_iso;
    q.v_lo = cis_offset_for(q.d_lo, a_iso, 10000, lo_allowed);
    q.v_hi = q.v_lo + (q.d_hi - q.d_lo);
  }
  if (lane == 1 && g_cfg.ofs2_min && g_cfg.ofs2_max >= g_cfg.ofs2_min) {
    ev_log_wait("[CIS] R: CIS_Offset window override OFS2 %lu..%lu us (computed: %lu..%lu%s)", (unsigned long)g_cfg.ofs2_min,
                (unsigned long)g_cfg.ofs2_max, (unsigned long)q.v_lo, (unsigned long)q.v_hi, aj_known ? "" : ", ACL 2 phase unknown");
    q.v_lo = g_cfg.ofs2_min;
    q.v_hi = g_cfg.ofs2_max;
  } else if (!aj_known) {
    if (lane == 1)
      ev_log_wait("[CIS] R: FAIL: ACL 2's position is unknown and no OFS2 window was given (OFS2 <min> <max>, then RIGHT FORCE)");
    else
      ev_log_wait("[CIS] L: FAIL: the new ACL 1's position is unknown: not joining blind");
    lane_failed(lane, true);
    return;
  }
  if (q.v_hi >= itvl_us) q.v_hi = itvl_us - 1;
  q.p.off_min_us = q.v_lo;
  q.p.off_max_us = q.v_hi;
  q.reject_code = 0;
  int tries = 0;
  q.aa = pick_aa(q.acl_aa, Q[r].acl_aa, Q[r].aa, &tries);
  ev_log_wait("[CIS] %s: CIS_Offset window %lu..%lu us (CIS %d at d %lu..%lu after the CIG anchor%s); CIS %d AA 0x%08lx (%d draw%s)"
              " channelIdentifier 0x%04x", tag, (unsigned long)q.v_lo, (unsigned long)q.v_hi, lane + 1, (unsigned long)q.d_lo,
              (unsigned long)q.d_hi, lane == 1 && E.ln[0].off_hus == 0 ? ", i.e. after CIS 1" : "", lane + 1, (unsigned long)q.aa,
              tries, tries == 1 ? "" : "s", csa2_chan_id(q.aa));
  q.req_acked_logged = q.ind_acked_logged = q.ind_late_logged = q.anchor_checked = q.est_logged = false;
  q.est_deadline_ev = INVALID;
  phase(lane, PH_REQ_SEND);
}

void send_or_retry(int lane, const uint8_t *pdu, int len, const char *name, uint8_t next_phase, uint32_t timeout_ms) {
  Proc &q = Q[lane];
  char why[120];
  int rc = llcp_inject(q.link, pdu, len, why, sizeof(why));
  if (rc == 0) {
    q.inj_seq = g_inj.n_injected;
    char hx[120];
    hex_str(hx, sizeof(hx), pdu, len);
    ev_log_wait("[LL] TX link %d (%s) %s queued (%d octets, ACL event %u): %s", q.link, slot_name(lane), name, len, g_inj.evt_queued, hx);
    phase(lane, next_phase);
    return;
  }
  if (rc < 0) {
    ev_log_wait("[CIS] %s: FAIL: could not queue %s: %s", slot_tag(lane), name, why);
    lane_failed(lane, true);
    return;
  }
  if (esp_timer_get_time() - q.t_phase > (int64_t)timeout_ms * 1000) {
    ev_log_wait("[CIS] %s: FAIL: %s not queued within %lu ms (llc flags %04x)", slot_tag(lane), name, (unsigned long)timeout_ms,
                llcp_llc_flags(q.link));
    lane_failed(lane, true);
  }
}

bool our_inj_acked(const Proc &q, uint8_t opcode) {
  return g_inj.n_injected == q.inj_seq && g_inj.state >= INJ_ACKED && g_inj.opcode == opcode;
}

void build_and_queue_ind0() {
  Proc &q = Q[0];
  AclSnap s;
  if (!acl_snapshot(q.link, q.acl_itvl_hs, s)) {
    if (esp_timer_get_time() - q.t_phase > 2000000) {
      ev_log_wait("[CIS] L: FAIL: ACL anchor capture failed for 2 s: %s - cancelling with LL_REJECT_EXT_IND", s.why);
      g_reject_err[q.link] = 0x1F;
      lane_failed(0, true);
    }
    return;
  }
  q.ref_cnt = s.cnt;
  q.ref_hs = s.hs;
  q.ref_hus = s.hus;
  q.ind_count = (uint16_t)(s.cnt + g_cfg.lead);
  acl_anchor_of(q.ref_cnt, q.ref_hs, q.ref_hus, q.acl_itvl_hs, q.ind_count, &q.anchor_ind_hs, &q.anchor_ind_hus);
  uint32_t t0hs, t0hus;
  int32_t adj = g_cfg.adj_hus;
  time_add_s(q.anchor_ind_hs, q.anchor_ind_hus, (int32_t)(2 * q.cis_offset) + adj, &t0hs, &t0hus);
  build_cis_ind(q.aa, q.cis_offset, G.csd, G.csd, q.ind_count, q.ind_pdu);
  char why[120];
  int rc = llcp_inject(q.link, q.ind_pdu, LL_CIS_IND_LEN, why, sizeof(why));
  if (rc == 1) {
    if (esp_timer_get_time() - q.t_phase > 3000000) {
      ev_log_wait("[CIS] L: FAIL: LL_CIS_IND not queued within 3 s (llc flags %04x) - cancelling with LL_REJECT_EXT_IND", llcp_llc_flags(q.link));
      g_reject_err[q.link] = 0x1F;
      lane_failed(0, true);
    }
    return;
  }
  if (rc < 0) {
    ev_log_wait("[CIS] L: FAIL: could not queue LL_CIS_IND: %s - cancelling with LL_REJECT_EXT_IND", why);
    g_reject_err[q.link] = 0x1F;
    lane_failed(0, true);
    return;
  }
  q.inj_seq = g_inj.n_injected;
  E.t0_hs = t0hs;
  E.t0_hus = (uint16_t)t0hus;
  G.adj_hus = adj;
  char hx[80];
  hex_str(hx, sizeof(hx), q.ind_pdu, LL_CIS_IND_LEN);
  ev_log_wait("[LL] TX link %d (left) LL_CIS_IND queued (16 octets, ACL event %u): %s | AA 0x%08lx CIS_Offset %lu us CIG_Sync_Delay %lu us"
              " CIS_Sync_Delay %lu us connEventCount %u", q.link, g_inj.evt_queued, hx, (unsigned long)q.aa, (unsigned long)q.cis_offset,
              (unsigned long)G.csd, (unsigned long)G.csd, q.ind_count);
  ev_log_wait("[CIS] L: anchor: ACL event %u at %07lx+%03u (%d ET entr%s, %.1f us from now) -> ACL anchor of event %u = %07lx+%03u; +"
              " CIS_Offset%s -> CIS event 0 at %07lx+%03u", s.cnt, (unsigned long)s.hs, s.hus, s.n_et, s.n_et == 1 ? "y" : "ies",
              s.until_hus / 2.0, q.ind_count, (unsigned long)q.anchor_ind_hs, q.anchor_ind_hus, adj ? " + ADJ" : "", (unsigned long)E.t0_hs,
              E.t0_hus);
  phase(0, PH_IND_SENT);
}

// LL_CIS_IND for a joining CIS, and its lane switched on inside the running schedule (Build B: CIS 2; CrossFade 4d:
// either lane). Nothing of the other lane is touched.
void build_and_queue_ind_join(int lane) {
  const int r = lane ^ 1;  // the lane that plays
  const char *tag = slot_tag(lane);
  Proc &q = Q[lane];
  // 4d: the playing lane may have stopped since LL_CIS_REQ (its bud gone, or a stop asked for): nothing left to join
  if (!E.active || Q[r].phase != PH_RUN || !E.ln[r].on) {
    ev_log_wait("[CIS] %s: FAIL: CIS %d stopped before LL_CIS_IND - cancelling with LL_REJECT_EXT_IND", tag, r + 1);
    g_reject_err[q.link] = 0x44;  // LL_CIS_RSP received: answer it (Core 5.1.15)
    lane_failed(lane, true);
    return;
  }
  AclSnap s;
  if (!acl_snapshot(q.link, q.acl_itvl_hs, s)) {
    if (esp_timer_get_time() - q.t_phase > 2000000) {
      ev_log_wait("[CIS] %s: FAIL: ACL anchor capture failed for 2 s: %s - cancelling with LL_REJECT_EXT_IND", tag, s.why);
      g_reject_err[q.link] = 0x1F;
      lane_failed(lane, true);
    }
    return;
  }
  q.ref_cnt = s.cnt;
  q.ref_hs = s.hs;
  q.ref_hus = s.hus;
  q.ind_count = (uint16_t)(s.cnt + g_cfg.lead);
  acl_anchor_of(q.ref_cnt, q.ref_hs, q.ref_hus, q.acl_itvl_hs, q.ind_count, &q.anchor_ind_hs, &q.anchor_ind_hus);
  // the CIS's event 0 = its ACL's anchor of connEventCount + CIS_Offset (+ ADJ, which moves the whole CIG); engine event
  // base and the lane's exact offset from a CIG anchor near now
  uint32_t chs, chus;
  time_add_s(q.anchor_ind_hs, q.anchor_ind_hus, (int32_t)(2 * q.cis_offset) + G.adj_hus, &chs, &chus);
  uint32_t rev, rhs, rhus;
  cig_ref(&rev, &rhs, &rhus);
  int32_t x = time_diff(chs, chus, rhs, rhus);
  int32_t iso = (int32_t)(E.iso_hs * HUS_PER_HS);
  int32_t nev = x >= 0 ? x / iso : -((-x + iso - 1) / iso);
  int32_t off = x - nev * iso;
  int32_t err = q.d_known ? off - (int32_t)(2 * q.d) : 0;
  if (!q.d_known) q.d = (uint32_t)off / 2;
  // its sub-events must never share time with the playing lane's (one radio): both lanes' exchanges + guard on the
  // 10 ms circle; and lane 0's come first in time (the schedule inserts sub-events in lane order)
  const uint32_t off_r = E.ln[r].off_hus / 2;
  bool lanes_clash = false;
  {
    uint32_t sub = G.p.sub_itvl_us, eof = eof_payload_us(G.p) + mic_us(G.p);
    for (uint8_t a = 0; a < NSE && !lanes_clash; a++)
      for (uint8_t b = 0; b < NSE && !lanes_clash; b++)
        lanes_clash = circle_overlap(off_r + a * sub, eof, (uint32_t)off / 2 + b * sub, eof, 10000, GUARD_US);
  }
  const bool order_ok = lane == 0 ? off < (int32_t)E.ln[r].off_hus : off > (int32_t)E.ln[r].off_hus;
  // 4d: a returning CIS 1 must end before the synchronization point CIS 2's bud was given (CIS_Sync_Delay > its event)
  const bool sync_ok = lane == 1 || (q.d_known && q.d <= G.d_max && q.d < G.csd);
  if (x < 0 || nev < 2 || err > 4 || err < -4 || lanes_clash || !order_ok || !sync_ok) {
    ev_log_wait("[CIS] %s: FAIL: CIS %d anchor %s (offset %.1f us, planned %lu, %ld events ahead) - cancelling with LL_REJECT_EXT_IND",
                tag, lane + 1,
                lanes_clash ? (lane ? "would put its sub-events on top of CIS 1's" : "would put its sub-events on top of CIS 2's")
                : !order_ok ? "is on the wrong side of the other CIS"
                : !sync_ok  ? "would end after the CIG synchronization point"
                            : "does not land on the CIG grid where planned",
                off / 2.0, (unsigned long)q.d, (long)nev);
    g_reject_err[q.link] = 0x1F;
    lane_failed(lane, true);
    return;
  }
  if (q.d + eof_payload_us(G.p) + (uint32_t)(NSE - 1) * G.p.sub_itvl_us > G.csd)
    ev_log_wait("[CIS] %s: WARNING: CIS %d ends after the announced CIG_Sync_Delay %lu us (d %lu us)", tag, lane + 1, (unsigned long)G.csd,
                (unsigned long)q.d);
  build_cis_ind(q.aa, q.cis_offset, G.csd, G.csd - q.d, q.ind_count, q.ind_pdu);
  char why[120];
  int rc = llcp_inject(q.link, q.ind_pdu, LL_CIS_IND_LEN, why, sizeof(why));
  if (rc == 1) {
    if (esp_timer_get_time() - q.t_phase > 3000000) {
      ev_log_wait("[CIS] %s: FAIL: LL_CIS_IND not queued within 3 s - cancelling with LL_REJECT_EXT_IND", tag);
      g_reject_err[q.link] = 0x1F;
      lane_failed(lane, true);
    }
    return;
  }
  if (rc < 0) {
    ev_log_wait("[CIS] %s: FAIL: could not queue LL_CIS_IND: %s - cancelling with LL_REJECT_EXT_IND", tag, why);
    g_reject_err[q.link] = 0x1F;
    lane_failed(lane, true);
    return;
  }
  q.inj_seq = g_inj.n_injected;
  Lane &l = E.ln[lane];
  crit_enter();
  if (l.aa) E.old_aa[lane] = l.aa;
  // CrossFade 4b.1: a bud whose link was already up when the play began can report its ASE Streaming before this
  // point (seen on hardware: "Enabling -> Streaming" 7 lines ahead of "CIS 2 event 0"). cis_lane_audio() had then
  // already switched the lane's audio on, and the reset below wiped it for good: CIS 2 ran with zero-length SDUs and
  // the encoder stayed on the left lane. The request is carried across the reset; payload numbers restart at 0.
  // 4d: the same for a returning CIS 1 (lane_stop switched its audio off when its bud went, so only a Streaming
  // reported by the returning bud can have set it).
  const bool audioAsked = l.audio;
  lane_reset(l, lane);
  if (audioAsked) {
    l.audio_from = 3;
    l.audio = true;
  }
  l.aa = q.aa;
  l.crcinit = q.crcinit;
  lane_crypto(l, q);
  l.chan_id = csa2_chan_id(q.aa);
  memcpy(l.chmap, q.chmap, 5);
  memcpy(l.remap, q.remap, 37);
  l.nused = q.nused;
  l.off_hus = (uint32_t)off;
  l.base = rev + (uint32_t)nev;
  l.on = true;
  crit_exit();
  char hx[80];
  hex_str(hx, sizeof(hx), q.ind_pdu, LL_CIS_IND_LEN);
  ev_log_wait("[LL] TX link %d (%s) LL_CIS_IND queued (16 octets, ACL event %u): %s | AA 0x%08lx CIS_Offset %lu us CIG_Sync_Delay %lu us"
              " CIS_Sync_Delay %lu us connEventCount %u", q.link, slot_name(lane), g_inj.evt_queued, hx, (unsigned long)q.aa,
              (unsigned long)q.cis_offset, (unsigned long)G.csd, (unsigned long)(G.csd - q.d), q.ind_count);
  ev_log_wait("[CIS] %s: CIS %d event 0 = CIG event %lu + %.1f us (planned d %lu us, grid error %+.1f us); its sub-events go into slots %d/%d",
              tag, lane + 1, (unsigned long)l.base, off / 2.0, (unsigned long)q.d, err / 2.0, lane * NSE + 1, lane * NSE + 2);
  phase(lane, PH_RUN);
}

// The whole schedule stops (Build B's lane0_lost_all: CIS 1 gone; CrossFade 4d: no CIS left up that could carry on, or
// the engine itself failed). lost: the lane whose loss caused it, whose procedure the caller ends (-1: none); every other
// lane's CIS is terminated (or its set-up cancelled), as CIS 2's always was.
void stop_all(int lost, const char *why) {
  engine_stop(why);
  for (int o = 0; o < NLANE; o++) {
    if (o == lost) continue;
    Proc &q = Q[o];
    if (q.phase == PH_IDLE || q.phase >= PH_TERM_SEND) continue;
    if (q.phase >= PH_IND_SENT && g_conns[q.slot].up) {
      if (lost >= 0) ev_log_wait("[CIS] %s: CIS %d stopped, so CIS %d is terminated too", slot_tag(o), lost + 1, o + 1);
      else ev_log_wait("[CIS] %s: the schedule stopped, so CIS %d is terminated", slot_tag(o), o + 1);
      phase(o, PH_TERM_SEND);
    } else {
      if (q.phase == PH_IND_SEND) g_reject_err[q.link] = 0x44;  // LL_CIS_RSP received: answer it (Core 5.1.15)
      lane_failed(o, true);
    }
  }
}

// CrossFade 4d: a lane's CIS ended without being asked to (its bud's ACL went, the bud terminated it, it was lost or never
// came up). While the other lane's CIS is up it carries on alone, on the same schedule (lane_stop touches nothing of
// it); otherwise everything stops, as before 4d. Build B stopped everything whenever lane 0 went (CIS 2 was terminated
// with it) and lane 1 alone when lane 1 went.
void lane_lost(int lane, const char *why) {
  const int o = lane ^ 1;
  if (Q[lane].phase >= PH_TERM_SEND) {
    // its stop was already under way (asked for, or after the other lane's loss): end only its own part of the schedule
    if (E.active && E.ln[o].on) lane_stop(lane, why);
    else if (E.active) stop_all(lane, why);  // it was the last lane on
    return;
  }
  const bool other_up = E.active && Q[o].phase == PH_RUN && E.ln[o].on && E.ln[o].established;
  if (other_up) {
    if (lane == 0 && E.ln[0].on)
      ev_log_wait("[CIS] L: CIS 1 lost (%s): CIS 2 is up, so it goes on alone - not terminated, its schedule not moved (CIG event"
                  " %lu, CIS 2 from event %lu at +%.1f us, payload %lu)", why, (unsigned long)(E.next_seq / NT), (unsigned long)E.ln[1].base,
                  E.ln[1].off_hus / 2.0, (unsigned long)E.ln[1].tx_pn_pub);
    lane_stop(lane, why);
    return;
  }
  if (lane == 0 && Q[1].phase != PH_IDLE && Q[1].phase < PH_TERM_SEND)
    ev_log_wait("[CIS] L: CIS 1 lost (%s) and CIS 2 is %s (not up): everything stops, as before 4d", why, phase_name(Q[1].phase));
  stop_all(lane, why);
}

void handle_ll_event(const LlEvent &e) {
  log_ll_event(e);
  if (e.kind != LE_RX) return;
  if (e.opcode == LL_CLOCK_ACCURACY_REQ) {
    if (e.link < LL_LINKS) g_sca_pending[e.link] = true;
    return;
  }
  int lane = lane_of_link(e.link);
  if (e.opcode == LL_CIS_TERMINATE_IND) {
    if (lane >= 0 && Q[lane].phase >= PH_IND_SENT) {
      ev_log_wait("[CIS] %s: RESULT: CIS terminated by the earbud (ErrorCode 0x%02x %s) after %.1f s up", slot_tag(lane), e.b[3],
                  hci_err_name(e.b[3]), E.ln[lane].established ? (esp_timer_get_time() - Q[lane].t_up) / 1e6 : 0.0);
      const bool was_up = E.ln[lane].established;
      lane_lost(lane, lane ? "the right bud sent LL_CIS_TERMINATE_IND" : "the left bud sent LL_CIS_TERMINATE_IND");
      lane_failed(lane, !was_up);
    }
    return;
  }
  if (e.opcode == LL_CIS_RSP && (lane < 0 || Q[lane].phase != PH_REQ_SENT)) {
    ev_log_wait("[CIS] LL_CIS_RSP on link %u while no request is open there - answering LL_REJECT_EXT_IND (0x44 Operation Cancelled by"
                " Host)", e.link);
    if (e.link < LL_LINKS) g_reject_err[e.link] = 0x44;
    return;
  }
  if (lane < 0 || Q[lane].phase != PH_REQ_SENT) return;
  Proc &q = Q[lane];
  if (e.opcode == LL_CIS_RSP) {
    if (!parse_cis_rsp(e.b, LL_CIS_RSP_LEN, &q.rsp)) return;
    const char *w = "";
    bool ok;
    if (!q.join) {  // CIS 1 creating the CIG (4d: a returning CIS 1 joins like CIS 2)
      ok = pick_cis_offset(q.p, q.rsp, (uint32_t)q.acl_itvl_125 * 1250u, &q.cis_offset, &w);
    } else {
      // a joining CIS's window may cross a multiple of 10 ms, so it is checked in absolute terms below
      q.cis_offset = q.rsp.off_min_us;
      ok = q.rsp.off_min_us <= q.rsp.off_max_us && q.rsp.off_min_us >= 500;
      w = ok ? "ok" : "invalid window in LL_CIS_RSP";
    }
    ev_log_wait("[CIS] %s: LL_CIS_RSP accepted: earbud window CIS_Offset %lu..%lu us at ACL event %u (we proposed %lu..%lu at %u) -> %lu us: %s",
                slot_tag(lane), (unsigned long)q.rsp.off_min_us, (unsigned long)q.rsp.off_max_us, q.rsp.conn_event_count,
                (unsigned long)q.p.off_min_us, (unsigned long)q.p.off_max_us, q.req_count, (unsigned long)q.cis_offset, w);
    if (ok && !q.join) {
      G.arr = g_cfg.arr;
      uint32_t cev = cis_event_us(q.p, true);
      CisParams pp = q.p;
      pp.off_min_us = pp.off_max_us = q.cis_offset;
      if (G.arr == 0) {  // sequential: CIS 2 after CIS 1's sub-events, ending before the next ACL 1 anchor
        G.d_min = (uint32_t)NSE * q.p.sub_itvl_us;
        G.d_max = cig_d_max(q.p, q.cis_offset + mic_us(q.p), 10000, GUARD_US);  // room for CIS 2's MIC if encrypted
        G.csd = G.d_max ? G.d_max + cev : cev;
        G.plan = cig_plan(pp, G.d_max ? 2 : 1, true, G.d_max, G.csd);
      } else {           // interleaved: CIS 2's sub-events between CIS 1's (Sub_Interval doubled)
        uint32_t lo = 0, hi = 0;
        if (!cig_interleaved_range(q.p, q.cis_offset + mic_us(q.p), 10000, GUARD_US, &lo, &hi)) lo = hi = 0;
        if (hi) {  // either lane may carry a MIC: its exchange ends mic_us later
          lo = (lo + mic_us(q.p) + 9) / 10 * 10;
          hi = (hi - mic_us(q.p)) / 10 * 10;
          if (hi < lo) lo = hi = 0;
        }
        G.d_min = lo;
        G.d_max = hi;
        G.csd = hi ? hi + cev : cev;
        G.plan = cig_plan(pp, 1, true, 0, G.csd);  // CIS 1's own checks with the announced CIG_Sync_Delay
      }
      ev_log_wait("[CIS] L: CIG (%s): CIS 1 at the CIG anchor, room for CIS 2 at d = %lu..%lu us; CIG_Sync_Delay announced %lu us (= d_max +"
                  " CIS event %lu us), CIS_Sync_Delay 1 %lu us; transport latency %lu us (CIG_Sync_Delay + FT x 10 ms - 10 ms, earbud max"
                  " 100 ms) -> %s", G.arr ? "interleaved" : "sequential", (unsigned long)G.d_min, (unsigned long)G.d_max,
                  (unsigned long)G.csd, (unsigned long)cev, (unsigned long)G.csd, (unsigned long)G.plan.transport_latency,
                  G.plan.ok ? "OK" : G.plan.why);
      if (!G.d_max) ev_log_wait("[CIS] L: WARNING: no room left for CIS 2 with this CIS_Offset - the right bud cannot join this CIG");
      if (!G.plan.ok) ok = false, w = G.plan.why;
    }
    if (ok && q.join) {
      if (q.cis_offset < q.v_lo || q.cis_offset > q.v_hi) {
        ok = false;
        w = "outside our window";
      } else if (q.d_known) {
        q.d = (q.cis_offset + q.a2_iso) % 10000;  // the CIS anchor = its ACL's anchor + CIS_Offset, on the CIG grid
        if (lane == 1)
          ev_log_wait("[CIS] R: CIS 2 at d = %lu us after CIS 1 -> CIS_Sync_Delay 2 = %lu us", (unsigned long)q.d, (unsigned long)(G.csd - q.d));
        else
          ev_log_wait("[CIS] L: CIS 1 back at d = %lu us after the CIG anchor (CIS 2 at %lu us) -> CIG_Sync_Delay %lu us, CIS_Sync_Delay 1"
                      " = %lu us: the same synchronization point as CIS 2's", (unsigned long)q.d, (unsigned long)(E.ln[1].off_hus / 2),
                      (unsigned long)G.csd, (unsigned long)(G.csd - q.d));
        if (lane == 0 && q.d > G.d_max) {  // cannot happen with the window offered; never announce a CIS_Sync_Delay that is too short
          ok = false;
          w = "it would end after the CIG synchronization point";
        }
      } else {
        ev_log_wait("[CIS] R: CIS 2's position follows from ACL 2's anchor at LL_CIS_IND (ACL 2 phase was not measured)");
      }
    }
    if (!ok) {
      ev_log_wait("[CIS] %s: FAIL: cancelling with LL_REJECT_EXT_IND (RejectOpcode 0x20, ErrorCode 0x20 Unsupported LL Parameter Value): %s",
                  slot_tag(lane), w);
      g_reject_err[q.link] = 0x20;
      lane_failed(lane, true);
      return;
    }
    phase(lane, PH_IND_SEND);
    return;
  }
  if ((e.opcode == LL_REJECT_EXT_IND || e.opcode == LL_UNKNOWN_RSP) && e.b[1] == LL_CIS_REQ) {
    q.reject_code = e.opcode == LL_REJECT_EXT_IND ? e.b[2] : 0xFF;
    if (e.opcode == LL_REJECT_EXT_IND)
      ev_log_wait("[CIS] %s: RESULT: the earbud REJECTED LL_CIS_REQ: ErrorCode 0x%02x %s | we offered CIS_Offset %lu..%lu us, NSE %u,"
                  " Sub_Interval %lu us, FT %u, CIG_ID %u CIS_ID %u", slot_tag(lane), e.b[2], hci_err_name(e.b[2]),
                  (unsigned long)q.p.off_min_us, (unsigned long)q.p.off_max_us, q.p.nse, (unsigned long)q.p.sub_itvl_us, q.p.ft_c2p,
                  q.p.cig_id, q.p.cis_id);
    else
      ev_log_wait("[CIS] %s: RESULT: the earbud answered LL_UNKNOWN_RSP to LL_CIS_REQ", slot_tag(lane));
    lane_failed(lane, true);
  }
}

void start_engine(int64_t now_us, int32_t until) {
  // never insert a sub-event that is already (nearly) due: start at the first CIS event >= 2 ms ahead
  rw_time_t tn = time_now();
  uint32_t ev0 = 0;
  for (; ev0 < 1000; ev0++) {
    uint32_t hs, hus;
    seq_time(ev0 * NT, &hs, &hus);
    if (time_diff(hs, hus, tn.hs, tn.hus) >= 4000) break;
  }
  if (ev0) ev_log_wait("[CIS] WARNING: the task reached CIS event 0 late; first %lu CIS event(s) not scheduled", (unsigned long)ev0);
  crit_enter();
  E.next_seq = ev0 * NT;
  E.resolved = ev0 * NT;
  G.rd_seq = ev0 * NT;
  E.ln[0].on = true;
  E.active = true;
  refill();
  crit_exit();
  G.t_engine_start = now_us;
  G.t_last_sum = G.t_last_detail = now_us;
  ev_log_wait("[CIS] schedule started %.1f us before CIS event 0 (%u sub-events inserted ahead); CIG slots CS%u..%u / TX descriptors %u..%u,"
              " payload buffers 0x%04x/0x%04x, reservation %lu half-us, prio %u, RXWINCNTL %u, RXMAXBUF %u, TX power %u, %s",
              until / 2.0, E.inflight, OUR_CS[0], OUR_CS[3], OUR_TXD[0], OUR_TXD[3], E.ln[0].buf, E.ln[1].buf, (unsigned long)E.reserve, PRIO,
              E.rxwin, CIS_RXMAXBUF, E.txpwr, E.ratecntl == 0x1105 ? "2M" : "1M");
  // 6j: each stream's first line on the card says what it is sent with.
  char line[80];
  snprintf(line, sizeof(line), "stream starts: transmit power level %u (%d dBm), %s", E.txpwr, leaudio::link_txpwr_dbm(E.txpwr),
           E.ratecntl == 0x1105 ? "2M" : "1M");
  audio::log::link(line);
}

void lane_run_checks(int lane, int64_t now_us) {
  Proc &q = Q[lane];
  Lane &l = E.ln[lane];
  uint16_t cnt = llcp_acl_event_counter(q.link);
  if (!q.ind_acked_logged && our_inj_acked(q, LL_CIS_IND)) {
    q.ind_acked_logged = true;
    int16_t before = (int16_t)(uint16_t)(q.ind_count - g_inj.evt_acked);
    ev_log_wait("[LL] %s: LL_CIS_IND acknowledged at ACL event %u (%d event%s before its connEventCount %u)", slot_tag(lane), g_inj.evt_acked,
                before, before == 1 ? "" : "s", q.ind_count);
    // CIS supervision for establishment starts at the next CIS event after the acknowledgement (4.5.2)
    uint32_t ahs;
    uint16_t ahus;
    acl_anchor_of(q.ref_cnt, q.ref_hs, q.ref_hus, q.acl_itvl_hs, g_inj.evt_acked, &ahs, &ahus);
    uint32_t hs0, hus0;
    seq_time(l.base * NT + (uint32_t)lane * NSE, &hs0, &hus0);  // this CIS's event 0
    int32_t d = time_diff(ahs, ahus, hs0, hus0);
    uint32_t first = d <= 0 ? 0 : (uint32_t)(d / (int32_t)(E.iso_hs * HUS_PER_HS)) + 1;
    q.est_deadline_ev = l.base + first + 6;
  }
  if (!q.ind_acked_logged && !q.ind_late_logged && (int16_t)(uint16_t)(cnt - q.ind_count) >= 0) {
    q.ind_late_logged = true;
    ev_log_wait("[CIS] %s: WARNING: ACL event %u reached connEventCount %u and LL_CIS_IND is not acknowledged yet (instant may have"
                " passed)", slot_tag(lane), cnt, q.ind_count);
    q.est_deadline_ev = l.base + 6;
  }
  if (!q.anchor_checked && (int16_t)(uint16_t)(cnt - q.ind_count) >= 0) {
    AclSnap s;
    if (acl_snapshot(q.link, q.acl_itvl_hs, s)) {
      q.anchor_checked = true;
      uint32_t ahs;
      uint16_t ahus;
      acl_anchor_of(s.cnt, s.hs, s.hus, q.acl_itvl_hs, q.ind_count, &ahs, &ahus);
      int32_t err = time_diff(ahs, ahus, q.anchor_ind_hs, q.anchor_ind_hus);
      ev_log_wait("[CIS] %s: anchor check: ACL anchor of event %u from the live event table differs from the prediction by %+.1f us%s",
                  slot_tag(lane), q.ind_count, err / 2.0, (err > 2 || err < -2) ? "  <== MISMATCH" : " (ok)");
    }
  }
  if (q.phase != PH_RUN) return;
  // pending ACL channel map update -> switch the lane at the first CIS event after the ACL instant
  ChmapUpdate u;
  llcp_chmap_get(q.link, &u);
  if (u.seq != q.last_chmap_seq) {
    q.last_chmap_seq = u.seq;
    uint8_t rm[37];
    uint8_t n = csa2_remap_table(u.map, rm);
    AclSnap s;
    if (acl_snapshot(q.link, q.acl_itvl_hs, s)) {
      q.ref_cnt = s.cnt;
      q.ref_hs = s.hs;
      q.ref_hus = s.hus;
    } else {
      ev_log_wait("[CIS] %s: WARNING: fresh ACL capture failed; projecting the instant from the last one", slot_tag(lane));
    }
    uint32_t ihs;
    uint16_t ihus;
    acl_anchor_of(q.ref_cnt, q.ref_hs, q.ref_hus, q.acl_itvl_hs, u.instant, &ihs, &ihus);
    if (n >= 2) {
      crit_enter();
      memcpy(l.chmap_n, u.map, 5);
      memcpy(l.remap_n, rm, 37);
      l.nused_n = n;
      l.map_hs = ihs;
      l.map_hus = ihus;
      l.map_pending = true;
      crit_exit();
    }
    ev_log_wait("[CIS] %s: the ACL announced channel map %02x%02x%02x%02x%02x (%u used) for ACL event %u: the CIS follows from the first CIS"
                " event after that anchor%s", slot_tag(lane), u.map[4], u.map[3], u.map[2], u.map[1], u.map[0], n, u.instant,
                n >= 2 ? "" : " - IGNORED (fewer than 2 channels)");
  }
  if (l.established && !q.est_logged) {
    q.est_logged = true;
    q.t_up = now_us;
    ev_log_wait("[CIS] %s: ESTABLISHED: first valid CIS PDU from the %s bud in its CIS event %lu", slot_tag(lane), slot_name(lane),
                (unsigned long)(l.est_ev - l.base));
  }
  uint32_t last_ok = l.last_ok_ev;  // read before next_seq: the ISR only moves both forward
  uint32_t cur_ev = E.next_seq / NT;
  int32_t lag_ev = (int32_t)(cur_ev - last_ok);
  if (lag_ev < 0) lag_ev = 0;
  // Encrypted lane: empty payloads carry no MIC, so keys are first exercised by the first LC3 payload. A receiver that
  // detects a MIC failure considers the CIS lost (Core Vol 6 Part E 1) and goes silent; acknowledgements alone do not
  // prove the MIC (they come before authentication).
  uint32_t fd = l.first_data_ev;
  if (l.enc && fd != INVALID && ((!q.enc_diag50 && (int32_t)(cur_ev - fd) >= 50) || (!q.enc_diag300 && (int32_t)(cur_ev - fd) >= 300))) {
    bool second = q.enc_diag50;
    q.enc_diag50 = true;
    if (second) q.enc_diag300 = true;
    Cnt c = cnt_of(l);
    int32_t since = (int32_t)(last_ok - fd);
    const char *verdict = since < 3 ? "the bud went SILENT right after the first encrypted LC3 payload: MIC / keying failure (key, IV,"
                                      " counter or direction wrong)"
                          : (c.a1s1 + c.a1s2 + c.alater) == 0 ? "the bud replies but acknowledges nothing: it hears the encrypted PDUs"
                                                                " and rejects them"
                          : lag_ev > 20 ? "acknowledged at first, silent for the last events: a MIC failure detected later, or range"
                                        : "encrypted payloads acknowledged and the bud keeps replying: keying OK";
    ev_log_wait("[CIS] %s: encrypted-CIS check %u events after the first LC3 payload (CIS event %lu): last reply %ld events after it,"
                " %ld events ago; acked %lu/%lu own event + %lu later, flushed %lu, MIC errors in replies %lu, plaintext refreshes %lu (too"
                " late %lu) -> %s", slot_tag(lane), second ? 300u : 50u, (unsigned long)(fd - l.base), (long)since, (long)lag_ev,
                (unsigned long)c.a1s1, (unsigned long)c.a1s2, (unsigned long)c.alater, (unsigned long)c.flushed, (unsigned long)l.rx_mic,
                (unsigned long)l.pl_refresh, (unsigned long)l.pl_refresh_late, verdict);
  }
  if (!l.established && q.est_deadline_ev != INVALID && (int32_t)(cur_ev - (q.est_deadline_ev + 1)) > 0) {
    ev_log_wait("[CIS] %s: RESULT: FAIL - the CIS was not established: no valid CIS PDU in 6 ISO intervals after the LL_CIS_IND"
                " acknowledgement (Core 4.5.2: lost). [CIS-SE] lines: 'no reply' everywhere = timing / AA / channel; 'CRC-ERR' = CRC init",
                slot_tag(lane));
    sum_line(true);
    lane_lost(lane, lane ? "CIS 2 not established" : "CIS 1 not established");
    lane_failed(lane, true);
    return;
  }
  if (l.established && (uint32_t)lag_ev * 10000u >= (uint32_t)q.acl_timeout_10ms * 10000u) {
    ev_log_wait("[CIS] %s: RESULT: CIS LOST after %.1f s up: no valid CIS PDU for %u ms (the ACL supervision timeout)", slot_tag(lane),
                (now_us - q.t_up) / 1e6, q.acl_timeout_10ms * 10);
    sum_line(true);
    lane_lost(lane, lane ? "CIS 2 supervision timeout" : "CIS 1 supervision timeout");
    lane_failed(lane, false);
  }
}

void run_step() {
  int64_t now_us = esp_timer_get_time();
  for (int lane = 0; lane < NLANE; lane++) {
    Proc &q = Q[lane];
    if (q.phase == PH_REQ_SENT && !q.req_acked_logged && our_inj_acked(q, LL_CIS_REQ)) {
      q.req_acked_logged = true;
      ev_log_wait("[LL] %s: LL_CIS_REQ acknowledged by the earbud at ACL event %u, %.1f ms after queuing", slot_tag(lane), g_inj.evt_acked,
                  (g_inj.t_acked - g_inj.t_queued) / 1e3);
    }
    if (q.phase == PH_REQ_SENT && now_us - q.t_phase > 10000000) {
      ev_log_wait("[CIS] %s: RESULT: no LL_CIS_RSP / LL_REJECT_EXT_IND / LL_UNKNOWN_RSP within 10 s", slot_tag(lane));
      lane_failed(lane, true);
    }
  }
  if (Q[0].phase == PH_IND_SENT) {
    lane_run_checks(0, now_us);
    rw_time_t tn = time_now();
    int32_t until = time_diff(E.t0_hs, E.t0_hus, tn.hs, tn.hus);
    if (Q[0].phase == PH_IND_SENT && until < 80000) {  // 40 ms before CIS event 0: start inserting sub-events
      start_engine(now_us, until);
      phase(0, PH_RUN);
    } else if (Q[0].phase == PH_IND_SENT && now_us - Q[0].t_phase > 3000000) {
      ev_log_wait("[CIS] L: FAIL: CIS event 0 is %.1f ms away - anchor projection broken", until / 2000.0);
      lane_failed(0, true);
    }
  }
  // A CS slot of ours in foreign use: cb_start has already cleared E.active, so this is looked at outside the E.active
  // block (CrossFade 4d: until now it sat inside it and never ran; with CIS 2 able to run alone, a lane left in PH_RUN
  // under a dead schedule would block every later start).
  if (E.foreign != G.foreign_seen) {
    G.foreign_seen = E.foreign;
    stop_all(-1, "one of our CS slots was in foreign use at a sub-event start");  // every running CIS terminated
    ev_log_wait("[CIS] RESULT: FAIL - a control structure slot of ours was taken by the stock controller; CIS stopped");
    return;
  }
  if (E.active) {
    consume_records();
    for (int lane = 0; lane < NLANE; lane++)
      if (Q[lane].phase == PH_RUN && E.active) lane_run_checks(lane, now_us);
    if (E.active && now_us - E.last_eof_us > 300000 && now_us - G.t_engine_start > 500000) {
      ev_log_wait("[CIS] STALLED: no end-of-frame callback for 300 ms (inflight %u, next sub-event %lu, resolved %lu)", E.inflight,
                  (unsigned long)E.next_seq, (unsigned long)E.resolved);
      const int lost = Q[0].phase != PH_IDLE ? 0 : 1;  // 4d: CIS 2 may be running alone
      stop_all(lost, "no end-of-frame callback for 300 ms");
      lane_failed(lost, true);
      return;
    }
    if (now_us - G.t_last_sum >= 1000000) {
      bool detail = now_us - G.t_last_detail >= 10000000;
      G.t_last_sum = now_us;
      if (detail) G.t_last_detail = now_us;
      sum_line(detail);
    }
  }
  for (int lane = NLANE - 1; lane >= 0; lane--) {
    Proc &q = Q[lane];
    if (q.phase == PH_TERM_SENT && (our_inj_acked(q, LL_CIS_TERMINATE_IND) || g_inj.n_injected != q.inj_seq || now_us - q.t_phase > 2000000)) {
      bool acked = our_inj_acked(q, LL_CIS_TERMINATE_IND) || (g_inj.n_injected != q.inj_seq);
      ev_log_wait("[CIS] %s: RESULT: CIS stopped on request after %.1f s up (%s)", slot_tag(lane),
                  E.ln[lane].established ? (now_us - q.t_up) / 1e6 : 0.0, acked ? "earbud acknowledged LL_CIS_TERMINATE_IND" : "no acknowledgement");
      lane_failed(lane, false);
    }
  }
}

void owed_pdus() {
  // the injection path describes one PDU at a time (g_inj): only when no lane is waiting for its own PDU's outcome
  bool quiet = g_inj.state == INJ_IDLE || g_inj.state == INJ_DONE;
  for (int i = 0; i < NLANE && quiet; i++) {
    const Proc &q = Q[i];
    if (q.phase == PH_REQ_SEND || q.phase == PH_IND_SEND || q.phase == PH_TERM_SEND || q.phase == PH_TERM_SENT) quiet = false;
    if (q.phase == PH_REQ_SENT && !q.req_acked_logged) quiet = false;
    if ((q.phase == PH_IND_SENT || q.phase == PH_RUN) && !q.ind_acked_logged) quiet = false;
  }
  if (!quiet) return;
  for (int link = 0; link < LL_LINKS; link++) {
    if (g_reject_err[link] && lane_of_link(link) < 0) {
      uint8_t rj[3];
      build_reject_ext(LL_CIS_RSP, g_reject_err[link], rj);
      char why[100];
      int rc = llcp_link_present(link) ? llcp_inject(link, rj, 3, why, sizeof(why)) : -1;
      if (rc == 0) {
        ev_log_wait("[LL] TX link %d LL_REJECT_EXT_IND queued: 11 20 %02x (RejectOpcode LL_CIS_RSP, ErrorCode 0x%02x %s)", link,
                    g_reject_err[link], g_reject_err[link], hci_err_name(g_reject_err[link]));
        g_reject_err[link] = 0;
        return;
      }
      if (rc < 0) {
        ev_log_wait("[LL] could not send LL_REJECT_EXT_IND on link %d", link);
        g_reject_err[link] = 0;
      }
    }
    if (g_sca_pending[link]) {
      uint8_t pdu[2];
      build_clock_accuracy_rsp(g_cfg.sca, pdu);
      char why[100];
      int rc = llcp_link_present(link) ? llcp_inject(link, pdu, 2, why, sizeof(why)) : -1;
      if (rc == 0) {
        g_sca_pending[link] = false;
        ev_log_wait("[LL] TX link %d (%s) LL_CLOCK_ACCURACY_RSP queued: 1e %02x (SCA %u = 251..500 ppm, the safe side)", link, link_who(link),
                    pdu[1], g_cfg.sca);
        return;
      }
      if (rc < 0) {
        g_sca_pending[link] = false;
        ev_log_wait("[LL] could not answer LL_CLOCK_ACCURACY_REQ on link %d", link);
      }
    }
  }
}

// CrossFade: the earbud link shut down (cis_shutdown): the task stops between two passes and waits to be deleted
// (4b: by cis_shutdown, which also frees a stack in PSRAM; a task made WithCaps does not delete itself cleanly).
volatile bool g_cis_quit = false;
volatile bool g_cis_running = false;
TaskHandle_t g_cis_task = nullptr;
bool g_cis_stack_psram = false;

void cis_task(void *) {
  for (;;) {
    if (g_cis_quit) {
      g_cis_running = false;
      vTaskSuspend(nullptr);  // cis_shutdown deletes it
    }
    LlEvent le;
    while (llcp_event_pop(&le)) handle_ll_event(le);
    if (g_acl_down[0]) {
      g_acl_down[0] = false;
      if (Q[0].phase != PH_IDLE) {
        ev_log_wait("[CIS] L: RESULT: the left bud's ACL disconnected while %s (CIS %s %.1f s)", phase_name(Q[0].phase),
                    E.ln[0].established ? "was up for" : "never up,", E.ln[0].established ? (esp_timer_get_time() - Q[0].t_up) / 1e6 : 0.0);
        sum_line(true);
        const bool was_up = E.ln[0].established;
        lane_lost(0, "left ACL disconnected");  // 4d: CIS 2 goes on alone if it is up
        lane_failed(0, !was_up);
      }
    }
    if (g_acl_down[1]) {
      g_acl_down[1] = false;
      if (Q[1].phase != PH_IDLE) {
        ev_log_wait("[CIS] R: RESULT: the right bud's ACL disconnected while %s", phase_name(Q[1].phase));
        const bool was_up = E.ln[1].established;
        lane_lost(1, "right ACL disconnected");  // CIS 1 goes on alone (4d: or everything stops if it is not up)
        lane_failed(1, !was_up);
      }
    }
    if (g_inj.state == INJ_ACKED && esp_timer_get_time() - g_inj.t_acked > 2000000) {
      ev_log_wait("[LL] WARNING: injected 0x%02x acknowledged but not confirmed by the controller for 2 s", g_inj.opcode);
      g_inj.state = INJ_DONE;
    }
    if ((g_inj.state == INJ_QUEUED || g_inj.state == INJ_ACKED) && !llcp_link_present(llcp_inj_link())) {
      ev_log_wait("[LL] injected 0x%02x was pending on link %d, which is gone: injection path released", g_inj.opcode, llcp_inj_link());
      g_inj.state = INJ_DONE;
    }
    for (int lane = 0; lane < NLANE; lane++) {
      Proc &q = Q[lane];
      if (q.req_start) {
        q.req_start = false;
        if (q.phase != PH_IDLE) ev_log_wait("[CIS] %s: already %s (STOP first)", slot_tag(lane), phase_name(q.phase));
        else if (lane == 0) begin_lane0();  // a fresh CIG, or (4d) a join next to CIS 2 running alone
        else begin_join(1);
      }
    }
    for (int lane = NLANE - 1; lane >= 0; lane--) {  // right first: CIS 2 ends before CIS 1
      Proc &q = Q[lane];
      if (!q.req_stop) continue;
      q.req_stop = false;
      if (q.phase == PH_RUN || q.phase == PH_IND_SENT) {
        phase(lane, PH_TERM_SEND);
      } else if (q.phase == PH_REQ_SEND || q.phase == PH_REQ_SENT || q.phase == PH_IND_SEND) {
        if (q.phase == PH_IND_SEND) g_reject_err[q.link] = 0x44;  // LL_CIS_RSP received, LL_CIS_IND not sent: cancel it
        lane_failed(lane, true);
        ev_log_wait("[CIS] %s: stop requested before the CIS was created", slot_tag(lane));
      }
    }
    for (int lane = NLANE - 1; lane >= 0; lane--) {
      Proc &q = Q[lane];
      switch (q.phase) {
        case PH_REQ_SEND: {
          uint16_t cnt = llcp_acl_event_counter(q.link);
          q.req_count = (uint16_t)(cnt + g_cfg.req_lead);
          build_cis_req(q.p, q.req_count, q.req_pdu);
          send_or_retry(lane, q.req_pdu, LL_CIS_REQ_LEN, "LL_CIS_REQ", PH_REQ_SENT, 3000);
          if (q.phase == PH_REQ_SENT)
            ev_log_wait("[LL]   %s LL_CIS_REQ: CIG %u CIS %u PHY 0x%02x/0x%02x Max_SDU %u/%u unframed SDU_Interval %lu us Max_PDU %u/%u NSE %u"
                        " Sub_Interval %lu us BN %u/%u FT %u/%u ISO_Interval %u CIS_Offset %lu..%lu us connEventCount %u",
                        slot_tag(lane), q.p.cig_id, q.p.cis_id, q.p.phy_c2p, q.p.phy_p2c, q.p.max_sdu_c2p, q.p.max_sdu_p2c,
                        (unsigned long)q.p.sdu_itvl_c2p, q.p.max_pdu_c2p, q.p.max_pdu_p2c, q.p.nse, (unsigned long)q.p.sub_itvl_us, q.p.bn_c2p,
                        q.p.bn_p2c, q.p.ft_c2p, q.p.ft_p2c, q.p.iso_itvl_125, (unsigned long)q.p.off_min_us, (unsigned long)q.p.off_max_us,
                        q.req_count);
          break;
        }
        case PH_IND_SEND:
          if (q.join) build_and_queue_ind_join(lane);  // CIS 2, or (4d) CIS 1 back next to CIS 2
          else build_and_queue_ind0();
          break;
        case PH_TERM_SEND: {
          if (!g_conns[q.slot].up) {
            lane_lost(lane, lane ? "right ACL gone before LL_CIS_TERMINATE_IND could be sent"
                                 : "left ACL gone before LL_CIS_TERMINATE_IND could be sent");
            lane_failed(lane, false);
            break;
          }
          uint8_t t[4];
          build_cis_terminate(q.p.cig_id, q.p.cis_id, 0x13, t);
          send_or_retry(lane, t, LL_CIS_TERM_LEN, "LL_CIS_TERMINATE_IND", PH_TERM_SENT, 2000);
          // Core 5.1.16: no CIS traffic once LL_CIS_TERMINATE_IND is queued. The schedule goes with the last lane
          // (4d: that may be CIS 2, running alone); a lane with the other still on stops alone.
          if (q.phase == PH_TERM_SENT || q.phase == PH_IDLE) {
            if (E.active && E.ln[lane ^ 1].on)
              lane_stop(lane, lane ? "LL_CIS_TERMINATE_IND queued for CIS 2" : "LL_CIS_TERMINATE_IND queued for CIS 1");
            else  // the last lane: the schedule ends, and a CIS still being set up next to it is cancelled (4d)
              stop_all(lane, lane ? "LL_CIS_TERMINATE_IND queued for CIS 2 (no CIS traffic after that, Core 5.1.16)"
                                  : "LL_CIS_TERMINATE_IND queued for CIS 1 (no CIS traffic after that, Core 5.1.16)");
          }
          break;
        }
        default:
          break;
      }
    }
    owed_pdus();
    run_step();
    // layout question from the loop task
    uint32_t lay_req = g_lay_req;
    if (lay_req != g_lay_ans) {
      __sync_synchronize();
      uint32_t lo = 0, hi = 0;
      int link = g_lay_link;
      const int lane = g_lay_lane == 0 ? 0 : 1;  // 4d: the joining lane (was always 1)
      uint32_t itvl_hs = Q[lane ^ 1].acl_itvl_hs;
      struct ble_gap_conn_desc d;
      if (g_conns[lane].up && ble_gap_conn_find(g_conns[lane].handle, &d) == 0) itvl_hs = (uint32_t)d.conn_itvl * 4;
      bool ok = join_range(lane, link, itvl_hs, g_lay_dur / 2, &lo, &hi, nullptr, nullptr, nullptr, g_lay_why, sizeof(g_lay_why));
      bool decidable = E.active && Q[lane ^ 1].phase == PH_RUN && strncmp(g_lay_why, "ACL capture", 11) != 0;
      g_lay_res = ok ? 0 : decidable ? -1 : 1;
      __sync_synchronize();
      g_lay_ans = lay_req;
    }
    vTaskDelay(1);
  }
}
}  // namespace

// ---------------------------------------------------------------------------------------------
// CrossFade 4b: see g_rec. Alloc: manager task, before the controller starts. Free: manager task, after the CIS task
// has ended and the controller is stopped (no interrupt of ours left) and the link's entry points are closed.
size_t cis_mem_bytes() { return LOGN * sizeof(EvRec) + NLANE * RING_N * sizeof(Frame); }
bool cis_mem_alloc() {
  if (!g_rec) g_rec = (EvRec *)heap_caps_malloc(LOGN * sizeof(EvRec), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (!g_ring)
    g_ring = (Frame(*)[RING_N])heap_caps_malloc(NLANE * RING_N * sizeof(Frame), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (!g_rec || !g_ring) {
    if (!g_cis_running) cis_mem_free();
    return false;
  }
  return true;
}
void cis_mem_free() {
  if (g_cis_running) return;  // its task did not end: the memory stays (and is used again by the next start)
  EvRec *rec = g_rec;
  Frame (*ring)[RING_N] = g_ring;
  g_ring = nullptr;
  g_rec = nullptr;
  __sync_synchronize();
  heap_caps_free(rec);
  heap_caps_free(ring);
}

void cis_init() {
  if (!g_rec || !g_ring) {
    P("[CIS] task NOT started: no memory for the records and frame rings\n");
    return;
  }
  memset((void *)&E, 0, sizeof(E));
  memset(Q, 0, sizeof(Q));
  G.foreign_seen = 0;  // CrossFade 4d: with E.foreign, both zero
  for (int i = 0; i < NLANE; i++) {
    Q[i].link = -1;
    Q[i].slot = i;
    lane_reset(E.ln[i], i);
  }
  for (int i = 0; i < LOGN; i++) g_rec[i].seq = INVALID;
  for (int i = 0; i < NLANE; i++)
    for (int f = 0; f < RING_N; f++) g_ring[i][f].pn = INVALID;
  // Controller ISRs and the controller task run on core 0; the task that inserts the first sub-events and injects
  // LLCP PDUs must too, at a priority below the controller task (see llcp_inject).
  // CrossFade 4b: its stack in PSRAM, as the tree this came from ran it from c.9.2 on (with every sub-event
  // delivered); internal RAM only if PSRAM has none. Safe without that tree's flash-call guard: this task calls
  // nothing that reads or writes flash, NVS or a mapping (ble_gap_conn_find, esp_random, esp_timer_get_time, the
  // event queue and the controller's own RAM routines), and all timing-critical work is in the controller's
  // interrupts, which run on the interrupt stack.
  const uint32_t kStack = 8192;
  g_cis_quit = false;
  g_cis_task = nullptr;
  BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(cis_task, "cis", kStack, nullptr, 2, &g_cis_task, 0,
                                                  MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  g_cis_stack_psram = ok == pdPASS;
  if (ok != pdPASS) ok = xTaskCreatePinnedToCore(cis_task, "cis", kStack, nullptr, 2, &g_cis_task, 0);
  g_cis_running = ok == pdPASS;
  P("[CIS] task %s, stack in %s\n", ok == pdPASS ? "started" : "NOT started (no memory)",
    g_cis_stack_psram ? "PSRAM" : "internal RAM");
}

// CrossFade: called with no CIS running and both ACLs down (manager.cpp radioOff), before the controller hooks are
// removed and the stack stops: the task ends, so nothing of this file touches the controller afterwards.
void cis_shutdown() {
  if (!g_cis_running) return;
  g_cis_quit = true;
  for (int i = 0; i < 100 && g_cis_running; i++) vTaskDelay(pdMS_TO_TICKS(10));
  P("[CIS] task %s\n", g_cis_running ? "did NOT end within 1 s" : "ended");
  if (g_cis_running || !g_cis_task) return;
  // It has parked itself (vTaskSuspend). Deleted from here: that frees its stack whichever RAM it is in.
  if (g_cis_stack_psram)
    vTaskDeleteWithCaps(g_cis_task);
  else
    vTaskDelete(g_cis_task);
  g_cis_task = nullptr;
}
void cis_request_start(int lane) {
  if (lane < 0 || lane >= NLANE) return;
  Q[lane].failed = false;
  Q[lane].failed_local = false;
  Q[lane].req_start = true;
}
void cis_request_stop(int lane) {
  if (lane < 0) {
    Q[1].req_stop = true;
    Q[0].req_stop = true;
  } else if (lane < NLANE) {
    Q[lane].req_stop = true;
    if (lane == 0) Q[1].req_stop = true;  // a stop of CIS 1 asked for stops CIS 2 too, as before 4d
  }
}
// CrossFade 4d (console LSTOP): end one CIS on request and leave the other running on its own schedule.
void cis_request_stop_alone(int lane) {
  if (lane >= 0 && lane < NLANE) Q[lane].req_stop = true;
}
void cis_set_join_at(bool last) { g_cfg.join_at = last ? 1 : 0; }
bool cis_join_at_last() { return g_cfg.join_at != 0; }
void cis_on_acl_down(int slot) {
  if (slot >= 0 && slot < 2) g_acl_down[slot] = true;
}
// 6j: one byte, read by the engine as it writes each packet's control word: the next packet goes out at the new level.
void cis_set_txpwr(uint8_t level) {
  g_txpwr_set = level;
  if (E.active) E.txpwr = level;
}
bool cis_active() { return Q[0].phase != PH_IDLE || Q[1].phase != PH_IDLE; }
bool cis_lane_busy(int lane) { return lane >= 0 && lane < NLANE && (Q[lane].phase != PH_IDLE || Q[lane].req_start); }
bool cis_lane_established(int lane) { return lane >= 0 && lane < NLANE && Q[lane].phase == PH_RUN && E.ln[lane].on && E.ln[lane].established; }
bool cis_lane_failed_local(int lane) { return cis_lane_failed(lane) && Q[lane].failed_local; }
bool cis_lane_failed(int lane) { return lane >= 0 && lane < NLANE && Q[lane].phase == PH_IDLE && !Q[lane].req_start && Q[lane].failed; }
void cis_lane_audio(int lane, bool on) {
  if (lane < 0 || lane >= NLANE || !g_ring) return;
  Lane &l = E.ln[lane];
  if (on) {
    // Reader (c.9): frames left from an earlier stream of this lane (a CIS 2 started again; only a CIS 1 start cleared
    // the rings) must not count as queued nor go out under new payload numbers. Audio is off here, so the interrupt
    // side does not read this ring, and the encoder only writes it once the lane streams.
    if (!l.audio)
      for (int f = 0; f < RING_N; f++) g_ring[lane][f].pn = INVALID;
    uint32_t ev = E.next_seq / NT;
    uint32_t e_now = (l.on && (int32_t)(ev - l.base) >= 0) ? ev - l.base : 0;
    l.audio_from = e_now + 3;
    __sync_synchronize();
    l.audio = true;
  } else {
    l.audio = false;
  }
}
bool cis_lane_view(int lane, LaneView *v) {
  Lane &l = E.ln[lane];
  uint32_t ev = E.next_seq / NT;
  v->on = E.active && l.on && (int32_t)(ev - l.base) >= 0;
  v->audio = l.audio;
  v->pn = l.tx_pn_pub;
  v->from = l.audio_from;
  v->e_now = v->on ? ev - l.base : 0;
  return v->on;
}
void cis_lane_put_frame(int lane, uint32_t pn, const uint8_t *data) {
  Frame (*const ring)[RING_N] = g_ring;
  if (!ring) return;  // CrossFade 4b: the link is shut down
  Frame &f = ring[lane][pn & (RING_N - 1)];
  f.pn = INVALID;
  __sync_synchronize();
  memcpy(f.d, data, E.octets ? E.octets : 100);  // Reader c.9.4: the running CIG's octets (the encoder makes that many)
  __sync_synchronize();
  f.pn = pn;
}
bool cis_set_phy(uint8_t phy_bit) {
  if (cis_active()) return false;  // CIS 2 must match the running CIG's PHY / Sub_Interval
  if (phy_bit == 1 && !oct_sub_itvl(g_cfg.octets, 0x01)) return false;  // Reader c.9.4: 120 / 155 octets are 2M only
  g_cfg.phy_bit = phy_bit == 1 ? 0x01 : 0x02;
  return true;
}
uint8_t cis_phy() { return g_cfg.phy_bit; }

// Reader c.9.4: LC3 octets per frame for the next CIG (LEA OCT). Not while a CIS runs (both CISes of the CIG carry the
// same size, CIS 2 joining a running CIS 1 included); 120 / 155 at LE 2M only. The EM layout for that size (payload
// buffers, LLCP injection buffer) is taken now for the LLCP buffer, at CIS 1's start for the payload buffers.
const char *cis_set_octets(int octets) {
  OctLayout lay;
  if (!oct_layout(octets, &lay)) return "not one of 100, 120, 155";
  if (cis_active()) return "a CIS is running (LEA STOP, or Disconnect, first)";
  if (g_cfg.phy_bit != 0x02 && !lay.sub_itvl_1m) return "120 and 155 octets run on LE 2M only (the CIS PHY is 1M)";
  const char *why = "";
  if (!oct_layout_valid(lay, &why)) return why;
  g_cfg.octets = lay.octets;
  llcp_set_inj_buf(lay.llcp_buf);
  return nullptr;
}
int cis_octets() { return g_cfg.octets; }
int cis_octets_active() { return E.active && E.octets ? E.octets : g_cfg.octets; }
void cis_set_adj(int32_t us) { g_cfg.adj_hus = 2 * us; }
bool cis_set_ft(uint8_t ft) {
  if (ft < 1 || ft > 10 || cis_active()) return false;  // 10: CIG_Sync_Delay 6774 + 10 x 10 ms - 10 ms = 96.8 ms <= 100 ms
  g_cfg.ft = ft;
  return true;
}
uint8_t cis_ft() { return g_cfg.ft; }
bool cis_set_arrangement(int arr) {
  if (cis_active()) return false;
  g_cfg.arr = arr ? 1 : 0;
  return true;
}
int cis_arrangement() { return g_cfg.arr; }
int cis_cig_arrangement() { return G.arr; }
void cis_set_ofs2(uint32_t mn, uint32_t mx) {
  g_cfg.ofs2_min = mn;
  g_cfg.ofs2_max = mx;
}
void cis_get_ofs2(uint32_t *mn, uint32_t *mx) {
  *mn = g_cfg.ofs2_min;
  *mx = g_cfg.ofs2_max;
}
void cis_set_force2(bool f) { g_cfg.force2 = f; }
uint8_t cis_lane_reject(int lane) { return lane >= 0 && lane < NLANE ? Q[lane].reject_code : 0; }
void cis_lane_offer(int lane, uint32_t *mn, uint32_t *mx) {
  *mn = Q[lane].p.off_min_us;
  *mx = Q[lane].p.off_max_us;
}
void cis_set_verbose(int v) { g_cfg.verbose = v < 0 ? 0 : v > 2 ? 2 : v; }
int cis_verbose() { return g_cfg.verbose; }

// Loop task. Keeps handling events while the CIS task answers (it may be blocked on a full log queue meanwhile).
// CrossFade 4d: for either lane joining next to the other (Build B: lane 1 only, cis_lane2_layout).
int cis_join_layout(int lane, int link, uint32_t acl_dur_hus, char *why, size_t n) {
  uint32_t req = g_lay_req + 1;
  if (req == g_lay_ans) req++;  // never equal to a stale answer
  g_lay_dur = acl_dur_hus;
  g_lay_link = link;
  g_lay_lane = lane == 0 ? 0 : 1;
  __sync_synchronize();
  g_lay_req = req;
  uint32_t t0 = millis();
  while (g_lay_ans != req && millis() - t0 < 3000) {
    pump_events();
    vTaskDelay(pdMS_TO_TICKS(5));
  }
  if (g_lay_ans != req) {
    snprintf(why, n, "no answer from the CIS task within 3 s");
    return 1;
  }
  __sync_synchronize();
  snprintf(why, n, "%s", g_lay_why);
  return g_lay_res;
}

void cis_status() {
  CisParams p = make_params(g_cfg.phy_bit, 1);
  CigPlan t = cig_plan(p, 2, true);
  P("[CIS] lane L (CIS 1): %s | lane R (CIS 2): %s | PHY %s, FT %u, NSE %u, Sub_Interval %lu us, ADJ %+.1f us, verbose %d\n",
    phase_name(Q[0].phase), phase_name(Q[1].phase), g_cfg.phy_bit == 2 ? "2M" : "1M", g_cfg.ft, NSE, (unsigned long)p.sub_itvl_us,
    g_cfg.adj_hus / 2.0, g_cfg.verbose);
  P("[CIS] plan (CIS 2 right after CIS 1): CIG span %lu us, end of frame %lu us, reservation %lu half-us: %s | announced CIG_Sync_Delay"
    " %lu us, d_max %lu us\n", (unsigned long)t.span, (unsigned long)t.eof_payload, (unsigned long)t.reserve_hus, t.ok ? "ok" : t.why,
    (unsigned long)G.csd, (unsigned long)G.d_max);
  for (int i = 0; i < NLANE; i++) {
    const Lane &l = E.ln[i];
    P("[CIS] %s: on %d established %d audio %d, AA 0x%08lx, base %lu, offset %.1f us, payload %lu, CIS_Offset %lu us\n", slot_tag(i), l.on,
      l.established, l.audio, (unsigned long)l.aa, (unsigned long)l.base, l.off_hus / 2.0, (unsigned long)l.tx_pn_pub,
      (unsigned long)Q[i].cis_offset);
  }
  P("[CIS] injection: state %u opcode 0x%02x, injected %lu acknowledged %lu confirmed %lu | engine %s, next sub-event %lu\n", g_inj.state,
    g_inj.opcode, (unsigned long)g_inj.n_injected, (unsigned long)g_inj.n_acked, (unsigned long)g_inj.n_done, E.active ? "active" : "off",
    (unsigned long)E.next_seq);
}

// CIS 1 window vs the ACL reservation: after the reservation (+ 300 us), and early enough that CIS 1 + CIS 2 back to
// back (+ guard) end before the next ACL anchor.
bool cis_acl_fits(uint32_t dur_hus, uint32_t *need_us, uint32_t *limit_us) {
  CisParams p = make_params(g_cfg.phy_bit, 1);
  CigPlan t = cig_plan(p, 2, true);
  if (g_cfg.arr) {
    uint32_t lo = 0, hi = 0;
    t.span = (cig_interleaved_range(p, 0, 10000, GUARD_US, &lo, &hi) ? lo : 0) + lane_span_us(p);
  }
  bool plausible = dur_hus >= 600 && dur_hus <= 20000;  // 0.3 .. 10 ms; anything else: field not what we think
  uint32_t need = plausible ? dur_hus / 2 + 300 : 0;    // + prefetch-abort gap and margin, us
  uint32_t iso = (uint32_t)p.iso_itvl_125 * 1250u;
  uint32_t limit = iso > t.span + GUARD_US ? iso - t.span - GUARD_US : 0;
  if (need_us) *need_us = need;
  if (limit_us) *limit_us = limit;
  return need <= limit;
}

void cis_features() {
  uint8_t st[8], ours[8], peer[8];
  llcp_local_features(st, ours);
  int link = g_conn.up ? g_conn.link : -1;
  bool have = link >= 0 && llcp_peer_features(link, peer);
  char a[40], b[40], c[40];
  feat_str(a, sizeof(a), st);
  feat_str(b, sizeof(b), ours);
  P("[FEAT] local FeatureSet: stock %s -> reported %s (getter called %lu times since boot)\n", a, b, (unsigned long)llcp_feature_calls());
  P("[FEAT]   reported: CIS Central %u, CIS Host Support %u, Sleep Clock Accuracy Updates %u, CSA#2 %u, 2M %u\n", fbit(ours, 28),
    fbit(ours, 32), fbit(ours, 26), fbit(ours, 14), fbit(ours, 8));
  if (link < 0) {
    P("[FEAT] %s bud: not connected / link unknown\n", slot_name(g_cur));
    return;
  }
  if (!have) memset(peer, 0, 8);
  feat_str(c, sizeof(c), peer);
  P("[FEAT] %s bud FeatureSet (link %d, llc flags %04x): %s%s\n", slot_name(g_cur), link, llcp_llc_flags(link), c,
    have ? "" : "  (feature exchange not completed)");
  if (have)
    P("[FEAT]   CIS Peripheral %u, CIS Central %u, CIS Host Support %u, SCA Updates %u, CSA#2 %u, 2M %u\n", fbit(peer, 29), fbit(peer, 28),
      fbit(peer, 32), fbit(peer, 26), fbit(peer, 14), fbit(peer, 8));
}

// ---------------------------------------------------------------------------------------------
// Reader (c.9): the engine-level view for the earbuds' encoder (src/audio/LeAudioStream.cpp through manager.cpp's link).
// Frames are numbered by CIG event (engine event = next_seq / NT); a lane's payload n is the frame of event base + n.
bool cis_engine_now(uint32_t *ev) {
  if (!E.active || !(E.ln[0].on || E.ln[1].on)) return false;
  *ev = E.next_seq / NT;
  return true;
}
uint32_t cis_lane_base(int lane) { return lane >= 0 && lane < NLANE ? E.ln[lane].base : 0; }
// A seek: frames not yet on air must not be heard. Their payloads go out as zero-length SDUs (the ISR finds no frame).
void cis_lane_drop_unsent(int lane) {
  Frame (*const ring)[RING_N] = g_ring;
  if (lane < 0 || lane >= NLANE || !ring) return;
  Lane &l = E.ln[lane];
  uint32_t last = l.last_tx_pn;
  for (int f = 0; f < RING_N; f++) {
    Frame &fr = ring[lane][f];
    uint32_t pn = fr.pn;
    if (pn != INVALID && (last == INVALID || (int32_t)(pn - last) > 0)) fr.pn = INVALID;
  }
}
uint32_t cis_lane_frames_queued(int lane) {
  Frame (*const ring)[RING_N] = g_ring;
  if (lane < 0 || lane >= NLANE || !ring || !E.ln[lane].on || !E.ln[lane].audio) return 0;
  const Lane &l = E.ln[lane];
  uint32_t last = l.last_tx_pn, n = 0;
  for (int f = 0; f < RING_N; f++) {
    uint32_t pn = ring[lane][f].pn;
    if (pn != INVALID && (last == INVALID || (int32_t)(pn - last) > 0)) n++;
  }
  return n;
}

#endif  // CROSSFADE_AUDIO && CROSSFADE_AUDIO_LE
