// Build A: LL control PDUs on the stock ACL. See llcp.h for the mechanism.
//
// ISR / controller-context code here: IRAM, DRAM data, no printing, no blocking. The receive handlers and the send
// wrapper run in the controller task (llc, core 0); the LLCP free hook runs in the controller ISR (r_lld_con_tx).
#include "../audio/AudioConfig.h"

#if CROSSFADE_AUDIO && CROSSFADE_AUDIO_LE

#include "llcp.h"

#include "app.h"
#include "cis_pure.h"
#include "esp_memory_utils.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "rw.h"

#ifndef BUILDA_CLAIM_SCA_UPD
#define BUILDA_CLAIM_SCA_UPD 1
#endif

namespace {
typedef const uint8_t *(*feat_get_fn)(void);
typedef void (*llcp_tx_free_fn)(uint16_t);
typedef void (*llcp_send_fn)(uint8_t, void *, void *);
typedef void *(*tab_get_fn)(void);
typedef uint8_t (*llcp_handler_fn)(uint8_t, void *, uint16_t);
typedef uint8_t (*con_llcp_tx_fn)(uint8_t, void *);
typedef void *(*ke_malloc_fn)(uint32_t, uint8_t);
typedef void (*ke_free_fn)(void *);
typedef void (*list_push_fn)(void *, void *);

// One entry of llcp_pdu_handler (lib .rodata, 35 x 12 bytes; dumped from llc_llcp.o): handler, co_util format, PDU
// length incl. opcode, role / encryption-state permission bits.
struct LlcpEntry {
  void *handler;
  const char *fmt;
  uint16_t len;
  uint8_t flags;
  uint8_t pad;
};
static_assert(sizeof(LlcpEntry) == 12, "llcp_pdu_handler entry");
const int N_OP = 35;  // opcodes 0x00..0x22 (r_lld_llcp_rx_ind_handler_hack rejects > 34)

DRAM_ATTR LlcpEntry g_tab[N_OP];
DRAM_ATTR llcp_handler_fn g_orig_handler[N_OP];
DRAM_ATTR const char FMT_BB[] = "BB";
DRAM_ATTR const char FMT_B8B[] = "B8B";
DRAM_ATTR const char FMT_BBBB[] = "BBBB";

DRAM_ATTR feat_get_fn g_orig_feat = nullptr;
DRAM_ATTR llcp_tx_free_fn g_orig_tx_free = nullptr;
DRAM_ATTR llcp_send_fn g_orig_send = nullptr;
DRAM_ATTR llcp_send_fn g_orig_send541 = nullptr;  // ESP "eco" slot r_ip_funcs[541], set to llc_llcp_send_eco at init
DRAM_ATTR tab_get_fn g_orig_tab_get = nullptr;
DRAM_ATTR uint32_t g_orig_entry[5];  // as read from r_ip_funcs before patching: 313, 369, 62, 365, 541
DRAM_ATTR volatile bool g_installed = false;

DRAM_ATTR uint8_t g_feat_stock[8], g_feat_ours[8];
DRAM_ATTR volatile uint32_t g_feat_calls = 0;

// Injection
struct BufElt {        // struct ble_em_llcp_buf_elt as r_lld_con_tx_prog_new_packet_hack reads it
  void *next;          // +0 co_list_hdr
  uint16_t buf_ptr;    // +4 EM offset of the PDU
  uint8_t length;      // +6
  uint8_t pad;
};
DRAM_ATTR BufElt g_buf_elt;
DRAM_ATTR volatile int g_inj_link = -1;
// Reader c.9.4: where llcp_inject puts the next PDU (LLCP_INJ_BUF, or LLCP_INJ_BUF_155 with 155-octet payloads).
volatile uint16_t g_inj_buf = LLCP_INJ_BUF;

// Event ring
const int RING = 32;
DRAM_ATTR LlEvent g_ring[RING];
DRAM_ATTR volatile uint32_t g_ring_wr = 0, g_ring_rd = 0, g_ring_drops = 0;
portMUX_TYPE g_ring_mux = portMUX_INITIALIZER_UNLOCKED;
portMUX_TYPE g_map_mux = portMUX_INITIALIZER_UNLOCKED;

// ncopy: bytes of the unpacked PDU struct to keep (the struct lives in the caller's stack frame)
RW_IRAM void ring_push(uint8_t kind, uint8_t op, uint8_t len, uint8_t consumed, uint16_t evt, const uint8_t *p, uint8_t link) {
  int ncopy = len + 2 > 28 ? 28 : len + 2;
  int64_t t = esp_timer_get_time();
  portENTER_CRITICAL_SAFE(&g_ring_mux);
  if (g_ring_wr - g_ring_rd >= (uint32_t)RING) {
    g_ring_drops = g_ring_drops + 1;
  } else {
    LlEvent &e = g_ring[g_ring_wr % RING];
    e.kind = kind;
    e.opcode = op;
    e.len = len;
    e.consumed = consumed;
    e.link = link;
    e.evt = evt;
    for (int i = 0; i < 28; i++) e.b[i] = (p && i < ncopy) ? p[i] : 0;
    e.t_us = t;
    g_ring_wr = g_ring_wr + 1;
  }
  portEXIT_CRITICAL_SAFE(&g_ring_mux);
}

RW_IRAM bool is_our_opcode(uint8_t op) {
  return op == LL_CLOCK_ACCURACY_RSP || op == LL_CIS_REQ || op == LL_CIS_IND || op == LL_CIS_TERMINATE_IND;
}

// ---------------------------------------------------------------------------------------------
// Hooks
// ---------------------------------------------------------------------------------------------
RW_IRAM const uint8_t *feat_hook(void) {
  const uint8_t *s = g_orig_feat();
  for (int i = 0; i < 8; i++) g_feat_stock[i] = s[i];
  for (int i = 0; i < 8; i++) g_feat_ours[i] = s[i];
  g_feat_ours[3] |= (uint8_t)(1u << (28 - 24));                     // bit 28 Connected Isochronous Stream - Central
  if (BUILDA_CLAIM_SCA_UPD) g_feat_ours[3] |= (uint8_t)(1u << (26 - 24));  // bit 26 Sleep Clock Accuracy Updates
  g_feat_ours[4] |= (uint8_t)(1u << (32 - 32));                     // bit 32 Connected Isochronous Stream (Host Support)
  g_feat_calls = g_feat_calls + 1;
  return g_feat_ours;
}

RW_IRAM void *tab_get_hook(void) { return g_tab; }

RW_IRAM void tx_free_hook(uint16_t buf) {
  // Reader c.9.4: either of our two LLCP buffers (the one in use can change between injections; neither is ever a
  // stock buffer, so neither may reach the stock pool).
  if (buf == LLCP_INJ_BUF || buf == LLCP_INJ_BUF_155) {  // our injected PDU was acknowledged (or the link is being torn down)
    if (g_inj.state == INJ_QUEUED) {
      g_inj.t_acked = esp_timer_get_time();
      int l = g_inj_link;
      g_inj.evt_acked = (l >= 0 && lld_con_env[l]) ? *(volatile uint16_t *)(lld_con_env[l] + 124) : 0;
      g_inj.n_acked = g_inj.n_acked + 1;
      g_inj.state = INJ_ACKED;
    }
    return;  // never hand our buffer to the stock pool (r_ble_util_buf_llcp_tx_free asserts on it)
  }
  g_orig_tx_free(buf);
}

RW_IRAM void send_log(uint8_t link, void *pdu) {
  uint8_t *p = (uint8_t *)pdu;
  uint8_t op = p ? p[0] : 0xFF;
  uint16_t evt = (link < RW_LINKS && lld_con_env[link]) ? *(volatile uint16_t *)(lld_con_env[link] + 124) : 0;
  ring_push(LE_TX_STOCK, op, op < N_OP ? (uint8_t)g_tab[op].len : 0, 0, evt, p, link);
  if (p && op == 0x01 && link < LL_LINKS) {  // LL_CHANNEL_MAP_IND: unpacked {opcode, ChM[5], u16 Instant}
    portENTER_CRITICAL_SAFE(&g_map_mux);
    ChmapUpdate &u = g_chmap_upd[link];
    for (int i = 0; i < 5; i++) u.map[i] = p[1 + i];
    u.instant = (uint16_t)(p[6] | (p[7] << 8));
    u.seq = u.seq + 1;
    portEXIT_CRITICAL_SAFE(&g_map_mux);
  }
}
RW_IRAM void send_hook(uint8_t link, void *pdu, void *cb) {
  send_log(link, pdu);
  g_orig_send(link, pdu, cb);
}
RW_IRAM void send_hook541(uint8_t link, void *pdu, void *cb) {
  send_log(link, pdu);
  g_orig_send541(link, pdu, cb);
}

// Every stock receive handler goes through here (handler signature: link, unpacked PDU, ACL event counter).
RW_IRAM uint8_t rx_wrap(uint8_t link, void *pdu, uint16_t evt) {
  uint8_t *p = (uint8_t *)pdu;
  uint8_t op = p[0];
  bool consume = (op == LL_UNKNOWN_RSP || op == LL_REJECT_EXT_IND) && is_our_opcode(p[1]);
  ring_push(LE_RX, op, op < N_OP ? (uint8_t)g_tab[op].len : 0, consume ? 1 : 0, evt, p, link);
  if (consume) return 0;  // answers one of our PDUs: the stock procedures know nothing about it
  llcp_handler_fn f = op < N_OP ? g_orig_handler[op] : nullptr;
  return f ? f(link, pdu, evt) : 0;
}
// LL_CLOCK_ACCURACY_REQ, LL_CIS_RSP, LL_CIS_TERMINATE_IND: recorded for the CIS task, which answers / acts.
RW_IRAM uint8_t rx_ours(uint8_t link, void *pdu, uint16_t evt) {
  uint8_t *p = (uint8_t *)pdu;
  uint8_t op = p[0];
  ring_push(LE_RX, op, op < N_OP ? (uint8_t)g_tab[op].len : 0, 1, evt, p, link);
  return 0;
}

RW_IRAM void inj_cfm_cb(uint8_t link, uint8_t opcode) {
  (void)link;
  (void)opcode;
  g_inj.t_done = esp_timer_get_time();
  g_inj.n_done = g_inj.n_done + 1;
  g_inj.state = INJ_DONE;
}
}  // namespace

