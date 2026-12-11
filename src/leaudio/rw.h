// Build B (from Build A): RW-BLE v9 controller access for the ESP32-S3 (Picco).
//
// Structures, EM layout, function-table indices and the ISR rules are E2E3's (radio-e2e3/src/e2e3.h, proven on the
// devices in E1a/E1b/E2E3). Added for Build A, all taken from the ESP controller library disassembly
// (le-audio-study/dis/*.dis, objects of framework-arduinoespressif32-libs/esp32s3/ld/libbtdm_app.a) and NOT yet run:
//   * r_ip_funcs[62]  r_ble_util_buf_llcp_tx_free(uint16 em_buf)      called from r_lld_con_tx (ISR) per acked LLCP PDU
//   * r_ip_funcs[206] r_lld_con_event_counter_get(link)               = lld_con_env[link]+124
//   * r_ip_funcs[218] r_lld_con_llcp_tx(link, buf_elt*)               asserts if lld_con_env[link]+36 != NULL
//   * r_ip_funcs[313] r_llm_le_features_get() -> const uint8_t[8]      used by LL_FEATURE_REQ / LL_FEATURE_RSP
//   * r_ip_funcs[365] r_llc_llcp_send(link, pdu, tx_cfm_cb)            every stock LLCP PDU goes through here
//   * r_ip_funcs[369] r_llcp_pdu_handler_tab_p_get() -> 35 x 12-byte entries {handler, format, u16 len, u8 flags}
//     (the live entry is the ROM getter; its table is at 0x3ff19a80 in data ROM)
//   * r_ip_funcs[541] ESP "eco" slot that ble_con_funcs_reset also points at llc_llcp_send_eco
//   * r_modules_funcs[17] co_list_push_back, [68] ke_free, [72] ke_malloc(size, type)
//   * llc_env[] / lld_con_env[] (esp32s3.rom.ld, 10 pointers each). llc_env[link]: +40 co_list LLCP TX queue,
//     +48..55 peer FeatureSet, +66 u16 flags (bit0 central, bit1 LLCP PDU in flight, bit6 disconnecting, bit7 peer
//     features received). lld_con_env[link]: +36 LLCP buffer waiting for the TX descriptor, +124 u16 event counter,
//     +142 u8 control-structure index.
//   * The stock connection driver writes the event counter into CS+0x50 (EVTCNT) in r_lld_con_evt_start_cbk, right
//     before it pushes that event's event-table entry.
#pragma once
#include <Arduino.h>
#include <stddef.h>
#include "esp_attr.h"

#define RW_IRAM IRAM_ATTR
#define RW_INLINE static inline __attribute__((always_inline))

extern "C" {
extern uint32_t *r_ip_funcs_p;
extern uint32_t *r_plf_funcs_p;
extern uint32_t *r_modules_funcs_p;
extern uint32_t *r_osi_funcs_p;
extern uint8_t *p_lld_env;
extern uint8_t rwip_prog_delay;
extern uint8_t sdk_cfg_priv_opts[];  // ROM data; +26 = stock connection RXWINCNTL
extern uint8_t *llc_env[];           // ROM data (esp32s3.rom.ld 0x3fcefcd8)
extern uint8_t *lld_con_env[];       // ROM data (esp32s3.rom.ld 0x3fcefc88)
}
static const int RW_LINKS = 10;

// ---------------------------------------------------------------------------------------------
// Controller structures (E2E3, verified layouts)
// ---------------------------------------------------------------------------------------------
struct rw_time_t {
  uint32_t hs;   // half-slots (312.5 us), 28 bit
  uint32_t hus;  // half-us inside the half-slot, 0..624
};
struct sch_arb_elt_t;
typedef void (*arb_cb_t)(sch_arb_elt_t *);
struct sch_arb_elt_t {
  void *next;              // +0
  rw_time_t time;          // +4 hs, +8 hus
  uint32_t asap_limit;     // +12
  uint32_t duration_min;   // +16 half-us
  uint16_t asap_settings;  // +20
  uint8_t current_prio;    // +22
  uint8_t stop_latency;    // +23
  arb_cb_t cb_start;       // +24
  arb_cb_t cb_stop;        // +28
  arb_cb_t cb_cancel;      // +32
};
static_assert(sizeof(sch_arb_elt_t) == 36, "sch_arb_elt layout");
typedef void (*frm_cbk_t)(uint32_t timestamp, uint32_t dummy, uint8_t irq_type);
struct sch_prog_params_t {
  frm_cbk_t frm_cbk;   // +0
  rw_time_t time;      // +4/+8
  uint32_t bandwidth;  // +12 half-us
  uint32_t dummy;      // +16
  uint8_t prio_1, prio_2, prio_3, pti_prio;  // +20..23
  uint8_t cs_idx;      // +24
  uint8_t mode;        // +25 0 = BLE
  uint8_t ae_nps, rsvd, iso, isochan, isobufsel, pad;
};
static_assert(offsetof(sch_prog_params_t, cs_idx) == 24, "cs_idx");
enum { IRQ_EOF = 0, IRQ_EOF_ABORT = 1, IRQ_RX = 2, IRQ_TX = 3, IRQ_SKIP = 4, IRQ_ABORT_AFTER_PRIO = 7 };
enum { ET_TERM_NORMAL = 3, ET_SKIPPED = 6 };

