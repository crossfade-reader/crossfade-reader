// Connection, security and GATT probing (E4): MTU, pairing (Just Works, SC, bonding), full discovery,
// Device Information, PACS, CAS / CSIS / VCS / TMAS. Blocking helpers run in the loop task and
// keep pumping host events while they wait.
// Build B: two connection slots (0 left bud, 1 right bud); the helpers work on g_conn = g_conns[g_cur]. No automatic
// pairing: an "insufficient authentication / encryption" answer is logged and the step stops.
// Build A changes: explicit 50 ms connection interval; peer connection-parameter requests are only accepted with
// an interval that is a whole number of 10 ms ISO intervals and never while a CIS is being set up or running;
// a disconnect stops the CIS at once.
#include "../audio/AudioConfig.h"

#if CROSSFADE_AUDIO && CROSSFADE_AUDIO_LE

#include "app.h"

#include <HalStorage.h>

#include "esp_heap_caps.h"
#include "gatt_cache.h"
#include "lea_caps.h"
#include "lea_csis.h"
#include "lea_select.h"
#include "freertos/event_groups.h"
#include "llcp.h"

Conn *g_conns = nullptr;  // Reader (c.9): allocated in PSRAM by gatt_init
volatile int g_cur = 0;
volatile int g_acl_phy_events = 0, g_acl_phy_status = 0, g_acl_phy_tx = 1, g_acl_phy_rx = 1, g_acl_dl_events = 0;
// Security (B3 r5): pairing / encryption is allowed only on a connection made to an LE Audio identity ("Zen Air Plus-LEA",
// extended advertising) while SEC is ON (default). The vendor identity (GO VENDOR) stays unencrypted: its SMP Security
// Requests are dropped before NimBLE sees them (extscan.cpp), and no automatic pairing follows an ATT error.
volatile bool g_sec_on = true;
volatile uint32_t g_secreq_ms[2] = {0, 0};  // c.9.5: when the bud's SMP Security Request came (0: not on this link)
volatile bool g_lea_quick = false;          // c.9.5: set per step by the manager (FAST)
const lquirk::Quirk *volatile g_lea_quirk = nullptr;  // Build 6: the remembered device's quirk entry (the manager sets it)
volatile uint8_t g_pair_fail[2] = {0, 0};             // Build 6: lcaps::PairFail of the slot's last pairing
volatile uint8_t g_lea_cfg_refused = 0;
volatile bool g_slot_lea[2] = {false, false};
volatile bool g_lea_diag = false;  // Build 6 (LEA CONNECT n): a look at a device's services only: never paired
bool sec_allowed(int slot) { return slot >= 0 && slot < 2 && g_sec_on && g_slot_lea[slot] && !g_lea_diag; }
volatile int g_connecting_slot = -1;  // slot of the connection being set up (its handle is not known to us yet)
bool conn_peer_bonded(int slot);

int conn_slot_by_handle(uint16_t h) {
  for (int i = 0; i < 2; i++)
    if (g_conns[i].up && g_conns[i].handle == h) return i;
  return -1;
}

