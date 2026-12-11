// Build B: controller helpers (E2E3 common.cpp, trimmed to what the CIS needs).
#include "../audio/AudioConfig.h"

#if CROSSFADE_AUDIO && CROSSFADE_AUDIO_LE

#include "rw.h"
#include "cis_pure.h"
#include "esp_memory_utils.h"

DRAM_ATTR EmMap g_em;

static inline uint32_t lut_addr(uint32_t r) { return 0x3FC00000u | ((r & 0x3FFFFu) << 2); }
static inline uint32_t lut_off(uint32_t r) { return (r >> 26) << 10; }

bool em_init() {
  EmMap m;
  memset(&m, 0, sizeof(m));
  uint32_t valid = rreg(0x2c4);
  for (int i = 0; i < 8; i++) {
    if (!(valid & (1u << i))) continue;
    uint32_t r = rreg(0x204 + 4 * i);
    uint32_t a = lut_addr(r);
    if (!esp_ptr_in_dram((const void *)a)) continue;
    m.base[m.n] = lut_off(r);
    m.dram[m.n] = a;
    m.n++;
  }
  for (int i = 0; i < m.n; i++)
    for (int j = i + 1; j < m.n; j++)
      if (m.base[j] < m.base[i]) {
        uint32_t t = m.base[i]; m.base[i] = m.base[j]; m.base[j] = t;
        t = m.dram[i]; m.dram[i] = m.dram[j]; m.dram[j] = t;
      }
  g_em = m;
  const uint32_t need[][2] = {{EM_ET, ET_COUNT * 16}, {EM_CS, CS_COUNT * CS_SIZE}, {EM_RXD, RXD_COUNT * RXD_SIZE},
                              {EM_TXD, TXD_COUNT * TXD_SIZE}};
  bool ok = m.n >= 4;
  for (auto &nd : need) {
    bool found = false;
    for (int i = 0; i < m.n; i++)
      if (m.base[i] == nd[0]) found = esp_ptr_in_dram((const void *)(m.dram[i] + nd[1] - 1));
    ok &= found;
  }
  g_em.ok = ok;
  return ok;
}

RW_IRAM uint32_t em_addr(uint32_t off) {
  int k = -1;
  for (int i = 0; i < g_em.n; i++)
    if (g_em.base[i] <= off) k = i;
  if (k < 0) return 0;
  return g_em.dram[k] + (off - g_em.base[k]);
}

bool tables_ok(char *why, size_t n) {
  if (!r_ip_funcs_p || !esp_ptr_in_dram(r_ip_funcs_p)) { snprintf(why, n, "r_ip_funcs_p not in DRAM"); return false; }
  if (!r_modules_funcs_p || !esp_ptr_in_dram(r_modules_funcs_p)) { snprintf(why, n, "r_modules_funcs_p bad"); return false; }
  if (!r_osi_funcs_p || !esp_ptr_in_dram(r_osi_funcs_p)) { snprintf(why, n, "r_osi_funcs_p bad"); return false; }
  if (!p_lld_env || !esp_ptr_in_dram(p_lld_env)) { snprintf(why, n, "p_lld_env bad"); return false; }
  if (!r_plf_funcs_p || !esp_ptr_in_dram(r_plf_funcs_p)) { snprintf(why, n, "r_plf_funcs_p bad"); return false; }
  if (!esp_ptr_executable((void *)r_plf_funcs_p[PLF_EMI_ADDR])) { snprintf(why, n, "plf[47] not code"); return false; }
  if (emi_addr(EM_CS) != em_addr(EM_CS) || emi_addr(EM_TXD) != em_addr(EM_TXD) || emi_addr(EM_RXD) != em_addr(EM_RXD) ||
      emi_addr(EM_ET) != em_addr(EM_ET)) { snprintf(why, n, "emi_get_mem_addr_by_offset disagrees with the LUT decode"); return false; }
  const int idx[] = {IP_RXDESC_CHECK, IP_RXDESC_FREE, IP_ARB_INSERT, IP_ARB_REMOVE, IP_PROG_PUSH, IP_LLCP_TX_FREE,
                     IP_CON_EVT_CNT, IP_CON_LLCP_TX, IP_FEATURES_GET, IP_LLCP_SEND, IP_LLCP_TAB_GET};
  for (int i : idx)
    if (!esp_ptr_executable((void *)r_ip_funcs_p[i])) { snprintf(why, n, "r_ip_funcs[%d]=0x%08lx not code", i, (unsigned long)r_ip_funcs_p[i]); return false; }
  const int midx[] = {MOD_TIME_GET, MOD_LIST_PUSH_BACK, MOD_KE_FREE, MOD_KE_MALLOC};
  for (int i : midx)
    if (!esp_ptr_executable((void *)r_modules_funcs_p[i])) { snprintf(why, n, "r_modules_funcs[%d] not code", i); return false; }
  if (!esp_ptr_executable((void *)r_osi_funcs_p[OSI_INT_DISABLE]) || !esp_ptr_executable((void *)r_osi_funcs_p[OSI_INT_RESTORE])) {
    snprintf(why, n, "osi[5]/[6] not code"); return false;
  }
  if (!esp_ptr_in_dram((const void *)llc_env) || !esp_ptr_in_dram((const void *)lld_con_env)) {
    snprintf(why, n, "llc_env / lld_con_env not in DRAM"); return false;
  }
  snprintf(why, n, "ok");
  return true;
}

