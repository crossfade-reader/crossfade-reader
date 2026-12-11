// Build B3: extended scanning and connecting to an extended advertiser, on top of the prebuilt NimBLE host.
//
// The prebuilt host was compiled without BLE_EXT_ADV: ble_gap_ext_disc() returns BLE_HS_ENOTSUP, there is no
// ble_gap_ext_connect(), and LE Extended Advertising Report events (LE Meta 0x0D) are dropped by its dispatcher. The
// controller supports extended advertising (FeatureSet bit 12) and NimBLE already enables the report event in the LE
// event mask (ble_hs_startup.c, HCI version >= 5.0). So:
//   * LE Set Extended Scan Parameters (0x2041) / Enable (0x2042) are sent through ble_hs_hci_cmd_tx (NimBLE's own
//     command path: flow control, Command Complete matching).
//   * The VHCI receive callback is wrapped at the controller-to-host boundary (linker --wrap of
//     esp_vhci_host_register_callback: NimBLE's callbacks are kept, ours is registered in front). LE Extended
//     Advertising Report events (LE Meta 0x0D) are copied into a ring here and NOT passed on: NimBLE has no use for them,
//     and its transport (esp_nimble_hci.c host_rcv_pkt) treats any event longer than CONFIG_BT_NIMBLE_HCI_EVT_BUF_SIZE
//     (70 bytes in the prebuilt libs) as a controller fault - it prints "Received HCI data length at host (N) exceeds
//     ...", drops the event and calls ble_hs_sched_reset(BLE_HS_ECONTROLLER), which resets the host and sends HCI Reset
//     to the controller (scan stopped, connections gone). B3 r1 lost the scan that way. Every other event goes to NimBLE
//     unchanged.
//   * To connect to a device that is connectable only through extended advertising, NimBLE's ble_gap_connect() runs as
//     usual (its state machine accepts the resulting connection), and the wrapped ble_hs_hci_cmd_tx replaces that one
//     LE Create Connection (0x200D, armed for one peer address) by LE Extended Create Connection (0x2043) with the same
//     parameters. The controller answers with LE Enhanced Connection Complete, which NimBLE handles.
//   * The controller keeps a legacy / extended command mode in llm_env+215 (1 = legacy commands used, 2 = extended;
//     the other kind is refused with Command Disallowed, Core Vol 4 Part E 3.1.1). NimBLE uses legacy commands (the
//     left bud's scan / connection), so the mode is cleared to 0 right before our extended commands and again after
//     extended scanning stops / the extended connection attempt ends, so NimBLE's legacy commands keep working.
//     (llm_scan.dis / llm_init.dis: hci_le_set_[ext_]scan_*, hci_le_[ext_]create_con handlers.)
#include "../audio/AudioConfig.h"

#if CROSSFADE_AUDIO && CROSSFADE_AUDIO_LE

#include "app.h"
#include "cis_pure.h"
#include "esp_bt.h"
#include "esp_timer.h"
#include "lea_rank.h"
#include "lea_select.h"
#include "rw.h"

extern "C" {
extern uint8_t *p_llm_env;  // ROM data (esp32s3.rom.ld)
esp_err_t __real_esp_vhci_host_register_callback(const esp_vhci_host_callback_t *callback);
esp_err_t __wrap_esp_vhci_host_register_callback(const esp_vhci_host_callback_t *callback);
int __real_ble_hs_hci_cmd_tx(uint16_t opcode, const void *cmd, uint8_t cmd_len, void *rsp, uint8_t rsp_len);
int __wrap_ble_hs_hci_cmd_tx(uint16_t opcode, const void *cmd, uint8_t cmd_len, void *rsp, uint8_t rsp_len);
}

// CrossFade: true from just before the earbud link starts NimBLE and the controller until it has stopped them again
// (manager.cpp). The two wraps below act only then.
volatile bool g_lea_owns_radio = false;