// ---------------------------------------------------------------------------------------------
// Registers / exchange memory (E2E3)
// ---------------------------------------------------------------------------------------------
static const uint32_t BLE_BASE = 0x60031000u;
RW_INLINE uint32_t rreg(uint32_t off) { return *(volatile uint32_t *)(BLE_BASE + off); }
static const uint32_t REG_RWBLECNTL = 0x000, REG_VERSION = 0x004, REG_TIMGENCNTL = 0x0e0, REG_RADIOTXRXTIM1 = 0x094;
static const uint16_t EM_ET = 0x0000, EM_CS = 0x0400, EM_RXD = 0x1000, EM_TXD = 0x1400;
static const int CS_SIZE = 90, CS_COUNT = 12, TXD_SIZE = 14, TXD_COUNT = 90, RXD_SIZE = 20, RXD_COUNT = 10, ET_COUNT = 16;
static const uint32_t HS_MASK = 0x0FFFFFFFu;
static const uint32_t HUS_PER_HS = 625;

struct EmMap {
  uint32_t base[8], dram[8];
  int n;
  bool ok;
};
extern EmMap g_em;
bool em_init();
uint32_t em_addr(uint32_t off);  // (IRAM) EM offset -> DRAM address (0 if unmapped)
RW_INLINE volatile uint16_t *em16(uint32_t off) { return (volatile uint16_t *)em_addr(off); }
RW_INLINE uint32_t cs_off(int i) { return EM_CS + (uint32_t)i * CS_SIZE; }
RW_INLINE uint32_t txd_off(int i) { return EM_TXD + (uint32_t)i * TXD_SIZE; }
RW_INLINE uint32_t rxd_off(int i) { return EM_RXD + (uint32_t)i * RXD_SIZE; }
RW_INLINE uint32_t et_off(int j) { return EM_ET + (uint32_t)j * 16; }
RW_INLINE uint16_t csptr_of(int cs) { return (uint16_t)(0x200 + 45 * cs); }
RW_INLINE uint32_t et_raw(volatile uint16_t *e) { return ((uint32_t)(e[2] & 0x0FFF) << 16) | e[1]; }

// ---------------------------------------------------------------------------------------------
// Controller functions through the live (RAM) pointer tables
// ---------------------------------------------------------------------------------------------
enum {
  IP_RXDESC_CHECK = 169, IP_RXDESC_FREE = 170, IP_ARB_INSERT = 428, IP_ARB_REMOVE = 430, IP_PROG_PUSH = 434,
  MOD_TIME_GET = 177, OSI_INT_DISABLE = 5, OSI_INT_RESTORE = 6, PLF_EMI_ADDR = 47,
  // Build A
  IP_LLCP_TX_FREE = 62, IP_CON_EVT_CNT = 206, IP_CON_LLCP_TX = 218, IP_FEATURES_GET = 313, IP_LLCP_SEND = 365,
  IP_LLCP_TAB_GET = 369, IP_LLCP_SEND_ECO = 541, MOD_LIST_PUSH_BACK = 17, MOD_KE_FREE = 68, MOD_KE_MALLOC = 72,
};
typedef uint8_t (*arb_insert_fn)(sch_arb_elt_t *);
typedef uint8_t (*arb_remove_fn)(sch_arb_elt_t *, bool);
typedef void (*prog_push_fn)(sch_prog_params_t *);
typedef bool (*rxdesc_check_fn)(uint8_t);
typedef void (*void_fn)(void);
typedef rw_time_t (*time_get_fn)(void);