// ---------------------------------------------------------------------------------------------
// ISR side
// ---------------------------------------------------------------------------------------------
RW_IRAM bool rx_take(uint8_t cs, RxInfo *r) {
  if (!rxdesc_check(cs)) return false;
  uint8_t idx = lld_curr_rxdesc();
  r->idx = idx;
  r->flags = 0;
  if (idx < RXD_COUNT) {
    volatile uint16_t *d = em16(rxd_off(idx));
    r->cntl = d[0];
    r->stat = d[1];
    r->hdr = d[2];
    r->chass = d[3];
    r->clkn = ((uint32_t)(d[5] & 0x0FFF) << 16) | d[4];
    r->fcnt = d[6] & 0x3FF;
    r->label = d[6] >> 11;
    r->plen = r->hdr >> 8;
  } else {
    r->flags |= 2;
    r->cntl = r->stat = r->hdr = r->chass = r->fcnt = 0;
    r->clkn = 0;
    r->label = 0xFF;
    r->plen = 0;
  }
  rxdesc_free();
  return true;
}

RW_IRAM void write_cs(int si, const CsCfg &k) {
  int cs = OUR_CS[si];
  volatile uint16_t *c = em16(cs_off(cs));
  for (int i = 0; i < CS_SIZE / 2; i++) c[i] = 0;              // whole slot: no SK/IV/CCM in Build A
  c[0x02 / 2] = (uint16_t)((k.link & (LC_NULLRXLLIDFLT | LC_TXCRYPT_EN | LC_RXCRYPT_EN)) | cs);  // label = CS index, CRYPT_MODE 0
  c[0x04 / 2] = k.ratecntl;
  c[0x0C / 2] = (uint16_t)k.aa;
  c[0x0E / 2] = (uint16_t)(k.aa >> 16);
  c[0x10 / 2] = (uint16_t)k.crcinit;
  c[0x12 / 2] = (uint16_t)((k.crcinit >> 16) & 0xFF);
  c[0x16 / 2] = (uint16_t)(k.ch & 0x3F);                         // HOPCNTL: FH_EN 0, CH_IDX = CSA#2 channel
  c[0x18 / 2] = k.trc;
  c[0x1A / 2] = k.rxwin;
  c[0x1C / 2] = k.txdptr;
  c[0x1E / 2] = k.minevt;
  c[0x20 / 2] = k.maxevt;
  c[0x22 / 2] = 0xFFFF; c[0x24 / 2] = 0xFFFF; c[0x26 / 2] = 0x001F;  // CHMAP unused (FH off)
  c[0x28 / 2] = k.rxmaxbuf;                                      // RXMAXBUF
  if ((k.link & (LC_TXCRYPT_EN | LC_RXCRYPT_EN)) && k.skw && k.ivw) {
    for (int w = 0; w < 8; w++) c[CS_SK / 2 + w] = k.skw[w];
    for (int w = 0; w < 4; w++) c[CS_IV / 2 + w] = k.ivw[w];
    c[CS_TXCCM / 2] = (uint16_t)k.txctr;
    c[CS_TXCCM / 2 + 1] = (uint16_t)(k.txctr >> 16);
    c[CS_TXCCM / 2 + 2] = 0;
    c[CS_RXCCM / 2] = 0;  // the earbud sends no payloads (only empty / Null PDUs, which carry no MIC)
    c[CS_RXCCM / 2 + 1] = 0;
    c[CS_RXCCM / 2 + 2] = 0;
  }
  c[0x50 / 2] = k.evtcnt;                                        // informational
  __sync_synchronize();
  c[0] = FMT_MST_CONNECT;
  __sync_synchronize();
}