namespace {
const uint16_t OP_LE_CREATE_CONN = 0x200D, OP_LE_EXT_SCAN_PARAM = 0x2041, OP_LE_EXT_SCAN_EN = 0x2042,
               OP_LE_EXT_CREATE_CONN = 0x2043;
// Build 6: the Zen Air Plus's address block, vendor UUID and vendor name are its entry in lea_quirks.h
bool vendor_uuid_known(const uint8_t u[16]) {
  for (const lquirk::Quirk &q : lquirk::kTable)
    if (q.has_vendor_uuid && memcmp(u, q.vendor_uuid, 16) == 0) return true;
  return false;
}

// ---- event capture (controller task context: short, no printing) ----
const int RING = 64;
const int HOST_EVT_MAX = 70;  // CONFIG_BT_NIMBLE_HCI_EVT_BUF_SIZE of the prebuilt libs
struct RawEv {
  uint16_t len;
  uint8_t d[258];
};
RawEv (&s_ring)[RING] = lea_psram<RawEv[RING]>();  // Reader (c.9): PSRAM (filled by the controller task, never an ISR)
volatile uint32_t s_wr = 0, s_rd = 0, s_drops = 0, s_events = 0;
volatile uint32_t s_evt_max = 0, s_evt_big = 0, s_evt_idle = 0;  // extended report events: largest, > 70 bytes, outside a scan
volatile uint32_t s_big_other = 0;                                // other events > 70 bytes (NimBLE resets on them)
volatile uint8_t s_big_other_code = 0;
volatile bool s_vhci_wrapped = false;
esp_vhci_host_callback_t s_nimble_cb = {nullptr, nullptr};
esp_vhci_host_callback_t s_our_cb = {nullptr, nullptr};
portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

volatile bool s_active = false;
volatile int s_mode = 0;
bool s_bg = false;  // Reader (c.9.4): background scan (xscan_set_background)
volatile bool s_conn_armed = false;
ble_addr_t s_conn_addr;
volatile bool s_conn_coded = false;
volatile int s_xlate_rc = -1, s_conn_status = -1;
volatile uint32_t s_xlate_n = 0;
volatile uint8_t s_mode_before = 0, s_mode_after = 0;

uint8_t mode_get() { return p_llm_env ? p_llm_env[215] : 0xFF; }
// The controller's own gate for extended scanning (hci_le_set_ext_scan_param_cmd_handler): sdk opts_ext[24] (BLE 5 mode)
// and opts_ext[35] must be non-zero, else Command Disallowed.
void opts(uint8_t *o24, uint8_t *o35) {
  const uint8_t *ox = ((const uint8_t *(*)(void))r_plf_funcs_p[60])();  // r_sdk_config_get_opts_ext
  *o24 = ox ? ox[24] : 0xFF;
  *o35 = ox ? ox[35] : 0xFF;
}
void mode_clear() {
  if (p_llm_env) p_llm_env[215] = 0;
}

// ---- device table (loop task) ----
struct XDev {
  ble_addr_t addr;
  uint8_t sid;
  bool legacy, connectable, scannable, coded;
  uint8_t pphy, sphy;
  int8_t rssi, txpwr;
  char name[32];
  bool has_rsi, rsi_match, vendor;
  bool directed;
  uint8_t daddr[6];
  uint32_t lea;
  uint32_t hash;
  uint32_t reports;
  bool cand, excluded, reported;
  uint32_t last_ms;  // Reader (c.9.4): when it was last heard (fast connection: a fresh candidate needs no new scan)
  bool hid;          // Reader c.9.8: HID service (0x1812) or a HID appearance (0x03C0..0x03FF), advert or scan response
  uint16_t appearance;
};
const int MAXD = 64;
XDev (&s_dev)[MAXD] = lea_psram<XDev[MAXD]>();  // Reader (c.9): PSRAM
int s_ndev = 0;
uint32_t s_reports = 0, s_t0 = 0;
ble_addr_t s_excl[4];
int s_nexcl = 0;
// fragment reassembly (Data_Status "incomplete, more to come")
struct Frag {
  bool used;
  ble_addr_t addr;
  uint8_t sid;
  uint16_t evt;
  uint8_t len;
  uint8_t d[255];
};
Frag s_frag[4];
char (&s_line)[2048] = lea_psram<char[2048]>();  // Reader (c.9): PSRAM

uint32_t fnv(const uint8_t *p, size_t n, uint32_t h) {
  for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 16777619u;
  return h ? h : 1;
}
const char *phy_name(uint8_t p) { return p == 1 ? "1M" : p == 2 ? "2M" : p == 3 ? "Coded" : p == 0 ? "-" : "?"; }
// The quirk entry whose address block holds this address (nullptr: none)
const lquirk::Quirk *block_of(const ble_addr_t &a) {
  for (const lquirk::Quirk &q : lquirk::kTable)
    if (lquirk::addr_in_block(q, a.val)) return &q;
  return nullptr;
}

int find_or_add(const ble_addr_t &a, uint8_t sid, bool legacy) {
  for (int i = 0; i < s_ndev; i++)
    if (ble_addr_cmp(&s_dev[i].addr, &a) == 0 && s_dev[i].legacy == legacy && (legacy || s_dev[i].sid == sid)) return i;
  if (s_ndev >= MAXD) {
    int old = -1;
    for (int i = 0; i < s_ndev; i++)
      if (!s_dev[i].cand) { old = i; break; }
    if (old < 0) return -1;
    memset(&s_dev[old], 0, sizeof(XDev));
    s_dev[old].addr = a;
    s_dev[old].sid = sid;
    s_dev[old].legacy = legacy;
    return old;
  }
  memset(&s_dev[s_ndev], 0, sizeof(XDev));
  s_dev[s_ndev].addr = a;
  s_dev[s_ndev].sid = sid;
  s_dev[s_ndev].legacy = legacy;
  return s_ndev++;
}

void dev_line(Sb &s, int i, const char *tag) {
  const XDev &d = s_dev[i];
  char as[32];
  fmt_addr(as, d.addr);
  s.f("%s #%d %s %s%s%s PHY %s/%s", tag, i, as, d.legacy ? "LEGACY" : "EXT", d.connectable ? " connectable" : "", d.scannable ? " scannable" : "",
      phy_name(d.pphy), phy_name(d.sphy));
  if (!d.legacy) s.f(" SID %u", d.sid);
  s.f(" rssi %d", d.rssi);
  if (d.txpwr != 127) s.f(" tx %d dBm", d.txpwr);
  if (d.name[0]) s.f(" name \"%s\"", d.name);
  if (d.lea) {
    s.f(" LE-AUDIO: ");
    fmt_lea_bits(s, d.lea);
  }
  if (d.has_rsi) s.f(" RSI %s", d.rsi_match ? "RESOLVES with the SIRK" : "(other set)");
  if (d.vendor) s.f(" vendor-UUID");
  if (d.directed)
    s.f(" DIRECTED to %02x:%02x:%02x:%02x:%02x:%02x", d.daddr[5], d.daddr[4], d.daddr[3], d.daddr[2], d.daddr[1], d.daddr[0]);
  if (const lquirk::Quirk *q = block_of(d.addr)) s.f(" %02x:%02x:%02x (%s)", q->oui[0], q->oui[1], q->oui[2], q->label);
}

uint16_t s_cur_evsz = 0;  // size of the HCI event being parsed (logged with the report)
const uint8_t *s_cur_daddr = nullptr;  // direct address of the report being handled (directed adverts)
void handle_report(uint16_t evt, const ble_addr_t &a, uint8_t pphy, uint8_t sphy, uint8_t sid, int8_t tx, int8_t rssi, const uint8_t *data,
                   uint8_t len) {
  s_reports++;
  bool legacy = evt & 0x10;
  int i = find_or_add(a, sid, legacy);
  if (i < 0) return;
  XDev &d = s_dev[i];
  d.reports++;
  d.last_ms = millis();
  d.rssi = rssi;
  d.txpwr = tx;
  d.pphy = pphy;
  d.sphy = sphy;
  if (evt & 0x01) d.connectable = true;
  if (evt & 0x02) d.scannable = true;
  if ((evt & 0x04) && s_cur_daddr) {
    d.directed = true;
    memcpy(d.daddr, s_cur_daddr, 6);
  }
  if (pphy == 3) d.coded = true;
  AdvInfo ai;
  parse_adv(data, len, &ai);
  if (ai.has_name && (ai.name_complete || !d.name[0])) {
    strncpy(d.name, ai.name, sizeof(d.name) - 1);
    d.name[sizeof(d.name) - 1] = 0;
  }
  d.lea |= ai.lea;
  // HID devices are noted (not used by the earbud link)
  for (int k = 0; k < ai.n_uuid16; k++)
    if (ai.uuid16[k] == 0x1812) d.hid = true;
  if (ai.has_appearance) {
    d.appearance = ai.appearance;
    if ((ai.appearance & 0xFFC0) == 0x03C0) d.hid = true;
  }
  for (int k = 0; k < ai.n_uuid128; k++)
    if (vendor_uuid_known(ai.uuid128[k])) d.vendor = true;
  if (ai.has_rsi) {
    d.has_rsi = true;
    uint8_t sirk[16];
    d.rsi_match = scan_get_sirk(sirk) && csis_rsi_resolves(sirk, ai.rsi);
  }
  bool was = d.cand;
  d.cand = block_of(a) != nullptr || (d.has_rsi && d.rsi_match) || (d.lea & (LEA_ASCS | LEA_CAS | LEA_PACS | LEA_BASS | LEA_CSIS | LEA_TMAS)) ||
           d.vendor;
  uint32_t h = fnv(data, len, 2166136261u ^ evt);
  bool changed = h != d.hash;
  d.hash = h;
  if (!s_bg && ((s_mode == 1 && changed) || (d.cand && (!was || (changed && s_mode == 1))))) {  // c.9.4: quiet in background
    Sb s(s_line, sizeof(s_line));
    dev_line(s, i, d.cand ? "[XSCAN] *" : "[XSCAN]");
    s.f(" | %s%s data %u bytes, HCI event %u bytes\n", (evt & 0x08) ? "scan response" : "advert", (evt & 0x60) == 0x40 ? " TRUNCATED" : "",
        len, s_cur_evsz);
    if (len) {
      s.f("[XSCAN]   raw: ");
      s.hex(data, len, 0);
      s.f("\n");
    }
    fmt_adv(s, ai);
    print_sb(s);
  }
}

void parse_event(const uint8_t *ev, uint16_t n) {
  // ev: 0x3E, len, 0x0D, Num_Reports, reports...
  if (n < 4) return;
  s_cur_evsz = n;
  uint8_t num = ev[3];
  size_t o = 4;
  for (uint8_t r = 0; r < num; r++) {
    if (o + 24 > n) return;
    const uint8_t *p = ev + o;
    uint16_t evt = (uint16_t)(p[0] | (p[1] << 8));
    ble_addr_t a;
    a.type = p[2] & 1;
    for (int k = 0; k < 6; k++) a.val[k] = p[3 + k];
    uint8_t pphy = p[9], sphy = p[10], sid = p[11];
    int8_t tx = (int8_t)p[12], rssi = (int8_t)p[13];
    s_cur_daddr = p + 17;
    uint8_t dlen = p[23];
    if (o + 24 + dlen > n) return;
    const uint8_t *data = p + 24;
    o += 24 + dlen;
    uint8_t status = (evt >> 5) & 3;
    // reassemble "incomplete, more data to come" fragments of one advertiser / SID
    int fi = -1;
    for (int k = 0; k < 4; k++)
      if (s_frag[k].used && ble_addr_cmp(&s_frag[k].addr, &a) == 0 && s_frag[k].sid == sid && ((s_frag[k].evt ^ evt) & 0x08) == 0) fi = k;
    if (status == 1) {
      if (fi < 0)
        for (int k = 0; k < 4 && fi < 0; k++)
          if (!s_frag[k].used) {
            fi = k;
            s_frag[k].used = true;
            s_frag[k].addr = a;
            s_frag[k].sid = sid;
            s_frag[k].len = 0;
            s_frag[k].evt = evt;
          }
      if (fi >= 0) {
        uint8_t room = (uint8_t)(255 - s_frag[fi].len);
        uint8_t c = dlen < room ? dlen : room;
        memcpy(s_frag[fi].d + s_frag[fi].len, data, c);
        s_frag[fi].len = (uint8_t)(s_frag[fi].len + c);
      }
      continue;
    }
    if (fi >= 0) {
      uint8_t room = (uint8_t)(255 - s_frag[fi].len);
      uint8_t c = dlen < room ? dlen : room;
      memcpy(s_frag[fi].d + s_frag[fi].len, data, c);
      s_frag[fi].len = (uint8_t)(s_frag[fi].len + c);
      handle_report(evt, a, pphy, sphy, sid, tx, rssi, s_frag[fi].d, s_frag[fi].len);
      s_frag[fi].used = false;
    } else {
      handle_report(evt, a, pphy, sphy, sid, tx, rssi, data, dlen);
    }
  }
}

int hci(uint16_t op, const uint8_t *p, uint8_t n) { return __real_ble_hs_hci_cmd_tx(op, p, n, nullptr, 0); }
void put_le16(uint8_t *p, uint16_t v) {
  p[0] = (uint8_t)v;
  p[1] = (uint8_t)(v >> 8);
}
}  // namespace

