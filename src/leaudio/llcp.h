// Build B (from Build A, now per link for two ACLs): LL control PDUs on the stock ACLs - feature bits, LLCP receive hooks, LLCP injection.
//
// Mechanism (all NEW in Build A, derived from the controller library disassembly; see BUILDA-NOTES.md):
//   * Feature bits: r_ip_funcs[313] (r_llm_le_features_get) is replaced by a wrapper that returns the stock
//     FeatureSet plus bit 28 (CIS Central), bit 32 (CIS Host Support) and, if BUILDA_CLAIM_SCA_UPD, bit 26 (Sleep Clock
//     Accuracy Updates). llc_ll_feature_req_pdu_send / llc_ll_feature_rsp_pdu_send read it through that entry. The hook
//     is installed right after the controller starts, before any connection, so the LL_FEATURE_REQ the stock
//     controller sends after NimBLE's automatic "read remote features" already carries the bits.
//   * Receive: r_ip_funcs[369] (r_llcp_pdu_handler_tab_p_get) is replaced so that r_lld_llcp_rx_ind_handler_hack and
//     r_llc_llcp_pdu_handler_get_overwrite use a RAM copy of the 35-entry table. Every stock handler is wrapped for
//     logging; LL_CLOCK_ACCURACY_REQ (0x1D), LL_CIS_RSP (0x20) and LL_CIS_TERMINATE_IND (0x22), empty in the stock
//     table, get entries of our own; LL_UNKNOWN_RSP / LL_REJECT_EXT_IND that answer our own PDUs are consumed.
//   * Transmit: the stock path (llc_llcp_send packs from the static table, LLCP buffers are 27 octets) cannot send
//     opcodes 0x1E..0x22 nor a 36-octet LL_CIS_REQ. An injected PDU is placed exactly the way llc_llcp_tx_check_hack
//     places a stock one: a ke_malloc'd element at the head of llc_env+40 with the "LLCP in flight" bit (+66 bit 1)
//     set, the PDU in our own EM buffer (0x17F0), a buffer element handed to r_lld_con_llcp_tx. On the peer's
//     acknowledgement r_lld_con_tx calls r_ble_util_buf_llcp_tx_free (r_ip_funcs[62], hooked: our buffer is not
//     returned to the stock pool) and sends LLD_LLCP_TX_CFM, whose stock handler pops and frees our element, calls our
//     confirmation callback and clears the in-flight bit, so stock LLCP traffic resumes normally.
//   * Logging: r_ip_funcs[365] (llc_llcp_send) is wrapped to log every stock LLCP PDU, and to catch
//     LL_CHANNEL_MAP_IND (the CIS must follow the ACL's channel map).
#pragma once
#include <stdint.h>
#include <stddef.h>

bool llcp_hooks_install(char *why, size_t n);  // after BLEDevice::init, before connecting
bool llcp_hooks_installed();
void llcp_hooks_remove();  // CrossFade: before the stack is stopped (manager.cpp radioOff)
void llcp_print_hooks();                        // task context (prints through ev_log)

// FeatureSet as the stock controller reports it and as we report it (after install)
void llcp_local_features(uint8_t stock[8], uint8_t ours[8]);
uint32_t llcp_feature_calls();

static const int LL_LINKS = 10;
// The one controller link (llc_env and lld_con_env both set), -1 if none or more than one.
int llcp_link_find();
bool llcp_link_present(int link);           // llc_env and lld_con_env both set
int llcp_inj_link();                        // link of the last injected PDU (-1 none)
void llcp_set_inj_buf(uint16_t em_off);     // Reader c.9.4: LLCP_INJ_BUF or LLCP_INJ_BUF_155 for the next injection
uint16_t llcp_inj_buf();
uint16_t llcp_llc_flags(int link);          // llc_env+66
bool llcp_peer_features(int link, uint8_t out[8]);  // valid when flags bit 7 (features received)
uint16_t llcp_acl_event_counter(int link);  // lld_con_env+124
uint8_t llcp_acl_cs(int link);              // lld_con_env+142
uint32_t llcp_acl_duration_min(int link);   // lld_con_env+92: the ACL event's scheduler reservation, half-us

// ---- Injection (call only from a task pinned to core 0 with a priority below the controller task) ----
enum : uint8_t { INJ_IDLE = 0, INJ_QUEUED = 1, INJ_ACKED = 2, INJ_DONE = 3 };
struct InjStatus {
  volatile uint8_t state;
  volatile uint8_t opcode;
  volatile uint8_t len;
  volatile int64_t t_queued, t_acked, t_done;  // esp_timer us
  volatile uint16_t evt_queued, evt_acked;     // ACL event counter at those moments
  volatile uint32_t n_injected, n_acked, n_done;
};
extern InjStatus g_inj;
// 0 = queued; 1 = busy (stock LLCP in flight / queued, or our previous PDU not confirmed yet: retry later);
// -1 = error (why filled).
int llcp_inject(int link, const uint8_t *pdu, int len, char *why, size_t n);

// ---- Events from controller context to the CIS task (single ring, drained by the CIS task) ----
enum : uint8_t { LE_RX = 1, LE_TX_STOCK = 2 };
struct LlEvent {
  uint8_t kind;      // LE_RX: a PDU from the peer reached a handler; LE_TX_STOCK: the stock controller queued a PDU
  uint8_t opcode;
  uint8_t len;       // raw PDU length from the table entry (opcode included)
  uint8_t consumed;  // LE_RX: 1 = handled by Build A, not passed to the stock handler
  uint8_t link;      // controller link the PDU belongs to
  uint16_t evt;      // ACL event counter (LE_RX: the event it arrived in)
  uint8_t b[28];     // unpacked PDU struct as the controller holds it (opcode first)
  int64_t t_us;
};
bool llcp_event_pop(LlEvent *e);
uint32_t llcp_event_drops();

// Latest channel map the stock controller announced in LL_CHANNEL_MAP_IND on each link (seq increments per new map).
struct ChmapUpdate {
  volatile uint32_t seq;
  uint8_t map[5];
  uint16_t instant;
};
extern ChmapUpdate g_chmap_upd[LL_LINKS];
bool llcp_chmap_get(int link, ChmapUpdate *out);  // consistent copy

// Text helpers
const char *ll_opcode_name(uint8_t op);
const char *hci_err_name(uint8_t e);