RW_INLINE uint8_t arb_insert(sch_arb_elt_t *e) { return ((arb_insert_fn)r_ip_funcs_p[IP_ARB_INSERT])(e); }
RW_INLINE uint8_t arb_remove(sch_arb_elt_t *e, bool not_waiting) { return ((arb_remove_fn)r_ip_funcs_p[IP_ARB_REMOVE])(e, not_waiting); }
RW_INLINE void prog_push(sch_prog_params_t *p) { ((prog_push_fn)r_ip_funcs_p[IP_PROG_PUSH])(p); }
RW_INLINE bool rxdesc_check(uint8_t label) { return ((rxdesc_check_fn)r_ip_funcs_p[IP_RXDESC_CHECK])(label); }
RW_INLINE void rxdesc_free() { ((void_fn)r_ip_funcs_p[IP_RXDESC_FREE])(); }
RW_INLINE rw_time_t time_now() { return ((time_get_fn)r_modules_funcs_p[MOD_TIME_GET])(); }
RW_INLINE void crit_enter() { ((void_fn)r_osi_funcs_p[OSI_INT_DISABLE])(); }
RW_INLINE void crit_exit() { ((void_fn)r_osi_funcs_p[OSI_INT_RESTORE])(); }
RW_INLINE uint8_t lld_curr_rxdesc() { return p_lld_env ? p_lld_env[216] : 0xFF; }
RW_INLINE uint32_t emi_addr(uint16_t off) { return ((uint32_t (*)(uint16_t))r_plf_funcs_p[PLF_EMI_ADDR])(off); }

// Signed difference a - b in half-us (valid for |a-b| < ~1000 s)
RW_INLINE int32_t time_diff(uint32_t ahs, uint32_t ahus, uint32_t bhs, uint32_t bhus) {
  int32_t dhs = (int32_t)(((ahs - bhs) & HS_MASK) << 4) >> 4;
  return dhs * (int32_t)HUS_PER_HS + (int32_t)ahus - (int32_t)bhus;
}
RW_INLINE void time_add(uint32_t hs, uint32_t hus, uint32_t add_hus, uint32_t *ohs, uint32_t *ohus) {
  uint32_t t = hus + add_hus;
  *ohs = (hs + t / HUS_PER_HS) & HS_MASK;
  *ohus = t % HUS_PER_HS;
}
// Signed add (add_hus may be negative, |add| < 2^30)
RW_INLINE void time_add_s(uint32_t hs, uint32_t hus, int32_t add_hus, uint32_t *ohs, uint32_t *ohus) {
  int32_t t = (int32_t)hus + add_hus;
  int32_t q = t >= 0 ? t / (int32_t)HUS_PER_HS : -(((-t) + (int32_t)HUS_PER_HS - 1) / (int32_t)HUS_PER_HS);
  *ohs = (uint32_t)(hs + (uint32_t)q) & HS_MASK;
  *ohus = (uint32_t)(t - q * (int32_t)HUS_PER_HS);
}

bool tables_ok(char *why, size_t n);
const char *irq_name(uint8_t t);

// ---------------------------------------------------------------------------------------------
// Resources Build B takes (E2E3's set plus E2E3's "big buffer" range; checked before the CIS starts)
//   CS 6..9 and TX descriptors 81..84 (EM 0x186E..0x18A5): one per CIG slot (CIS 1 se1, se2, CIS 2 se1, se2).
//   EM 0x16F4..0x17BB: two 100-octet payload buffers, one per CIS (0x16F4 left, 0x1758 right). This is E2E3's TM_BIG
//   range (TX descriptors 54..64, unused by the stock controller with 6 activities configured; 124-byte payloads ran
//   from 0x16F4 in E2E3 on the Picco).
//   EM 0x17F0..0x181F: LLCP injection buffer (36-byte LL_CIS_REQ), as Build A.
//   Reader c.9.4 (LEA OCT): 120 octets use 0x16F4 / 0x1770 and the same LLCP buffer; 155 octets use 0x16F4 / 0x1794 and
//   move the LLCP buffer to 0x1834..0x1863 (LLCP_INJ_BUF_155). All inside the range below (cis_pure.h oct_layout).
//   The whole range 0x16F4..0x18EB (TX descriptors 54..89) must be zero at boot and never referenced by a stock CS.
// ---------------------------------------------------------------------------------------------
static DRAM_ATTR const uint8_t OUR_CS[4] = {6, 7, 8, 9};
static DRAM_ATTR const uint8_t OUR_TXD[4] = {81, 82, 83, 84};
static DRAM_ATTR const uint16_t LANE_BUF[2] = {0x16F4, 0x1758};
static const uint16_t LLCP_INJ_BUF = 0x17F0;      // 48 bytes up to 0x181F (100 and 120 octets)
static const uint16_t LLCP_INJ_BUF_155 = 0x1834;  // 48 bytes up to 0x1863 (155 octets: the right payload buffer covers 0x17F0)
static const uint16_t SCRATCH_LO = 0x16F4, SCRATCH_HI = 0x1400 + 90 * 14;
static const uint16_t CIS_RXMAXBUF = 16;  // the earbud sends no payloads; a corrupted length field stops early (Build A run 3)
RW_INLINE bool is_our_cs(int i) { return i >= OUR_CS[0] && i <= OUR_CS[3]; }
RW_INLINE int cs_format(int i) { return em16(cs_off(i))[0] & 0x1F; }
RW_INLINE uint32_t cs_aa(int i) {
  volatile uint16_t *c = em16(cs_off(i));
  return ((uint32_t)c[0x0E / 2] << 16) | c[0x0C / 2];
}
enum { FMT_MST_CONNECT = 0x02, FMT_SLV_CONNECT = 0x03 };
// RXSTAT bits (v9, seen on the devices in E1a/E1b)
enum { RXS_SYNC = 1, RXS_TIME = 2, RXS_LEN = 4, RXS_CRC = 8, RXS_MIC = 16, RXS_LLID = 32, RXS_SN = 64, RXS_NESN = 128 };
// CS TXRXCNTL bits
enum { TRC_LASTEMPTY = 0x4000, TRC_SN = 0x2000, TRC_NESN = 0x1000, TRC_SEQ = 0x7000 };
enum { LC_NULLRXLLIDFLT = 0x0800, LC_CRYPT_MODE = 0x0400, LC_TXCRYPT_EN = 0x0200, LC_RXCRYPT_EN = 0x0100 };
// CS crypto fields (v9; r_lld_con_enc_key_load writes them for an encrypted ACL, E2E3 verified the hardware CCM with them):
// SK at +0x2C, 16 octets in FIPS-197 key order; IV at +0x3C, 8 octets in nonce order (octet 0 = IV[7:0] = nonce octet 5);
// TX / RX packet counters at +0x44 / +0x4A (39 bits: low 16, next 16, top 7).
static const uint16_t CS_SK = 0x2C, CS_IV = 0x3C, CS_TXCCM = 0x44, CS_RXCCM = 0x4A;