// ---------------------------------------------------------------------------------------------
// Wrapped entry points
namespace {
// Controller -> host, controller task context. data[0] = H4 type (4 = event), data[1] = event code, data[2] = parameter
// length, data[3] = LE subevent.
int our_host_recv(uint8_t *data, uint16_t len) {
  // CrossFade: the stack may be the Bluetooth page turner's (lib/BlePageTurner), not ours: then everything goes to
  // NimBLE untouched (its remote's SMP Security Request must not be taken for an earbud's and dropped).
  if (!g_lea_owns_radio) return s_nimble_cb.notify_host_recv ? s_nimble_cb.notify_host_recv(data, len) : 0;
  if (data && len >= 4 && data[0] == 0x04 && data[1] == 0x3E) {
    uint8_t sub = data[3];
    uint16_t n = (uint16_t)(data[2] + 2);  // event code + length + parameters, as NimBLE's buffers hold it
    if (sub == 0x0D) {
      if (n > s_evt_max) s_evt_max = n;
      if (n > HOST_EVT_MAX) s_evt_big = s_evt_big + 1;
      if (!s_active) {
        s_evt_idle = s_evt_idle + 1;
        return 0;
      }
      if (n + 1u > len) return 0;  // malformed
      portENTER_CRITICAL(&s_mux);
      if (s_wr - s_rd >= (uint32_t)RING) {
        s_drops = s_drops + 1;
      } else {
        RawEv &r = s_ring[s_wr % RING];
        r.len = n;
        memcpy(r.d, data + 1, n);
        s_wr = s_wr + 1;
      }
      portEXIT_CRITICAL(&s_mux);
      s_events = s_events + 1;
      return 0;  // not for NimBLE (it drops them, and resets itself on any longer than 70 bytes)
    }
    if ((sub == 0x01 || sub == 0x0A) && s_conn_armed) {  // connection complete (any status) for the armed attempt
      s_conn_status = data[4];
      s_conn_armed = false;
      s_mode_after = mode_get();
      mode_clear();
    }
  }
  // ACL data: SMP Security Requests (L2CAP CID 0x0006, code 0x0B) are logged with their AuthReq, and dropped where security
  // is off for that connection (NimBLE would otherwise pair or start encryption by itself, ble_sm_sec_req_rx). Host flow
  // control is off in the prebuilt libs, so a dropped packet costs no controller buffer credit.
  if (data && len >= 11 && data[0] == 0x02) {
    uint16_t hf = (uint16_t)(data[1] | (data[2] << 8));
    uint16_t cid = (uint16_t)(data[7] | (data[8] << 8));
    if (((hf >> 12) & 3) != 1 && cid == 0x0006) {
      uint16_t h = hf & 0x0FFF;
      int slot = conn_slot_by_handle(h);
      if (slot < 0) slot = g_connecting_slot;  // a request right after the connection, before the host saw it
      uint8_t code = data[9];
      if (code == 0x0B) {
        uint8_t ar = data[10];
        bool allow = sec_allowed(slot);
        if (slot == 0 || slot == 1) g_secreq_ms[slot] = millis() | 1;  // c.9.5: the bud asked (lea_secure waits for it)
        ev_log("[SEC] SMP Security Request from the %s bud (handle %u, AuthReq 0x%02x: bonding %u MITM %u SC %u) -> %s",
               slot == 1 ? "right" : slot == 0 ? "left" : "?", h, ar, ar & 3 ? 1 : 0, (ar >> 2) & 1, (ar >> 3) & 1,
               allow ? "passed to NimBLE (encryption from a stored bond, or pairing)" : "DROPPED (security off for this connection)");
        if (!allow) return 0;
      } else if (code == 0x05 && len >= 11) {
        ev_log("[SEC] SMP Pairing Failed from the %s bud (handle %u): reason 0x%02x", slot == 1 ? "right" : slot == 0 ? "left" : "?", h,
               data[10]);
      }
    }
  }
  if (data && len >= 3 && data[0] == 0x04 && data[2] + 2 > HOST_EVT_MAX) {
    s_big_other = s_big_other + 1;
    s_big_other_code = data[1];
  }
  return s_nimble_cb.notify_host_recv ? s_nimble_cb.notify_host_recv(data, len) : 0;
}
}  // namespace