namespace {
EventGroupHandle_t s_eg;
const EventBits_t BIT_CONN = 1, BIT_ENC = 2, BIT_OP = 4;

volatile int s_conn_status = -1;
volatile int s_connecting_slot = 0;
volatile int s_enc_status = -1;

volatile uint32_t s_op_id = 0;
volatile int s_op_rc = 0;
uint8_t *s_op_buf = nullptr;
size_t s_op_cap = 0;
volatile size_t s_op_len = 0;
volatile bool s_op_trunc = false;
int s_cur_svc = 0, s_cur_chr = 0;

uint8_t s_rd[512];
char (&s_text)[6144] = lea_psram<char[6144]>();  // Reader (c.9): PSRAM

void op_begin() {
  s_op_id = s_op_id + 1;
  s_op_rc = BLE_HS_ETIMEOUT;
  s_op_len = 0;
  s_op_trunc = false;
  xEventGroupClearBits(s_eg, BIT_OP);
}
void *op_arg() { return (void *)(uintptr_t)s_op_id; }
bool op_mine(void *arg) { return (uint32_t)(uintptr_t)arg == s_op_id; }
void op_done(int rc) {
  s_op_rc = rc;
  xEventGroupSetBits(s_eg, BIT_OP);
}

// Wait for bits while pumping events. Returns false on timeout (or on disconnect, unless waiting for BIT_CONN).
bool wait_bits(EventBits_t bits, uint32_t ms) {
  uint32_t t0 = millis();
  while (millis() - t0 < ms) {
    EventBits_t b = xEventGroupWaitBits(s_eg, bits, pdTRUE, pdFALSE, pdMS_TO_TICKS(10));
    if (b & bits) return true;
    pump_events();
    if (!(bits & BIT_CONN) && !g_conn.up) return false;
  }
  return false;
}

int op_wait(int start_rc, uint32_t ms) {
  if (start_rc) return start_rc;
  if (!wait_bits(BIT_OP, ms)) return g_conn.up ? BLE_HS_ETIMEOUT : BLE_HS_ENOTCONN;
  // A disconnect also sets BIT_OP to wake us; report it as such rather than as a timeout.
  if (!g_conn.up && s_op_rc == BLE_HS_ETIMEOUT) return BLE_HS_ENOTCONN;
  return s_op_rc;
}

void refresh_sec() {
  struct ble_gap_conn_desc d;
  if (g_conn.up && ble_gap_conn_find(g_conn.handle, &d) == 0) {
    g_conn.encrypted = d.sec_state.encrypted;
    g_conn.authenticated = d.sec_state.authenticated;
    g_conn.bonded = d.sec_state.bonded;
    g_conn.key_size = d.sec_state.key_size;
  }
}

// ---------------------------------------------------------------------------------------------
// NimBLE host-task callbacks
int gap_cb(struct ble_gap_event *ev, void *) {
  Ev e;
  struct ble_gap_conn_desc d;
  switch (ev->type) {
    case BLE_GAP_EVENT_CONNECT: {
      s_conn_status = ev->connect.status;
      if (ev->connect.status == 0) {
        Conn &C = g_conns[s_connecting_slot];
        C.handle = ev->connect.conn_handle;
        C.mtu = 23;
        C.up = true;
      }
      xEventGroupSetBits(s_eg, BIT_CONN);
      return 0;
    }
    case BLE_GAP_EVENT_DISCONNECT: {
      int slot = -1;
      for (int i = 0; i < 2; i++)
        if (g_conns[i].handle == ev->disconnect.conn.conn_handle && g_conns[i].up) slot = i;
      if (slot >= 0) {
        g_conns[slot].up = false;
        cis_on_acl_down(slot);
      }
      e.type = EV_DISCONN;
      e.status = ev->disconnect.reason;
      e.conn = ev->disconnect.conn.conn_handle;
      e.len = 0;
      ev_post(e);
      if (slot < 0 || slot == g_cur) xEventGroupSetBits(s_eg, BIT_ENC | BIT_OP);  // wake a GATT wait on this connection only
      return 0;
    }
    case BLE_GAP_EVENT_ENC_CHANGE: {
      s_enc_status = ev->enc_change.status;
      int slot = conn_slot_by_handle(ev->enc_change.conn_handle);
      if (slot >= 0 && ble_gap_conn_find(ev->enc_change.conn_handle, &d) == 0) {
        Conn &C = g_conns[slot];
        C.encrypted = d.sec_state.encrypted;
        C.authenticated = d.sec_state.authenticated;
        C.bonded = d.sec_state.bonded;
        C.key_size = d.sec_state.key_size;
      }
      e.type = EV_ENC;
      e.status = ev->enc_change.status;
      e.conn = ev->enc_change.conn_handle;
      e.len = 0;
      ev_post(e);
      xEventGroupSetBits(s_eg, BIT_ENC);
      return 0;
    }
    case BLE_GAP_EVENT_NOTIFY_RX: {
      e.type = EV_NOTIFY;
      e.adv_type = ev->notify_rx.indication;
      e.conn = ev->notify_rx.conn_handle;
      e.handle = ev->notify_rx.attr_handle;
      uint16_t l = OS_MBUF_PKTLEN(ev->notify_rx.om);
      e.status = l;  // original length
      e.len = l > sizeof(e.data) ? sizeof(e.data) : l;
      os_mbuf_copydata(ev->notify_rx.om, 0, e.len, e.data);
      ev_post(e);
      return 0;
    }
    case BLE_GAP_EVENT_MTU: {
      int slot = conn_slot_by_handle(ev->mtu.conn_handle);
      if (slot >= 0) g_conns[slot].mtu = ev->mtu.value;
      e.type = EV_MTU;
      e.conn = ev->mtu.conn_handle;
      e.status = ev->mtu.value;
      e.handle = ev->mtu.channel_id;
      e.len = 0;
      ev_post(e);
      return 0;
    }
    case BLE_GAP_EVENT_REPEAT_PAIRING:
      if (ble_gap_conn_find(ev->repeat_pairing.conn_handle, &d) == 0) ble_store_util_delete_peer(&d.peer_id_addr);
      ev_log("[SEC] peer started pairing again although we hold a bond: old bond deleted, pairing again");
      return BLE_GAP_REPEAT_PAIRING_RETRY;
    case BLE_GAP_EVENT_PASSKEY_ACTION: {
      uint8_t act = ev->passkey.params.action;
      if (act == BLE_SM_IOACT_NUMCMP) {
        struct ble_sm_io io;
        memset(&io, 0, sizeof(io));
        io.action = BLE_SM_IOACT_NUMCMP;
        io.numcmp_accept = 1;
        int rc = ble_sm_inject_io(ev->passkey.conn_handle, &io);
        ev_log("[SEC] numeric comparison %06lu requested: accepted (rc=%d)", (unsigned long)ev->passkey.params.numcmp, rc);
      } else {
        // Build 6: said on the screen too ("needs a passkey"), and the wait for the pairing ends now instead of
        // after 30 s. The reader pairs with Just Works only.
        const int slot = conn_slot_by_handle(ev->passkey.conn_handle);
        if (slot >= 0) g_pair_fail[slot] = (uint8_t)lcaps::PairFail::Passkey;
        s_enc_status = BLE_HS_ERR_SM_US_BASE + 0x01;
        ev_log("[SEC] the device asks for a passkey (action %u); the reader pairs with Just Works only - not answered, pairing given up", act);
        xEventGroupSetBits(s_eg, BIT_ENC);
      }
      return 0;
    }
    case BLE_GAP_EVENT_CONN_UPDATE:
      if (ble_gap_conn_find(ev->conn_update.conn_handle, &d) == 0)
        ev_log("[CONN] connection update status %d: interval %.2f ms latency %u timeout %u ms", ev->conn_update.status,
               d.conn_itvl * 1.25, d.conn_latency, d.supervision_timeout * 10);
      return 0;
    case BLE_GAP_EVENT_L2CAP_UPDATE_REQ:
    case BLE_GAP_EVENT_CONN_UPDATE_REQ: {
      const ble_gap_upd_params *pp = ev->conn_update_req.peer_params;
      ble_gap_upd_params *sp = ev->conn_update_req.self_params;
      const char *via = ev->type == BLE_GAP_EVENT_L2CAP_UPDATE_REQ ? "L2CAP" : "LL";
      // a whole number of 10 ms (8 x 1.25 ms) inside the peer's range, 50 ms preferred
      uint16_t pick = 0;
      if (pp->itvl_min <= ACL_ITVL_125 && pp->itvl_max >= ACL_ITVL_125) pick = ACL_ITVL_125;
      else
        for (uint16_t v = (uint16_t)((pp->itvl_min + 7) / 8 * 8); v && v <= pp->itvl_max; v += 8) { pick = v; break; }
      if (cis_active() || !pick) {
        ev_log("[CONN] peer asks (%s) for interval %.2f..%.2f ms latency %u timeout %u ms: REJECTED (%s)", via, pp->itvl_min * 1.25,
               pp->itvl_max * 1.25, pp->latency, pp->supervision_timeout * 10,
               cis_active() ? "a CIS is being set up or running" : "no multiple of 10 ms in range");
        return BLE_ERR_CONN_PARMS;
      }
      if (sp) {
        sp->itvl_min = sp->itvl_max = pick;
        sp->latency = pp->latency;
        sp->supervision_timeout = pp->supervision_timeout;
      }
      ev_log("[CONN] peer asks (%s) for interval %.2f..%.2f ms latency %u timeout %u ms: accepted with %.2f ms", via,
             pp->itvl_min * 1.25, pp->itvl_max * 1.25, pp->latency, pp->supervision_timeout * 10, pick * 1.25);
      return 0;
    }
    case BLE_GAP_EVENT_PHY_UPDATE_COMPLETE:
      ev_log("[CONN] PHY update status %d: tx PHY %u rx PHY %u (1=1M 2=2M 3=Coded)", ev->phy_updated.status,
             ev->phy_updated.tx_phy, ev->phy_updated.rx_phy);
      g_acl_phy_status = ev->phy_updated.status;
      g_acl_phy_tx = ev->phy_updated.tx_phy;
      g_acl_phy_rx = ev->phy_updated.rx_phy;
      g_acl_phy_events = g_acl_phy_events + 1;
      return 0;
    case BLE_GAP_EVENT_DATA_LEN_CHG:
      ev_log("[CONN] data length changed: TX %u octets / %u us, RX %u octets / %u us", ev->data_len_chg.max_tx_octets,
             ev->data_len_chg.max_tx_time, ev->data_len_chg.max_rx_octets, ev->data_len_chg.max_rx_time);
      g_acl_dl_events = g_acl_dl_events + 1;
      return 0;
    case BLE_GAP_EVENT_IDENTITY_RESOLVED:
      ev_log("[SEC] peer identity resolved");
      return 0;
    case BLE_GAP_EVENT_PARING_COMPLETE: {
      ev_log("[SEC] pairing complete, status %d", ev->pairing_complete.status);
      // Build 6: why it failed, for the screen (lea_caps.h pair_fail). A success changes nothing.
      const int slot = conn_slot_by_handle(ev->pairing_complete.conn_handle);
      const lcaps::PairFail f = lcaps::pair_fail(ev->pairing_complete.status);
      if (slot >= 0 && f != lcaps::PairFail::None && g_pair_fail[slot] == 0) {
        g_pair_fail[slot] = (uint8_t)f;
        if (f == lcaps::PairFail::Passkey)
          ev_log("[SEC] pairing refused: the device wants a passkey or a stronger pairing than Just Works, the only method the reader has");
        else if (f == lcaps::PairFail::NotPairable)
          ev_log("[SEC] pairing refused: the device does not accept pairing now (not in pairing mode)");
      }
      return 0;
    }
  }
  return 0;
}

int mtu_cb(uint16_t, const struct ble_gatt_error *err, uint16_t mtu, void *arg) {
  if (!op_mine(arg)) return 0;
  if (err->status == 0) g_conn.mtu = mtu;
  op_done(err->status);
  return 0;
}

int read_cb(uint16_t, const struct ble_gatt_error *err, struct ble_gatt_attr *attr, void *arg) {
  if (!op_mine(arg)) return 0;
  if (err->status == 0 && attr) {
    uint16_t l = OS_MBUF_PKTLEN(attr->om);
    size_t room = s_op_cap - s_op_len;
    size_t c = l < room ? l : room;
    if (l > room) s_op_trunc = true;
    os_mbuf_copydata(attr->om, 0, c, s_op_buf + s_op_len);
    s_op_len += c;
    return 0;
  }
  if (err->status == BLE_HS_EDONE) op_done(0);
  else if (err->status == BLE_HS_ERR_ATT_BASE + BLE_ATT_ERR_ATTR_NOT_LONG && s_op_len > 0) op_done(0);
  else op_done(err->status);
  return 0;
}

int write_cb(uint16_t, const struct ble_gatt_error *err, struct ble_gatt_attr *, void *arg) {
  if (!op_mine(arg)) return 0;
  op_done(err->status);
  return 0;
}

int svc_cb(uint16_t, const struct ble_gatt_error *err, const struct ble_gatt_svc *s, void *arg) {
  if (!op_mine(arg)) return 0;
  if (err->status == 0 && s) {
    if (g_conn.nsvc < MAX_SVC) {
      Svc &v = g_conn.svc[g_conn.nsvc++];
      ble_uuid_copy(&v.uuid, &s->uuid.u);
      v.start = s->start_handle;
      v.end = s->end_handle;
    }
    return 0;
  }
  op_done(err->status == BLE_HS_EDONE ? 0 : err->status);
  return 0;
}

int chr_cb(uint16_t, const struct ble_gatt_error *err, const struct ble_gatt_chr *c, void *arg) {
  if (!op_mine(arg)) return 0;
  if (err->status == 0 && c) {
    if (g_conn.nchr < MAX_CHR) {
      Chr &v = g_conn.chr[g_conn.nchr++];
      ble_uuid_copy(&v.uuid, &c->uuid.u);
      v.def = c->def_handle;
      v.val = c->val_handle;
      v.props = c->properties;
      v.svc = (uint8_t)s_cur_svc;
      v.cccd = 0;
      v.end = 0;
    }
    return 0;
  }
  op_done(err->status == BLE_HS_EDONE ? 0 : err->status);
  return 0;
}

int dsc_cb(uint16_t, const struct ble_gatt_error *err, uint16_t, const struct ble_gatt_dsc *ds, void *arg) {
  if (!op_mine(arg)) return 0;
  if (err->status == 0 && ds) {
    if (g_conn.ndsc < MAX_DSC) {
      Dsc &v = g_conn.dsc[g_conn.ndsc++];
      ble_uuid_copy(&v.uuid, &ds->uuid.u);
      v.handle = ds->handle;
      v.chr = (uint8_t)s_cur_chr;
      if (uuid16_of(v.uuid) == DSC_CCCD) g_conn.chr[s_cur_chr].cccd = ds->handle;
    }
    return 0;
  }
  op_done(err->status == BLE_HS_EDONE ? 0 : err->status);
  return 0;
}

bool needs_security(int rc) {
  if (rc <= BLE_HS_ERR_ATT_BASE || rc >= BLE_HS_ERR_ATT_BASE + 0x100) return false;
  int att = rc - BLE_HS_ERR_ATT_BASE;
  return att == BLE_ATT_ERR_INSUFFICIENT_AUTHEN || att == BLE_ATT_ERR_INSUFFICIENT_ENC || att == BLE_ATT_ERR_INSUFFICIENT_KEY_SZ;
}

bool peer_bonded(const ble_addr_t &a) {
  ble_addr_t peers[MYNEWT_VAL(BLE_STORE_MAX_BONDS)];
  int n = 0;
  if (ble_store_util_bonded_peers(peers, &n, MYNEWT_VAL(BLE_STORE_MAX_BONDS)) != 0) return false;
  for (int i = 0; i < n; i++)
    if (ble_addr_cmp(&peers[i], &a) == 0) return true;
  return false;
}

void uuid_str(const ble_uuid_any_t &u, char out[BLE_UUID_STR_LEN]) { ble_uuid_to_str(&u.u, out); }

const char *uuid_name(const ble_uuid_any_t &u) {
  uint16_t v = uuid16_of(u);
  return v ? uuid16_name(v) : "";
}

// ---------------------------------------------------------------------------------------------
int discover() {
  g_conn.nsvc = g_conn.nchr = g_conn.ndsc = 0;
  op_begin();
  int rc = op_wait(ble_gattc_disc_all_svcs(g_conn.handle, svc_cb, op_arg()), 15000);
  if (rc) return rc;
  for (int s = 0; s < g_conn.nsvc; s++) {
    s_cur_svc = s;
    op_begin();
    rc = op_wait(ble_gattc_disc_all_chrs(g_conn.handle, g_conn.svc[s].start, g_conn.svc[s].end, chr_cb, op_arg()), 15000);
    if (rc && rc != BLE_HS_ERR_ATT_BASE + BLE_ATT_ERR_ATTR_NOT_FOUND) {
      print_err("[GATT]", "characteristic discovery", rc);
      if (!g_conn.up) return rc;
    }
  }
  // Characteristic end handles, then descriptors in (val, end].
  for (int i = 0; i < g_conn.nchr; i++) {
    Chr &c = g_conn.chr[i];
    uint16_t end = g_conn.svc[c.svc].end;
    if (i + 1 < g_conn.nchr && g_conn.chr[i + 1].svc == c.svc) end = g_conn.chr[i + 1].def - 1;
    c.end = end;
  }
  for (int i = 0; i < g_conn.nchr; i++) {
    Chr &c = g_conn.chr[i];
    if (c.end <= c.val) continue;
    s_cur_chr = i;
    op_begin();
    rc = op_wait(ble_gattc_disc_all_dscs(g_conn.handle, c.val, c.end, dsc_cb, op_arg()), 15000);
    if (rc && rc != BLE_HS_ERR_ATT_BASE + BLE_ATT_ERR_ATTR_NOT_FOUND) {
      print_err("[GATT]", "descriptor discovery", rc);
      if (!g_conn.up) return rc;
    }
  }
  return 0;
}

void print_gatt() {
  P("[GATT] %d service(s), %d characteristic(s), %d descriptor(s)\n", g_conn.nsvc, g_conn.nchr, g_conn.ndsc);
  char us[BLE_UUID_STR_LEN];
  for (int s = 0; s < g_conn.nsvc; s++) {
    const Svc &v = g_conn.svc[s];
    uuid_str(v.uuid, us);
    const char *nm = uuid_name(v.uuid);
    bool lea = false;
    switch (uuid16_of(v.uuid)) {
      case UUID_ASCS: case UUID_PACS: case UUID_CAS: case UUID_CSIS: case UUID_VCS: case UUID_TMAS: case UUID_BASS:
      case UUID_HAS: case UUID_GMAS: case UUID_MICS: case UUID_VOCS: case UUID_AICS: lea = true;
    }
    P("[GATT] service %s %s  handles 0x%04x..0x%04x%s\n", us, nm, v.start, v.end, lea ? "  <== LE AUDIO" : "");
    for (int i = 0; i < g_conn.nchr; i++) {
      const Chr &c = g_conn.chr[i];
      if (c.svc != s) continue;
      uuid_str(c.uuid, us);
      char pr[64];
      Sb ps(pr, sizeof(pr));
      fmt_props(ps, c.props);
      P("[GATT]   chr %s %s  def 0x%04x val 0x%04x props 0x%02x %s%s\n", us, uuid_name(c.uuid), c.def, c.val, c.props, pr,
        c.cccd ? "" : ((c.props & 0x30) ? "  (no CCCD found!)" : ""));
      for (int k = 0; k < g_conn.ndsc; k++) {
        const Dsc &d = g_conn.dsc[k];
        if (d.chr != i) continue;
        uuid_str(d.uuid, us);
        P("[GATT]     dsc 0x%04x %s %s\n", d.handle, us, uuid_name(d.uuid));
      }
    }
  }
}

bool has_svc(uint16_t u) {
  for (int s = 0; s < g_conn.nsvc; s++)
    if (uuid16_of(g_conn.svc[s].uuid) == u) return true;
  return false;
}

// Read + print the raw value. Returns 0 or rc (already printed).
int read_print(const Chr &c, const char *tag, size_t *len) {
  *len = 0;
  int rc = gatt_read(c.val, s_rd, sizeof(s_rd), len);
  char us[BLE_UUID_STR_LEN];
  uuid_str(c.uuid, us);
  if (rc) {
    char what[96];
    snprintf(what, sizeof(what), "read %s %s (val 0x%04x)", us, uuid_name(c.uuid), c.val);
    print_err(tag, what, rc);
    return rc;
  }
  Sb s(s_text, sizeof(s_text));
  s.f("%s %s %s (val 0x%04x, %u bytes%s): ", tag, us, uuid_name(c.uuid), c.val, (unsigned)*len, s_op_trunc ? ", TRUNCATED" : "");
  s.hex(s_rd, *len);
  s.f("\n");
  print_sb(s);
  return 0;
}

bool printable(const uint8_t *p, size_t n) {
  for (size_t i = 0; i < n; i++)
    if ((p[i] < 0x20 || p[i] > 0x7E) && !(i == n - 1 && p[i] == 0)) return false;
  return true;
}

void probe_dis() {
  // Reader (c.9): renamed (the reader's i18n scanner takes every token that starts with S-T-R-underscore for a string key)
  static const uint16_t TEXT_CHRS[] = {0x2A00, CHR_MANUF, CHR_MODEL, CHR_SERIAL, CHR_FW_REV, CHR_HW_REV, CHR_SW_REV};
  if (!has_svc(UUID_DIS)) P("[DIS] no Device Information service (0x180A)\n");
  for (uint16_t u : TEXT_CHRS) {
    const Chr *c = find_chr(u);
    if (!c || !(c->props & 0x02)) continue;
    size_t n;
    int rc = gatt_read(c->val, s_rd, sizeof(s_rd) - 1, &n);
    if (rc == 0) {
      if (printable(s_rd, n)) P("[DIS] %s: \"%.*s\"\n", uuid16_name(u), (int)n, (const char *)s_rd);
      else {
        Sb s(s_text, sizeof(s_text));
        s.f("[DIS] %s: ", uuid16_name(u));
        s.hex(s_rd, n);
        s.f("\n");
        print_sb(s);
      }
    } else {
      print_err("[DIS]", uuid16_name(u), rc);
    }
  }
  if (const Chr *c = find_chr(CHR_PNP_ID)) {
    size_t n;
    if (gatt_read(c->val, s_rd, sizeof(s_rd), &n) == 0 && n >= 7)
      P("[DIS] PnP ID: vendor source %u (%s) vendor 0x%04x product 0x%04x version 0x%04x\n", s_rd[0],
        s_rd[0] == 1 ? "Bluetooth SIG" : s_rd[0] == 2 ? "USB-IF" : "?", le16(s_rd + 1), le16(s_rd + 3), le16(s_rd + 5));
  }
  if (const Chr *c = find_chr(0x2A01)) {
    size_t n;
    if (gatt_read(c->val, s_rd, sizeof(s_rd), &n) == 0 && n >= 2)
      P("[DIS] GAP Appearance 0x%04x %s\n", le16(s_rd), appearance_name(le16(s_rd)));
  }
  if (const Chr *c = find_chr(0x2A19)) {
    size_t n;
    if (gatt_read(c->val, s_rd, sizeof(s_rd), &n) == 0 && n >= 1) P("[DIS] Battery Level %u %%\n", s_rd[0]);
  }
}

void probe_pacs() {
  if (!has_svc(UUID_PACS)) {
    P("[PACS] no PACS service (0x1850)\n");
    return;
  }
  static const uint16_t ORDER[] = {CHR_SINK_PAC, CHR_SINK_LOC, CHR_SRC_PAC, CHR_SRC_LOC, CHR_AVAIL_CTX, CHR_SUPP_CTX};
  for (uint16_t u : ORDER) {
    bool any = false;
    for (int nth = 0;; nth++) {
      const Chr *c = find_chr(u, nth);
      if (!c) break;
      any = true;
      size_t n;
      if (read_print(*c, "[PACS]", &n)) continue;
      Sb s(s_text, sizeof(s_text));
      switch (u) {
        case CHR_SINK_PAC:
        case CHR_SRC_PAC:
          fmt_pac(s, "[PACS]", s_rd, n);
          if (u == CHR_SINK_PAC && g_conn.sink_pac_n < 2) {
            memcpy(g_conn.sink_pac[g_conn.sink_pac_n], s_rd, n);
            g_conn.sink_pac_len[g_conn.sink_pac_n] = n;
            g_conn.sink_pac_n++;
          }
          break;
        case CHR_SINK_LOC:
        case CHR_SRC_LOC:
          if (n >= 4) {
            s.f("[PACS]   %s audio locations 0x%08lx = ", u == CHR_SINK_LOC ? "Sink" : "Source", (unsigned long)le32(s_rd));
            fmt_locations(s, le32(s_rd));
            s.f("\n");
            if (u == CHR_SINK_LOC) {
              g_conn.sink_loc = le32(s_rd);
              g_conn.sink_loc_known = true;
            }
          } else s.f("[PACS]   (short)\n");
          break;
        case CHR_AVAIL_CTX:
        case CHR_SUPP_CTX:
          if (n >= 4) {
            if (u == CHR_AVAIL_CTX) g_conn.avail_ctx_sink = le16(s_rd);
            s.f("[PACS]   %s contexts: sink 0x%04x = ", u == CHR_AVAIL_CTX ? "Available" : "Supported", le16(s_rd));
            fmt_contexts(s, le16(s_rd));
            s.f("; source 0x%04x = ", le16(s_rd + 2));
            fmt_contexts(s, le16(s_rd + 2));
            s.f("\n");
          } else s.f("[PACS]   (short)\n");
          break;
      }
      print_sb(s);
    }
    if (!any) P("[PACS] characteristic 0x%04x %s not present\n", u, uuid16_name(u));
  }
}

void probe_others() {
  P("[CAS] Common Audio Service (0x1853): %s\n", has_svc(UUID_CAS) ? "present" : "absent");
  P("[CSIS] Coordinated Set Identification (0x1846): %s\n", has_svc(UUID_CSIS) ? "present" : "absent");
  size_t n;
  // Build 6: the key itself is never printed (until build 6 the log held it). An encrypted SIRK (type 0x00) is
  // decrypted with the link's key (CSIS 1.0.1 4.6 sdf, lea_csis.h); without a key the set member's partner is looked
  // for by name instead (lea_caps.h partner_plan).
  g_conn.sirk_state = (uint8_t)lcaps::Sirk::Absent;
  if (const Chr *c = find_chr(CHR_SIRK)) {
    int rc = (c->props & 0x02) ? gatt_read(c->val, s_rd, sizeof(s_rd), &n) : -1;
    if (rc == 0 && n >= 17) {
      if (s_rd[0] == 1) {
        memcpy(g_conn.sirk, s_rd + 1, 16);
        g_conn.sirk_known = true;
        g_conn.sirk_state = (uint8_t)lcaps::Sirk::Plain;
        P("[CSIS]   SIRK type 0x01 (plain text): read (17 bytes, value not logged)\n");
      } else if (s_rd[0] == 0) {
        struct ble_store_key_sec key;
        struct ble_store_value_sec val;
        memset(&key, 0, sizeof(key));
        memset(&val, 0, sizeof(val));
        key.peer_addr = g_conn.peer;
        refresh_sec();
        if (g_conn.encrypted && ble_store_read_peer_sec(&key, &val) == 0 && val.ltk_present) {
          lcsis::sirk_decrypt_le(val.ltk, s_rd + 1, g_conn.sirk);
          g_conn.sirk_known = true;
          g_conn.sirk_state = (uint8_t)lcaps::Sirk::Decrypted;
          P("[CSIS]   SIRK type 0x00 (encrypted): decrypted with this link's key (key size %u; values not logged)\n", val.key_size);
        } else {
          g_conn.sirk_state = (uint8_t)lcaps::Sirk::NoKey;
          P("[CSIS]   SIRK type 0x00 (encrypted): NOT decrypted - %s\n",
            g_conn.encrypted ? "no stored key for this device (pairing without bonding?)" : "the link is not encrypted");
        }
        memset(&val, 0, sizeof(val));
      } else {
        P("[CSIS]   SIRK type 0x%02x (reserved): not used\n", s_rd[0]);
      }
      memset(s_rd, 0, 17);
    } else if (!(c->props & 0x02)) {
      P("[CSIS]   SIRK not readable (props 0x%02x)\n", c->props);
    } else {
      print_err("[CSIS]", "read Set Identity Resolving Key", rc ? rc : BLE_HS_EBADDATA);
    }
  }
  if (const Chr *c = find_chr(CHR_SET_SIZE))
    if (read_print(*c, "[CSIS]", &n) == 0 && n >= 1) {
      g_conn.set_size = s_rd[0];
      P("[CSIS]   set size %u%s\n", s_rd[0], s_rd[0] > 2 ? " - the reader plays two members of a set at most" : "");
    }
  if (const Chr *c = find_chr(CHR_SET_RANK))
    if (read_print(*c, "[CSIS]", &n) == 0 && n >= 1) {
      g_conn.rank = s_rd[0];
      P("[CSIS]   set member rank %u\n", s_rd[0]);
    }
  if (const Chr *c = find_chr(CHR_SET_LOCK))
    if ((c->props & 0x02) && read_print(*c, "[CSIS]", &n) == 0 && n >= 1)
      P("[CSIS]   lock %u (%s)\n", s_rd[0], s_rd[0] == 1 ? "unlocked" : s_rd[0] == 2 ? "locked" : "?");

  P("[VCS] Volume Control Service (0x1844): %s\n", has_svc(UUID_VCS) ? "present" : "absent");
  if (const Chr *c = find_chr(CHR_VOL_STATE))
    if (read_print(*c, "[VCS]", &n) == 0 && n >= 3)
      P("[VCS]   volume %u/255 mute %u change counter %u\n", s_rd[0], s_rd[1], s_rd[2]);
  if (const Chr *c = find_chr(CHR_VOL_FLAGS))
    if (read_print(*c, "[VCS]", &n) == 0 && n >= 1) P("[VCS]   flags 0x%02x\n", s_rd[0]);

  P("[TMAS] Telephony and Media Audio Service (0x1855): %s\n", has_svc(UUID_TMAS) ? "present" : "absent");
  if (const Chr *c = find_chr(CHR_TMAP_ROLE))
    if (read_print(*c, "[TMAS]", &n) == 0 && n >= 2) {
      Sb s(s_text, sizeof(s_text));
      s.f("[TMAS]   TMAP role 0x%04x = ", le16(s_rd));
      fmt_tmap_role(s, le16(s_rd));
      s.f("\n");
      print_sb(s);
    }
  P("[GATT] also: BASS %s, HAS %s, GMAS %s, MICS %s, VOCS %s, AICS %s\n", has_svc(UUID_BASS) ? "yes" : "no",
    has_svc(UUID_HAS) ? "yes" : "no", has_svc(UUID_GMAS) ? "yes" : "no", has_svc(UUID_MICS) ? "yes" : "no",
    has_svc(UUID_VOCS) ? "yes" : "no", has_svc(UUID_AICS) ? "yes" : "no");
}
}  // namespace