RW_IRAM void cs_patch_trc(int si, uint16_t trc) {
  volatile uint16_t *c = em16(cs_off(OUR_CS[si]));
  c[0x18 / 2] = trc;
  __sync_synchronize();
}

RW_IRAM void cs_patch_txctr(int si, uint32_t txctr) {
  volatile uint16_t *c = em16(cs_off(OUR_CS[si]));
  c[CS_TXCCM / 2] = (uint16_t)txctr;
  c[CS_TXCCM / 2 + 1] = (uint16_t)(txctr >> 16);
  c[CS_TXCCM / 2 + 2] = 0;
  __sync_synchronize();
}

RW_IRAM void txd_write(int txd, uint16_t buf, uint16_t phce, uint16_t nextptr) {
  volatile uint16_t *t = em16(txd_off(txd));
  t[1] = phce;
  t[2] = buf;
  t[3] = 0; t[4] = 0; t[5] = 0; t[6] = 0;
  t[0] = nextptr & 0x7FFF;  // TXDONE 0
  __sync_synchronize();
}

RW_IRAM void em_put(uint16_t off, const uint8_t *src, int n) {
  volatile uint16_t *d = em16(off);
  for (int i = 0; i < n / 2; i++) d[i] = (uint16_t)(src[2 * i] | (src[2 * i + 1] << 8));
  if (n & 1) d[n / 2] = src[n - 1];
  __sync_synchronize();
}

// ---------------------------------------------------------------------------------------------
// Task side
// ---------------------------------------------------------------------------------------------
// Our CS slots are FORMAT 0 (cleared after every CIS run), no pending event-table entry points at them, and no
// stock CS has a TX descriptor pointer inside our scratch area.
bool check_resources(char *why, size_t n, uint32_t running_aa) {
  for (int si = 0; si < 4; si++) {
    int f = cs_format(OUR_CS[si]);
    if (running_aa && f == FMT_MST_CONNECT && cs_aa(OUR_CS[si]) == running_aa) continue;  // our running CIS
    if (f != 0) {
      snprintf(why, n, "CS%d has FORMAT 0x%02x AA 0x%08lx (expected a free slot)", OUR_CS[si], f, (unsigned long)cs_aa(OUR_CS[si]));
      return false;
    }
  }
  for (int j = 0; j < ET_COUNT; j++) {
    volatile uint16_t *t = em16(et_off(j));
    uint16_t p = t[4] & 0x7FFF;
    uint8_t st = (t[0] >> 3) & 7;
    for (int si = 0; si < 4; si++)
      if (p == csptr_of(OUR_CS[si]) && st < ET_TERM_NORMAL && !running_aa) {
        snprintf(why, n, "ET[%d] (status %u) still points at CS%d", j, st, OUR_CS[si]);
        return false;
      }
  }
  for (int i = 0; i < CS_COUNT; i++) {
    const int f = cs_format(i);
    if (is_our_cs(i) || f == 0) continue;
    volatile uint16_t *c = em16(cs_off(i));
    // 5i: +0x34 of a connection CS is session-key material, not a pointer (cs_scratch_ptr_hit)
    uint16_t p = 0;
    const int o = cs_scratch_ptr_hit(f, c[0x1C / 2], c[0x34 / 2], &p);
    if (o) {
      snprintf(why, n, "stock CS%d (FORMAT 0x%02x) +0x%02x = 0x%04x is inside our scratch area", i, f, o, p);
      return false;
    }
  }
  snprintf(why, n, "ok");
  return true;
}

