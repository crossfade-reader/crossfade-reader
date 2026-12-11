// Scanning (E4): active 30 s windows, every advertiser printed once per window (and again when its
// payload changes), LE Audio indicators highlighted, candidates marked.
// Build B: remembers each advertiser's CSIS RSI (AD type 0x2E) and 128-bit UUID; once the left bud's SIRK is known
// (scan_set_sirk) every RSI is checked against it (CSIS 1.0.1 4.9 sih), and scan_find_right picks the second set member.
#include "../audio/AudioConfig.h"

#if CROSSFADE_AUDIO && CROSSFADE_AUDIO_LE

#include "app.h"
#include "cis_pure.h"

namespace {
struct Dev {
  ble_addr_t addr;
  char name[32];
  int8_t rssi;
  uint8_t last_adv_type;
  bool connectable;
  bool cand;
  uint32_t lea;
  uint16_t appearance;
  uint32_t hash_adv, hash_rsp;  // last printed payload hash this window (0 = not printed)
  uint32_t seen_ms;
  bool has_rsi, rsi_match;
  uint8_t rsi[6];
  bool has_u128;
  uint8_t u128[16];
};
uint8_t s_sirk[16];
bool s_sirk_set = false;
const int MAX_DEV = 128;
Dev (&s_dev)[MAX_DEV] = lea_psram<Dev[MAX_DEV]>();  // Reader (c.9): PSRAM
int s_ndev = 0;
bool s_repeat = true;
volatile bool s_active = false;
int s_window = 0;
int s_window_new = 0;
uint32_t s_window_reports = 0;
char (&s_line)[4096] = lea_psram<char[4096]>();  // Reader (c.9): PSRAM

uint32_t fnv(uint8_t t, const uint8_t *p, size_t n) {
  uint32_t h = 2166136261u ^ t;
  for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 16777619u;
  return h ? h : 1;
}

int find_or_add(const ble_addr_t &a) {
  for (int i = 0; i < s_ndev; i++)
    if (ble_addr_cmp(&s_dev[i].addr, &a) == 0) return i;
  if (s_ndev >= MAX_DEV) {
    // Table full: recycle the oldest non-candidate entry.
    int old = -1;
    for (int i = 0; i < s_ndev; i++)
      if (!s_dev[i].cand && (old < 0 || s_dev[i].seen_ms < s_dev[old].seen_ms)) old = i;
    if (old < 0) return -1;
    memset(&s_dev[old], 0, sizeof(Dev));
    s_dev[old].addr = a;
    return old;
  }
  memset(&s_dev[s_ndev], 0, sizeof(Dev));
  s_dev[s_ndev].addr = a;
  return s_ndev++;
}

const char *adv_type_name(uint8_t t) {
  switch (t) {
    case 0: return "ADV_IND";
    case 1: return "ADV_DIRECT_IND";
    case 2: return "ADV_SCAN_IND";
    case 3: return "ADV_NONCONN_IND";
    case 4: return "SCAN_RSP";
  }
  return "?";
}

int disc_cb(struct ble_gap_event *event, void *) {
  Ev e;
  switch (event->type) {
    case BLE_GAP_EVENT_DISC: {
      const ble_gap_disc_desc &d = event->disc;
      e.type = EV_ADV;
      e.adv_type = d.event_type;
      e.rssi = d.rssi;
      e.addr = d.addr;
      e.len = d.length_data > sizeof(e.data) ? sizeof(e.data) : d.length_data;
      memcpy(e.data, d.data, e.len);
      ev_post(e);
      return 0;
    }
    case BLE_GAP_EVENT_DISC_COMPLETE:
      e.type = EV_DISC_DONE;
      e.status = event->disc_complete.reason;
      e.len = 0;
      ev_post(e);
      return 0;
  }
  return 0;
}
}  // namespace

volatile int g_pending_connect = -1;
bool g_auto_connect = false;

uint8_t own_addr_type() {
  // Reader (c.9): by default connect from the public address, which is the identity NimBLE gives the buds when pairing,
  // so a bond made in one session is recognised after a restart (Build B used a random static address, new each boot:
  // ADDR RANDOM brings that back).
  if (g_lea_own_addr == 0 && ble_hs_id_copy_addr(BLE_ADDR_PUBLIC, nullptr, nullptr) == 0) return BLE_OWN_ADDR_PUBLIC;
  uint8_t t = BLE_OWN_ADDR_PUBLIC;
  if (ble_hs_id_infer_auto(0, &t) != 0) t = BLE_OWN_ADDR_PUBLIC;
  return t;
}

bool scan_active() { return s_active; }