// ---------------------------------------------------------------------------------------------
void gatt_init() {
  if (!s_eg) s_eg = xEventGroupCreate();
  // Reader (c.9): 2 x ~10 KB of discovery tables, used by tasks only: PSRAM, not the reader's internal RAM.
  if (!g_conns) g_conns = (Conn *)heap_caps_calloc(2, sizeof(Conn), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!g_conns) g_conns = (Conn *)calloc(2, sizeof(Conn));
}

uint16_t uuid16_of(const ble_uuid_any_t &u) { return u.u.type == BLE_UUID_TYPE_16 ? u.u16.value : 0; }

const Chr *find_chr(uint16_t u, int nth) {
  for (int i = 0; i < g_conn.nchr; i++)
    if (uuid16_of(g_conn.chr[i].uuid) == u && nth-- == 0) return &g_conn.chr[i];
  return nullptr;
}

const Chr *chr_by_val_in(int slot, uint16_t v) {
  if (slot < 0 || slot > 1) return nullptr;
  Conn &C = g_conns[slot];
  for (int i = 0; i < C.nchr; i++)
    if (C.chr[i].val == v) return &C.chr[i];
  return nullptr;
}

bool rc_is_security(int rc) { return needs_security(rc); }

const Chr *chr_by_val(uint16_t v) {
  for (int i = 0; i < g_conn.nchr; i++)
    if (g_conn.chr[i].val == v) return &g_conn.chr[i];
  return nullptr;
}