// One received descriptor, copied out before lld_rxdesc_free
struct RxInfo {
  uint16_t cntl, stat, hdr, chass;
  uint32_t clkn;  // CLKNRXSYNC, half-slots
  uint16_t fcnt;  // FCNTRXSYNC (count-down: half-us inside the half-slot = 624 - fcnt)
  uint8_t idx, label, plen, flags;
};
bool rx_take(uint8_t cs, RxInfo *out);  // (IRAM)

// The whole CS of one CIS sub-event (IRAM). Field values as E2E3's write_cs (r_lld_con_start + live CS dumps); here
// with the CIS access address, the ACL's CRC init, the CIS PHY, FH_EN 0 + the CSA#2 channel, no encryption.
struct CsCfg {
  uint32_t aa, crcinit;
  uint16_t ratecntl;  // 0x1105 2M, 0x1100 1M (RXTHR/TXTHR 1)
  uint8_t ch;
  uint16_t link;      // LINKCNTL bits besides the label
  uint16_t trc;       // TXRXCNTL: TX power | SN / NESN
  uint16_t rxwin, txdptr, evtcnt;
  uint8_t minevt, maxevt;
  uint16_t rxmaxbuf;
  // encrypted CIS (link has LC_TXCRYPT_EN / LC_RXCRYPT_EN): key and IV as CS words, TX packet counter
  const uint16_t *skw;  // 8 words (copied from the ACL's CS)
  const uint16_t *ivw;  // 4 words (the ACL's IV with the CIS access address XORed into IV[31:0])
  uint32_t txctr;
};
void write_cs(int si, const CsCfg &c);
void cs_patch_trc(int si, uint16_t trc);
void cs_patch_txctr(int si, uint32_t txctr);  // (IRAM) late write of an encrypted sub-event's packet counter
// phce = TXPHCE (TXLEN << 8 | RFU 7:5 | MD/CIE 4 | LLID 1:0); SN / NESN come from the CS.
void txd_write(int txd, uint16_t buf, uint16_t phce, uint16_t nextptr);
void em_put(uint16_t off, const uint8_t *src, int n);  // (IRAM) copy bytes into exchange memory (16-bit writes)
RW_INLINE uint16_t phce_word(int txlen, uint8_t llid, uint8_t md, uint8_t rfu) {
  return (uint16_t)((txlen << 8) | ((rfu & 7) << 5) | ((md & 1) << 4) | (llid & 3));
}
bool check_resources(char *why, size_t n, uint32_t running_aa = 0);  // running_aa: slots holding that CIS are ours
void scratch_clear();  // CrossFade: the scratch area zeroed when the link is shut down (no CIS running)
bool check_scratch_boot(char *why, size_t n);  // at boot: EM 0x16F4..0x18EB all zero (nothing of the stock stack lives there)
void clear_our_cs(uint32_t our_aa, uint32_t our_aa2);  // FORMAT 0 in those of our slots that still hold one of our CISes
uint8_t pick_txpwr();
uint16_t stock_rxwin();
void hdr_str(uint16_t h, char *out, size_t n);  // "len 0 llid 0 nesn 1 sn 0 cie 1 npi 1"
