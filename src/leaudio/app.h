// Build B - shared declarations (E4's e4.h, the CIS manager, two connections: slot 0 = left bud, slot 1 = right bud).
// Reader (c.9): ported from radio-buildB commit 5f0bc71 (Build B3 r5). Changes from that commit are marked "Reader (c.9)".
// manager.cpp takes main.cpp's place (P(), the event pump, the procedures) and bridges audio.cpp's frame path to the
// reader's audio engine (src/audio/LeAudioStream.h).
#pragma once
#include <Arduino.h>

// CrossFade: this tree's NimBLE host is NimBLE-Arduino (compiled from source, shared with the Bluetooth page
// turner), not the SDK's prebuilt one: its own host headers, so structures match the host that is linked.
#include <NimBLEDevice.h>

#include "esp_heap_caps.h"
#include "nimble/nimble/host/include/host/ble_hs.h"
#include "nimble/nimble/host/util/include/host/util/util.h"
#include "lea_decode.h"
#include "lea_quirks.h"

// Reader (c.9): the large buffers only tasks use (scan tables, text buffers, the extended-advert ring the controller
// task fills) live in PSRAM: the reader's internal RAM did not hold them next to the controller (the link failed by
// 5 KB) and the prebuilt libs keep no BSS in PSRAM. Declared as references to arrays, so sizeof and indexing are as
// before. Zeroed like the statics they replace. Never for anything the interrupt side touches (that stays DRAM_ATTR).
template <typename T>
T &lea_psram() {
  void *p = heap_caps_calloc(1, sizeof(T), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!p) p = calloc(1, sizeof(T));
  return *static_cast<T *>(p);
}

// ---------------------------------------------------------------------------------------------
// Output. P() writes to Serial: loop task only. Other tasks post text with ev_log / ev_log_wait.
void P(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
// 6j: the audio stream's transmit power level (esp_power_level_t), for streams that start from now on and, live,
// the one that runs (cis.cpp).
void cis_set_txpwr(uint8_t level);
void print_sb(const Sb &s);
void fmt_addr(char out[32], const ble_addr_t &a);  // "aa:bb:cc:dd:ee:ff (random static)"

// ---------------------------------------------------------------------------------------------
// Events from the NimBLE host task / CIS task to the loop task
enum : uint8_t { EV_ADV = 1, EV_DISC_DONE, EV_NOTIFY, EV_DISCONN, EV_ENC, EV_MTU, EV_LOG };
struct Ev {
  uint8_t type;
  uint8_t adv_type;      // EV_ADV: HCI advertising report event type; EV_NOTIFY: 1 = indication
  int8_t rssi;
  ble_addr_t addr;
  uint16_t conn, handle;
  int status;
  uint16_t len;
  uint8_t data[320];     // adv data / notification value / log text (one line)
};
bool ev_post(const Ev &e);                       // never blocks
void ev_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));               // never blocks (drops if full)
void ev_log_wait(const char *fmt, ...) __attribute__((format(printf, 1, 2)));          // CIS task: waits up to 50 ms
void pump_events();                              // loop task
void pump_for(uint32_t ms);                      // loop task: process events for ms

// ---------------------------------------------------------------------------------------------
// scan.cpp
extern volatile int g_pending_connect;  // device index set by auto-connect, handled in loop()
extern bool g_auto_connect;
void scan_start(bool repeat);
void scan_stop();
void scan_stop_quiet();  // any task, no printing
bool scan_active();
void scan_on_adv(const Ev &e);
void scan_on_done(int reason);
void scan_list(bool all);
bool scan_get(int idx, ble_addr_t *addr, char *name, size_t name_cap);
int scan_find_name(const char *substr, const ble_addr_t *exclude = nullptr);  // first connectable advertiser whose name contains substr
void scan_set_sirk(const uint8_t sirk[16]);              // left bud's SIRK: RSIs in adverts are resolved with it
void scan_clear_sirk();                                  // Build 6: no SIRK is held (no RSI resolves)
bool scan_get_sirk(uint8_t out[16]);