void print_err(const char *tag, const char *what, int rc) {
  if (rc > BLE_HS_ERR_ATT_BASE && rc < BLE_HS_ERR_ATT_BASE + 0x100)
    P("%s %s failed: ATT error 0x%02x %s\n", tag, what, rc - BLE_HS_ERR_ATT_BASE, att_err_name(rc - BLE_HS_ERR_ATT_BASE));
  else if (rc >= BLE_HS_ERR_HCI_BASE && rc < BLE_HS_ERR_HCI_BASE + 0x100)
    P("%s %s failed: HCI error 0x%02x\n", tag, what, rc - BLE_HS_ERR_HCI_BASE);
  else if (rc >= BLE_HS_ERR_SM_US_BASE && rc < BLE_HS_ERR_SM_US_BASE + 0x100)
    P("%s %s failed: SM error (ours) 0x%02x\n", tag, what, rc - BLE_HS_ERR_SM_US_BASE);
  else if (rc >= BLE_HS_ERR_SM_PEER_BASE && rc < BLE_HS_ERR_SM_PEER_BASE + 0x100)
    P("%s %s failed: SM error (peer) 0x%02x\n", tag, what, rc - BLE_HS_ERR_SM_PEER_BASE);
  else
    P("%s %s failed: NimBLE rc %d%s\n", tag, what, rc,
      rc == BLE_HS_ETIMEOUT ? " (timeout)" : rc == BLE_HS_ENOTCONN ? " (not connected)" : rc == BLE_HS_EBUSY ? " (busy)" : "");
}