void scan_start(bool repeat) {
  s_repeat = repeat;
  if (s_active) ble_gap_disc_cancel();
  for (int i = 0; i < s_ndev; i++) s_dev[i].hash_adv = s_dev[i].hash_rsp = 0;
  s_window++;
  s_window_new = 0;
  s_window_reports = 0;
  struct ble_gap_disc_params p;
  memset(&p, 0, sizeof(p));
  p.itvl = 0x50;    // 50 ms
  p.window = 0x30;  // 30 ms
  p.filter_policy = 0;
  p.limited = 0;
  p.passive = 0;    // active: ask for scan responses (names often live there)
  p.filter_duplicates = 0;
  int rc = ble_gap_disc(own_addr_type(), 30000, &p, disc_cb, nullptr);
  if (rc == 0) {
    s_active = true;
    P("[SCAN] window %d started (active, 30 s, interval 50 ms / window 30 ms, legacy advertising PDUs only)%s\n", s_window,
      g_auto_connect ? " - auto-connect armed" : "");
  } else {
    s_active = false;
    P("[SCAN] ble_gap_disc failed rc=%d\n", rc);
  }
}

void scan_stop() {
  s_repeat = false;
  if (s_active) {
    ble_gap_disc_cancel();
    s_active = false;
    P("[SCAN] stopped\n");
  }
}

// For other tasks (no printing): stop scanning and do not restart.
void scan_stop_quiet() {
  s_repeat = false;
  if (s_active) {
    ble_gap_disc_cancel();
    s_active = false;
  }
}

void scan_on_done(int reason) {
  s_active = false;
  int cands = 0;
  for (int i = 0; i < s_ndev; i++) cands += s_dev[i].cand;
  P("[SCAN] window %d done (reason %d): %lu reports, %d new advertisers, %d known, %d candidate(s)\n", s_window, reason,
    (unsigned long)s_window_reports, s_window_new, s_ndev, cands);
  if (s_repeat && g_pending_connect < 0) scan_start(true);
}

void scan_on_adv(const Ev &e) {
  s_window_reports++;
  int i = find_or_add(e.addr);
  if (i < 0) return;
  Dev &d = s_dev[i];
  bool fresh = d.seen_ms == 0;
  if (fresh) s_window_new++;
  d.seen_ms = millis();
  d.rssi = e.rssi;
  d.last_adv_type = e.adv_type;
  if (e.adv_type == 0 || e.adv_type == 1) d.connectable = true;

  AdvInfo a;
  parse_adv(e.data, e.len, &a);
  if (a.has_name && (a.name_complete || !d.name[0])) {
    strncpy(d.name, a.name, sizeof(d.name) - 1);
    d.name[sizeof(d.name) - 1] = 0;
  }
  if (a.has_appearance) d.appearance = a.appearance;
  d.lea |= a.lea;
  if (a.n_uuid128 > 0) {
    d.has_u128 = true;
    memcpy(d.u128, a.uuid128[0], 16);
  }
  bool rsi_new = false;
  if (a.has_rsi) {
    rsi_new = !d.has_rsi || memcmp(d.rsi, a.rsi, 6) != 0;
    d.has_rsi = true;
    memcpy(d.rsi, a.rsi, 6);
    if (s_sirk_set) d.rsi_match = csis_rsi_resolves(s_sirk, d.rsi);
  }
  bool was_cand = d.cand;
  d.cand = name_is_candidate(d.name) || (d.lea & (LEA_ASCS | LEA_PACS | LEA_CAS));

  uint32_t h = fnv(e.adv_type, e.data, e.len);
  uint32_t &slot = e.adv_type == 4 ? d.hash_rsp : d.hash_adv;
  if (slot != h || (d.cand && !was_cand) || rsi_new) {
    slot = h;
    char as[32];
    fmt_addr(as, e.addr);
    Sb s(s_line, sizeof(s_line));
    s.f("[SCAN] #%d %s rssi %d %s len %u", i, as, e.rssi, adv_type_name(e.adv_type), e.len);
    if (d.name[0]) s.f(" name \"%s\"", d.name);
    if (d.lea) {
      s.f(" LE-AUDIO: ");
      fmt_lea_bits(s, d.lea);
    }
    if (d.cand) s.f("  *** CANDIDATE ***");
    if (d.has_rsi && s_sirk_set) s.f("  RSI %s the left bud's SIRK", d.rsi_match ? "RESOLVES with" : "does not resolve with");
    s.f("\n");
    if (e.len) {
      s.f("[SCAN]   raw: ");
      s.hex(e.data, e.len, 0);
      s.f("\n");
    }
    fmt_adv(s, a);
    print_sb(s);
  }

  if (g_auto_connect && d.connectable && (d.lea & (LEA_ASCS | LEA_PACS | LEA_CAS)) && g_pending_connect < 0) {
    g_auto_connect = false;
    g_pending_connect = i;
    P("[SCAN] auto-connect: #%d is a connectable ASCS/PACS/CAS advertiser\n", i);
  }
}