// ---------------------------------------------------------------------------------------------
// extscan.cpp: extended scanning without NimBLE's extended-advertising support (the prebuilt host has none:
// ble_gap_ext_disc returns BLE_HS_ENOTSUP). HCI LE Set Extended Scan Parameters / Enable go out through NimBLE's
// ble_hs_hci_cmd_tx; LE Extended Advertising Reports are taken from the event stream (linker --wrap of
// ble_hs_hci_rx_evt) before NimBLE drops them.
extern volatile bool g_lea_owns_radio;    // CrossFade: the running stack was started by the earbud link (manager.cpp)
bool xscan_start(bool coded, int mode);   // mode 0 quiet (candidates only), 1 every advertiser
void xscan_stop();
bool xscan_active();
void xscan_poll();                          // loop task (pump_events)
void xscan_summary();
void xscan_reset();
struct XTarget { ble_addr_t addr; char name[32]; bool legacy, connectable, coded; int rank; int8_t rssi; };
// best right-bud candidate other than 'left' and the excluded addresses; rank 0 = none
int xscan_best_right(const ble_addr_t &left, XTarget *out, char *why, size_t n);
void xscan_exclude(const ble_addr_t &a);
void xscan_set_background(bool on);                                      // Reader (c.9.4): low-duty scan for xscan_start
int xscan_find_addr(const ble_addr_t &a, uint32_t within_ms, XTarget *out);  // Reader (c.9.4): heard recently?
namespace lsel {
struct Dev;
}
int xscan_list_lea(lsel::Dev* out, int max);    // Reader (c.9.6): connectable LE Audio advertisers seen (any vendor)
void xscan_set_name(const char* name);          // Reader (c.9.6): the remembered device's advertised name, a search fallback
// Build 6 (LEA SCAN ALL / LEA CONNECT n): every advertiser heard, one line each; and one of them by its number.
int xscan_print_all();
bool xscan_get(int index, XTarget* out);
void xscan_clear_excludes();
void xscan_arm_connect(const ble_addr_t &a, bool coded);
void xscan_disarm_connect();
void xscan_connect_report();
void xscan_status();
int scan_find_right(const ble_addr_t &left, char *why, size_t n);  // second set member, -1 if none seen
uint8_t own_addr_type();

// ---------------------------------------------------------------------------------------------
// gatt_probe.cpp
void gatt_init();
struct Svc {
  ble_uuid_any_t uuid;
  uint16_t start, end;
};
struct Chr {
  ble_uuid_any_t uuid;
  uint16_t def, val, end, cccd;
  uint8_t props;
  uint8_t svc;
};
struct Dsc {
  ble_uuid_any_t uuid;
  uint16_t handle;
  uint8_t chr;
};
enum { MAX_SVC = 32, MAX_CHR = 128, MAX_DSC = 160 };
struct Conn {
  volatile bool up;
  volatile uint16_t handle;
  ble_addr_t peer;
  volatile uint16_t mtu;
  volatile bool encrypted, authenticated, bonded;
  volatile uint8_t key_size;
  int link;                 // controller link index (llc_env / lld_con_env), -1 unknown
  int nsvc, nchr, ndsc;
  Svc svc[MAX_SVC];
  Chr chr[MAX_CHR];
  Dsc dsc[MAX_DSC];
  // probe results
  uint8_t sink_pac[2][512];
  size_t sink_pac_len[2];
  int sink_pac_n;
  uint32_t sink_loc;
  bool sink_loc_known;
  uint8_t sirk[16];         // CSIS SIRK as read (plain text type only), least significant octet first
  bool sirk_known;
  uint8_t rank;             // CSIS Set Member Rank (0 = not read)
  uint16_t avail_ctx_sink;  // PACS Available Audio Contexts (sink)
  bool vol_ok;              // volume set low on this connection (required before any LC3 is sent)
  // Build 6 (none of these is in the GATT cache file: its layout is unchanged)
  bool vol_soft;            // no Volume Control Service: the volume is a software gain (vcs.cpp vol_set)
  uint8_t vol_soft_val;     //   0..255 as it would be written to VCS
  uint8_t sirk_state;       // lcaps::Sirk: how the SIRK was read in this connection's full probe (0 when from the cache)
  uint8_t set_size;         // CSIS Coordinated Set Size (0 = not read)
};
extern Conn *g_conns;  // Reader (c.9): the two slots live in PSRAM (gatt_init); tasks only, never the ISR side
extern volatile int g_cur;          // slot the GATT helpers / ASCS / VCS commands work on
#define g_conn (g_conns[g_cur])
int conn_slot_by_handle(uint16_t h);  // -1 if no connected slot has it
extern volatile bool g_sec_on;          // SEC ON|OFF: pairing / encryption on LE Audio identity connections
extern volatile uint32_t g_secreq_ms[2]; // c.9.5: millis() when the slot's bud sent an SMP Security Request, 0 none
extern volatile bool g_lea_quick;        // c.9.5 FAST: VCS / ASCS steps end on the bud's notification, not fixed waits
// Build 6: the remembered device's quirk entry (lea_quirks.h), nullptr for a device without one. Set by the manager.
// Until build 6 this was g_lea_generic, false meaning "the Zen Air Plus pair".
extern const lquirk::Quirk* volatile g_lea_quirk;
extern volatile uint8_t g_pair_fail[2];  // Build 6: lcaps::PairFail of the slot's last pairing (0 none)
extern volatile uint8_t g_lea_cfg_refused;  // c.9.6: lsel::CfgWhy of the last refused configuration, 0 none
extern volatile bool g_slot_lea[2];     // the slot's connection was made to an LE Audio identity (extended advertising)
bool sec_allowed(int slot);             // pairing / encryption allowed on this slot's connection
bool conn_peer_bonded(int slot);        // a bond is stored for this slot's peer
// Reader (c.9.4): the GATT cache (gatt_probe.cpp, container in gatt_cache.h)
extern volatile bool g_slot_cached[2];   // the slot's GATT description came from the cache
extern volatile bool g_cache_suspect[2]; // an ATT error said a cached handle is wrong
bool probe_cached();                     // probe_all() from the cache; false: none usable (probe in full)
void gatt_cache_save(int slot);
void gatt_cache_drop(int slot, const char *why);
bool gatt_cache_load(int slot);
bool acl_shrink_start();   // Reader (c.9.4): acl_shrink() in two halves (fast connection)
bool acl_shrink_finish();
extern volatile int g_connecting_slot;  // slot of a connection being set up, -1 none
static inline const char *slot_name(int s) { return s ? "right" : "left"; }
static inline const char *slot_tag(int s) { return s ? "R" : "L"; }
// ACL connection parameters Build A asks for: 50 ms interval (a whole number of 10 ms ISO intervals, as E4 got),
// latency 0, 2.56 s supervision timeout.
static const uint16_t ACL_ITVL_125 = 40;
static const uint16_t ACL_TIMEOUT_10MS = 256;