// Reader (c.9.4): an ATT error that says the handle is wrong, on a connection whose description came from the cache.
volatile bool g_slot_cached[2] = {false, false};
volatile bool g_cache_suspect[2] = {false, false};
static int note_att(int rc, uint16_t h) {
  const int att = rc - BLE_HS_ERR_ATT_BASE;
  if (rc > BLE_HS_ERR_ATT_BASE && (att == BLE_ATT_ERR_INVALID_HANDLE || att == BLE_ATT_ERR_ATTR_NOT_FOUND) && g_cur >= 0 &&
      g_cur < 2 && g_slot_cached[g_cur] && !g_cache_suspect[g_cur]) {
    g_cache_suspect[g_cur] = true;
    P("[CACHE] %s bud: ATT 0x%02x on handle 0x%04x from the cached description: it will be read again\n", slot_name(g_cur),
      att, h);
  }
  return rc;
}
static int gatt_read_raw(uint16_t h, uint8_t *buf, size_t cap, size_t *len);
int gatt_read(uint16_t h, uint8_t *buf, size_t cap, size_t *len) { return note_att(gatt_read_raw(h, buf, cap, len), h); }
static int gatt_read_raw(uint16_t h, uint8_t *buf, size_t cap, size_t *len) {
  *len = 0;
  for (int attempt = 0; attempt < 2; attempt++) {
    if (!g_conn.up) return BLE_HS_ENOTCONN;
    op_begin();
    s_op_buf = buf;
    s_op_cap = cap;
    int rc = op_wait(ble_gattc_read_long(g_conn.handle, h, 0, read_cb, op_arg()), 10000);
    *len = s_op_len;
    if (rc == 0) return 0;
    refresh_sec();
    if (attempt == 0 && needs_security(rc) && !g_conn.encrypted) {
      if (!sec_allowed(g_cur)) {
        P("[SEC] %s bud: read of handle 0x%04x: ATT 0x%02x %s - the earbud wants a secure link for this; security is off for this"
          " connection (SEC OFF or vendor identity): STOP here\n", slot_name(g_cur), h, rc - BLE_HS_ERR_ATT_BASE,
          att_err_name(rc - BLE_HS_ERR_ATT_BASE));
        return rc;
      }
      P("[SEC] read of handle 0x%04x: ATT 0x%02x %s -> pairing, then retrying\n", h, rc - BLE_HS_ERR_ATT_BASE,
        att_err_name(rc - BLE_HS_ERR_ATT_BASE));
      if (conn_pair("insufficient security on read")) continue;
    }
    return rc;
  }
  return BLE_HS_EUNKNOWN;
}

// Read By Type over the whole handle range (one ATT request, no discovery needed): the first match's value.
int gatt_read_by_uuid16(uint16_t uuid16, uint8_t *buf, size_t cap, size_t *len) {
  *len = 0;
  if (!g_conn.up) return BLE_HS_ENOTCONN;
  ble_uuid16_t u = BLE_UUID16_INIT(0);
  u.value = uuid16;
  op_begin();
  s_op_buf = buf;
  s_op_cap = cap;
  int rc = op_wait(ble_gattc_read_by_uuid(g_conn.handle, 1, 0xFFFF, &u.u, read_cb, op_arg()), 5000);
  *len = s_op_len;
  return rc;
}

static int gatt_write_raw(uint16_t h, const uint8_t *data, size_t len);
int gatt_write(uint16_t h, const uint8_t *data, size_t len) { return note_att(gatt_write_raw(h, data, len), h); }
static int gatt_write_raw(uint16_t h, const uint8_t *data, size_t len) {
  for (int attempt = 0; attempt < 2; attempt++) {
    if (!g_conn.up) return BLE_HS_ENOTCONN;
    uint16_t mtu = ble_att_mtu(g_conn.handle);
    op_begin();
    int start;
    if (len + 3 <= mtu) {
      start = ble_gattc_write_flat(g_conn.handle, h, data, (uint16_t)len, write_cb, op_arg());
    } else {
      struct os_mbuf *om = ble_hs_mbuf_from_flat(data, (uint16_t)len);
      if (!om) return BLE_HS_ENOMEM;
      P("[GATT] write of %u bytes to 0x%04x exceeds MTU-3 (%u): using Write Long (prepare/execute)\n", (unsigned)len, h,
        mtu - 3);
      start = ble_gattc_write_long(g_conn.handle, h, 0, om, write_cb, op_arg());
    }
    int rc = op_wait(start, 10000);
    if (rc == 0) return 0;
    refresh_sec();
    if (attempt == 0 && needs_security(rc) && !g_conn.encrypted) {
      if (!sec_allowed(g_cur)) {
        P("[SEC] %s bud: write to handle 0x%04x: ATT 0x%02x %s - the earbud wants a secure link for this; security is off for this"
          " connection (SEC OFF or vendor identity): STOP here\n", slot_name(g_cur), h, rc - BLE_HS_ERR_ATT_BASE,
          att_err_name(rc - BLE_HS_ERR_ATT_BASE));
        return rc;
      }
      P("[SEC] write to handle 0x%04x: ATT 0x%02x %s -> pairing, then retrying\n", h, rc - BLE_HS_ERR_ATT_BASE,
        att_err_name(rc - BLE_HS_ERR_ATT_BASE));
      if (conn_pair("insufficient security on write")) continue;
    }
    return rc;
  }
  return BLE_HS_EUNKNOWN;
}

int gatt_subscribe(const Chr &c) {
  if (!c.cccd) return BLE_HS_ENOENT;
  uint8_t v[2] = {(uint8_t)((c.props & 0x10) ? 0x01 : (c.props & 0x20) ? 0x02 : 0x01), 0x00};
  return gatt_write(c.cccd, v, 2);
}

bool conn_pair(const char *why) {
  if (!g_conn.up) {
    P("[SEC] not connected\n");
    return false;
  }
  refresh_sec();
  if (g_conn.encrypted) {
    P("[SEC] already encrypted (authenticated %d, bonded %d, key size %u)\n", g_conn.authenticated, g_conn.bonded,
      g_conn.key_size);
    return true;
  }
  for (int attempt = 0; attempt < 2; attempt++) {
    bool known = peer_bonded(g_conn.peer);
    P("[SEC] %s: %s (Just Works, Secure Connections, bonding)\n", why,
      known ? "stored bond -> starting encryption" : "no stored bond -> starting pairing");
    xEventGroupClearBits(s_eg, BIT_ENC);
    s_enc_status = -1;
    int rc = ble_gap_security_initiate(g_conn.handle);
    if (rc && rc != BLE_HS_EALREADY) {
      print_err("[SEC]", "ble_gap_security_initiate", rc);
      return false;
    }
    bool got = wait_bits(BIT_ENC, 30000);
    refresh_sec();
    if (g_conn.encrypted) {
      P("[SEC] link encrypted: authenticated %d bonded %d key size %u\n", g_conn.authenticated, g_conn.bonded, g_conn.key_size);
      return true;
    }
    if (!g_conn.up) {
      P("[SEC] disconnected during pairing\n");
      return false;
    }
    if (!got) {
      P("[SEC] no encryption change within 30 s\n");
      return false;
    }
    if (known && attempt == 0 && s_enc_status != 0) {
      // Peer lost its half of the bond (typ. HCI 0x06 PIN or Key Missing): forget ours and pair fresh.
      P("[SEC] encryption with the stored bond failed (status %d): deleting our bond and pairing again\n", s_enc_status);
      ble_store_util_delete_peer(&g_conn.peer);
      continue;
    }
    print_err("[SEC]", "pairing", s_enc_status);
    return false;
  }
  return false;
}

void conn_on_enc(const Ev &e) {
  if (e.status == 0)
    P("[SEC] encryption change: OK (encrypted %d authenticated %d bonded %d key size %u)\n", g_conn.encrypted,
      g_conn.authenticated, g_conn.bonded, g_conn.key_size);
  else
    print_err("[SEC]", "encryption change", e.status);
}

void conn_on_disconnect(const Ev &e) {
  P("[CONN] (handle %u was the %s bud)\n", e.conn, g_conns[0].handle == e.conn ? "left" : g_conns[1].handle == e.conn ? "right" : "?");
  int r = e.status;
  if (r >= BLE_HS_ERR_HCI_BASE && r < BLE_HS_ERR_HCI_BASE + 0x100)
    P("[CONN] disconnected (handle %u): HCI reason 0x%02x%s\n", e.conn, r - BLE_HS_ERR_HCI_BASE,
      r - BLE_HS_ERR_HCI_BASE == 0x13 ? " remote user terminated" : r - BLE_HS_ERR_HCI_BASE == 0x16 ? " local host terminated"
      : r - BLE_HS_ERR_HCI_BASE == 0x08 ? " supervision timeout" : r - BLE_HS_ERR_HCI_BASE == 0x3E ? " failed to establish"
      : r - BLE_HS_ERR_HCI_BASE == 0x05 ? " authentication failure" : "");
  else
    P("[CONN] disconnected (handle %u): reason %d\n", e.conn, r);
  // Reader (c.9): no scan after a disconnect unless asked (the radio stays quiet; reconnecting is the manager's)
  if (g_lea_scan_after_disconnect && g_pending_connect < 0 && !g_conns[0].up && !g_conns[1].up) scan_start(true);
}