bool check_scratch_boot(char *why, size_t n) {
  for (uint32_t o = SCRATCH_LO; o < SCRATCH_HI; o += 2)
    if (*em16(o) != 0) {
      snprintf(why, n, "EM 0x%04lx (TX descriptor %lu) is not zero", (unsigned long)o, (unsigned long)((o - EM_TXD) / TXD_SIZE));
      return false;
    }
  snprintf(why, n, "ok");
  return true;
}

// CrossFade: the earbud link shut down with no CIS running: our control structures' FORMAT and the scratch area back
// to zero, so the next start's check_scratch_boot finds it as a fresh controller leaves it.
void scratch_clear() {
  if (!g_em.ok) return;
  crit_enter();
  for (int si = 0; si < 4; si++)
    if (cs_format(OUR_CS[si]) == FMT_MST_CONNECT) em16(cs_off(OUR_CS[si]))[0] = 0;
  for (uint32_t o = SCRATCH_LO; o < SCRATCH_HI; o += 2) *em16(o) = 0;
  __sync_synchronize();
  crit_exit();
}

void clear_our_cs(uint32_t our_aa, uint32_t our_aa2) {
  crit_enter();
  for (int si = 0; si < 4; si++) {
    int cs = OUR_CS[si];
    int f = cs_format(cs);
    if (f == FMT_MST_CONNECT && (cs_aa(cs) == our_aa || cs_aa(cs) == our_aa2)) em16(cs_off(cs))[0] = 0;  // only slots holding our CISes
  }
  __sync_synchronize();
  crit_exit();
}

uint8_t pick_txpwr() {
  for (int pass = 0; pass < 2; pass++)
    for (int i = 0; i < CS_COUNT; i++) {
      if (is_our_cs(i)) continue;
      int f = cs_format(i);
      bool con = f == FMT_MST_CONNECT || f == FMT_SLV_CONNECT, adv = f == 0x04 || f == 0x05 || f == 0x06;
      if (pass == 0 ? con : adv) return em16(cs_off(i))[0x18 / 2] & 0xFF;
    }
  return 11;
}

uint16_t stock_rxwin() {
  uint8_t v = sdk_cfg_priv_opts[26];
  return (v >= 7 && v <= 127) ? v : 30;
}

void hdr_str(uint16_t h, char *out, size_t n) {
  snprintf(out, n, "len %u llid %u nesn %u sn %u cie %u npi %u", h >> 8, h & 3, (h >> 2) & 1, (h >> 3) & 1, (h >> 4) & 1,
           (h >> 6) & 1);
}

const char *irq_name(uint8_t t) {
  if (t == IRQ_EOF) return "EOF";
  if (t == IRQ_EOF_ABORT) return "EOF_ABORT";
  if (t == IRQ_RX) return "RX";
  if (t == IRQ_TX) return "TX";
  if (t == IRQ_SKIP) return "SKIP";
  if (t == IRQ_ABORT_AFTER_PRIO) return "ABORT_AFTER_PRIO";
  if (t == 0xFF) return "-";
  return "?";
}

#endif  // CROSSFADE_AUDIO && CROSSFADE_AUDIO_LE