extern "C" esp_err_t __wrap_esp_vhci_host_register_callback(const esp_vhci_host_callback_t *cb) {
  if (!cb) return __real_esp_vhci_host_register_callback(cb);
  s_nimble_cb = *cb;
  s_our_cb.notify_host_send_available = cb->notify_host_send_available;
  s_our_cb.notify_host_recv = our_host_recv;
  s_vhci_wrapped = true;
  return __real_esp_vhci_host_register_callback(&s_our_cb);
}

extern "C" int __wrap_ble_hs_hci_cmd_tx(uint16_t op, const void *cmd, uint8_t len, void *rsp, uint8_t rsp_len) {
  if (g_lea_owns_radio && op == OP_LE_CREATE_CONN && s_conn_armed && len >= 25 && memcmp((const uint8_t *)cmd + 6, s_conn_addr.val, 6) == 0) {
    // HCI LE Create Connection -> LE Extended Create Connection with the same parameters (Core Vol 4 Part E 7.8.12 / 7.8.66)
    const uint8_t *c = (const uint8_t *)cmd;
    uint8_t x[10 + 16 * 2];
    x[0] = c[4];   // Initiator_Filter_Policy
    x[1] = c[12];  // Own_Address_Type
    x[2] = c[5];   // Peer_Address_Type
    memcpy(x + 3, c + 6, 6);
    uint8_t phys = s_conn_coded ? 0x05 : 0x01;  // 1M (+ Coded)
    x[9] = phys;
    int nphy = s_conn_coded ? 2 : 1;
    for (int k = 0; k < nphy; k++) {
      uint8_t *q = x + 10 + 16 * k;
      memcpy(q, c + 0, 4);         // LE_Scan_Interval, LE_Scan_Window
      memcpy(q + 4, c + 13, 12);   // Connection_Interval_Min/Max, Max_Latency, Supervision_Timeout, Min/Max_CE_Length
    }
    s_mode_before = mode_get();
    mode_clear();
    int rc = __real_ble_hs_hci_cmd_tx(OP_LE_EXT_CREATE_CONN, x, (uint8_t)(10 + 16 * nphy), rsp, rsp_len);
    s_xlate_rc = rc;
    s_xlate_n = s_xlate_n + 1;
    if (rc) {
      s_conn_armed = false;
      mode_clear();
    }
    return rc;
  }
  return __real_ble_hs_hci_cmd_tx(op, cmd, len, rsp, rsp_len);
}