InjStatus g_inj;
ChmapUpdate g_chmap_upd[LL_LINKS];

bool llcp_chmap_get(int link, ChmapUpdate *out) {
  if (link < 0 || link >= LL_LINKS) return false;
  portENTER_CRITICAL(&g_map_mux);
  out->seq = g_chmap_upd[link].seq;
  memcpy(out->map, g_chmap_upd[link].map, 5);
  out->instant = g_chmap_upd[link].instant;
  portEXIT_CRITICAL(&g_map_mux);
  return true;
}

// ---------------------------------------------------------------------------------------------
bool llcp_hooks_install(char *why, size_t n) {
  if (g_installed) { snprintf(why, n, "already installed"); return true; }
  if (!tables_ok(why, n)) return false;
  uint32_t *t = r_ip_funcs_p;
  g_orig_entry[0] = t[IP_FEATURES_GET];
  g_orig_entry[1] = t[IP_LLCP_TAB_GET];
  g_orig_entry[2] = t[IP_LLCP_TX_FREE];
  g_orig_entry[3] = t[IP_LLCP_SEND];
  g_orig_entry[4] = t[IP_LLCP_SEND_ECO];
  g_orig_feat = (feat_get_fn)g_orig_entry[0];
  g_orig_tab_get = (tab_get_fn)g_orig_entry[1];
  g_orig_tx_free = (llcp_tx_free_fn)g_orig_entry[2];
  g_orig_send = (llcp_send_fn)g_orig_entry[3];
  g_orig_send541 = (llcp_send_fn)g_orig_entry[4];
  // The live getter is the ROM's (via ROM jump 0x40003f9c): it returns the ROM table at 0x3ff19a80 (data ROM, 35
  // entries, same layout and contents as the lib's .rodata.llcp_pdu_handler, entries 0x1A..0x22 empty).
  const LlcpEntry *stock = (const LlcpEntry *)g_orig_tab_get();
  uintptr_t sa = (uintptr_t)stock;
  if (!stock || !(esp_ptr_in_dram(stock) || esp_ptr_in_drom(stock) || (sa >= 0x3FF00000u && sa + sizeof(LlcpEntry) * N_OP <= 0x3FF20000u))) {
    snprintf(why, n, "llcp_pdu_handler table pointer %p not in memory", stock);
    return false;
  }
  // Sanity: the entries we rely on look like the dump of llc_llcp.o .rodata.llcp_pdu_handler.
  if (stock[LL_FEATURE_RSP].len != 9 || stock[LL_UNKNOWN_RSP].len != 2 || stock[LL_REJECT_EXT_IND].len != 3 ||
      !stock[LL_FEATURE_RSP].handler) {
    snprintf(why, n, "llcp_pdu_handler table does not look as expected (FEATURE_RSP len %u, UNKNOWN_RSP len %u, REJECT_EXT len %u)",
             stock[LL_FEATURE_RSP].len, stock[LL_UNKNOWN_RSP].len, stock[LL_REJECT_EXT_IND].len);
    return false;
  }
  for (int i = 0; i < N_OP; i++) {
    g_tab[i] = stock[i];
    g_orig_handler[i] = (llcp_handler_fn)stock[i].handler;
    if (stock[i].handler) g_tab[i].handler = (void *)rx_wrap;
  }
  struct New { uint8_t op; const char *fmt; uint16_t len; } add[] = {
      {LL_CLOCK_ACCURACY_REQ, FMT_BB, 2}, {LL_CIS_RSP, FMT_B8B, LL_CIS_RSP_LEN}, {LL_CIS_TERMINATE_IND, FMT_BBBB, LL_CIS_TERM_LEN}};
  for (auto &a : add) {
    if (stock[a.op].handler || stock[a.op].len) {
      snprintf(why, n, "stock table already has opcode 0x%02x (len %u) - not overriding", a.op, stock[a.op].len);
      return false;
    }
    g_tab[a.op].handler = (void *)rx_ours;
    g_tab[a.op].fmt = a.fmt;
    g_tab[a.op].len = a.len;
    g_tab[a.op].flags = 0x0F;  // every role / encryption state (as LL_TERMINATE_IND)
  }
  memset((void *)&g_inj, 0, sizeof(g_inj));
  memset((void *)g_chmap_upd, 0, sizeof(g_chmap_upd));
  feat_hook();  // fill g_feat_stock / g_feat_ours once
  g_feat_calls = 0;
  crit_enter();
  t[IP_FEATURES_GET] = (uint32_t)feat_hook;
  t[IP_LLCP_TAB_GET] = (uint32_t)tab_get_hook;
  t[IP_LLCP_TX_FREE] = (uint32_t)tx_free_hook;
  t[IP_LLCP_SEND] = (uint32_t)send_hook;
  if (g_orig_send541 && esp_ptr_executable((void *)g_orig_send541)) t[IP_LLCP_SEND_ECO] = (uint32_t)send_hook541;
  crit_exit();
  if (t[IP_FEATURES_GET] != (uint32_t)feat_hook || t[IP_LLCP_TAB_GET] != (uint32_t)tab_get_hook ||
      t[IP_LLCP_TX_FREE] != (uint32_t)tx_free_hook || t[IP_LLCP_SEND] != (uint32_t)send_hook) {
    snprintf(why, n, "r_ip_funcs entries did not take the new values (table not writable?)");
    return false;
  }
  g_installed = true;
  snprintf(why, n, "ok");
  return true;
}