void scan_list(bool all) {
  int shown = 0;
  P("[LIST] %s (index for `C <index>`):\n", all ? "all advertisers" : "candidates");
  uint32_t now = millis();
  for (int i = 0; i < s_ndev; i++) {
    const Dev &d = s_dev[i];
    if (!all && !d.cand) continue;
    char as[32];
    fmt_addr(as, d.addr);
    char lea[96];
    Sb s(lea, sizeof(lea));
    fmt_lea_bits(s, d.lea);
    P("[LIST] #%-3d %s rssi %4d %-13s %s \"%s\" LE-Audio: %s, seen %lu s ago%s\n", i, as, d.rssi,
      adv_type_name(d.last_adv_type), d.connectable ? "conn" : "non-conn", d.name, lea,
      (unsigned long)((now - d.seen_ms) / 1000), d.cand ? "  *" : "");
    shown++;
  }
  if (!shown) P("[LIST] (none yet)\n");
}

bool scan_get(int idx, ble_addr_t *addr, char *name, size_t cap) {
  if (idx < 0 || idx >= s_ndev) return false;
  *addr = s_dev[idx].addr;
  if (name && cap) {
    strncpy(name, s_dev[idx].name, cap - 1);
    name[cap - 1] = 0;
  }
  return true;
}

int scan_find_name(const char *substr, const ble_addr_t *exclude) {
  for (int i = 0; i < s_ndev; i++)
    if (s_dev[i].connectable && s_dev[i].name[0] && strstr(s_dev[i].name, substr) &&
        !(exclude && ble_addr_cmp(&s_dev[i].addr, exclude) == 0))
      return i;
  return -1;
}

bool scan_get_sirk(uint8_t out[16]) {
  if (s_sirk_set) memcpy(out, s_sirk, 16);
  return s_sirk_set;
}

// Build 6: no SIRK is held (the remembered device has none yet): no RSI resolves.
void scan_clear_sirk() {
  s_sirk_set = false;
  for (int i = 0; i < s_ndev; i++) s_dev[i].rsi_match = false;
}

void scan_set_sirk(const uint8_t sirk[16]) {
  memcpy(s_sirk, sirk, 16);
  s_sirk_set = true;
  for (int i = 0; i < s_ndev; i++)
    if (s_dev[i].has_rsi) s_dev[i].rsi_match = csis_rsi_resolves(s_sirk, s_dev[i].rsi);
}

// The right bud: a connectable advertiser other than the left bud that (1) carries an RSI resolving with the left
// bud's SIRK, else (2) has the left bud's name ("BLE EF1100"), else (3) the left bud's vendor 128-bit UUID.
int scan_find_right(const ble_addr_t &left, char *why, size_t n) {
  int li = -1;
  for (int i = 0; i < s_ndev; i++)
    if (ble_addr_cmp(&s_dev[i].addr, &left) == 0) li = i;
  int best = -1, best_rank = 0;
  for (int i = 0; i < s_ndev; i++) {
    const Dev &d = s_dev[i];
    if (i == li || !d.connectable || ble_addr_cmp(&d.addr, &left) == 0) continue;
    int r = 0;
    if (d.has_rsi && d.rsi_match) r = 3;
    else if (d.name[0] && strstr(d.name, "EF1100")) r = 2;
    else if (li >= 0 && d.has_u128 && s_dev[li].has_u128 && memcmp(d.u128, s_dev[li].u128, 16) == 0) r = 1;
    if (r > best_rank || (r == best_rank && r && d.rssi > s_dev[best].rssi)) {
      best = i;
      best_rank = r;
    }
  }
  if (best >= 0) {
    char as[32];
    fmt_addr(as, s_dev[best].addr);
    snprintf(why, n, "#%d %s \"%s\" rssi %d: %s", best, as, s_dev[best].name, s_dev[best].rssi,
             best_rank == 3 ? "its RSI resolves with the left bud's SIRK" : best_rank == 2 ? "same name as the left bud, other address"
                                                                         : "same vendor UUID as the left bud, other address");
  } else {
    snprintf(why, n, "no second set member advertising yet");
  }
  return best;
}

#endif  // CROSSFADE_AUDIO && CROSSFADE_AUDIO_LE