uint16_t uuid16_of(const ble_uuid_any_t &u);  // 0 if not a 16-bit UUID
const Chr *find_chr(uint16_t uuid16, int nth = 0);
const Chr *chr_by_val(uint16_t val_handle);
const Chr *chr_by_val_in(int slot, uint16_t val_handle);
bool conn_connect(int dev_index, int slot, bool probe = true);
bool conn_connect_addr(const ble_addr_t &a, const char *name, int slot, bool probe, int ext);  // ext: 0 legacy, 1 ext 1M, 2 ext Coded
void conn_disconnect();
bool conn_pair(const char *why);
void conn_on_disconnect(const Ev &e);
void conn_on_enc(const Ev &e);
bool conn_params(uint16_t *itvl_125, uint16_t *latency, uint16_t *timeout_10ms, bool *encrypted);
bool acl_fit_for_cis();  // loop task, current slot: shrink the ACL reservation (2M + short TX data length) if needed
bool acl_shrink();      // loop task, current slot: ACL to 2M + 27-octet TX data length unconditionally
extern volatile int g_acl_phy_events, g_acl_phy_status, g_acl_phy_tx, g_acl_phy_rx, g_acl_dl_events;
void probe_all();
void probe_services();                   // Build 6 (LEA CONNECT n): services and characteristics only, nothing read
extern volatile bool g_lea_diag;         //   while it runs: no pairing on any connection
int gatt_read(uint16_t handle, uint8_t *buf, size_t cap, size_t *len);
int gatt_write(uint16_t handle, const uint8_t *data, size_t len);
int gatt_read_by_uuid16(uint16_t uuid16, uint8_t *buf, size_t cap, size_t *len);  // current slot, no discovery needed
int gatt_subscribe(const Chr &c);
void print_err(const char *tag, const char *what, int rc);
bool rc_is_security(int rc);  // ATT insufficient authentication / encryption / key size