// ---------------------------------------------------------------------------------------------
void xscan_reset() {
  s_ndev = 0;
  s_reports = 0;
  memset(s_frag, 0, sizeof(s_frag));
}

bool xscan_active() { return s_active; }

// Reader (c.9.4): the background scan (fast connection: the missing bud looked for while the other plays) listens 30 ms
// of every 300 ms (10 %) instead of 30 of every 50 (60 %), and prints nothing.
void xscan_set_background(bool on) { s_bg = on; }

bool xscan_start(bool coded, int mode) {
  if (s_active) xscan_stop();
  scan_stop_quiet();  // NimBLE's legacy scan off: the controller runs one or the other
  pump_for(50);
  s_mode = mode;
  s_wr = 0;
  s_rd = 0;
  s_events = 0;
  s_drops = 0;
  s_evt_max = 0;
  s_evt_big = 0;
  s_t0 = millis();
  if (!s_vhci_wrapped) {
    P("[XSCAN] the VHCI receive callback is not wrapped - extended reports would reset the host; not scanning\n");
    return false;
  }
  uint8_t before = mode_get();
  uint8_t o24 = 0, o35 = 0;
  opts(&o24, &o35);
  if (!s_bg)
  P("[XSCAN] controller: command mode %u (0 none, 1 legacy, 2 extended), sdk opts_ext[24] %u, opts_ext[35] %u (both must be"
    " non-zero for extended scanning)\n", before, o24, o35);
  mode_clear();
  uint8_t p[3 + 5 * 2];
  p[0] = own_addr_type();
  p[1] = 0;                        // accept all advertising packets
  p[2] = coded ? 0x05 : 0x01;      // primary PHYs: 1M (+ Coded); secondary channels are followed on 1M / 2M / Coded
  int o = 3;
  for (int k = 0; k < (coded ? 2 : 1); k++) {
    p[o++] = 1;                    // active: ask for (AUX_)SCAN_RSP, names often live there
    put_le16(p + o, s_bg ? 0x01E0 : 0x0050);  // interval 50 ms (background: 300 ms)
    o += 2;
    put_le16(p + o, k == 0 ? 0x0030 : 0x0020);  // window 30 ms (1M), 20 ms (Coded)
    o += 2;
  }
  int rc = hci(OP_LE_EXT_SCAN_PARAM, p, (uint8_t)o);
  if (rc) {
    P("[XSCAN] LE Set Extended Scan Parameters refused: rc 0x%x (HCI status 0x%02x) - command mode was %u%s\n", rc, rc & 0xFF, before,
      (rc & 0xFF) == 0x0C ? " (Command Disallowed: the controller is not in extended-command mode, or its BLE 5 options are off)" : "");
    mode_clear();
    return false;
  }
  uint8_t e[6] = {1, 0, 0, 0, 0, 0};  // enable, no duplicate filtering, until disabled
  rc = hci(OP_LE_EXT_SCAN_EN, e, 6);
  if (rc) {
    P("[XSCAN] LE Set Extended Scan Enable refused: rc 0x%x (HCI status 0x%02x)\n", rc, rc & 0xFF);
    mode_clear();
    return false;
  }
  s_active = true;
  if (!s_bg)
  P("[XSCAN] extended scan on (primary PHY 1M%s, active, %s; command mode %u -> %u)%s\n", coded ? " + Coded" : "",
    s_bg ? "background: 30 ms every 300 ms" : "50 ms interval", before, mode_get(), mode ? "" : " - printing candidates only");
  return true;
}