bool llcp_hooks_installed() { return g_installed; }

// CrossFade: the earbud link shut down: the controller's own routines back in the table (if the entries are still
// ours), before the controller is stopped. A later start installs the hooks afresh on the new tables.
void llcp_hooks_remove() {
  if (!g_installed) return;
  uint32_t *t = r_ip_funcs_p;
  if (t && esp_ptr_in_dram(t)) {
    crit_enter();
    if (t[IP_FEATURES_GET] == (uint32_t)feat_hook) t[IP_FEATURES_GET] = g_orig_entry[0];
    if (t[IP_LLCP_TAB_GET] == (uint32_t)tab_get_hook) t[IP_LLCP_TAB_GET] = g_orig_entry[1];
    if (t[IP_LLCP_TX_FREE] == (uint32_t)tx_free_hook) t[IP_LLCP_TX_FREE] = g_orig_entry[2];
    if (t[IP_LLCP_SEND] == (uint32_t)send_hook) t[IP_LLCP_SEND] = g_orig_entry[3];
    if (t[IP_LLCP_SEND_ECO] == (uint32_t)send_hook541) t[IP_LLCP_SEND_ECO] = g_orig_entry[4];
    crit_exit();
  }
  g_installed = false;
}

void llcp_print_hooks() {
  P("[HOOK] r_ip_funcs @%p: [313] features_get 0x%08lx -> %p, [369] llcp table getter 0x%08lx -> %p (table %p -> RAM copy %p),"
    " [62] llcp_tx_free 0x%08lx -> %p, [365] llcp_send 0x%08lx -> %p, [541] llcp_send (eco slot) 0x%08lx -> %s\n",
    r_ip_funcs_p, (unsigned long)g_orig_entry[0], (void *)feat_hook, (unsigned long)g_orig_entry[1], (void *)tab_get_hook,
    g_orig_tab_get ? g_orig_tab_get() : nullptr, (void *)g_tab, (unsigned long)g_orig_entry[2], (void *)tx_free_hook,
    (unsigned long)g_orig_entry[3], (void *)send_hook, (unsigned long)g_orig_entry[4],
    r_ip_funcs_p[IP_LLCP_SEND_ECO] == (uint32_t)send_hook541 ? "hooked" : "left alone");
  P("[HOOK] FeatureSet stock %02x %02x %02x %02x %02x %02x %02x %02x -> reported %02x %02x %02x %02x %02x %02x %02x %02x"
    " (bit 28 CIS Central, bit 32 CIS Host Support%s)\n",
    g_feat_stock[0], g_feat_stock[1], g_feat_stock[2], g_feat_stock[3], g_feat_stock[4], g_feat_stock[5], g_feat_stock[6],
    g_feat_stock[7], g_feat_ours[0], g_feat_ours[1], g_feat_ours[2], g_feat_ours[3], g_feat_ours[4], g_feat_ours[5],
    g_feat_ours[6], g_feat_ours[7], BUILDA_CLAIM_SCA_UPD ? ", bit 26 Sleep Clock Accuracy Updates" : "");
  const uint8_t *ox = ((const uint8_t *(*)(void))r_plf_funcs_p[60])();  // r_sdk_config_get_opts_ext
  P("[HOOK] sdk opts_ext[24] = %u (%s)\n", ox ? ox[24] : 0,
    (ox && ox[24]) ? "BLE 5 mode: received LLCP opcodes above 0x15 reach the table, so LL_CIS_RSP reaches our handler"
                   : "4.2 mode: the controller answers LL_UNKNOWN_RSP to every opcode above 0x15 - LL_CIS_RSP will NOT reach us");
  P("[HOOK] receive table: opcode 0x1D LL_CLOCK_ACCURACY_REQ len 2 \"BB\", 0x20 LL_CIS_RSP len 9 \"B8B\", 0x22"
    " LL_CIS_TERMINATE_IND len 4 \"BBBB\" added; %d stock handlers wrapped for logging\n",
    [] { int k = 0; for (int i = 0; i < N_OP; i++) k += g_orig_handler[i] != nullptr; return k; }());
}