bool conn_connect(int idx, int slot, bool probe) {
  ble_addr_t a;
  char name[32];
  if (!scan_get(idx, &a, name, sizeof(name))) {
    P("[CONN] no device #%d (see L / LA)\n", idx);
    return false;
  }
  return conn_connect_addr(a, name, slot, probe, 0);
}

// ext: 0 = the device advertises legacy PDUs (NimBLE's LE Create Connection as before); 1 / 2 = it is connectable only
// through extended advertising on primary PHY 1M / Coded: NimBLE still drives the connection, and extscan.cpp turns its
// LE Create Connection into LE Extended Create Connection for this one address.
bool conn_peer_bonded(int slot) { return slot >= 0 && slot < 2 && g_conns[slot].up && peer_bonded(g_conns[slot].peer); }

bool conn_connect_addr(const ble_addr_t &a, const char *name, int slot, bool probe, int ext) {
  if (g_conns[slot].up) {
    P("[CONN] the %s slot is already connected (D first)\n", slot ? "right" : "left");
    return false;
  }
  for (int i = 0; i < 2; i++)
    if (g_conns[i].up && ble_addr_cmp(&g_conns[i].peer, &a) == 0) {
      P("[CONN] that device is already connected in the %s slot\n", i ? "right" : "left");
      return false;
    }
  scan_stop();
  g_cur = slot;
  s_connecting_slot = slot;
  memset((void *)&g_conn, 0, sizeof(g_conn));
  g_secreq_ms[slot] = 0;
  g_conn.link = -1;
  // An LE Audio identity, which may be paired: every connection, except one made through legacy advertising to a
  // device whose quirk entry says that is its other, unsecured identity (the Zen Air Plus's "BLE EF1100").
  g_slot_lea[slot] = ext != 0 || !(g_lea_quirk && g_lea_quirk->legacy_identity_unsecured);
  g_pair_fail[slot] = 0;
  g_connecting_slot = slot;
  ascs_reset();
  xEventGroupClearBits(s_eg, BIT_CONN | BIT_ENC | BIT_OP);
  s_conn_status = -1;
  char as[32];
  fmt_addr(as, a);
  P("[CONN] %s slot: connecting to %s \"%s\"%s (10 s timeout)\n", slot ? "right" : "left", as, name ? name : "",
    ext ? (ext == 2 ? " via LE Extended Create Connection (1M + Coded)" : " via LE Extended Create Connection (1M)") : "");
  // 50 ms interval (a whole number of 10 ms ISO intervals - E4 got 50 ms from the defaults), latency 0, 2.56 s timeout
  struct ble_gap_conn_params cp;
  memset(&cp, 0, sizeof(cp));
  cp.scan_itvl = 0x0010;
  cp.scan_window = 0x0010;
  cp.itvl_min = ACL_ITVL_125;
  cp.itvl_max = ACL_ITVL_125;
  cp.latency = 0;
  cp.supervision_timeout = ACL_TIMEOUT_10MS;
  cp.min_ce_len = 0;
  cp.max_ce_len = 0;
  if (ext) xscan_arm_connect(a, ext == 2);
  int rc = ble_gap_connect(own_addr_type(), &a, 10000, &cp, gap_cb, nullptr);
  if (rc) {
    xscan_disarm_connect();
    print_err("[CONN]", "ble_gap_connect", rc);
    g_connecting_slot = -1;
    scan_start(true);
    return false;
  }
  wait_bits(BIT_CONN, 12000);
  if (ext) xscan_connect_report();
  if (!g_conn.up) {
    if (s_conn_status == -1) ble_gap_conn_cancel();
    xscan_disarm_connect();
    print_err("[CONN]", "connect", s_conn_status == -1 ? BLE_HS_ETIMEOUT : s_conn_status);
    g_connecting_slot = -1;
    scan_start(true);
    return false;
  }
  // controller link of this connection: the one whose index is the connection handle if present, else the llc
  // environment that is not the other slot's
  pump_for(50);
  {
    int other = g_conns[slot ^ 1].up ? g_conns[slot ^ 1].link : -1;
    if (llcp_link_present(g_conn.handle) && (int)g_conn.handle != other) g_conn.link = g_conn.handle;
    for (int i = 0; i < 10 && g_conn.link < 0; i++)
      if (llcp_link_present(i) && i != other) g_conn.link = i;
    P("[CONN] %s slot: controller link %d (handle %u)\n", slot_name(slot), g_conn.link, g_conn.handle);
  }
  struct ble_gap_conn_desc d;
  if (ble_gap_conn_find(g_conn.handle, &d) == 0) {
    g_conn.peer = d.peer_id_addr;
    char ia[32], oa[32];
    fmt_addr(ia, d.peer_id_addr);
    fmt_addr(oa, d.our_ota_addr);
    P("[CONN] connected: handle %u, peer identity %s, our address %s, interval %.2f ms latency %u timeout %u ms\n",
      g_conn.handle, ia, oa, d.conn_itvl * 1.25, d.conn_latency, d.supervision_timeout * 10);
  } else {
    g_conn.peer = a;
    P("[CONN] connected: handle %u\n", g_conn.handle);
  }
  g_connecting_slot = -1;
  if (probe) probe_all();
  return true;
}

bool conn_params(uint16_t *itvl, uint16_t *latency, uint16_t *timeout, bool *encrypted) {
  struct ble_gap_conn_desc d;
  if (!g_conn.up || ble_gap_conn_find(g_conn.handle, &d) != 0) return false;
  if (itvl) *itvl = d.conn_itvl;
  if (latency) *latency = d.conn_latency;
  if (timeout) *timeout = d.supervision_timeout;
  if (encrypted) *encrypted = d.sec_state.encrypted;
  return true;
}

void conn_disconnect() {
  if (!g_conn.up) {
    P("[CONN] not connected\n");
    return;
  }
  int rc = ble_gap_terminate(g_conn.handle, BLE_ERR_REM_USER_CONN_TERM);
  P("[CONN] disconnect requested (rc=%d)\n", rc);
}

void probe_all() {
  if (!g_conn.up) {
    P("[PROBE] not connected\n");
    return;
  }
  uint32_t t0 = millis();
  P("[PROBE] ---- %s bud: begin ----\n", slot_name(g_cur));
  op_begin();
  int rc = op_wait(ble_gattc_exchange_mtu(g_conn.handle, mtu_cb, op_arg()), 10000);
  if (rc && rc != BLE_HS_EALREADY) print_err("[CONN]", "MTU exchange", rc);
  P("[CONN] ATT MTU %u (asked for 247)\n", ble_att_mtu(g_conn.handle));
  if (!g_conn.up) return;

  if (peer_bonded(g_conn.peer)) {
    if (sec_allowed(g_cur)) {
      if (!g_conn.encrypted) conn_pair("bond stored for this peer");
    } else {
      P("[SEC] a bond is stored for this peer, but security is off for this connection - staying unencrypted (F clears bonds)\n");
    }
  }

  ascs_reset();
  g_conn.sink_pac_n = 0;
  g_conn.sink_loc_known = false;
  g_conn.sirk_known = false;
  g_conn.rank = 0;
  rc = discover();
  if (rc) {
    print_err("[GATT]", "service discovery", rc);
    if (!g_conn.up) return;
  }
  print_gatt();
  if (!g_conn.up) return;
  probe_dis();
  if (!g_conn.up) return;
  probe_pacs();
  if (!g_conn.up) return;
  ascs_probe();
  if (!g_conn.up) return;
  probe_others();
  refresh_sec();
  {
    // Build 6: the one line that says how this device will be played, or why not (lea_caps.h verdict)
    PacRecord recs[8];
    int nrec = 0;
    for (int i = 0; i < g_conn.sink_pac_n; i++) {
      int declared;
      bool bad;
      nrec += parse_pac(g_conn.sink_pac[i], g_conn.sink_pac_len[i], recs + nrec, 8 - nrec, &declared, &bad);
    }
    const lsel::CfgChoice cc = lsel::choose_config(recs, nrec, cis_octets());
    char line[240];
    lcaps::verdict(line, sizeof(line),
                   lcaps::VerdictIn{ascs_sink_count(g_cur), ascs_has_cp(g_cur), (int)cc.why, lsel::cfg_why_text(cc.why),
                                    g_lea_quirk && g_lea_quirk->config_without_pac, g_conn.sink_loc, g_conn.sink_loc_known,
                                    g_conn.rank, g_conn.set_size, vcs_absent() ? false : find_chr(CHR_VOL_STATE) != nullptr});
    P("[PROBE] VERDICT: %s\n", line);
  }
  P("[PROBE] ---- %s bud: done in %lu ms ---- (encrypted %d bonded %d)\n", slot_name(g_cur), (unsigned long)(millis() - t0),
    g_conn.encrypted, g_conn.bonded);
  g_slot_cached[g_cur] = false;
  g_cache_suspect[g_cur] = false;
  // c.9.5: written as soon as this bud's probe is done, whatever happens next; a bond in the store is what counts (c.9.4
  // asked the link's own bonded flag, which an encryption the host did not see end leaves at 0).
  if (g_conn.up && g_conn.encrypted && peer_bonded(g_conn.peer))
    gatt_cache_save(g_cur);
  else
    P("[CACHE] %s bud: not written (%s)\n", slot_name(g_cur),
      !g_conn.up ? "disconnected" : !g_conn.encrypted ? "link not encrypted" : "no bond stored for it");
}