void xscan_stop() {
  if (!s_active) return;
  uint8_t e[6] = {0, 0, 0, 0, 0, 0};
  uint8_t m0 = mode_get();
  int rc = hci(OP_LE_EXT_SCAN_EN, e, 6);
  int rc2 = -1;
  if (rc) {  // e.g. the mode byte was changed meanwhile: the disable must run in extended mode
    if (p_llm_env) p_llm_env[215] = 2;
    rc2 = hci(OP_LE_EXT_SCAN_EN, e, 6);
  }
  s_active = false;
  pump_for(20);
  xscan_poll();
  mode_clear();  // back to "no command kind used yet": NimBLE's legacy scanning / connecting work again
  if (!s_bg)
  P("[XSCAN] extended scan off (rc %d%s%d, mode was %u, now %u) after %.1f s: %lu reports, %d advertisers, %lu events (largest %lu bytes,"
    " %lu over 70), %lu lost (ring full)%s\n", rc, rc ? ", retried in extended mode: rc " : "", rc ? rc2 : 0, m0, mode_get(),
    (millis() - s_t0) / 1000.0, (unsigned long)s_reports, s_ndev, (unsigned long)s_events, (unsigned long)s_evt_max,
    (unsigned long)s_evt_big, (unsigned long)s_drops, s_big_other ? "  WARNING: another event over 70 bytes went to NimBLE" : "");
}

void xscan_poll() {
  for (int guard = 0; guard < 16; guard++) {
    static RawEv r;
    bool got = false;
    portENTER_CRITICAL(&s_mux);
    if (s_rd != s_wr) {
      r = s_ring[s_rd % RING];
      s_rd = s_rd + 1;
      got = true;
    }
    portEXIT_CRITICAL(&s_mux);
    if (!got) return;
    parse_event(r.d, r.len);
  }
}