void llcp_local_features(uint8_t stock[8], uint8_t ours[8]) {
  memcpy(stock, g_feat_stock, 8);
  memcpy(ours, g_feat_ours, 8);
}
uint32_t llcp_feature_calls() { return g_feat_calls; }

int llcp_inj_link() { return g_inj_link; }
// Reader c.9.4: llcp_inject never writes a buffer while an earlier injected PDU is pending (it returns 1 first), and
// tx_free_hook knows both buffers, so switching between injections is safe.
void llcp_set_inj_buf(uint16_t em_off) { g_inj_buf = em_off == LLCP_INJ_BUF_155 ? LLCP_INJ_BUF_155 : LLCP_INJ_BUF; }
uint16_t llcp_inj_buf() { return g_inj_buf; }

bool llcp_link_present(int i) { return i >= 0 && i < RW_LINKS && llc_env[i] && lld_con_env[i]; }

int llcp_link_find() {
  int found = -1, n = 0;
  for (int i = 0; i < RW_LINKS; i++)
    if (llc_env[i] && lld_con_env[i]) {
      found = i;
      n++;
    }
  return n == 1 ? found : -1;
}
// The controller frees and NULLs llc_env[link] / lld_con_env[link] on disconnect: copy the pointer once with
// interrupts off and read only through the copy.
uint16_t llcp_llc_flags(int link) {
  if (link < 0 || link >= RW_LINKS) return 0;
  uint16_t v = 0;
  crit_enter();
  uint8_t *le = llc_env[link];
  if (le) v = *(volatile uint16_t *)(le + 66);
  crit_exit();
  return v;
}
bool llcp_peer_features(int link, uint8_t out[8]) {
  for (int i = 0; i < 8; i++) out[i] = 0;
  if (link < 0 || link >= RW_LINKS) return false;
  uint16_t fl = 0;
  crit_enter();
  uint8_t *le = llc_env[link];
  if (le) {
    for (int i = 0; i < 8; i++) out[i] = le[48 + i];
    fl = *(volatile uint16_t *)(le + 66);
  }
  crit_exit();
  return (fl & 0x80) != 0;
}
uint16_t llcp_acl_event_counter(int link) {
  if (link < 0 || link >= RW_LINKS) return 0;
  uint16_t v = 0;
  crit_enter();
  uint8_t *de = lld_con_env[link];
  if (de) v = *(volatile uint16_t *)(de + 124);  // what r_lld_con_event_counter_get returns
  crit_exit();
  return v;
}
uint32_t llcp_acl_duration_min(int link) {
  if (link < 0 || link >= RW_LINKS) return 0;
  uint32_t v = 0;
  crit_enter();
  uint8_t *de = lld_con_env[link];
  if (de) v = *(volatile uint32_t *)(de + 92);  // r_lld_con_evt_duration_min_get reads this field
  crit_exit();
  return v;
}
uint8_t llcp_acl_cs(int link) {
  if (link < 0 || link >= RW_LINKS) return 0xFF;
  uint8_t v = 0xFF;
  crit_enter();
  uint8_t *de = lld_con_env[link];
  if (de) v = de[142];
  crit_exit();
  return v;
}