// Build 6 (LEA CONNECT n): what a connected device has over GATT, without pairing, reading no value: its services
// and characteristics, and whether ASCS and PACS are among them. For devices that advertise no LE Audio service to
// an unbonded central: do they have it once connected?
void probe_services() {
  if (!g_conn.up) {
    P("[CONNECT] not connected\n");
    return;
  }
  op_begin();
  int rc = op_wait(ble_gattc_exchange_mtu(g_conn.handle, mtu_cb, op_arg()), 10000);
  if (rc && rc != BLE_HS_EALREADY) print_err("[CONN]", "MTU exchange", rc);
  if (!g_conn.up) return;
  rc = discover();
  if (rc) print_err("[GATT]", "service discovery", rc);
  print_gatt();
  int sinks = 0;
  while (find_chr(CHR_SINK_ASE, sinks)) sinks++;
  P("[CONNECT] RESULT over GATT (not paired, no value read): ASCS %s, PACS %s, CAS %s, CSIS %s, VCS %s, TMAS %s; %d Sink ASE"
    " characteristic(s), ASE Control Point %s\n",
    has_svc(UUID_ASCS) ? "PRESENT" : "absent", has_svc(UUID_PACS) ? "PRESENT" : "absent", has_svc(UUID_CAS) ? "present" : "absent",
    has_svc(UUID_CSIS) ? "present" : "absent", has_svc(UUID_VCS) ? "present" : "absent", has_svc(UUID_TMAS) ? "present" : "absent",
    sinks, find_chr(CHR_ASE_CP) ? "present" : "absent");
  if (!g_conn.nsvc)
    P("[CONNECT] no service was listed%s\n", g_conn.up ? " (the device may list them only to a paired central)" : ": it disconnected");
  else if (!has_svc(UUID_ASCS) || !has_svc(UUID_PACS))
    P("[CONNECT] this device shows no LE Audio sink to an unpaired central over LE (it may need pairing first, or pairing"
      " over Bluetooth Classic, which this chip does not have)\n");
}

// ---------------------------------------------------------------------------------------------
// Reader (c.9.4): the GATT cache. A bonded bud's full description (services, characteristics, descriptors) and what the
// probe read once (PACs, locations, SIRK, rank, contexts, the GATT Database Hash) go to the SD card after a full probe;
// a later connection loads them and only subscribes and reads the ASE states (probe_cached). A Database Hash that
// differs, a rank that differs, or an ATT "invalid handle" / "attribute not found" on a cached handle drops the file
// and the description is read again (manager.cpp configure()).
namespace {
constexpr uint16_t kChrDbHash = 0x2B2A;
struct CacheExtras {
  uint8_t sink_pac[2][512];
  uint16_t sink_pac_len[2];
  int32_t sink_pac_n;
  uint32_t sink_loc;
  uint8_t sirk[16];
  uint16_t avail_ctx_sink;
  uint8_t sink_loc_known, sirk_known, rank, db_hash_known;
  uint8_t db_hash[16];
};
uint8_t s_dbhash[2][16];
bool s_dbhash_known[2];

void cache_path(char *out, size_t n, const ble_addr_t &a) {
  snprintf(out, n, "/.crosspoint/lea/%02x%02x%02x%02x%02x%02x.gatt", a.val[5], a.val[4], a.val[3], a.val[2], a.val[1],
           a.val[0]);
}

uint32_t cache_layout() {
  return gcache::layoutWord(sizeof(Svc), sizeof(Chr), sizeof(Dsc), sizeof(CacheExtras) % 251);
}

// The GATT Database Hash (GATT service), if the bud has one: read once in the full probe, compared in the cached one.
bool read_db_hash(uint8_t out[16]) {
  const Chr *c = find_chr(kChrDbHash);
  if (!c) return false;
  size_t n = 0;
  return gatt_read(c->val, out, 16, &n) == 0 && n >= 16;
}
}  // namespace