// ---------------------------------------------------------------------------------------------
// ascs.cpp (current slot unless a slot is passed). Build B configures one Sink ASE per bud: the first one.
void ascs_reset();
void ascs_probe();
void ascs_read_all();
bool ascs_on_notify(int slot, uint16_t handle, const uint8_t *d, size_t n);
bool ascs_cfg();                                   // Config Codec on the first Sink ASE
int ascs_sink_count(int slot);                     // Build 6: Sink ASEs found on that connection
bool ascs_has_cp(int slot);                        //   and its ASE Control Point
bool ascs_qos(int cis_id, uint8_t phy_bit);        // Config QoS (CIG 1, CIS cis_id); phy_bit 0x01 1M / 0x02 2M
bool ascs_enable(uint16_t contexts);               // Enable (Streaming_Audio_Contexts metadata)
bool ascs_disable();
bool ascs_qos_configured(int slot, uint8_t cig, uint8_t cis);  // that bud's Sink ASE is QoS Configured / Enabling for CIG / CIS
int ascs_sink_state(int slot);                     // ASE_State of the configured Sink ASE, -1 unknown
bool ascs_codec_matches(int slot, int octets);     // Reader c.9.4: false if QoS Configured for another SDU size
const char *ase_state_short(int st);
bool ascs_wait_state(int slot, int state, uint32_t ms);  // pumps events until the Sink ASE reaches state (or timeout)

// ---------------------------------------------------------------------------------------------
// vcs.cpp (current slot)
static const uint8_t VOL_DEFAULT = 40;           // of 255: low (the earbud ships at 255)
bool vcs_set_volume(uint8_t vol);                // read state, Set Absolute Volume, read back, unmute; false = do not play
void vcs_read();
void vcs_subscribe();
void vcs_on_notify(int slot, const uint8_t *d, size_t n);  // Volume State notification: logs who changed it
// Build 6: a device without a Volume Control Service. vcs_absent: its services were read and there is none (a
// service that is there but does not answer is a failure, as before). vol_set: the volume through VCS, or for such
// a device as a software gain (the sound is scaled before it is encoded); false = do not play.
bool vcs_absent();
bool vol_set(uint8_t vol);
int lea_soft_volume(int slot);  // 0..255 while that slot's volume is in software, -1 otherwise (any task)

// ---------------------------------------------------------------------------------------------
// setup.cpp (Build 6: moved unchanged from manager.cpp's configureOnce so the host test runs the same order):
// volume first, then Config Codec and Config QoS for CIS cis_id unless the ASE already holds them.
enum { SETUP_OK = 0, SETUP_VOLUME, SETUP_CODEC, SETUP_QOS };
int lea_setup_bud(int slot, int cis_id, uint8_t first_volume, const char *tag);

// ---------------------------------------------------------------------------------------------
// audio.cpp (LC3 encoder task on core 1)
void audio_init();
void audio_set_tone(float hz, float dbfs);
void audio_tone_on(bool on);
bool audio_tone_is_on();
float audio_tone_hz();
float audio_tone_dbfs();
void audio_lane_start(int lane);                 // the lane's ASE is Streaming: encode from now on
void audio_lane_stop(int lane);
struct AudioStats { uint32_t encoded, late_skips; uint32_t t_min_us, t_max_us, t_sum_us, t_n; };
void audio_stats_take(int lane, AudioStats *out);  // since the last call (per summary window)
void audio_status();