void xscan_summary() {
  int n = 0;
  P("[XSCAN] summary: %lu reports from %d advertisers (legacy and extended); candidates (RSI resolving with the SIRK, LE Audio"
    " service data / UUIDs, or a quirk entry's address block or vendor UUID):\n", (unsigned long)s_reports, s_ndev);
  for (int i = 0; i < s_ndev; i++) {
    if (!s_dev[i].cand) continue;
    Sb s(s_line, sizeof(s_line));
    dev_line(s, i, "[XSCAN]  ");
    s.f(" | %lu reports\n", (unsigned long)s_dev[i].reports);
    print_sb(s);
    n++;
  }
  if (!n) P("[XSCAN]   (none)\n");
}

void xscan_clear_excludes() { s_nexcl = 0; }

void xscan_exclude(const ble_addr_t &a) {
  if (s_nexcl < 4) s_excl[s_nexcl++] = a;
  else s_excl[3] = a;
}

// Right bud: connectable, not the left bud, not excluded. Rank: RSI resolving (4), LE Audio data from a 00:02:3c
// address (3), the left bud's name (2), vendor UUID or 00:02:3c address (1).
// Reader (c.9): the reader's flow takes LE Audio identities only (rank >= 3) and prefers the addresses its earbuds had
// last time (rank 5), also when they advertise directed (a bonded bud calling its central back carries no RSI).
static bool s_lea_only = false;
static ble_addr_t s_prefer[2];
static int s_nprefer = 0;
static char s_gen_name[32];  // c.9.6 (L6): the remembered device's name (a device whose private address changes)
void xscan_set_name(const char* name) {
  strncpy(s_gen_name, name ? name : "", sizeof(s_gen_name) - 1);
  s_gen_name[sizeof(s_gen_name) - 1] = 0;
}
void xscan_set_policy(bool lea_only, const ble_addr_t *prefer, int n) {
  s_lea_only = lea_only;
  s_nprefer = 0;
  for (int i = 0; i < n && i < 2; i++)
    if (prefer[i].val[0] | prefer[i].val[1] | prefer[i].val[2] | prefer[i].val[3] | prefer[i].val[4] | prefer[i].val[5])
      s_prefer[s_nprefer++] = prefer[i];
}

int xscan_best_right(const ble_addr_t &left, XTarget *out, char *why, size_t n) {
  int best = -1, rank = 0;
  for (int i = 0; i < s_ndev; i++) {
    const XDev &d = s_dev[i];
    if (!d.connectable || ble_addr_cmp(&d.addr, &left) == 0) continue;
    bool ex = false;
    for (int k = 0; k < s_nexcl; k++) ex |= ble_addr_cmp(&s_excl[k], &d.addr) == 0;
    if (ex) continue;
    bool pref = false;  // Reader (c.9): the value only: a directed advert may report the address type differently
    for (int k = 0; k < s_nprefer; k++) pref |= memcmp(s_prefer[k].val, d.addr.val, 6) == 0;
    // Build 6: the rank itself is lea_rank.h's (pure, host-tested)
    const lrank::Seen seen{d.connectable, pref, d.has_rsi, d.rsi_match, d.directed, d.vendor, d.lea, d.addr.val, d.name};
    const int r = lrank::rank(seen, lrank::Policy{s_lea_only, g_lea_quirk, s_gen_name});
    if (!r) continue;
    if (r > rank || (r == rank && r && d.rssi > s_dev[best].rssi)) {
      best = i;
      rank = r;
    }
  }
  if (best < 0) {
    snprintf(why, n, "no connectable second set member seen (legacy or extended)");
    return 0;
  }
  const XDev &d = s_dev[best];
  out->addr = d.addr;
  strncpy(out->name, d.name, sizeof(out->name) - 1);
  out->name[sizeof(out->name) - 1] = 0;
  out->legacy = d.legacy;
  out->connectable = d.connectable;
  out->coded = d.coded;
  out->rank = rank;
  out->rssi = d.rssi;
  char as[32];
  fmt_addr(as, d.addr);
  snprintf(why, n, "%s %s \"%s\" rssi %d, %s advertising on %s: %s", as, d.legacy ? "LEGACY" : "EXT", d.name, d.rssi,
           d.legacy ? "legacy" : "extended", phy_name(d.pphy),
           rank == 5   ? (d.directed ? "the address these earbuds had last time, advertising DIRECTED"
                                     : "the address these earbuds had last time")
           : rank == 4 ? "RSI resolves with the SIRK"
           : rank == 3 ? (!g_lea_quirk  ? "the remembered device's name with LE Audio data"
                          : d.directed ? "its maker's address block, advertising DIRECTED"
                                       : "LE Audio data from its maker's address block")
           : rank == 2 ? "its vendor identity's name"
                       : "its vendor UUID / address block");
  return rank;
}