void gatt_cache_save(int slot) {
  Conn &c = g_conns[slot];
  if (c.nsvc <= 0) return;
  s_dbhash_known[slot] = read_db_hash(s_dbhash[slot]);
  auto *x = static_cast<CacheExtras *>(heap_caps_calloc(1, sizeof(CacheExtras), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!x) return;
  memcpy(x->sink_pac, c.sink_pac, sizeof(x->sink_pac));
  for (int i = 0; i < 2; i++) x->sink_pac_len[i] = (uint16_t)c.sink_pac_len[i];
  x->sink_pac_n = c.sink_pac_n;
  x->sink_loc = c.sink_loc;
  memcpy(x->sirk, c.sirk, 16);
  x->avail_ctx_sink = c.avail_ctx_sink;
  x->sink_loc_known = c.sink_loc_known;
  x->sirk_known = c.sirk_known;
  x->rank = c.rank;
  x->db_hash_known = s_dbhash_known[slot];
  memcpy(x->db_hash, s_dbhash[slot], 16);
  const gcache::Section sec[4] = {{c.svc, (uint32_t)(c.nsvc * sizeof(Svc))},
                                  {c.chr, (uint32_t)(c.nchr * sizeof(Chr))},
                                  {c.dsc, (uint32_t)(c.ndsc * sizeof(Dsc))},
                                  {x, (uint32_t)sizeof(CacheExtras)}};
  const size_t need = gcache::packedSize(sec, 4);
  auto *buf = static_cast<uint8_t *>(heap_caps_malloc(need, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  size_t n = buf ? gcache::pack(buf, need, c.peer.val, c.peer.type, cache_layout(), sec, 4) : 0;
  bool ok = false;
  if (n) {
    char path[48];
    cache_path(path, sizeof(path), c.peer);
    Storage.mkdir("/.crosspoint");
    Storage.mkdir("/.crosspoint/lea");
    HalFile f = Storage.open(path, O_WRONLY | O_CREAT | O_TRUNC);
    ok = f && f.write(buf, n) == n;
    if (f) f.close();  // CrossFade: this tree's HalFile asserts when a file that never opened is closed
  }
  P("[CACHE] %s bud: %s (%d services, %d characteristics, %d descriptors, %u bytes%s)\n", slot_name(slot),
    ok ? "written to the SD card" : "NOT written (SD card)", c.nsvc, c.nchr, c.ndsc, (unsigned)n,
    s_dbhash_known[slot] ? ", with its Database Hash" : ", no Database Hash");
  heap_caps_free(buf);
  heap_caps_free(x);
}

void gatt_cache_drop(int slot, const char *why) {
  char path[48];
  cache_path(path, sizeof(path), g_conns[slot].peer);
  if (Storage.exists(path)) Storage.remove(path);
  g_slot_cached[slot] = false;
  g_cache_suspect[slot] = false;
  P("[CACHE] %s bud: dropped (%s); its description is read again\n", slot_name(slot), why);
}

// Fills g_conns[slot] from the cache file; false (and nothing changed) if there is none or it does not check out.
bool gatt_cache_load(int slot) {
  Conn &c = g_conns[slot];
  char path[48];
  cache_path(path, sizeof(path), c.peer);
  if (!Storage.exists(path)) {
    P("[CACHE] %s bud: miss (nothing stored for this bud yet)\n", slot_name(slot));
    return false;
  }
  HalFile f = Storage.open(path, O_RDONLY);
  if (!f) {
    P("[CACHE] %s bud: miss (the file does not open)\n", slot_name(slot));
    return false;
  }
  const uint64_t size = f.fileSize64();
  if (size < sizeof(gcache::Header) || size > 64 * 1024) {
    f.close();
    P("[CACHE] %s bud: miss (file size %lu)\n", slot_name(slot), (unsigned long)size);
    return false;
  }
  auto *buf = static_cast<uint8_t *>(heap_caps_malloc((size_t)size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  const bool read = buf && f.read(buf, (size_t)size) == (int)size;
  f.close();
  gcache::Check ck = read ? gcache::check(buf, (size_t)size, c.peer.val, cache_layout(), 4) : gcache::Check::Short;
  uint32_t ls = 0, lc = 0, ld = 0, lx = 0;
  const uint8_t *ps = nullptr, *pc = nullptr, *pd = nullptr, *px = nullptr;
  if (ck == gcache::Check::Ok) {
    ps = gcache::section(buf, 0, &ls);
    pc = gcache::section(buf, 1, &lc);
    pd = gcache::section(buf, 2, &ld);
    px = gcache::section(buf, 3, &lx);
    if (ls % sizeof(Svc) || lc % sizeof(Chr) || ld % sizeof(Dsc) || lx != sizeof(CacheExtras) || ls == 0 ||
        ls / sizeof(Svc) > MAX_SVC || lc / sizeof(Chr) > MAX_CHR || ld / sizeof(Dsc) > MAX_DSC)
      ck = gcache::Check::Sections;
  }
  if (ck != gcache::Check::Ok) {
    P("[CACHE] %s bud: miss (file %s)\n", slot_name(slot), gcache::checkName(ck));
    heap_caps_free(buf);
    return false;
  }
  c.nsvc = (int)(ls / sizeof(Svc));
  c.nchr = (int)(lc / sizeof(Chr));
  c.ndsc = (int)(ld / sizeof(Dsc));
  memcpy(c.svc, ps, ls);
  memcpy(c.chr, pc, lc);
  memcpy(c.dsc, pd, ld);
  CacheExtras x;
  memcpy(&x, px, sizeof(x));
  memcpy(c.sink_pac, x.sink_pac, sizeof(c.sink_pac));
  for (int i = 0; i < 2; i++) c.sink_pac_len[i] = x.sink_pac_len[i];
  c.sink_pac_n = x.sink_pac_n;
  c.sink_loc = x.sink_loc;
  c.sink_loc_known = x.sink_loc_known;
  memcpy(c.sirk, x.sirk, 16);
  c.sirk_known = x.sirk_known;
  if (!c.rank) c.rank = x.rank;
  c.avail_ctx_sink = x.avail_ctx_sink;
  s_dbhash_known[slot] = x.db_hash_known;
  memcpy(s_dbhash[slot], x.db_hash, 16);
  heap_caps_free(buf);
  g_slot_cached[slot] = true;
  g_cache_suspect[slot] = false;
  return true;
}

// Reader (c.9.4): probe_all() from the cache: MTU and security as there, the Database Hash checked, then only the ASE
// subscriptions and states (ascs_probe). False: no usable cache (the caller probes in full).
bool probe_cached() {
  if (!g_conn.up) return false;
  const int slot = g_cur;
  const uint8_t rank_read = g_conn.rank;  // read by lea_connect before anything else, if it could
  uint32_t t0 = millis();
  if (!gatt_cache_load(slot)) return false;
  if (rank_read && g_conn.rank && rank_read != g_conn.rank) {
    gatt_cache_drop(slot, "the bud reports another set rank than the cached one");
    g_conn.nsvc = g_conn.nchr = g_conn.ndsc = 0;
    g_conn.rank = rank_read;
    return false;
  }
  P("[CACHE] %s bud: hit (%d services, %d characteristics)\n", slot_name(slot), g_conn.nsvc, g_conn.nchr);
  P("[PROBE] ---- %s bud: GATT description from the cache ----\n", slot_name(slot));
  op_begin();
  int rc = op_wait(ble_gattc_exchange_mtu(g_conn.handle, mtu_cb, op_arg()), 10000);
  if (rc && rc != BLE_HS_EALREADY) print_err("[CONN]", "MTU exchange", rc);
  if (!g_conn.up) return false;
  if (peer_bonded(g_conn.peer) && sec_allowed(slot) && !g_conn.encrypted) conn_pair("bond stored for this peer");
  if (!g_conn.up) return false;
  if (s_dbhash_known[slot]) {
    uint8_t h[16];
    size_t n = 0;
    rc = gatt_read_by_uuid16(kChrDbHash, h, sizeof(h), &n);
    if (rc == 0 && n >= 16 && memcmp(h, s_dbhash[slot], 16) != 0) {
      gatt_cache_drop(slot, "its GATT Database Hash changed");
      g_conn.nsvc = g_conn.nchr = g_conn.ndsc = 0;
      return false;
    }
    if (rc) print_err("[CACHE]", "Database Hash read (going on with the cache)", rc);
  }
  ascs_reset();
  ascs_probe();
  refresh_sec();
  P("[PROBE] ---- %s bud: from the cache in %lu ms ---- (encrypted %d bonded %d)\n", slot_name(slot),
    (unsigned long)(millis() - t0), g_conn.encrypted, g_conn.bonded);
  return g_conn.up && !g_cache_suspect[slot];
}

// Build A: the ACL event's scheduler reservation must leave room for the CIS event inside each 10 ms. NimBLE asks for
// the maximum data length on every connection; at 1M with 251-octet packets both ways the reservation is ~8.8 ms.
// If it does not fit: ACL to LE 2M and our TX data length to 27 octets / 328 us, then measure again.
bool acl_shrink() {
  if (!g_conn.up) {
    P("[ACL] not connected\n");
    return false;
  }
  int link = g_conn.link;
  uint32_t dur0 = llcp_acl_duration_min(link);
  int ph0 = g_acl_phy_events, dl0 = g_acl_dl_events;
  int rc = ble_gap_set_prefered_le_phy(g_conn.handle, BLE_GAP_LE_PHY_2M_MASK, BLE_GAP_LE_PHY_2M_MASK, 0);
  P("[ACL] %s: ble_gap_set_prefered_le_phy(2M) rc=%d\n", slot_name(g_cur), rc);
  uint32_t t0 = millis();
  while (rc == 0 && g_acl_phy_events == ph0 && millis() - t0 < 5000 && g_conn.up) pump_for(50);
  rc = ble_gap_set_data_len(g_conn.handle, 27, 328);
  P("[ACL] %s: ble_gap_set_data_len(27, 328) rc=%d\n", slot_name(g_cur), rc);
  t0 = millis();
  while (rc == 0 && g_acl_dl_events == dl0 && millis() - t0 < 3000 && g_conn.up) pump_for(50);
  pump_for(300);
  uint32_t dur = llcp_acl_duration_min(link);
  P("[ACL] %s: PHY tx %d rx %d, ACL event reservation %.1f us -> %.1f us\n", slot_name(g_cur), g_acl_phy_tx, g_acl_phy_rx, dur0 / 2.0,
    dur / 2.0);
  return g_conn.up;
}

// Reader (c.9.4) fast connection: the same shrink split in two, so the right ACL's PHY update and data length change run
// while the link is encrypted and set up. start: both requests out at once; finish: wait (bounded) for both and report.
static int s_shrink_ph0 = 0, s_shrink_dl0 = 0, s_shrink_link = -1;
static uint32_t s_shrink_dur0 = 0;
static bool s_shrink_pending = false;
bool acl_shrink_start() {
  if (!g_conn.up) return false;
  s_shrink_link = g_conn.link;
  s_shrink_dur0 = llcp_acl_duration_min(s_shrink_link);
  s_shrink_ph0 = g_acl_phy_events;
  s_shrink_dl0 = g_acl_dl_events;
  int rc1 = ble_gap_set_prefered_le_phy(g_conn.handle, BLE_GAP_LE_PHY_2M_MASK, BLE_GAP_LE_PHY_2M_MASK, 0);
  int rc2 = ble_gap_set_data_len(g_conn.handle, 27, 328);
  P("[ACL] %s: 2M and a 27-octet TX data length asked at once (rc %d / %d), finished while the link is set up\n",
    slot_name(g_cur), rc1, rc2);
  s_shrink_pending = rc1 == 0 || rc2 == 0;
  return s_shrink_pending;
}
bool acl_shrink_finish() {
  if (!s_shrink_pending) return g_conn.up;
  s_shrink_pending = false;
  uint32_t t0 = millis();
  while ((g_acl_phy_events == s_shrink_ph0 || g_acl_dl_events == s_shrink_dl0) && millis() - t0 < 5000 && g_conn.up)
    pump_for(50);
  pump_for(100);
  P("[ACL] %s: PHY tx %d rx %d, ACL event reservation %.1f us -> %.1f us (waited %lu ms more)\n", slot_name(g_cur),
    g_acl_phy_tx, g_acl_phy_rx, s_shrink_dur0 / 2.0, llcp_acl_duration_min(s_shrink_link) / 2.0,
    (unsigned long)(millis() - t0));
  return g_conn.up;
}

bool acl_fit_for_cis() {
  if (!g_conn.up) {
    P("[ACL] not connected\n");
    return false;
  }
  int link = g_conn.link;
  uint32_t need = 0, limit = 0;
  uint32_t dur = llcp_acl_duration_min(link);
  bool fits = cis_acl_fits(dur, &need, &limit);
  P("[ACL] ACL event reservation %.1f us -> earliest CIS offset %lu us, latest %lu us: %s\n", dur / 2.0, (unsigned long)need,
    (unsigned long)limit, fits ? "fits" : "does NOT fit - asking for LE 2M and a 27-octet TX data length on the ACL");
  if (fits) return true;
  int ph0 = g_acl_phy_events, dl0 = g_acl_dl_events;
  int rc = ble_gap_set_prefered_le_phy(g_conn.handle, BLE_GAP_LE_PHY_2M_MASK, BLE_GAP_LE_PHY_2M_MASK, 0);
  P("[ACL] ble_gap_set_prefered_le_phy(2M) rc=%d\n", rc);
  uint32_t t0 = millis();
  while (rc == 0 && g_acl_phy_events == ph0 && millis() - t0 < 5000 && g_conn.up) pump_for(50);
  rc = ble_gap_set_data_len(g_conn.handle, 27, 328);
  P("[ACL] ble_gap_set_data_len(27, 328) rc=%d\n", rc);
  t0 = millis();
  while (rc == 0 && g_acl_dl_events == dl0 && millis() - t0 < 3000 && g_conn.up) pump_for(50);
  pump_for(300);
  dur = llcp_acl_duration_min(link);
  fits = cis_acl_fits(dur, &need, &limit);
  P("[ACL] now: PHY tx %d rx %d, reservation %.1f us -> earliest CIS offset %lu us (latest %lu): %s\n", g_acl_phy_tx, g_acl_phy_rx,
    dur / 2.0, (unsigned long)need, (unsigned long)limit, fits ? "fits" : "STILL does not fit");
  return fits;
}

#endif  // CROSSFADE_AUDIO && CROSSFADE_AUDIO_LE