int llcp_inject(int link, const uint8_t *pdu, int len, char *why, size_t n) {
  if (!g_installed) { snprintf(why, n, "hooks not installed"); return -1; }
  if (len < 1 || len > 48) { snprintf(why, n, "length %d out of range", len); return -1; }
  if (link < 0 || link >= RW_LINKS) { snprintf(why, n, "no link"); return -1; }
  if (g_inj.state == INJ_QUEUED || g_inj.state == INJ_ACKED) return 1;  // our previous PDU not confirmed yet
  // The PDU goes into our EM buffer first (nothing references it while no injection is pending).
  const uint16_t inj_buf = g_inj_buf;  // Reader c.9.4
  volatile uint16_t *b = em16(inj_buf);
  for (int i = 0; i < (len + 1) / 2; i++) b[i] = (uint16_t)(pdu[2 * i] | ((2 * i + 1 < len ? pdu[2 * i + 1] : 0) << 8));
  int rc = -1;
  crit_enter();
  uint8_t *le = llc_env[link], *de = lld_con_env[link];
  do {
    if (!le || !de) { snprintf(why, n, "link %d has no llc/lld environment (disconnected?)", link); break; }
    volatile uint16_t *fl = (volatile uint16_t *)(le + 66);
    if (*fl & 0x40) { snprintf(why, n, "link is disconnecting"); break; }
    if ((*fl & 0x02) || *(void *volatile *)(le + 40) != nullptr || *(void *volatile *)(de + 36) != nullptr) {
      rc = 1;  // a stock LLCP PDU is in flight or queued: try again later
      break;
    }
    uint8_t *elt = (uint8_t *)((ke_malloc_fn)r_modules_funcs_p[MOD_KE_MALLOC])((uint32_t)len + 12, 2);
    if (!elt) { snprintf(why, n, "ke_malloc(%d) failed", len + 12); break; }
    for (int i = 0; i < len + 12; i++) elt[i] = 0;
    *(uint32_t *)(elt + 4) = (uint32_t)inj_cfm_cb;
    elt[8] = (uint8_t)len;
    for (int i = 0; i < len; i++) elt[9 + i] = pdu[i];
    ((list_push_fn)r_modules_funcs_p[MOD_LIST_PUSH_BACK])(le + 40, elt);
    *fl = (uint16_t)(*fl | 0x02);
    g_buf_elt.next = nullptr;
    g_buf_elt.buf_ptr = inj_buf;
    g_buf_elt.length = (uint8_t)len;
    g_inj_link = link;
    g_inj.opcode = pdu[0];
    g_inj.len = (uint8_t)len;
    g_inj.t_queued = esp_timer_get_time();
    g_inj.evt_queued = *(volatile uint16_t *)(de + 124);
    g_inj.t_acked = 0;
    g_inj.t_done = 0;
    g_inj.state = INJ_QUEUED;
    uint8_t r = ((con_llcp_tx_fn)r_ip_funcs_p[IP_CON_LLCP_TX])((uint8_t)link, &g_buf_elt);
    if (r) {
      // undo: the element is the only one in the (previously empty) queue
      *(void *volatile *)(le + 40) = nullptr;
      *(void *volatile *)(le + 44) = nullptr;
      ((ke_free_fn)r_modules_funcs_p[MOD_KE_FREE])(elt);
      *fl = (uint16_t)(*fl & ~0x02);
      g_inj.state = INJ_IDLE;
      snprintf(why, n, "r_lld_con_llcp_tx returned %u", r);
      break;
    }
    g_inj.n_injected = g_inj.n_injected + 1;
    rc = 0;
  } while (0);
  crit_exit();
  return rc;
}