// Reader (c.9.6, L6): every connectable advertiser seen with LE Audio service data / UUIDs, whatever its vendor, for
// the device list (lea_select.h ranks and merges them).
int xscan_list_lea(lsel::Dev* out, int max) {
  int k = 0;
  for (int i = 0; i < s_ndev && k < max; i++) {
    const XDev& d = s_dev[i];
    if (!d.connectable || !(d.lea & (LEA_ASCS | LEA_CAS | LEA_PACS))) continue;
    lsel::Dev& o = out[k++];
    memset(&o, 0, sizeof(o));
    memcpy(o.addr, d.addr.val, 6);
    o.addr_type = d.addr.type;
    o.lea = d.lea;
    o.rsi = d.has_rsi;
    o.connectable = true;
    o.rssi = d.rssi;
    strncpy(o.name, d.name, sizeof(o.name) - 1);
  }
  return k;
}

// Build 6 (LEA SCAN ALL): every advertiser heard, whatever it is: its number (for LEA CONNECT), name, address and
// address type, connectable or not, legacy or extended advertising, and the LE Audio services it advertises.
int xscan_print_all() {
  P("[SCANALL] %d advertiser(s) heard, %lu reports:\n", s_ndev, (unsigned long)s_reports);
  int nlea = 0;
  for (int i = 0; i < s_ndev; i++) {
    const XDev &d = s_dev[i];
    char as[32];
    fmt_addr(as, d.addr);
    Sb s(s_line, sizeof(s_line));
    s.f("[SCANALL] %2d: \"%s\" %s, %s, %s advertising, rssi %d", i, d.name, as, d.connectable ? "connectable" : "NOT connectable",
        d.legacy ? "legacy" : d.coded ? "extended (Coded)" : "extended", d.rssi);
    if (d.appearance) s.f(", appearance 0x%04x %s", d.appearance, appearance_name(d.appearance));
    s.f(" | LE Audio: ");
    if (d.lea) fmt_lea_bits(s, d.lea);
    else s.f("none advertised");
    if (d.has_rsi) s.f(" | set member (RSI)");
    s.f("\n");
    print_sb(s);
    if (d.lea & (LEA_ASCS | LEA_CAS | LEA_PACS)) nlea++;
  }
  P("[SCANALL] %d of them advertise an LE Audio sink (ASCS / CAS / PACS). LEA CONNECT <n> connects one and reports what it has"
    " over GATT\n", nlea);
  return s_ndev;
}
bool xscan_get(int index, XTarget *out) {
  if (index < 0 || index >= s_ndev) return false;
  const XDev &d = s_dev[index];
  out->addr = d.addr;
  strncpy(out->name, d.name, sizeof(out->name) - 1);
  out->name[sizeof(out->name) - 1] = 0;
  out->legacy = d.legacy;
  out->connectable = d.connectable;
  out->coded = d.coded;
  out->rank = 0;
  out->rssi = d.rssi;
  return true;
}

// Reader (c.9.4): this address heard (connectable) within the last within_ms: its target, else 0.
int xscan_find_addr(const ble_addr_t &a, uint32_t within_ms, XTarget *out) {
  const uint32_t now = millis();
  for (int i = 0; i < s_ndev; i++) {
    const XDev &d = s_dev[i];
    if (!d.connectable || memcmp(d.addr.val, a.val, 6) != 0 || now - d.last_ms > within_ms) continue;
    out->addr = d.addr;
    strncpy(out->name, d.name, sizeof(out->name) - 1);
    out->name[sizeof(out->name) - 1] = 0;
    out->legacy = d.legacy;
    out->connectable = d.connectable;
    out->coded = d.coded;
    out->rank = 5;
    out->rssi = d.rssi;
    return 1;
  }
  return 0;
}

void xscan_arm_connect(const ble_addr_t &a, bool coded) {
  s_conn_addr = a;
  s_conn_coded = coded;
  s_xlate_rc = -1;
  s_conn_status = -1;
  s_conn_armed = true;
}
void xscan_disarm_connect() {
  if (s_conn_armed) {
    s_conn_armed = false;
    mode_clear();
  }
}
void xscan_connect_report() {
  P("[XSCAN] extended connection: LE Create Connection replaced by LE Extended Create Connection %lu time(s), last command rc %d"
    " (mode %u before), connection complete status %d (mode %u, cleared)\n", (unsigned long)s_xlate_n, s_xlate_rc, s_mode_before,
    s_conn_status, s_mode_after);
}

void xscan_status() {
  P("[XSCAN] %s, %d advertisers, %lu reports, controller command mode %u (0 none, 1 legacy, 2 extended), excluded %d | VHCI receive"
    " callback %s; extended report events: largest %lu bytes, %lu over 70, %lu outside a scan, %lu lost; other events over 70 bytes"
    " %lu (last code 0x%02x)\n", s_active ? "scanning" : "off", s_ndev, (unsigned long)s_reports, mode_get(), s_nexcl,
    s_vhci_wrapped ? "wrapped" : "NOT wrapped", (unsigned long)s_evt_max, (unsigned long)s_evt_big, (unsigned long)s_evt_idle,
    (unsigned long)s_drops, (unsigned long)s_big_other, s_big_other_code);
}

#endif  // CROSSFADE_AUDIO && CROSSFADE_AUDIO_LE