// ---------------------------------------------------------------------------------------------
// cis.cpp (CIS manager task on core 0). Lane 0 = CIS 1 on the left bud's ACL (slot 0), lane 1 = CIS 2 on the right's.
// CrossFade 4d: CIS 1 creates the CIG, but after that either lane may stop on its own and join the running CIG again.
size_t cis_mem_bytes();            // CrossFade 4b: the records and frame rings: internal RAM, held only while the link is up
bool cis_mem_alloc();              //   before the controller starts
void cis_mem_free();               //   after the stack has stopped and the link's entry points are closed
void cis_init();                   // after the hooks are installed: creates the task
void cis_shutdown();               // CrossFade: no CIS running: ends the task (before the hooks go and the stack stops)
void cis_request_start(int lane);  // console: LL_CIS_REQ .. LL_CIS_IND .. schedule (a lane joins the other one if it runs)
void cis_request_stop(int lane);   // LL_CIS_TERMINATE_IND; lane -1 = both (right first); lane 0 stops lane 1 too
void cis_request_stop_alone(int lane);  // CrossFade 4d: that lane's CIS only, the other one keeps running
void cis_set_join_at(bool last);   // CrossFade 4d: a joining CIS at the last room offered instead of the first (LEA JOINAT)
bool cis_join_at_last();
void cis_on_acl_down(int slot);    // ACL disconnected (host task / loop task)
bool cis_active();                 // a CIS procedure or schedule is running on any lane
bool cis_lane_busy(int lane);      // a procedure or schedule is running on this lane
bool cis_lane_established(int lane);
bool cis_lane_failed_local(int lane);  // ... and it was our own pre-start check (the bud was asked nothing)
bool cis_lane_failed(int lane);    // the lane's last procedure ended without a running CIS (since its start request)
void cis_lane_audio(int lane, bool on);  // payloads carry LC3 frames (ASE Streaming) or zero-length SDUs
void cis_status();                 // loop task: one status block
bool cis_set_phy(uint8_t phy_bit); // before CIS / QOS; false while a CIS runs
uint8_t cis_phy();
void cis_set_adj(int32_t us);      // CIS anchor fine adjust (us, may be negative)
bool cis_set_ft(uint8_t ft);       // Flush Timeout C->P for the next CIS (1..10, not while a CIS runs)
uint8_t cis_ft();
// Reader c.9.4: LC3 octets per frame for the next CIG (100 | 120 | 155; LEA OCT). nullptr = taken, else why not.
const char *cis_set_octets(int octets);
int cis_octets();         // the setting (what the next connect configures)
int cis_octets_active();  // what the running CIG carries (the setting when none runs)
bool cis_set_arrangement(int arr); // next CIS 1: 0 sequential (CIS 2 after CIS 1), 1 interleaved (Sub_Interval x2)
int cis_arrangement();
int cis_cig_arrangement();         // arrangement of the running CIG
void cis_set_ofs2(uint32_t mn, uint32_t mx);   // CIS 2 CIS_Offset window override (0 0 = computed)
void cis_get_ofs2(uint32_t *mn, uint32_t *mx);
void cis_set_force2(bool f);       // next CIS 2 start ignores the layout check
uint8_t cis_lane_reject(int lane); // last LL_REJECT_EXT_IND code for LL_CIS_REQ (0 none, 0xFF unknown-rsp)
void cis_lane_offer(int lane, uint32_t *mn, uint32_t *mx);  // last CIS_Offset window offered
void cis_set_verbose(int v);       // 0 summaries, 1 + one line per CIS event, 2 + every sub-event
int cis_verbose();
void cis_features();               // loop task: local / peer FeatureSet (current slot)
// ACL reservation (half-us) vs the CIS 1 window: earliest CIS offset needed / latest allowed (us)
bool cis_acl_fits(uint32_t acl_dur_hus, uint32_t *need_us, uint32_t *limit_us);
// A bud joining the running CIG next to the other one (lane 1: the right slot's, Build B; lane 0: the left slot's, back
// next to CIS 2, CrossFade 4d): where its ACL sits against it. 0 = its CIS fits, 1 = not yet decidable, -1 = collides.
int cis_join_layout(int lane, int link, uint32_t acl_dur_hus, char *why, size_t n);
// Encoder side (audio.cpp): which payload numbers the lane will need, and handing over one encoded frame.
struct LaneView { bool on, audio; uint32_t pn, e_now, from; };
bool cis_lane_view(int lane, LaneView *v);
void cis_lane_put_frame(int lane, uint32_t pn, const uint8_t *data);

// ---------------------------------------------------------------------------------------------
// Reader (c.9): manager.cpp
extern volatile bool g_lea_scan_after_disconnect;  // Build B restarted the legacy scan when nothing stayed connected; the reader does not
extern volatile uint8_t g_lea_own_addr;            // 0: connect from the public address (our bond identity), 1: random static (Build B)
void lea_volume_report(int slot, uint8_t vol, uint8_t mute, bool ours);  // vcs.cpp: every Volume State read or notified
// cis.cpp: the engine-level view the earbuds' encoder needs (CIG event numbers; a lane's payload n = event base + n)
bool cis_engine_now(uint32_t *ev);           // the CIG event being scheduled; false while no CIS runs
uint32_t cis_lane_base(int lane);            // CIG event of that CIS's event 0
void cis_lane_drop_unsent(int lane);         // frames not yet on air withdrawn (zero-length SDUs instead)
uint32_t cis_lane_frames_queued(int lane);   // frames handed over and not yet on air
// extscan.cpp: LE Audio identities only (rank >= 3), and these addresses first (rank 5), for xscan_best_right
void xscan_set_policy(bool lea_only, const ble_addr_t *prefer, int n);