bool llcp_event_pop(LlEvent *e) {
  bool got = false;
  portENTER_CRITICAL(&g_ring_mux);
  if (g_ring_rd != g_ring_wr) {
    *e = g_ring[g_ring_rd % RING];
    g_ring_rd = g_ring_rd + 1;
    got = true;
  }
  portEXIT_CRITICAL(&g_ring_mux);
  return got;
}
uint32_t llcp_event_drops() { return g_ring_drops; }

const char *ll_opcode_name(uint8_t op) {
  static const char *const n[] = {
      "LL_CONNECTION_UPDATE_IND", "LL_CHANNEL_MAP_IND", "LL_TERMINATE_IND", "LL_ENC_REQ", "LL_ENC_RSP",
      "LL_START_ENC_REQ", "LL_START_ENC_RSP", "LL_UNKNOWN_RSP", "LL_FEATURE_REQ", "LL_FEATURE_RSP",
      "LL_PAUSE_ENC_REQ", "LL_PAUSE_ENC_RSP", "LL_VERSION_IND", "LL_REJECT_IND", "LL_PERIPHERAL_FEATURE_REQ",
      "LL_CONNECTION_PARAM_REQ", "LL_CONNECTION_PARAM_RSP", "LL_REJECT_EXT_IND", "LL_PING_REQ", "LL_PING_RSP",
      "LL_LENGTH_REQ", "LL_LENGTH_RSP", "LL_PHY_REQ", "LL_PHY_RSP", "LL_PHY_UPDATE_IND", "LL_MIN_USED_CHANNELS_IND",
      "LL_CTE_REQ", "LL_CTE_RSP", "LL_PERIODIC_SYNC_IND", "LL_CLOCK_ACCURACY_REQ", "LL_CLOCK_ACCURACY_RSP",
      "LL_CIS_REQ", "LL_CIS_RSP", "LL_CIS_IND", "LL_CIS_TERMINATE_IND", "LL_POWER_CONTROL_REQ",
      "LL_POWER_CONTROL_RSP", "LL_POWER_CHANGE_IND", "LL_SUBRATE_REQ", "LL_SUBRATE_IND", "LL_CHANNEL_REPORTING_IND",
      "LL_CHANNEL_STATUS_IND"};
  return op < sizeof(n) / sizeof(n[0]) ? n[op] : "LL_?";
}

const char *hci_err_name(uint8_t e) {
  switch (e) {
    case 0x00: return "Success";
    case 0x02: return "Unknown Connection Identifier";
    case 0x05: return "Authentication Failure";
    case 0x06: return "PIN or Key Missing";
    case 0x07: return "Memory Capacity Exceeded";
    case 0x08: return "Connection Timeout";
    case 0x09: return "Connection Limit Exceeded";
    case 0x0C: return "Command Disallowed";
    case 0x0D: return "Connection Rejected due to Limited Resources";
    case 0x0E: return "Connection Rejected Due To Security Reasons";
    case 0x0F: return "Connection Rejected due to Unacceptable BD_ADDR";
    case 0x10: return "Connection Accept Timeout Exceeded";
    case 0x11: return "Unsupported Feature or Parameter Value";
    case 0x12: return "Invalid HCI Command Parameters";
    case 0x13: return "Remote User Terminated Connection";
    case 0x14: return "Remote Device Terminated due to Low Resources";
    case 0x15: return "Remote Device Terminated due to Power Off";
    case 0x16: return "Connection Terminated By Local Host";
    case 0x19: return "Unknown LMP PDU";
    case 0x1A: return "Unsupported Remote Feature";
    case 0x1E: return "Invalid LL Parameters";
    case 0x1F: return "Unspecified Error";
    case 0x20: return "Unsupported LL Parameter Value";
    case 0x22: return "LL Response Timeout";
    case 0x23: return "LL Procedure Collision";
    case 0x24: return "LMP PDU Not Allowed";
    case 0x28: return "Instant Passed";
    case 0x2A: return "Different Transaction Collision";
    case 0x2F: return "Insufficient Security";
    case 0x30: return "Parameter Out Of Mandatory Range";
    case 0x3A: return "Controller Busy";
    case 0x3B: return "Unacceptable Connection Parameters";
    case 0x3D: return "Connection Terminated due to MIC Failure";
    case 0x3E: return "Connection Failed to be Established";
    case 0x43: return "Limit Reached";
    case 0x44: return "Operation Cancelled by Host";
    case 0x45: return "Packet Too Long";
  }
  return "?";
}

#endif  // CROSSFADE_AUDIO && CROSSFADE_AUDIO_LE
