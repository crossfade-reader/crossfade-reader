// Reader (c.9): the Bluetooth LE Audio radio inside the reader, in place of Build B's main.cpp (radio-buildB 5f0bc71).
//
//   * One task (core 1, priority 2) owns everything Build B's Arduino loop did: the event pump, the blocking GATT
//     procedures (connect, pair, volume, ASCS, CIS), the serial console ("LEA <command>" lines) and the link status.
//   * RadioLink is the audio engine's audio::LeLink: control calls set flags this task picks up; the frame path goes
//     straight to cis.cpp's per-lane ring (DRAM, read by the CIS interrupt code).
//   * The procedures are Build B3 r5's GO (left bud through its LE Audio identity, paired / encrypted, volume first,
//     Config Codec / QoS, Enable, encrypted CIS 1) and RIGHT (right bud, the ACL 2 shrink, CIS 2 in the same CIG),
//     with GO VENDOR kept as a console-only diagnostic. What changed is marked "Reader:".
//   * Nothing starts the radio until the earbuds are asked for (the Earbuds screen, or a play on the Bluetooth
//     route); boot is unchanged.
#include "../audio/AudioConfig.h"

#if CROSSFADE_AUDIO && CROSSFADE_AUDIO_LE

#include <NimBLEDevice.h>
#include <Logging.h>
#include <Preferences.h>
#include <esp_arduino_version.h>
#include <esp_bt.h>
#include <esp_heap_caps.h>
#include <esp_idf_version.h>
#if CF_DEV_TOOLS
#include <esp_private/wifi_os_adapter.h>  // 6t test: Wi-Fi's allocator table (wifiInitBesideLink)
#include <esp_wifi.h>
#endif
#include <freertos/FreeRTOS.h>
#include <freertos/idf_additions.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <nvs.h>
#include <stdarg.h>

#include <atomic>
#include <cstring>

#include "CrossPointSettings.h"
#include "LeAudioRadio.h"
#include "app.h"
#include "audio/AudioLog.h"
#include "audio/AudioOutput.h"
#include "audio/AudioSettings.h"
#include "audio/LeAudioLink.h"
#include "audio/LeAudioStream.h"
#include "audio/LeLc3.h"
#include "audio/LeStatusLine.h"
#include "cis_pure.h"
#include "esp_timer.h"
#include "lea_caps.h"
#include "lea_known.h"
#include "link_log_pure.h"
#include "lea_select.h"
#include "open_connect_pure.h"
#include "reconnect_pure.h"
#include "llcp.h"
#include "rw.h"
#include "util/BackgroundService.h"

#ifndef CROSSFADE_LEA_CTRL_LIB_OK
#define CROSSFADE_LEA_CTRL_LIB_OK 0  // set by scripts/check_le_audio_platform.py
#endif
#ifndef CROSSFADE_LEA_CTRL_LIB_SHA
#define CROSSFADE_LEA_CTRL_LIB_SHA "unknown"
#endif

// The controller and ROM this code was proven on (Build A / B logs: VERSION 0x09001b00; the ROM LLCP table getter and
// LLCP TX free routine at these addresses). Anything else: the radio refuses to start.
static const uint32_t kCtrlVersion = 0x09001b00u;
static const uint32_t kRomLlcpTabGet = 0x40003f9cu;  // r_ip_funcs[369]
static const uint32_t kRomLlcpTxFree = 0x40003234u;  // r_ip_funcs[62]
// Reader (c.9.2): internal RAM the controller and NimBLE take when they start, from this build's sdkconfig (c.9.1 asked
// for a round 70 KB). NimBLE (MEM_ALLOC_MODE_INTERNAL): msys pools 12 x (256 + 24) + 24 x (320 + 24) = 11.6 KB, ACL
// buffers from the controller 24 x (255 + 32) = 6.9 KB, HCI events 38 x (70 + 8) = 3.0 KB, host task 5.1 KB + TCB,
// connection / L2CAP / GATT / SM / 3-bond store state about 3 KB. Controller: its task about 4.4 KB, its own
// allocations for 6 activities, 2 x 100 duplicate-scan entries and VHCI, about 20 KB (the one figure not taken from
// the config: the first radio start logs what was really used). Arduino's BLE objects about 1 KB. Total about 55 KB:
// 56 KB asked. The largest single pieces are the msys2 pool (8.3 KB) and the ACL pool (6.9 KB): 12 KB asked of the
// largest free block. LEA RAMMIN <bytes> overrides the total for this session (0: no check at all).
static const uint32_t kRadioNeedDefault = 56 * 1024;
static const uint32_t kRadioLargestNeed = 12 * 1024;

namespace leaudio {
bool needsRestart();
}
// CrossFade: the link's own [MEM] line: internal RAM free, lowest, largest block, and PSRAM.
// 4b: "lowest" is the lowest since the link's previous [MEM] line, so each phase shows its own low (radio ready,
// after pairing, stream start, stream running, stream stopped, radio off); "since start" is the lowest of all of
// them. The heap keeps that figure itself (heap_caps_monitor_local_minimum_free_size_start starts a new count), so
// a dip between two lines is caught however short. While the link is up the reader's own 10-second [MEM] line
// therefore shows the same per-phase low in "Min Free"; the last line of a shutdown (last = true) hands the count
// back and "Min Free" is the lowest since start again. Own buffer: called from the manager and the encoder task.
static std::atomic<uint32_t> s_memLowStart{0xFFFFFFFFu};
static void logMemoryStats(const char* phase, bool last = false) {
  const uint32_t low = (uint32_t)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
  uint32_t all = s_memLowStart.load();
  if (low < all) s_memLowStart = all = low;
  char line[200];
  const int n = snprintf(line, sizeof(line),
                         "[MEM] %s: internal RAM free %u, lowest %u (since start %u), largest block %u | PSRAM free %u\n",
                         phase, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned)low, (unsigned)all,
                         (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                         (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
  if (n > 0) logSerial.write((const uint8_t*)line, n < (int)sizeof(line) ? n : (int)sizeof(line) - 1);
  if (last)
    heap_caps_monitor_local_minimum_free_size_stop();
  else
    heap_caps_monitor_local_minimum_free_size_start();
}

// c.9.3: what the BT controller itself takes of the radio's internal RAM (the call is wrapped:
// -Wl,--wrap=esp_bt_controller_init).
// CrossFade: this tree's NimBLE host is NimBLE-Arduino, which starts the controller itself and asks for 4 activities
// (connections + observer) and its own duplicate-scan settings. The link code was run with the configuration the
// SDK's own NimBLE port passes (BT_CONTROLLER_INIT_CONFIG_DEFAULT: 6 activities), and its free control-structure
// slots and exchange-memory scratch area were established for that. So when the earbud link starts the radio the
// controller gets that configuration; a start by anything else (the page turner) is passed through unchanged.
static_assert(CONFIG_BT_CTRL_BLE_MAX_ACT_EFF == 6, "src/leaudio assumes a controller configured for 6 activities");
static int s_ctrlInitUsed = -1;
static volatile bool s_leStartsController = false;
extern "C" esp_err_t __real_esp_bt_controller_init(esp_bt_controller_config_t* cfg);
extern "C" esp_err_t __wrap_esp_bt_controller_init(esp_bt_controller_config_t* cfg) {
  if (!s_leStartsController || !cfg) return __real_esp_bt_controller_init(cfg);
  const esp_bt_controller_config_t sdkDefault = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
  *cfg = sdkDefault;
  const size_t before = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  const esp_err_t rc = __real_esp_bt_controller_init(cfg);
  s_ctrlInitUsed = static_cast<int>(before) - static_cast<int>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
  return rc;
}

// 6j: the transmit power of the earbud links as an esp_power_level_t (11 = +9 dBm, the chip default; 15 = +20 dBm).
// Until the next restart: a restart (a brown-out included) comes back at the default.
static std::atomic<uint8_t> s_txLevel{static_cast<uint8_t>(ESP_PWR_LVL_P15)};  // 6j 1M test: +15 dBm from the start
static void applyTxLevel(const char* why) {
  const auto level = static_cast<esp_power_level_t>(s_txLevel.load());
  // The default for links made from now on, and the links that exist (a handle without a link is refused: ignored).
  const esp_err_t rc = esp_ble_tx_power_set(ESP_BLE_PWR_TYPE_DEFAULT, level);
  for (int h = ESP_BLE_PWR_TYPE_CONN_HDL0; h <= ESP_BLE_PWR_TYPE_CONN_HDL8; h++)
    esp_ble_tx_power_set(static_cast<esp_ble_power_type_t>(h), level);
  cis_set_txpwr(static_cast<uint8_t>(level));  // the audio stream's own level, live
  char line[96];
  snprintf(line, sizeof(line), "transmit power level %d (%d dBm) %s%s", static_cast<int>(level),
           leaudio::link_txpwr_dbm(level), why, rc == ESP_OK ? "" : ": the set call FAILED");
  P("[LEA] %s\n", line);
  audio::log::link(line);
}

volatile bool g_lea_scan_after_disconnect = false;
volatile uint8_t g_lea_own_addr = 0;

namespace {

using audio::LeBudState;
using audio::LeBudStatus;
using audio::LeLinkStatus;
using audio::LeSecurity;

QueueHandle_t s_q = nullptr;      // events from the NimBLE host task and the CIS task (PSRAM)
QueueHandle_t s_lines = nullptr;  // console lines
// CrossFade: one NimBLE stack, two users. The earbud link claims the radio from the moment it is asked to start until
// it has shut the stack down again (radioOff); while claimed, the Bluetooth page turner is kept off (main.cpp reports
// the card as busy to it, lib/BlePageTurner's SdkRadio refuses to start) and the main loop reports when it is down.
std::atomic<bool> s_claim{false};
std::atomic<bool> s_pageTurnerDown{false};
std::atomic<bool> s_wiredChosen{false};  // the wired USB-C output is the chosen one: no play brings the earbuds up
std::atomic<bool> s_cmdOff{false};  // Disconnect from Settings, LEA OFF, the wired route chosen: links down, stack off
std::atomic<bool> s_cmdPair{false};  // Connect from Settings, LEA PAIR: find, connect and pair, no stream set-up
std::atomic<uint32_t> s_drops{0};
char (&s_pbuf)[1024] = lea_psram<char[1024]>();  // c.9.2: PSRAM
bool s_radioTried = false;
bool s_radioRetry = false;              // c.9.2: refused for RAM only: the next Connect checks again
uint32_t s_ramMin = kRadioNeedDefault;  // c.9.2: LEA RAMMIN <bytes>, this session only
bool s_radioUp = false;  // controller + NimBLE + hooks + CIS task
bool s_hooksOk = false;
char s_hooksWhy[160] = "the radio has not been started";
TaskHandle_t s_task = nullptr;

// Commands from other tasks
std::atomic<bool> s_cmdConnect{false}, s_cmdDisconnect{false}, s_cmdStart{false}, s_cmdStop{false}, s_cmdForget{false};
std::atomic<int> s_cmdShutdown{0};  // 1 asked, 2 done
// CrossFade 4c: the earbuds are to be let go (Disconnect, the wired output, sleep, Wi-Fi): a search or a set-up that
// is running ends at its next wait. (Until 4b a link-off from Settings or the wired output waited a search out.)
// s_cmdShutdown counts only while it is 1: it stays 2 after a shutdown, and since 4c the link is used again after one
// (Wi-Fi on and off again) without a restart in between.
inline bool stopAsked() { return s_cmdDisconnect.load() || s_cmdOff.load() || s_cmdShutdown.load() == 1; }
std::atomic<int> s_wantVcs{VOL_DEFAULT};
std::atomic<bool> s_volumeDirty{false};
// CrossFade 4c: true while Wi-Fi is on (from esp_wifi_start being asked for until esp_wifi_stop or esp_wifi_deinit
// has returned): the earbud link stays off meanwhile. Until 4b it stayed set until a restart.
std::atomic<bool> s_wifiBlock{false};
// Wi-Fi shut down a link that was in use, and the earbuds have not been asked for since: Settings > Audio says so.
// The firmware restarts itself after most Wi-Fi screens, so the note is also kept across that restart (RTC memory).
std::atomic<bool> s_wifiStopped{false};
// Wi-Fi was started at least once since this start-up: for Settings > Audio's wording only (wifiRanSinceStart()).
std::atomic<bool> s_wifiRan{false};
constexpr uint32_t kWifiStoppedMark = 0x57694669u;
RTC_NOINIT_ATTR uint32_t s_wifiStoppedRtc;
std::atomic<uint32_t> s_autoStreams{0};  // LeLinkStatus::autoStreams
// 4c.2: LeLinkStatus::joining. Set while a play's (or a reconnect's) earbuds are brought up; the player holds its
// sound meanwhile. kJoinWaitMs after the first earbud streams the hold ends anyway (an earbud left in its case).
std::atomic<bool> s_joining{false};
uint32_t s_joinFirstMs = 0;
constexpr uint32_t kJoinWaitMs = 14000;
// The second earbud is found about 1 s after the first streams. Not even connected after this long, it is not
// there (in its case, flat): sound starts on the one earbud without waiting the whole kJoinWaitMs.
constexpr uint32_t kJoinAbsentMs = 4000;
// c.9.7: a Connect that cannot go ahead says why on the status line (c.9.6: a Connect after Wi-Fi was dropped without
// a word, and one waiting behind a long procedure looked dead). The manager's last pass (its loop and every pump_for),
// what it is doing, and when a Connect was asked that it has not picked up yet (0: none).
std::atomic<uint32_t> s_beatMs{0};
std::atomic<const char*> s_doing{"starting"};
std::atomic<uint32_t> s_connectAskedMs{0};
const char* const kWifiBlockWhy = "Off while Wi-Fi is on";
constexpr uint32_t kBusySayMs = 4000;   // a Connect not picked up by then: say what holds it
constexpr uint32_t kStuckSayMs = 10000; // no pass of the manager for this long: it is not answering

// Status (this task writes, anyone reads)
portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
LeLinkStatus s_status;
LeBudState s_step[2] = {LeBudState::Absent, LeBudState::Absent};
char s_detail[2][48] = {};
bool s_notSeen[2] = {false, false};  // 6q: the last step is a search that never saw the bud (LeBudStatus::notSeen)
volatile int s_vol[2] = {-1, -1};
volatile bool s_volByBud[2] = {false, false};
volatile uint32_t s_volChanges[2] = {0, 0};
bool s_busy = false;  // a procedure runs

// Build B3 r5 knobs (console)
const uint16_t CTX_MEDIA = 0x0004;
bool s_enable_first = true, s_enable_first_r = true;
int s_shrink_l = 0, s_shrink_r = 1;
bool s_shrunk_l = false, s_shrunk_r = false;

// Reader: reconnecting (C2). After a link loss the manager looks for the buds again for s_autoMs (LEA AUTO).
// CrossFade 4c: when it tries and when it stops is reconnect_pure.h's (tries further and further apart, a limit on
// their number, and a limit of its own for one bud missing next to a playing one); that tree tried every 5 s for
// the whole window, asked a missing right bud back every 30 s, and listened for it in the background without end.
uint32_t s_autoMs = 120000;
leaudio::Reconnect s_rc;
bool s_userDisconnected = true;  // the buds were let go on purpose (no reconnecting)
// CrossFade 4d: a bud that is back but has no room next to the playing one asks for the group to be started again
// (regroup, run from the manager's loop, at most once per Regroup::kGapMs).
leaudio::Regroup s_regroup;
bool s_regroupWanted = false;
const char* s_regroupWho = "";
// 4c.1: the radio does not stay on with nothing to do. It is switched off (as Disconnect does) once a search for
// lost earbuds has stopped at its limit with nothing streaming, and after kIdleOffMs without a frame of sound for
// a bud (connected but paused or never played). A play connects again from cold.
constexpr uint32_t kIdleOffMs = 10UL * 60UL * 1000UL;
std::atomic<uint32_t> s_lastSoundMs{0};  // the last frame for a bud; also set while the link is busy on its own
const uint32_t kScanUserMs = 60000;  // a Connect from the screen
const uint32_t kScanAutoMs = 20000;  // one reconnect attempt
// 6f: the earbuds connected while an audio player is open (open_connect_pure.h). The UI says whether a player screen is
// open and that one opened; what is done about it is the manager's (s_open, this task only).
std::atomic<bool> s_playerOpen{false};
std::atomic<bool> s_cmdOpen{false};
leaudio::OpenConnect s_open;
// The chosen device was found to have no stored bond (only a bonded one is connected for an open player; a new one is
// paired from Settings > Audio, where its refusals are shown). Until a device is chosen, forgotten or secured.
bool s_openNoBond = false;

// c.9.4 layer L1, fast connection (LEA CONN FAST|SEQ, default FAST; SEQ is c.9.3's path unchanged). FAST: GATT
// description from the SD card cache, no wrong-bud connects (each bud's stored address is kept by its rank and the
// other bud's address is never taken for it), a candidate heard in the last seconds is connected without a new scan,
// encryption started 0.5 s after connecting to a bonded bud, the right ACL's PHY / data length changed while it is set
// up, and the missing bud looked for continuously in the background while the other plays. A failure after a bud was
// connected switches to SEQ for the session, with the step and the reason on serial.
bool s_connFast = true;     // the user's choice (LEA CONN)
bool s_attemptSeq = false;  // c.9.5: this attempt fell back to the sequential way (the next one is fast again)
inline bool fastNow() { return s_connFast && !s_attemptSeq; }
uint32_t s_stepT0 = 0;       // [T] lines: time since the procedure began
char s_stepWhat[48] = "";    // the last [T] step (named when FAST falls back)
bool s_bgScan = false;       // the background scan for the missing bud runs
bool s_bgSaid = false;
unsigned long s_bgRestart = 0;
unsigned long s_connectedAt[2] = {0, 0};

// Settings kept in NVS (namespace "lea_buds"): what has to survive a restart and may be guessed wrong.
struct Settings {
  uint8_t ownAddr = 0;  // 0 public (bond identity), 1 random static (Build B)
  uint8_t haveAddr[2] = {0, 0};
  ble_addr_t addr[2] = {};  // the LE Audio identity each bud had last time
  uint8_t haveSirk = 0;
  uint8_t sirk[16] = {};
  uint32_t autoMs = 120000;
};
Settings s_set;
bool s_byRank = false;  // c.9.5: the stored addresses are by rank and were confirmed by a read (NVS lea_buds/byrank)
// c.9.6: LEA OCT is kept (NVS lea_buds/oct); nothing stored means 155, which ran on the Picco in c5c.log (both buds took
// it, 40 s of music dry 0 / late 0). If the first bud does not take the stored size, that attempt goes on at 100 and so
// does the rest of the session.
uint8_t s_octStored = 0;   // 0: not set (default)
bool s_octRefused = false; // this attempt: a codec / QoS / CIS step failed at more than 100 octets
const int kOctDefault = 155;

// Build 6: the remembered LE Audio devices (NVS lea_buds/known, lea_known.h): several, one of them chosen. The chosen
// one's addresses, SIRK and rank confirmation live in s_set / s_byRank while it is the chosen one (as before build 6,
// when there was one device), and go back into its entry whenever the settings are saved or another is chosen.
// Until build 6: one device, "kind 0" the Zen Air Plus pair on its own path (also when nothing was stored), "kind 1"
// any other. Now a device has a quirk entry (lea_quirks.h) or none, and nothing chosen means nothing is connected.
struct ChosenDev {
  uint8_t quirk = 0;  // lquirk id, 0 none
  ble_addr_t addr = {};
  char name[32] = {};
  bool pair = false;
};
ChosenDev s_dev;
bool s_have = false;  // a device is chosen
bool s_devLoaded = false;
bool s_nameDirty = false;  // the chosen device's advertised name was learnt: saved with the next settings write
struct ListDev {
  ble_addr_t addr;
  char name[32];
  bool pair;
  uint8_t quirk;
};
// 6b: the device list lives in PSRAM. As static data in internal RAM (6a) these four tables and the remembered
// devices took 1.9 KB of it for good, and the right earbud's stream was then refused for 832 bytes (6a log:
// "stream start REFUSED: internal RAM free 19648 (needed 20480)"). Nothing here is touched from an interrupt.
struct ListState {
  lknown::Store known;                 // the remembered devices (NVS lea_buds/known)
  ListDev list[8];                     // heard in the last search
  lknown::Row rows[lknown::kListMax];  // what the screen and the console list: remembered first, then nearby
  lknown::Nearby near[8];              // buildRows' working copies
  lknown::Row work[lknown::kListMax];
};
ListState& listState() {
  static ListState* const p = [] {
    void* m = heap_caps_calloc(1, sizeof(ListState), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!m) m = heap_caps_calloc(1, sizeof(ListState), MALLOC_CAP_8BIT);  // no PSRAM: internal RAM, as in 6a
    return new (m) ListState();
  }();
  return *p;
}
#define s_known (listState().known)
#define s_list (listState().list)
#define s_rows (listState().rows)
int s_nlist = 0;
int s_nrows = 0;
volatile bool s_discovering = false;
std::atomic<bool> s_cmdDiscover{false};
std::atomic<int> s_cmdChoose{-1};
// Build 6: why the last attempt could not use the device (for the screen: "Not supported: needs 48 kHz")
std::atomic<uint8_t> s_refusal{0};  // audio::LeRefusal
// Build 6 (LEA SCAN ALL): the scan table holds a finished list LEA CONNECT may index
bool s_scanAllDone = false;

const lquirk::Quirk* quirkNow() { return s_have ? lquirk::by_id(s_dev.quirk) : nullptr; }
// Which set member a new group starts with: the chosen device's quirk entry says (the Zen Air Plus: 1), else any.
int firstRankNow() {
  const lquirk::Quirk* q = quirkNow();
  return q ? q->first_rank : 0;
}

void copyText(char* dst, size_t cap, const char* src) {
  strncpy(dst, src ? src : "", cap - 1);
  dst[cap - 1] = '\0';
}

void step(int slot, LeBudState st, const char* detail) {
  if (slot < 0 || slot > 1) return;
  s_step[slot] = st;
  s_notSeen[slot] = false;  // every step clears it; the scan that never saw the bud sets it after its step
  if (detail) copyText(s_detail[slot], sizeof(s_detail[slot]), detail);
}

// CrossFade 4d.1: does this slot's bud play, for the manager's decisions (reconnect, background scan, play requests)?
// Its CIS up AND its ACL up. cis_lane_established() alone lags an ACL loss: the CIS task notices g_acl_down on its
// own loop and, for the left slot, prints a full summary (with ACL captures of up to 110 ms) before it stops the lane,
// so for a few hundred ms after the disconnect event both lanes still looked "up". The reconnect's first poll, in the
// same manager pass as the loss, then saw both buds playing and ended the search at once (4d run 2: the missing bud
// was never looked for, left or right). g_conns[slot].up is cleared by the host task before the event is posted.
bool lanePlays(const int slot) {
  return s_radioUp && s_hooksOk && g_conns && slot >= 0 && slot < 2 && g_conns[slot].up && cis_lane_established(slot);
}

// 6c: the output chosen in Settings > Audio is the wired one. Read from the saved choice, so it holds from start-up
// on, before anything has switched the route; routeChanged() keeps it up to date for the manager task. Main task
// only (the requests from the screens and the console arrive there).
bool wiredChosenNow() {
  const bool wired = !audio::Output::earbudsFor(audio::settings().output);
  s_wiredChosen = wired;
  return wired;
}

// 6c: a connect or a search asked while the wired output is chosen is refused, whoever asks; the log says so.
bool refusedForWired(const leaudio::LinkAsk ask, const bool wiredChosen) {
  if (leaudio::linkAskStands(ask, wiredChosen)) return false;
  audio::log::trace("lea: %s refused: the wired USB-C output is chosen", leaudio::linkAskName(ask));
  return true;
}

}  // namespace

// ---------------------------------------------------------------------------------------------
// Output and events (as Build B's main.cpp; P() writes to the reader's serial transport)
void P(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  int n = vsnprintf(s_pbuf, sizeof(s_pbuf), fmt, ap);
  va_end(ap);
  if (n < 0) return;
  if (n >= (int)sizeof(s_pbuf)) n = sizeof(s_pbuf) - 1;
  logSerial.write((const uint8_t*)s_pbuf, n);
}

void print_sb(const Sb& s) { logSerial.write((const uint8_t*)s.b, s.n); }

void fmt_addr(char out[32], const ble_addr_t& a) {
  const char* t = "?";
  switch (a.type) {
    case BLE_ADDR_PUBLIC:
      t = "public";
      break;
    case BLE_ADDR_RANDOM:
      t = (a.val[5] >> 6) == 3   ? "random static"
          : (a.val[5] >> 6) == 1 ? "random RPA"
          : (a.val[5] >> 6) == 0 ? "random NRPA"
                                 : "random";
      break;
    case BLE_ADDR_PUBLIC_ID:
      t = "public-id";
      break;
    case BLE_ADDR_RANDOM_ID:
      t = "random-id";
      break;
  }
  snprintf(out, 32, "%02x:%02x:%02x:%02x:%02x:%02x (%s)", a.val[5], a.val[4], a.val[3], a.val[2], a.val[1], a.val[0],
           t);
}

bool ev_post(const Ev& e) {
  if (!s_q || xQueueSend(s_q, &e, 0) != pdTRUE) {
    s_drops.fetch_add(1);
    return false;
  }
  return true;
}

static void ev_vlog(TickType_t wait, const char* fmt, va_list ap) {
  Ev mine;  // on the caller's stack, as in Build B (the CIS task and the NimBLE host task both log through here)
  mine.type = EV_LOG;
  int n = vsnprintf((char*)mine.data, sizeof(mine.data), fmt, ap);
  mine.len = n < 0 ? 0 : (n >= (int)sizeof(mine.data) ? sizeof(mine.data) - 1 : n);
  if (!s_q || xQueueSend(s_q, &mine, wait) != pdTRUE) s_drops.fetch_add(1);
}

void ev_log(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  ev_vlog(0, fmt, ap);
  va_end(ap);
}

void ev_log_wait(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  ev_vlog(pdMS_TO_TICKS(50), fmt, ap);
  va_end(ap);
}

static void print_notify(int slot, const Ev& e) {
  static char (&buf)[1024] = lea_psram<char[1024]>();  // c.9.2: PSRAM
  Sb s(buf, sizeof(buf));
  const Chr* c = chr_by_val_in(slot, e.handle);
  uint16_t u = c ? uuid16_of(c->uuid) : 0;
  s.f("[NOTIFY-%s] %s handle 0x%04x", slot >= 0 ? slot_tag(slot) : "?", e.adv_type ? "indication" : "notification",
      e.handle);
  if (u) s.f(" (0x%04x %s)", u, uuid16_name(u));
  s.f(" %d bytes: ", e.status);
  s.hex(e.data, e.len);
  s.f("\n");
  if ((u == CHR_AVAIL_CTX || u == CHR_SUPP_CTX) && e.len >= 4) {
    s.f("[PACS]   contexts now: sink 0x%04x = ", le16(e.data));
    fmt_contexts(s, le16(e.data));
    s.f("; source 0x%04x = ", le16(e.data + 2));
    fmt_contexts(s, le16(e.data + 2));
    s.f("\n");
    if (u == CHR_AVAIL_CTX && slot >= 0) g_conns[slot].avail_ctx_sink = le16(e.data);
  } else if ((u == CHR_SINK_PAC || u == CHR_SRC_PAC)) {
    fmt_pac(s, "[PACS]", e.data, e.len);
  }
  print_sb(s);
  if (u == CHR_VOL_STATE) vcs_on_notify(slot, e.data, e.len);
}

namespace {
// Reader: what a disconnect means for the listener (the reason the bud gave).
void noteDisconnect(const Ev& e) {
  int slot = -1;
  for (int i = 0; i < 2; i++)
    if (g_conns && g_conns[i].handle == e.conn && !g_conns[i].up) slot = i;
  int r = e.status;
  int hci = (r >= BLE_HS_ERR_HCI_BASE && r < BLE_HS_ERR_HCI_BASE + 0x100) ? r - BLE_HS_ERR_HCI_BASE : -1;
  const char* what = hci == 0x13   ? "put away or switched off (the bud ended the link)"
                     : hci == 0x08 ? "out of range (supervision timeout)"
                     : hci == 0x16 ? "disconnected by the Picco"
                     : hci == 0x3E ? "connection failed"
                                   : "disconnected";
  if (slot >= 0) {
    char d[48];
    snprintf(d, sizeof(d), "%s", what);
    step(slot, LeBudState::Absent, d);
    P("[LEA] %s bud: %s (HCI reason 0x%02x)\n", slot_name(slot), what, hci < 0 ? 0 : hci);
    if (!s_userDisconnected && hci != 0x16 && !stopAsked()) {
      // Reader (C2): look for them again for a while; both buds put away at once still gets the window (they may
      // come straight back out of the case), and its end is shown on the screen. 4c: a loss while it is already
      // looking does not start the count again (reconnect_pure.h). 4d: either slot's bud may be the one that plays on
      // (until 4d only the left slot's could: its CIS carried the group).
      const bool otherPlays = lanePlays(slot ^ 1);
      if (!s_rc.active())
        audio::log::trace("lea: %s bud lost (%s): looking for it again%s", slot_name(slot), what,
                          otherPlays ? ", the other one plays on" : "");
      s_rc.lost(millis(), otherPlays, s_autoMs);
    }
  }
}
}  // namespace

void pump_events() {
  static Ev e;
  static uint32_t last_drops = 0;
  while (s_q && xQueueReceive(s_q, &e, 0) == pdTRUE) {
    switch (e.type) {
      case EV_ADV:
        scan_on_adv(e);
        break;
      case EV_DISC_DONE:
        scan_on_done(e.status);
        break;
      case EV_NOTIFY: {
        int slot = conn_slot_by_handle(e.conn);
        if (!ascs_on_notify(slot, e.handle, e.data, e.len)) print_notify(slot, e);
        break;
      }
      case EV_DISCONN:
        conn_on_disconnect(e);
        noteDisconnect(e);
        break;
      case EV_ENC:
        conn_on_enc(e);
        break;
      case EV_MTU:
        P("[CONN] MTU updated (handle %u): %d\n", e.conn, e.status);
        break;
      case EV_LOG:
        P("%.*s\n", e.len, (const char*)e.data);
        break;
    }
  }
  xscan_poll();
  uint32_t d = s_drops.load();
  if (d != last_drops) {
    P("[WARN] event queue overflow: %lu event(s) dropped so far\n", (unsigned long)d);
    last_drops = d;
  }
}

namespace {
void refreshStatus();
void applyVolume();
void stopAll(const char* why, bool disconnect);
bool s_inShutdown = false;
unsigned long s_statusAt = 0;
}  // namespace

void pump_for(uint32_t ms) {
  uint32_t t0 = millis();
  do {
    s_beatMs = millis();
    pump_events();
    // Reader: the screen sees the steps of a long procedure as they happen, not only when it ends.
    if (millis() - s_statusAt >= 50) {
      s_statusAt = millis();
      refreshStatus();
    }
    // Reader: sleep or Wi-Fi waiting: let the buds go now; the procedure that is running fails at its next wait.
    if (s_cmdShutdown.load() == 1 && !s_inShutdown) {
      s_inShutdown = true;
      s_userDisconnected = true;  // 4c: asked for: nothing is looked for again
      s_rc.cancel();
      stopAll("sleep / Wi-Fi", true);
      s_inShutdown = false;
    }
    vTaskDelay(pdMS_TO_TICKS(5));
  } while (millis() - t0 < ms);
}

// ---------------------------------------------------------------------------------------------
// The audio side Build B's audio.cpp had (the tone generator is gone: frames come from the reader's engine)
void audio_stats_take(int lane, AudioStats* out) {
  audio::Lc3Encoder::Timing t;
  audio::leDefaultLc3().takeLaneTiming(lane, t);
  out->encoded = t.frames;
  out->late_skips = 0;
  out->t_min_us = t.minUs;
  out->t_max_us = t.maxUs;
  out->t_sum_us = (uint32_t)t.sumUs;
  out->t_n = t.frames;
}

void audio_status() {
  ev_log("[AUDIO] reader engine -> LC3 lanes (48 kHz, 10 ms, %d octets): left %s, right %s; FIFO %lu ms, %lu ms queued",
         cis_octets_active(), cis_lane_established(0) ? "on" : "off", cis_lane_established(1) ? "on" : "off",
         (unsigned long)(audio::Output::get().leStream().fifoFrames() * 1000 / audio::le::kRate),
         (unsigned long)audio::Output::get().leStream().queuedMs());
}

void audio_lane_start(int lane) {
  P("[AUDIO] %s: ASE Streaming -> the reader's sound from now on (zero-length SDUs while nothing plays)\n",
    slot_name(lane));
}

void audio_lane_stop(int lane) { P("[AUDIO] %s: frames stopped (ASE left Streaming)\n", slot_name(lane)); }

void lea_volume_report(int slot, uint8_t vol, uint8_t mute, bool ours) {
  (void)mute;
  if (slot < 0 || slot > 1) return;
  s_vol[slot] = vol;
  s_volByBud[slot] = !ours;  // a touch gesture on the bud; the player follows only those
  s_volChanges[slot] = s_volChanges[slot] + 1;
}

namespace {

// ---------------------------------------------------------------------------------------------
// Settings (NVS). Written only when they change: a bud reached under a new address, a console setting.
lknown::Addr toKnown(const ble_addr_t& a) {
  lknown::Addr k;
  k.type = a.type;
  memcpy(k.val, a.val, 6);
  return k;
}
ble_addr_t fromKnown(const lknown::Addr& k) {
  ble_addr_t a;
  a.type = k.type;
  memcpy(a.val, k.val, 6);
  return a;
}

// The chosen device's working copy (s_dev, s_set's addresses and SIRK, s_byRank) into its entry, and back.
void syncCurrent() {
  if (!s_have || s_known.current < 0) return;
  lknown::Device& d = s_known.dev[s_known.current];
  d.used = 1;
  d.quirk = s_dev.quirk;
  d.pair = s_dev.pair ? 1 : 0;
  d.byRank = s_byRank ? 1 : 0;
  memcpy(d.name, s_dev.name, sizeof(d.name));
  d.chosen = toKnown(s_dev.addr);
  for (int i = 0; i < 2; i++) {
    d.haveAddr[i] = s_set.haveAddr[i];
    d.addr[i] = toKnown(s_set.addr[i]);
  }
  d.haveSirk = s_set.haveSirk;
  memcpy(d.sirk, s_set.sirk, 16);
}
void loadCurrent() {
  s_have = s_known.current >= 0 && s_known.dev[s_known.current].used;
  s_dev = ChosenDev{};
  memset(s_set.haveAddr, 0, sizeof(s_set.haveAddr));
  memset(s_set.addr, 0, sizeof(s_set.addr));
  s_set.haveSirk = 0;
  memset(s_set.sirk, 0, sizeof(s_set.sirk));
  s_byRank = false;
  if (!s_have) return;
  const lknown::Device& d = s_known.dev[s_known.current];
  s_dev.quirk = d.quirk;
  s_dev.pair = d.pair != 0;
  memcpy(s_dev.name, d.name, sizeof(s_dev.name));
  s_dev.name[sizeof(s_dev.name) - 1] = 0;
  s_dev.addr = fromKnown(d.chosen);
  for (int i = 0; i < 2; i++) {
    s_set.haveAddr[i] = d.haveAddr[i];
    s_set.addr[i] = fromKnown(d.addr[i]);
  }
  s_set.haveSirk = d.haveSirk;
  memcpy(s_set.sirk, d.sirk, 16);
  s_byRank = d.byRank != 0;
}

// What the search and the set-up do for the chosen device and for no other: its quirk entry (or none), its name as a
// search fallback, and the SIRK its set members' RSIs are resolved with.
void applyPolicy() {
  const lquirk::Quirk* q = quirkNow();
  g_lea_quirk = q;
  xscan_set_name(!q && s_have ? s_dev.name : "");
}
void applySirk() {
  if (s_have && s_set.haveSirk) scan_set_sirk(s_set.sirk);
  else scan_clear_sirk();
}

// The remembered devices from NVS. Nothing stored in build 6's form: what the builds before kept becomes the first
// entry - earbuds whose addresses are stored were the Zen Air Plus pair on its own path (its quirk entry now), a
// "chosen device" any other. s_set must already hold the stored settings.
void loadDevice(Preferences& p, bool byRankStored) {
  lknown::Store st;
  if (p.isKey("known") && p.getBytesLength("known") == sizeof(st) && p.getBytes("known", &st, sizeof(st)) == sizeof(st) &&
      lknown::valid(st)) {
    s_known = st;
    loadCurrent();
  } else {
    struct OldDev {  // builds before 6 (NVS lea_buds/dev)
      uint8_t kind = 0;
      ble_addr_t addr = {};
      char name[32] = {};
    } od;
    const bool haveOld = p.isKey("dev") && p.getBytesLength("dev") == sizeof(OldDev) && p.getBytes("dev", &od, sizeof(od)) == sizeof(od) &&
                         od.kind <= 1;
    lknown::reset(s_known);
    if ((haveOld && od.kind == 1) || s_set.haveAddr[0] || s_set.haveAddr[1]) {
      s_have = true;
      s_dev = ChosenDev{};
      s_dev.quirk = haveOld && od.kind == 1 ? 0 : lquirk::kZenAirPlus;
      if (haveOld && od.kind == 1) {
        s_dev.addr = od.addr;
        memcpy(s_dev.name, od.name, sizeof(s_dev.name));
        s_dev.name[sizeof(s_dev.name) - 1] = 0;
      }
      s_dev.pair = s_dev.quirk != 0;
      s_byRank = byRankStored;
      s_known.current = 0;
      s_known.dev[0].stamp = 1;
      syncCurrent();
    } else {
      s_have = false;
    }
  }
  s_devLoaded = true;
  applyPolicy();
}

void buildRows();

// The remembered device before the radio task has started (Settings > Audio shows its name).
void peekDevice() {
  if (s_devLoaded) return;
  Preferences p;
  if (p.begin("lea_buds", true)) {
    Settings s;
    if (p.getBytesLength("set") == sizeof(Settings) && p.getBytes("set", &s, sizeof(s)) == sizeof(s)) s_set = s;
    loadDevice(p, p.getUChar("byrank", 0) != 0);
    p.end();
  } else {
    lknown::reset(s_known);
  }
  s_devLoaded = true;
  buildRows();
}

// 6f: a device is chosen and has been reached before (an address stored for it): an opened player may connect it.
bool rememberedNow() { return s_have && (s_set.haveAddr[0] || s_set.haveAddr[1]); }

// Is a device chosen? Or one connected right now (the console's diagnostics).
bool deviceSaved() {
  if (s_have) return true;
  return s_radioUp && g_conns && (g_conns[0].up || g_conns[1].up);
}

// Its name for the screens: the name it advertises; until that has been stored (a pair remembered by a build before
// 6), its quirk entry's label; "" when nothing is chosen.
const char* deviceName() {
  if (!s_have) return "";
  if (s_dev.name[0]) return s_dev.name;
  const lquirk::Quirk* q = quirkNow();
  return q ? q->label : "";
}

// The list for the screen and the console: remembered devices, then those the last search heard.
void buildRows() {
  lknown::Nearby* const near = listState().near;
  for (int i = 0; i < s_nlist; i++) {
    near[i].addr = toKnown(s_list[i].addr);
    memcpy(near[i].name, s_list[i].name, sizeof(near[i].name));
    near[i].pair = s_list[i].pair;
    near[i].quirk = s_list[i].quirk;
  }
  lknown::Row* const rows = listState().work;
  const int n = lknown::build_rows(s_known, near, s_nlist, rows, lknown::kListMax);
  for (int i = 0; i < n; i++)
    if (!rows[i].name[0] && rows[i].known >= 0) {  // a pair remembered before build 6: no advertised name stored yet
      const lquirk::Quirk* q = lquirk::by_id(s_known.dev[rows[i].known].quirk);
      copyText(rows[i].name, sizeof(rows[i].name), q ? q->label : "");
    }
  portENTER_CRITICAL(&s_mux);
  memcpy(s_rows, rows, sizeof(listState().rows));
  s_nrows = n;
  portEXIT_CRITICAL(&s_mux);
}

// 6j: Settings > Audio > Earbud link. Indoor: LE 2M at the stored packet size (155 octets unless LEA OCT chose another).
// Outdoor: LE 1M at 100 octets (the only size that fits at 1M). Only while no stream runs; the earbuds are configured
// with it at the next connect.
void applyLinkMode(const char* when) {
  if (cis_active()) return;
  const bool outdoor = audio::settings().earbudLink == 1;
  if (outdoor) {
    if (cis_octets() != 100) cis_set_octets(100);
    cis_set_phy(1);
  } else {
    cis_set_phy(2);
    const int want = s_octStored ? s_octStored : kOctDefault;
    if (cis_octets() != want) {
      const char* why = cis_set_octets(want);
      if (why && want != 100) cis_set_octets(100);
    }
  }
  char line[96];
  snprintf(line, sizeof(line), "earbud link %s: LE %s, %d octets (%d kbit/s per ear) %s", outdoor ? "Outdoor" : "Indoor",
           cis_phy() == 2 ? "2M" : "1M", cis_octets(), cis_octets() * 8 / 10, when);
  P("[LEA] %s\n", line);
  audio::log::link(line);
}

void loadSettings() {
  Preferences p;
  if (!p.begin("lea_buds", true)) return;
  Settings s;
  if (p.getBytesLength("set") == sizeof(Settings) && p.getBytes("set", &s, sizeof(s)) == sizeof(s)) s_set = s;
  s_octStored = p.getUChar("oct", 0);         // c.9.6
  loadDevice(p, p.getUChar("byrank", 0) != 0);  // c.9.5's byrank belongs to the chosen device (build 6)
  p.end();
  buildRows();
  applyLinkMode("at radio start");
  if (s_set.ownAddr > 1) s_set.ownAddr = 0;
  if (s_set.autoMs < 10000 || s_set.autoMs > 900000) s_set.autoMs = 120000;
  g_lea_own_addr = s_set.ownAddr;
  s_autoMs = s_set.autoMs;
}

bool s_setDirty = false;  // c.9.4 FAST: settings waiting for the stream to stop (no flash write while streaming)
void saveSettings() {
  // c.9.4 FAST: an NVS write stops both cores' caches for tens of milliseconds (c3.log: a bond write stalled the encoder
  // about 120 ms, "late 12"); while a CIS runs the settings wait until it stops.
  if (s_connFast && s_radioUp && s_hooksOk && cis_active()) {
    if (!s_setDirty) P("[LEA] settings kept until the stream stops (no flash write while streaming)\n");
    s_setDirty = true;
    return;
  }
  s_setDirty = false;
  Preferences p;
  if (!p.begin("lea_buds", false)) {
    P("[LEA] settings: NVS namespace lea_buds could not be opened\n");
    return;
  }
  syncCurrent();  // Build 6
  s_nameDirty = false;
  p.putBytes("set", &s_set, sizeof(s_set));
  p.putUChar("byrank", s_byRank ? 1 : 0);  // c.9.5
  p.putUChar("oct", s_octStored);           // c.9.6
  p.putBytes("known", &s_known, sizeof(s_known));  // Build 6
  p.end();
  P("[LEA] settings saved (NVS lea_buds)\n");
}

// c.9.4: "[T] +s.ss <step>" from the start of the procedure, so a session shows where the time goes.
void stepT(const char* what) {
  copyText(s_stepWhat, sizeof(s_stepWhat), what);
  const uint32_t ms = millis() - s_stepT0;
  P("[T] +%lu.%02lu s %s\n", (unsigned long)(ms / 1000), (unsigned long)(ms % 1000 / 10), what);
}

// c.9.5: FAST failed after a bud was connected: this attempt goes on the sequential way, the next one is fast again
// (c.9.4 switched to SEQ for the whole session).
void fastFallback(const char* why) {
  if (!fastNow()) return;
  s_attemptSeq = true;
  P("[CONN] fast connection failed at \"%s\" (%s): this attempt again the sequential way; the next one is fast "
    "again\n",
    s_stepWhat, why);
}

// c.9.4: which stored address belongs to the bud of this rank (FAST keeps them by rank: 0 left, 1 right).
int addrIndexFor(int slot) {
  if (g_conns[slot].rank >= 1 && g_conns[slot].rank <= 2) return g_conns[slot].rank - 1;  // c.9.5: both paths
  return slot;
}

void rememberBud(int slot) {
  s_openNoBond = false;  // 6f: called once a bud is secured (it has its bond now)
  if (slot < 0 || slot > 1 || !g_conns[slot].up || !g_slot_lea[slot]) return;
  if (s_nameDirty) saveSettings();  // Build 6: the device's advertised name, learnt at this connection
  const ble_addr_t& a = g_conns[slot].peer;
  const int ix = addrIndexFor(slot);
  if (ix != slot) {  // c.9.4 FAST: by rank (the right bud alone in the left slot keeps the right bud's entry)
    bool changed = !s_set.haveAddr[ix] || ble_addr_cmp(&s_set.addr[ix], &a) != 0;
    if (s_set.haveAddr[ix ^ 1] && ble_addr_cmp(&s_set.addr[ix ^ 1], &a) == 0) {
      s_set.haveAddr[ix ^ 1] = 0;  // an older entry put this bud under the other rank
      changed = true;
    }
    if (!changed) return;
    s_set.addr[ix] = a;
    s_set.haveAddr[ix] = 1;
    saveSettings();
    return;
  }
  bool changed = !s_set.haveAddr[slot] || ble_addr_cmp(&s_set.addr[slot], &a) != 0;
  if (g_conns[slot].sirk_known && (!s_set.haveSirk || memcmp(s_set.sirk, g_conns[slot].sirk, 16) != 0)) {
    memcpy(s_set.sirk, g_conns[slot].sirk, 16);
    s_set.haveSirk = 1;
    changed = true;
  }
  if (!changed) return;
  s_set.addr[slot] = a;
  s_set.haveAddr[slot] = 1;
  saveSettings();
}

void listBonds() {
  ble_addr_t peers[MYNEWT_VAL(BLE_STORE_MAX_BONDS)];
  int n = 0;
  ble_store_util_bonded_peers(peers, &n, MYNEWT_VAL(BLE_STORE_MAX_BONDS));
  P("[SEC] %d stored bond(s) in NVS (max %d): the reader uses them for the buds' LE Audio identities (encryption "
    "restarts"
    " from a bond; a bud that lost its half is paired again); \"Forget earbuds\" (LEA F) clears them\n",
    n, MYNEWT_VAL(BLE_STORE_MAX_BONDS));
  for (int i = 0; i < n; i++) {
    char as[32];
    fmt_addr(as, peers[i]);
    P("[SEC]   %s\n", as);
  }
}

// Build 6: the bond store is full (4 bonds, shared with the page turner) and a new device pairs. Until build 6 the
// oldest bond went, whoever's it was - pairing a third device could cost the chosen earbuds their bond. Now: never the
// chosen device's, a page turner remote's, or a connected device's; first a bond no remembered device owns, then the
// remembered device chosen longest ago (lea_known.h bond_to_drop). Nothing may go: the host's own choice, as before.
// Runs in the NimBLE host task.
bool pageTurnerAddress(const ble_addr_t& a);
int storeStatus(struct ble_store_status_event* ev, void* arg) {
  if (ev->event_code == BLE_STORE_EVENT_OVERFLOW &&
      (ev->overflow.obj_type == BLE_STORE_OBJ_TYPE_OUR_SEC || ev->overflow.obj_type == BLE_STORE_OBJ_TYPE_PEER_SEC)) {
    ble_addr_t peers[MYNEWT_VAL(BLE_STORE_MAX_BONDS)];
    int n = 0;
    if (ble_store_util_bonded_peers(peers, &n, MYNEWT_VAL(BLE_STORE_MAX_BONDS)) == 0 && n > 0) {
      lknown::Addr a[MYNEWT_VAL(BLE_STORE_MAX_BONDS)];
      bool keep[MYNEWT_VAL(BLE_STORE_MAX_BONDS)];
      for (int i = 0; i < n; i++) {
        a[i].type = peers[i].type;
        memcpy(a[i].val, peers[i].val, 6);
        keep[i] = pageTurnerAddress(peers[i]);
        for (int k = 0; k < 2; k++) {
          if (g_conns && g_conns[k].up && memcmp(g_conns[k].peer.val, peers[i].val, 6) == 0) keep[i] = true;
          if (s_set.haveAddr[k] && memcmp(s_set.addr[k].val, peers[i].val, 6) == 0) keep[i] = true;
        }
        if (ev->overflow.value && memcmp(ev->overflow.value->sec.peer_addr.val, peers[i].val, 6) == 0) keep[i] = true;
      }
      const int v = lknown::bond_to_drop(s_known, a, keep, n);
      if (v >= 0) {
        ev_log("[SEC] bond store full (%d): the bond of %02x:%02x:%02x:%02x:%02x:%02x goes (%s); the chosen device's and the page "
               "turner's stay", n, peers[v].val[5], peers[v].val[4], peers[v].val[3], peers[v].val[2], peers[v].val[1],
               peers[v].val[0], lknown::owner(s_known, a[v]) >= 0 ? "the remembered device chosen longest ago" : "no remembered device's");
        return ble_gap_unpair(&peers[v]);
      }
    }
  }
  return ble_store_util_status_rr(ev, arg);
}

// ---------------------------------------------------------------------------------------------
// Starting the radio: self-checks first, so a controller or ROM that is not the proven one refuses instead of crashing.
void ramLine(const char* when, bool last = false) { ::logMemoryStats(when, last); }

// CrossFade 4b: [MEM] "Stream start" when the first CIS is asked for, "Stream stopped" once none runs any more.
bool s_streamUp = false;
void noteStreamEnd() {
  if (!s_streamUp || (s_radioUp && s_hooksOk && cis_active())) return;
  s_streamUp = false;
  ramLine("Stream stopped");
}

// CrossFade 4b: a stream is not started into too little internal RAM. What a start takes of it: the LC3 encoder
// states (2 x 5.4 KB) and the encoder task's stack (8 KB) the first time, which AudioOutputLe.cpp puts in PSRAM
// instead when internal RAM is short, and what NimBLE and the controller take for a moment while the buds are set
// up (7.6 KB at most in the 4a hardware run). With 20 KB free and an 8 KB block the start cannot run the heap
// dry; with less it is refused and the status line says so (4a went down to 480 bytes free without a word).
// 6c: a second earbud joining a running stream needs far less (leaudio::streamNeed, reconnect_pure.h).
char s_startRefused[48] = "";
// say: a refusal is logged and shown (7a-11: not while memory is still to be asked for, streamRamOrAsk()).
bool streamRamOk(const char* tag, const bool otherLaneStreams, const bool say = true) {
  const uint32_t free = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  const uint32_t largest = (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
  const leaudio::StreamNeed need = leaudio::streamNeed(otherLaneStreams);
  const uint32_t kStreamNeedFree = need.free;
  const uint32_t kStreamNeedLargest = need.largest;
  if (leaudio::streamRamEnough(free, largest, otherLaneStreams)) {
    s_startRefused[0] = '\0';
    return true;
  }
  if (!say) return false;
  if (free < kStreamNeedFree)
    snprintf(s_startRefused, sizeof(s_startRefused), "Not enough memory to play (%u of %u KB free)",
             (unsigned)(free / 1024), (unsigned)(kStreamNeedFree / 1024));
  else
    snprintf(s_startRefused, sizeof(s_startRefused), "Not enough memory to play (largest block %u KB)",
             (unsigned)(largest / 1024));
  P("[%s] stream start REFUSED: internal RAM free %u (needed %u), largest block %u (needed %u). Close the book or "
    "app that holds the memory, or restart, then play again\n",
    tag, (unsigned)free, (unsigned)kStreamNeedFree, (unsigned)largest, (unsigned)kStreamNeedLargest);
  audio::log::line("earbuds: play not started: internal RAM free %u (needed %u), largest block %u (needed %u)",
                   (unsigned)free, (unsigned)kStreamNeedFree, (unsigned)largest, (unsigned)kStreamNeedLargest);
  return false;
}

// 7a-11: memory for the first earbud's stream, given back by whoever holds some it can let go of at once (the radio's
// Wi-Fi, idle but kept for a few minutes: radio::device::loop() says so every main-loop pass and answers the ask).
// Until 7a-11 the radio let its Wi-Fi go at every new source instead, needed or not.
std::atomic<bool> s_memHeld{false};
enum : uint8_t { kMemNone, kMemAsked, kMemGiven, kMemNotGiven };
std::atomic<uint8_t> s_memAsk{kMemNone};
constexpr uint32_t kMemAskWaitMs = 5000;  // the main task's turn (a screen's refresh) and Wi-Fi's teardown (~0.4 s)

// A stream start's memory check (manager task). A first earbud's start that finds too little asks for memory back
// when some is held, waits for the answer (the link's events go on meanwhile), and checks again; the refusal is
// logged only once it stands.
bool streamRamOrAsk(const char* tag, const bool otherLaneStreams) {
  const bool canAsk = leaudio::memoryWorthAsking(otherLaneStreams, s_memHeld.load());
  if (streamRamOk(tag, otherLaneStreams, !canAsk)) return true;
  if (!canAsk) return false;
  P("[%s] internal RAM free %u, largest %u: short for the stream; the radio's idle Wi-Fi is asked to let go\n", tag,
    (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
    (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
  const uint32_t t0 = millis();
  s_memAsk.store(kMemAsked);
  while (s_memAsk.load() == kMemAsked && millis() - t0 < kMemAskWaitMs) pump_for(20);
  const uint8_t answer = s_memAsk.exchange(kMemNone);
  audio::log::line("earbuds: memory short for the stream: %s after %lu ms | internal RAM free %u, largest %u",
                   answer == kMemGiven      ? "the radio's idle Wi-Fi let go"
                   : answer == kMemNotGiven ? "nothing was given back"
                                            : "no answer",
                   (unsigned long)(millis() - t0), (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                   (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
  return streamRamOk(tag, otherLaneStreams);
}

bool ensureRadio() {
  if (s_radioUp) return s_hooksOk;
  if (s_radioTried && !s_radioRetry) return false;
  s_radioTried = true;
  s_radioRetry = false;
  size_t heap0 = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  size_t largest0 = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
  P("[LEA] starting the radio: internal RAM free %u (largest %u), PSRAM free %u | controller library %s (%s) | ESP-IDF "
    "%s,"
    " Arduino %d.%d.%d\n",
    (unsigned)heap0, (unsigned)largest0, (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
    CROSSFADE_LEA_CTRL_LIB_SHA, CROSSFADE_LEA_CTRL_LIB_OK ? "the pinned one" : "NOT the pinned one",
    esp_get_idf_version(), ESP_ARDUINO_VERSION_MAJOR, ESP_ARDUINO_VERSION_MINOR, ESP_ARDUINO_VERSION_PATCH);
  // c.9.2: every refusal says why on serial too (c.9.1 only put it on the screen).
  if (!CROSSFADE_LEA_CTRL_LIB_OK) {
    copyText(s_hooksWhy, sizeof(s_hooksWhy), "Bluetooth library not the checked one");
    P("[LEA] radio REFUSED: %s\n", s_hooksWhy);
    return false;
  }
#if !(ESP_ARDUINO_VERSION_MAJOR == 3 && ESP_ARDUINO_VERSION_MINOR == 3 && ESP_ARDUINO_VERSION_PATCH == 11)
  copyText(s_hooksWhy, sizeof(s_hooksWhy), "Arduino-ESP32 is not 3.3.11");
  P("[LEA] radio REFUSED: %s\n", s_hooksWhy);
  return false;
#endif
  // CrossFade 4b: the CIS records and frame rings come from the heap now (cis_mem_alloc below): asked for on top.
  const uint32_t ramNeed = s_ramMin + (uint32_t)cis_mem_bytes();
  // 7a-15: short, with the radio's idle Wi-Fi held (memoryHeld()), it is asked to let go first, as a stream start
  // asks (streamRamOrAsk()), and the memory is looked at again. Wi-Fi in use (a Find request, a download) does not
  // answer in time and is not interrupted: the start is refused as before.
  if (leaudio::radioStartPlan((uint32_t)heap0, (uint32_t)largest0, ramNeed, kRadioLargestNeed, s_ramMin != 0,
                              s_memHeld.load()) == leaudio::RadioStart::Ask) {
    P("[LEA] internal RAM free %u, largest %u: short for the radio; the radio's idle Wi-Fi is asked to let go\n",
      (unsigned)heap0, (unsigned)largest0);
    const uint32_t t0 = millis();
    s_memAsk.store(kMemAsked);
    while (s_memAsk.load() == kMemAsked && millis() - t0 < kMemAskWaitMs) vTaskDelay(pdMS_TO_TICKS(20));
    const uint8_t answer = s_memAsk.exchange(kMemNone);
    heap0 = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    largest0 = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
    audio::log::line("earbuds: memory short for Bluetooth: %s after %lu ms | internal RAM free %u, largest %u",
                     answer == kMemGiven      ? "the radio's idle Wi-Fi let go"
                     : answer == kMemNotGiven ? "nothing was given back"
                                              : "no answer",
                     (unsigned long)(millis() - t0), (unsigned)heap0, (unsigned)largest0);
  }
  if (s_ramMin && (heap0 < ramNeed || largest0 < kRadioLargestNeed)) {
    // Short for the screen (under 48 characters, shown under "Bluetooth is not available" since c.9.7); the numbers
    // in full on serial and in the route trace. (After wired audio the USB host keeps its memory until a restart:
    // 5l restarts by itself before this is reached, network/NetPlan.h "Wired, then earbuds".)
    if (heap0 < ramNeed)
      snprintf(s_hooksWhy, sizeof(s_hooksWhy), "Not enough memory: %u KB free, %u KB needed", (unsigned)(heap0 / 1024),
               (unsigned)((ramNeed + 1023) / 1024));
    else
      snprintf(s_hooksWhy, sizeof(s_hooksWhy), "Not enough memory: largest block %u KB of %u", (unsigned)(largest0 / 1024),
               (unsigned)(kRadioLargestNeed / 1024));
    audio::log::trace("lea: radio not started: internal RAM free %u (needed %u), largest %u (needed %u)%s",
                      (unsigned)heap0, (unsigned)ramNeed, (unsigned)largest0, (unsigned)kRadioLargestNeed,
                      audio::Output::get().usbHostStarted() ? ", USB host running" : "");
    P("[LEA] radio REFUSED: internal RAM free %u (needed %u), largest block %u (needed %u). LEA RAMMIN <bytes> changes"
      " the check for this session (0: no check), then Connect again\n",
      (unsigned)heap0, (unsigned)ramNeed, (unsigned)largest0, (unsigned)kRadioLargestNeed);
    s_radioRetry = true;  // not a fault of the radio: the next Connect checks again
    return false;
  }
  if (!s_q) s_q = xQueueCreateWithCaps(96, sizeof(Ev), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!s_q) s_q = xQueueCreate(96, sizeof(Ev));
  gatt_init();
  if (!s_q || !g_conns) {
    copyText(s_hooksWhy, sizeof(s_hooksWhy), "no memory for the event queue / connection tables");
    P("[LEA] radio REFUSED: %s\n", s_hooksWhy);
    return false;
  }
  loadSettings();
  // CrossFade: the page turner's stack must be down before this one comes up (one controller, one NimBLE host).
  // The claim keeps it from starting; the main loop stops it and reports when it is down.
  s_pageTurnerDown = false;
  s_claim = true;
  {
    const uint32_t t0 = millis();
    while (!s_pageTurnerDown.load() && millis() - t0 < 6000) vTaskDelay(pdMS_TO_TICKS(20));
    if (!s_pageTurnerDown.load() || NimBLEDevice::isInitialized()) {
      copyText(s_hooksWhy, sizeof(s_hooksWhy), "The page turner's Bluetooth is still on");
      P("[LEA] radio REFUSED: the Bluetooth page turner did not stop within 6 s (%s). Try again\n",
        NimBLEDevice::isInitialized() ? "its stack is still up" : "the main loop did not report it down");
      audio::log::trace("lea: radio not started: the page turner's Bluetooth did not stop");
      s_claim = false;
      s_radioRetry = true;
      return false;
    }
    P("[LEA] the Bluetooth page turner is off (waited %lu ms); it stays off until the earbud link is shut down\n",
      (unsigned long)(millis() - t0));
  }
  // CrossFade 4b: the CIS records and frame rings first (internal RAM, 19.5 KB in two pieces), so they sit together
  // ahead of what the controller and NimBLE take; then the largest block must still hold NimBLE's largest pool.
  if (!cis_mem_alloc() ||
      (s_ramMin && heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) < kRadioLargestNeed)) {
    const unsigned largestNow = (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
    cis_mem_free();
    snprintf(s_hooksWhy, sizeof(s_hooksWhy), "Not enough memory: largest block %u KB of %u", largestNow / 1024,
             (unsigned)(kRadioLargestNeed / 1024));
    P("[LEA] radio REFUSED: no room for the link's own tables (%u bytes) and a %u-byte block after them (largest "
      "block %u)\n", (unsigned)cis_mem_bytes(), (unsigned)kRadioLargestNeed, largestNow);
    audio::log::trace("lea: radio not started: no room for the link's tables (largest block %u)", largestNow);
    s_claim = false;
    s_radioRetry = true;
    return false;
  }
  s_leStartsController = true;
  g_lea_owns_radio = true;
  const bool hostUp = NimBLEDevice::init("CrossFade");
  s_leStartsController = false;
  if (!hostUp) {
    cis_mem_free();
    g_lea_owns_radio = false;
    copyText(s_hooksWhy, sizeof(s_hooksWhy), "Bluetooth did not start");
    P("[LEA] radio REFUSED: NimBLE / the controller did not start (see the lines above)\n");
    audio::log::trace("lea: radio not started: NimBLEDevice::init failed");
    if (NimBLEDevice::isInitialized()) NimBLEDevice::deinit(true);
    s_claim = false;
    s_radioRetry = true;
    return false;
  }
  ble_hs_cfg.sm_io_cap = BLE_HS_IO_NO_INPUT_OUTPUT;
  ble_hs_cfg.sm_bonding = 1;
  ble_hs_cfg.sm_mitm = 0;
  ble_hs_cfg.sm_sc = 1;
  ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
  ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
  ble_hs_cfg.store_status_cb = storeStatus;  // Build 6 (was ble_store_util_status_rr: the oldest bond went)
  int rc = ble_att_set_preferred_mtu(247);
  // 6j: the earbud links' transmit power. +20 dBm (level 15) browned the Picco out on the first packet (6j run 1,
  // 2026-12-06: "Brownout detector was triggered" as the first link started encryption), so the start-up level is
  // the chip default again and the test command "CMD:TXPWR <dBm>" (setTxPower) steps it while music plays, to find
  // what the reader's supply holds. Each new link takes the default set here; the audio stream uses the same level
  // (cis.cpp, cis_set_txpwr).
  applyTxLevel("at radio start");
  s_radioUp = true;
  s_lastSoundMs = static_cast<uint32_t>(millis());
  const uint32_t ver = rreg(REG_VERSION);
  // Self-checks beyond Build B's: the controller version and the two ROM routines the hooks assume.
  if (ver != kCtrlVersion) {
    snprintf(s_hooksWhy, sizeof(s_hooksWhy), "controller VERSION 0x%08lx, not 0x%08lx", (unsigned long)ver,
             (unsigned long)kCtrlVersion);
  } else if (!r_ip_funcs_p || r_ip_funcs_p[IP_LLCP_TAB_GET] != kRomLlcpTabGet ||
             r_ip_funcs_p[IP_LLCP_TX_FREE] != kRomLlcpTxFree) {
    snprintf(s_hooksWhy, sizeof(s_hooksWhy), "ROM entries differ: [369] 0x%08lx [62] 0x%08lx",
             r_ip_funcs_p ? (unsigned long)r_ip_funcs_p[IP_LLCP_TAB_GET] : 0UL,
             r_ip_funcs_p ? (unsigned long)r_ip_funcs_p[IP_LLCP_TX_FREE] : 0UL);
  } else if (!em_init()) {
    copyText(s_hooksWhy, sizeof(s_hooksWhy), "EM map not decodable");
  } else {
    char w[96];
    // Build B checked this at boot; the reader starts the radio later, before any connection: still all zero.
    if (!check_scratch_boot(w, sizeof(w))) {
      snprintf(s_hooksWhy, sizeof(s_hooksWhy), "EM scratch area in use: %s", w);
    } else {
      s_hooksOk = llcp_hooks_install(s_hooksWhy, sizeof(s_hooksWhy));
    }
  }
  P("[BOOT] controller: VERSION 0x%08lx RWBLECNTL 0x%08lx TIMGENCNTL 0x%08lx, rwip_prog_delay %u | hooks: %s\n",
    (unsigned long)ver, (unsigned long)rreg(REG_RWBLECNTL), (unsigned long)rreg(REG_TIMGENCNTL), rwip_prog_delay,
    s_hooksOk ? "installed" : s_hooksWhy);
  audio::log::trace("lea: radio %s (internal RAM free %u before, %u after)%s%s", s_hooksOk ? "started" : "REFUSED",
                    (unsigned)heap0, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), s_hooksOk ? "" : ": ",
                    s_hooksOk ? "" : s_hooksWhy);
  if (s_hooksOk) {
    llcp_print_hooks();
    cis_init();
  }
  uint8_t own[6] = {0};
  ble_hs_id_copy_addr(BLE_ADDR_PUBLIC, own, nullptr);
  P("[BOOT] own public address %02x:%02x:%02x:%02x:%02x:%02x, connecting from the %s address (ADDR PUBLIC|RANDOM), "
    "preferred ATT"
    " MTU 247 (rc=%d)\n",
    own[5], own[4], own[3], own[2], own[1], own[0], g_lea_own_addr ? "random static" : "public", rc);
  listBonds();
  {
    // Build 6: the chosen device's stored SIRK, else its quirk entry's (the Zen Air Plus's, as before), else none
    applySirk();
    for (int i = 0; i < 2; i++) {
      if (!s_set.haveAddr[i]) continue;
      char as[32];
      fmt_addr(as, s_set.addr[i]);
      P("[LEA] %s bud last reached at %s\n", slot_name(i), as);
    }
  }
  P("[LEA] radio %s: internal RAM free %u after the controller and NimBLE (%d used: controller init %d, NimBLE host, "
    "its task and the rest %d) | manager stack in internal RAM\n",
    s_hooksOk ? "ready" : "REFUSED", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
    (int)(heap0 - heap_caps_get_free_size(MALLOC_CAP_INTERNAL)), s_ctrlInitUsed,
    (int)(heap0 - heap_caps_get_free_size(MALLOC_CAP_INTERNAL)) - (s_ctrlInitUsed > 0 ? s_ctrlInitUsed : 0));
  ramLine("Radio ready");
  if (!s_hooksOk) {
    // CrossFade: a controller the self-checks refuse is not kept: the stack goes down again and the page turner
    // gets the radio back. The refusal stands until a restart (s_radioTried).
    P("[LEA] the stack is shut down again (the checks refused this controller); the page turner may use Bluetooth\n");
    NimBLEDevice::deinit(true);
    cis_mem_free();
    g_lea_owns_radio = false;
    s_radioUp = false;
    s_claim = false;
    ramLine("Radio off", true);
  }
  return s_hooksOk;
}

// CrossFade: the earbud link shut down for good: links closed, the CIS task and the controller hooks gone, NimBLE and
// the controller stopped. The page turner may start Bluetooth again; a later Connect starts the link afresh.
void stopAll(const char* why, bool disconnect);
void radioOff(const char* why) {
  if (!s_radioUp) {
    s_claim = false;
    return;
  }
  P("[LEA] shutting the earbud link down (%s)\n", why);
  stopAll(why, true);
  noteStreamEnd();
  xscan_stop();
  xscan_set_background(false);
  scan_stop_quiet();
  s_bgScan = false;
  s_bgSaid = false;
  if (s_hooksOk) {
    cis_shutdown();
    llcp_hooks_remove();
    scratch_clear();
  }
  const bool down = NimBLEDevice::deinit(true);
  g_lea_owns_radio = false;
  for (int i = 0; i < 2 && g_conns; i++) {
    g_conns[i].up = false;
    g_slot_lea[i] = false;
  }
  pump_events();
  s_radioUp = false;
  s_hooksOk = false;
  s_radioTried = false;
  s_shrunk_l = s_shrunk_r = false;
  s_rc.cancel();
  s_open.reset();  // 6f
  s_regroupWanted = false;  // 4d
  s_regroup.reset();
  s_userDisconnected = true;
  copyText(s_hooksWhy, sizeof(s_hooksWhy), "the radio has not been started");
  s_startRefused[0] = '\0';
  // CrossFade 4b: the CIS records and frame rings go back. The CIS task has ended, the controller is stopped (no
  // interrupt of ours is left) and the engine's entry points are closed (s_hooksOk, above); 20 ms lets a call that
  // was already inside one on the other core finish (they never block).
  vTaskDelay(pdMS_TO_TICKS(20));
  cis_mem_free();
  P("[LEA] earbud link %s: internal RAM free %u; the Bluetooth page turner may start again\n",
    down ? "off (NimBLE and the controller stopped)" : "off, but NimBLE did NOT report a clean stop",
    (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
  audio::log::trace("lea: radio off (%s)%s", why, down ? "" : ", NimBLE deinit did not complete");
  ramLine("Radio off", true);
  s_claim = false;
}

// ---------------------------------------------------------------------------------------------
// The procedures (Build B3 r5 main.cpp, with status steps)
bool wait_down(int slot, uint32_t ms) {
  uint32_t t0 = millis();
  while (g_conns[slot].up && millis() - t0 < ms) pump_for(20);
  return !g_conns[slot].up;
}

uint8_t firstVolume() {
  int v = s_wantVcs.load();
  return (uint8_t)(v < 0 ? VOL_DEFAULT : v > VOL_DEFAULT ? VOL_DEFAULT : v);  // volume first, and low
}

enum { SS_OK = 0, SS_ENABLE, SS_CIS, SS_NOT_STREAMING, SS_RAM };
int start_stream(int lane, const char* tag, bool enable_first) {
  if (!streamRamOrAsk(tag, cis_lane_established(lane == 0 ? 1 : 0))) return SS_RAM;  // CrossFade 4b, 6c; 7a-11
  if (!s_streamUp) {
    s_streamUp = true;
    ramLine("Stream start");
  }
  g_cur = lane;
  g_lea_quick = fastNow();
  step(lane, LeBudState::Starting, "starting the stream");
  auto wait_cis = [&](uint32_t ms) {
    uint32_t t0 = millis();
    while (millis() - t0 < ms) {
      pump_for(50);
      if (cis_lane_established(lane)) return true;
      if (cis_lane_failed(lane) || !g_conns[lane].up) return false;
    }
    return false;
  };
  int st0 = ascs_sink_state(lane);
  if (st0 == ASE_ENABLING || st0 == ASE_STREAMING) {
    P("[%s] ASE already %s: creating the CIS only\n", tag, ase_state_short(st0));
    cis_request_start(lane);
    if (!wait_cis(15000)) {
      P("[%s] FAIL: CIS %d not established (see [LL] / [CIS] lines)\n", tag, lane + 1);
      return SS_CIS;
    }
  } else if (enable_first) {
    P("[%s] order: Enable first, then the CIS (BAP 1.0.1 5.6.3)\n", tag);
    if (!ascs_enable(CTX_MEDIA)) {
      P("[%s] FAIL: Enable not accepted (see [ASCS-%s] lines)\n", tag, slot_tag(lane));
      return SS_ENABLE;
    }
    cis_request_start(lane);
    if (!wait_cis(15000)) {
      P("[%s] FAIL: CIS %d not established (see [LL] / [CIS] lines); the ASE stays Enabling\n", tag, lane + 1);
      return SS_CIS;
    }
  } else {
    P("[%s] order: CIS first, then Enable\n", tag);
    cis_request_start(lane);
    if (!wait_cis(15000)) {
      P("[%s] FAIL: CIS %d not established (see [LL] / [CIS] lines)\n", tag, lane + 1);
      return SS_CIS;
    }
    if (!ascs_enable(CTX_MEDIA)) {
      P("[%s] FAIL: Enable not accepted (see [ASCS-%s] lines)\n", tag, slot_tag(lane));
      return SS_ENABLE;
    }
  }
  stepT(lane ? "CIS 2 up" : "CIS 1 up");
  P("[%s] CIS %d up; waiting for the earbud's Receiver Start Ready (ASE -> Streaming)\n", tag, lane + 1);
  if (!ascs_wait_state(lane, ASE_STREAMING, 6000)) {
    P("[%s] RESULT: CIS %d is up but the ASE is %s after 6 s - nothing is sent until Streaming\n", tag, lane + 1,
      ase_state_short(ascs_sink_state(lane)));
    return SS_NOT_STREAMING;
  }
  stepT(lane ? "right bud streaming" : "left bud streaming");
  // CrossFade 4d: an ASE that was Streaming before this CIS (no new Streaming notification comes for it) still gets
  // its frames: the lane's audio follows the ASE, and only a transition switches it on (ascs_on_notify).
  {
    LaneView v;
    if (g_conns[lane].vol_ok && cis_lane_view(lane, &v) && !v.audio) {
      P("[%s] the %s bud's ASE is Streaming but its lane had no frames on: switching them on\n", tag, slot_name(lane));
      cis_lane_audio(lane, true);
      audio_lane_start(lane);
    }
  }
  step(lane, LeBudState::Connected, "");  // Streaming comes from the lane itself (refreshStatus)
  P("[%s] RESULT: %s bud ASE Streaming%s, volume %d/255: the reader's sound goes to it from now on\n", tag,
    slot_name(lane), g_conns[lane].encrypted ? " (encrypted CIS)" : "", s_vol[lane]);
  return SS_OK;
}

// 6f: a play asked while the connect begun for an open player runs joins that connect: it is picked up here (no
// "Busy" note for it) and goes on from what the connect does, in the loop pass the connect ends in. No second
// connect is started for it.
void noteOpenPlay() {
  if (!s_open.running() || s_open.joined() || !s_cmdStart.load()) return;
  s_open.playJoins(static_cast<uint32_t>(millis()));
  s_connectAskedMs = 0;
  const bool none = !(g_conns && (g_conns[0].up || g_conns[1].up));
  P("[OPEN] a play joined this connect (no second one is started)%s\n",
    none ? ": the search goes on as long as the play's own would have" : "");
  audio::log::trace("lea: a play joined the connect begun when the player opened");
}
// How long a search may go on (ms from t0): its own window, or, in the open player's connect with a play joined and
// nothing connected yet, until the play's own search would have ended (open_connect_pure.h searchWindow).
uint32_t scanWindow(const uint32_t scan_ms, const uint32_t t0, const int slot) {
  if (!s_open.running()) return scan_ms;
  noteOpenPlay();
  return s_open.searchWindow(scan_ms, t0, kScanUserMs, g_conns[slot ^ 1].up);
}

// Find, connect and identify one bud through its LE Audio identity into `slot` (Build B3 r5 lea_connect).
// want_rank 1 left / FL, 2 right / FR, 0 either (Reader: the right bud alone, in the left slot, when the left one is
// not there).
bool lea_connect(int slot, int want_rank, const char* tag, uint32_t scan_ms) {
  char why[240];
  xscan_set_background(false);
  xscan_clear_excludes();
  // c.9.4 FAST (L1 item 5): the other bud's stored address is never taken for this one.
  const int me = want_rank ? want_rank - 1 : -1;
  if (me >= 0 && s_set.haveAddr[me ^ 1] &&  // c.9.5: on both paths (c4: SEQ connected the right bud as the left)
      !(s_set.haveAddr[me] && ble_addr_cmp(&s_set.addr[me], &s_set.addr[me ^ 1]) == 0)) {
    xscan_exclude(s_set.addr[me ^ 1]);
    char as[32];
    fmt_addr(as, s_set.addr[me ^ 1]);
    P("[%s] fast: %s is the %s bud's stored address - not taken for this one\n", tag, as, me ? "left" : "right");
  }
  for (int cand = 0; cand < 3; cand++) {
    XTarget t;
    int rank = 0;
    step(slot, LeBudState::Searching, "looking for the earbuds");
    // c.9.4 FAST: this bud's own stored address heard in the last seconds (the other bud's search, the background
    // scan): connect without a new scan.
    if (fastNow() && me >= 0 && cand == 0 && s_set.haveAddr[me] &&
        xscan_find_addr(s_set.addr[me], g_conns[slot ^ 1].up ? 10000 : 3000, &t)) {
      rank = 5;
      char as[32];
      fmt_addr(as, t.addr);
      snprintf(why, sizeof(why), "%s \"%s\" rssi %d: the %s bud's stored address, heard moments ago (no new scan)", as,
               t.name, t.rssi, me ? "right" : "left");
      stepT("candidate (heard moments ago)");
    } else {
    P("[%s] scanning for the %s bud's LE Audio identity (extended + legacy advertising; stored addresses first, also"
      " directed), up to %lu s\n",
      tag, want_rank ? slot_name(slot) : "left or right", (unsigned long)(scan_ms / 1000));
    stepT("search");
    xscan_reset();
    if (me >= 0 && s_set.haveAddr[me])
      xscan_set_policy(true, &s_set.addr[me], 1);  // c.9.4 FAST: only this bud's own address first
    else
      xscan_set_policy(true, s_set.addr, 2);
    if (!xscan_start(false, 0)) {
      P("[%s] FAIL: the extended scan did not start (see [XSCAN])\n", tag);
      step(slot, LeBudState::Failed, "the scan did not start");
      return false;
    }
    ble_addr_t other;
    memset(&other, 0, sizeof(other));
    if (g_conns[slot ^ 1].up) other = g_conns[slot ^ 1].peer;
    uint32_t t0 = millis();
    bool coded = false;
    while (millis() - t0 < scanWindow(scan_ms, t0, slot)) {  // 6f: a play joining an open player's connect
      pump_for(200);
      if (stopAsked()) break;
      applyVolume();  // Reader: volume keys reach a playing bud while the other is looked for
      rank = xscan_best_right(other, &t, why, sizeof(why));
      if (rank >= 3 || (rank > 0 && millis() - t0 > 8000)) {
        // c.9.4 FAST (L1 item 2, one search): a little longer for the other bud's stored address, so its join after
        // this one needs no scan of its own.
        if (fastNow() && me >= 0 && s_set.haveAddr[me ^ 1] && !g_conns[slot ^ 1].up) {
          XTarget o;
          const uint32_t t1 = millis();
          while (!xscan_find_addr(s_set.addr[me ^ 1], 2000, &o) && millis() - t1 < 1500) pump_for(100);
        }
        break;
      }
      if (!coded && millis() - t0 > 20000) {
        coded = true;
        xscan_stop();
        if (!xscan_start(true, 0)) break;
      }
    }
    xscan_stop();
    xscan_summary();  // Reader (C2): everything seen is in the log, so one session tells how the buds advertise
    if (!rank) {
      P("[%s] FAIL: %s\n", tag, why);
      step(slot, LeBudState::Failed, "not found");
      s_notSeen[slot] = true;  // 6q: the screens tell "never seen" from "failed after it was seen" (data only)
      return false;
    }
    stepT("candidate found");
    }  // c.9.4: end of the scan (no fresh candidate)
    P("[%s] candidate %s\n", tag, why);
    step(slot, LeBudState::Connecting, "connecting");
    if (!conn_connect_addr(t.addr, t.name, slot, false, t.legacy ? 0 : (t.coded ? 2 : 1)) || !g_conns[slot].up) {
      P("[%s] FAIL: connection did not complete\n", tag);
      step(slot, LeBudState::Failed, "connection failed");
      return false;
    }
    g_cur = slot;
    s_connectedAt[slot] = millis();
    stepT("connected");
    // Build 6: the name the device advertises is what the screens call it (a pair remembered by an earlier build
    // had none stored; a directed advert carries none)
    if (s_have && !s_dev.name[0] && t.name[0]) {
      copyText(s_dev.name, sizeof(s_dev.name), t.name);
      s_nameDirty = true;
    }
    uint8_t b[8];
    size_t got = 0;
    int rk = -1;
    uint32_t loc = 0;
    bool loc_ok = false;
    // c.9.5 FAST: a bud at the address stored for its rank (a mapping a FAST connection has read and confirmed once) is
    // not asked again (about 1.2 s on the right bud while CIS 1 runs).
    const bool byAddr = fastNow() && s_byRank && me >= 0 && s_set.haveAddr[me] &&
                        memcmp(s_set.addr[me].val, t.addr.val, 6) == 0;
    int rc1 = 0, rc2 = 0;
    if (byAddr) {
      rk = want_rank;
      loc = want_rank == 1 ? 0x1 : 0x2;
      loc_ok = true;
      P("[%s] identified by its stored address (the %s bud's, confirmed earlier): no reads\n", tag, me ? "right" : "left");
    } else {
      rc1 = gatt_read_by_uuid16(CHR_SET_RANK, b, sizeof(b), &got);
      if (rc1 == 0 && got >= 1) rk = b[0];
      rc2 = gatt_read_by_uuid16(CHR_SINK_LOC, b, sizeof(b), &got);
      if (rc2 == 0 && got >= 4) {
        loc = le32(b);
        loc_ok = true;
        g_conns[slot].sink_loc = loc;  // Build 6: read here, so the side is known before the probe (the screen)
        g_conns[slot].sink_loc_known = true;
      }
      // the stored address for this rank, read and confirmed: later FAST connections may trust it
      if (fastNow() && !s_byRank && me >= 0 && rk == want_rank && s_set.haveAddr[me] &&
          memcmp(s_set.addr[me].val, t.addr.val, 6) == 0) {
        s_byRank = true;
        saveSettings();
      }
    }
    if (rc1 || rc2)
      P("[%s] read by UUID before any encryption: rank rc %d, Sink Audio Locations rc %d\n", tag, rc1, rc2);
    bool wrong = false, right_one = true;
    if (want_rank) {
      uint32_t want_loc = want_rank == 1 ? 0x1 : 0x2, other_loc = want_rank == 1 ? 0x2 : 0x1;
      wrong = (rk >= 0 && rk != want_rank) || (loc_ok && (loc & other_loc) && !(loc & want_loc));
      right_one = !wrong && (rk == want_rank || (loc_ok && (loc & want_loc)));
    }
    char as[32];
    fmt_addr(as, t.addr);
    P("[%s] connected bud %s (%s): CSIS rank %d, Sink Audio Locations 0x%08lx%s, bond stored: %s -> %s\n", tag, as,
      t.legacy ? "legacy advert" : "LE Audio identity, extended advert", rk, (unsigned long)loc,
      loc_ok ? "" : " (not read)", conn_peer_bonded(slot) ? "yes" : "no",
      wrong       ? "the OTHER bud: excluding the address, trying the next"
      : right_one ? (rk == 2 ? "the RIGHT bud" : "the LEFT bud")
                  : "not confirmed (rank / location not read) - continuing");
    if (!wrong) {
      g_conns[slot].rank = rk > 0 ? (uint8_t)rk : g_conns[slot].rank;
      stepT("identified");
      return true;
    }
    xscan_exclude(t.addr);
    conn_disconnect();
    wait_down(slot, 3000);
    pump_for(300);
  }
  step(slot, LeBudState::Failed, "the wrong bud answered three times");
  return false;
}

// Build 6: the step text of a failed pairing.
const char* pairFailText(int slot) {
  switch (static_cast<lcaps::PairFail>(g_pair_fail[slot & 1])) {
    case lcaps::PairFail::Passkey:
      return "needs a passkey";
    case lcaps::PairFail::NotPairable:
      return "not in pairing mode";
    default:
      return "pairing failed";
  }
}

// Build B3 r5 lea_secure: the bud asks (SMP Security Request) right after connecting; NimBLE encrypts from a stored
// bond or pairs. If it has not asked within 6 s, we start it. A stale bond (the bud lost its half) is deleted and the
// pairing redone by conn_pair.
bool lea_secure(int slot, const char* tag) {
  // 6d: a link Connect already encrypted (its key size known) has nothing left to do here: a play does not show
  // "securing" again or wait out the 200 ms settle.
  if (g_conns[slot].up && g_conns[slot].encrypted && g_conns[slot].key_size > 0 && sec_allowed(slot)) return true;
  step(slot, LeBudState::Securing, "pairing / encrypting");
  if (!sec_allowed(slot)) {
    P("[%s] security off for this connection (SEC OFF): staying unencrypted\n", tag);
    return true;
  }
  uint32_t t0 = millis();
  // c.9.5: the bud's own request is never raced. c.9.4 started encryption 0.5 s after identifying the right bud while its
  // Security Request was being handled and the ACL's PHY and data-length changes were queued: the host lost the
  // procedure, saw the encryption only after conn_pair's 30 s wait, and without the bond's key size ("bonded 0 key
  // size 0"). Now the encryption the bud's request starts is awaited (up to 6 s, as c.9.3); only if the bud has not
  // asked 1.5 s after connecting (FAST, stored bond) or within 6 s is it started here. The right ACL's shrink waits too.
  const uint32_t connAt = s_connectedAt[slot] ? s_connectedAt[slot] : t0;
  bool asked = false;
  while (g_conns[slot].up && !g_conns[slot].encrypted && millis() - t0 < 6000) {
    asked = g_secreq_ms[slot] != 0;
    if (fastNow() && !asked && conn_peer_bonded(slot) && millis() - connAt >= 1500) break;
    pump_for(50);
  }
  if (!g_conns[slot].up) return false;
  if (!g_conns[slot].encrypted) {
    P("[%s] no encryption after %lu ms (%s): starting it (%s)\n", tag, (unsigned long)(millis() - t0),
      asked ? "the bud asked, nothing followed" : "the bud did not ask", conn_peer_bonded(slot) ? "stored bond" : "pairing");
    g_cur = slot;
    conn_pair("SEC ON");
  }
  pump_for(200);
  g_cur = slot;
  // c.9.5: encrypted with the bond's key: the host saw the procedure end (key size known). An encryption the host did
  // not see end is not used for a CIS: this attempt stops here and the bud is let go.
  const bool keyed = g_conns[slot].encrypted && g_conns[slot].key_size > 0;
  stepT(keyed ? "encrypted" : g_conns[slot].encrypted ? "encrypted, key not confirmed" : "not encrypted");
  P("[%s] %s bud link: encrypted %d, bonded %d, key size %u (bond stored now: %s)%s\n", tag, slot_name(slot),
    g_conns[slot].encrypted, g_conns[slot].bonded, g_conns[slot].key_size, conn_peer_bonded(slot) ? "yes" : "no",
    g_conns[slot].encrypted && !keyed ? " - the security procedure ended unseen: not used, the bud is let go" : "");
  if (g_conns[slot].encrypted && !keyed) {
    conn_disconnect();
    wait_down(slot, 3000);
  }
  // Build 6: the device refused Just Works (it wants a passkey, or is not in pairing mode): said on the screen, and
  // the link is not kept half-paired.
  if (!keyed && g_pair_fail[slot] && g_conns[slot].up) {
    P("[%s] %s: letting it go\n", tag, pairFailText(slot));
    conn_disconnect();
    wait_down(slot, 3000);
  }
  return keyed;
}

// Volume first on this connection, then Config Codec / QoS for CIS cis_id, unless already done (Build B3 r5).
bool configureOnce(int slot, int cis_id, const char* tag);
bool configure(int slot, int cis_id, const char* tag) {
  g_cur = slot;
  g_lea_quick = fastNow();  // c.9.5: VCS / ASCS steps end on the bud's notifications
  step(slot, LeBudState::Configuring, "volume first, then the codec");
  if (g_conns[slot].nsvc == 0) {
    // c.9.4 (L1 item 1): the GATT description from the cache; probe in full if there is none or it is wrong. c.9.5: on
    // both paths (c.9.4 used it only in FAST, so after its fallback every probe was a full one).
    const bool cached = probe_cached();
    if (!cached && g_conns[slot].up) {
      if (g_cache_suspect[slot]) gatt_cache_drop(slot, "a cached handle was wrong");
      probe_all();
    }
    stepT(cached ? "GATT description from the cache" : "GATT probe done");
  }
  if (!g_conns[slot].up) {
    P("[%s] FAIL: disconnected during the probe\n", tag);
    return false;
  }
  if (configureOnce(slot, cis_id, tag)) return true;
  if (!g_conns[slot].up || !g_slot_cached[slot]) return false;
  // c.9.4: a failure on a cached description: read it again and try once more.
  gatt_cache_drop(slot, "setting up on the cached description failed");
  g_cur = slot;
  probe_all();
  if (!g_conns[slot].up) return false;
  return configureOnce(slot, cis_id, tag);
}

bool configureOnce(int slot, int cis_id, const char* tag) {
  g_cur = slot;
  if (slot == 0 && g_conn.sirk_known) scan_set_sirk(g_conn.sirk);
  // Build 6: volume first, Config Codec, Config QoS - the order is setup.cpp's (moved there unchanged, so the host
  // test runs it against the Zen Air Plus's recorded answers). A device without a Volume Control Service gets its
  // volume in software instead, starting as low.
  const int rc = lea_setup_bud(slot, cis_id, firstVolume(), tag);
  if (rc == SETUP_VOLUME) {
    P("[%s] FAIL: the volume could not be set low - nothing will play on this bud\n", tag);
    step(slot, LeBudState::Failed, "its volume could not be set");
    return false;
  }
  // c.9.7: set low first, then the player's volume (the Settings starting volume, or what plays now when a bud
  // rejoins): applyVolume raises it from the manager loop even if the reader asked before this bud was up.
  if (s_wantVcs.load() >= 0 && s_wantVcs.load() != s_vol[slot]) s_volumeDirty = true;
  if (rc == SETUP_CODEC) {
    if (g_conns[slot].up && cis_octets() != 100) s_octRefused = true;  // c.9.6
    P("[%s] FAIL: Config Codec\n", tag);
    step(slot, LeBudState::Failed, "codec configuration refused");
    return false;
  }
  if (rc == SETUP_QOS) {
    if (g_conns[slot].up && cis_octets() != 100) s_octRefused = true;  // c.9.6
    P("[%s] FAIL: Config QoS\n", tag);
    step(slot, LeBudState::Failed, "QoS configuration refused");
    return false;
  }
  if (!fastNow()) pump_for(300);  // c.9.5 FAST: the states are confirmed by notification, no settle wait
  stepT("volume and codec set");
  step(slot, LeBudState::Connected, "connected");
  return true;
}

// CrossFade 4d: a bud that is back has no room next to the one that plays (its new link landed where its CIS cannot go):
// the manager's loop starts the group again (regroup). go_right / go_left_join only note it (noteNoRoom); the attempts
// (goRightAttempt / goLeftAttempt: Connect, a play, a reconnect) ask for the regroup, the console's RIGHT / LEFT do not.
const char* s_noRoomWho = nullptr;
void noteNoRoom(const char* who) { s_noRoomWho = who; }
void askRegroup(const char* who) {
  s_regroupWanted = true;
  s_regroupWho = who;
}

bool go_left_join(uint32_t scan_ms);

// GO (default): the left bud (slot 0, CIS 1) through its LE Audio identity, encrypted. Reader: want_rank 0 takes either
// bud (the right one alone plays the downmix on CIS 1).
bool go_left(int want_rank, uint32_t scan_ms) {
  if (!s_hooksOk) {
    P("[GO] controller hooks are not installed (%s) - stopping\n", s_hooksWhy);
    return false;
  }
  if (cis_lane_established(0)) return true;
  // CrossFade 4d: the right slot's bud plays on its own (the left slot's went): this one joins its group
  if (cis_lane_established(1)) return go_left_join(scan_ms);
  if (cis_lane_busy(0)) {
    P("[GO] CIS 1 is being set up\n");
    return false;
  }
  g_cur = 0;
  if (g_conns[0].up && !g_slot_lea[0]) {
    P("[GO] the left slot is connected through the vendor identity (GO VENDOR): letting it go first\n");
    conn_disconnect();
    wait_down(0, 3000);
  }
  if (!g_conns[0].up) {
    if (!lea_connect(0, want_rank, "GO", scan_ms)) return false;
    s_shrunk_l = false;  // a new link (4d: a rejoin may have shrunk the one before)
  }
  if (!lea_secure(0, "GO")) {
    P("[GO] FAIL: the left link is not encrypted although SEC is ON (LEA F forgets the bonds; LEA SEC OFF tests "
      "without)\n");
    step(0, LeBudState::Failed, pairFailText(0));
    fastFallback("the left bud's encryption");
    return false;
  }
  rememberBud(0);
  if (!configure(0, 1, "GO")) {
    if (fastNow() && g_conns[0].up) fastFallback("the left bud's setup failed");
    return false;
  }
  P("[GO] room for the CIG next to the ACL\n");
  if (!acl_fit_for_cis()) {
    P("[GO] FAIL: the ACL's scheduler reservation leaves no room for the CIS (see [ACL] lines)\n");
    step(0, LeBudState::Failed, "no room for the audio link");
    return false;
  }
  cis_features();
  P("[GO] Enable + CIS 1 (%s)\n", g_conns[0].encrypted ? "ENCRYPTED" : "unencrypted");
  int r = start_stream(0, "GO", s_enable_first);
  if (r == SS_RAM) {  // CrossFade 4b: nothing was asked of the bud; it stays connected
    step(0, LeBudState::Failed, "not enough memory to play");
    return false;
  }
  // c.9.6; 5i: not when our own pre-start check stopped the CIS (the bud refused nothing)
  if (r != SS_OK && cis_octets() != 100 && g_conns[0].up && !(r == SS_CIS && cis_lane_failed_local(0))) s_octRefused = true;
  if (r != SS_OK) {
    step(0, LeBudState::Failed, r == SS_ENABLE ? "the bud refused to start" : "the audio link did not start");
    if (fastNow()) fastFallback(r == SS_ENABLE ? "the left bud refused Enable" : "CIS 1 did not start");
  }
  return r == SS_OK;
}

// RIGHT: the right bud (slot 1, CIS 2) into the running CIG (Build B3 r5 go_right, without the step hints).
bool go_right(bool force, bool fresh, uint32_t scan_ms) {
  if (!cis_lane_established(0)) {
    P("[RIGHT] the left bud's CIS is not running - GO first\n");
    return false;
  }
  if (cis_lane_established(1)) return true;
  if (cis_lane_busy(1)) {
    P("[RIGHT] CIS 2 is being set up\n");
    return false;
  }
  if (g_conns[0].sirk_known) scan_set_sirk(g_conns[0].sirk);
  else if (!s_set.haveSirk) scan_clear_sirk();  // Build 6: none held, none guessed
  char why[240];
  if (fresh && g_conns[1].up) {
    P("[RIGHT] NEW: dropping the right ACL first\n");
    g_cur = 1;
    conn_disconnect();
    wait_down(1, 3000);
    pump_for(300);
  }
  bool just_connected = false;
  if (!s_busy) s_stepT0 = millis();  // a rejoin on its own: its steps timed from here
  if (!g_conns[1].up) {
    int want = g_conns[0].rank == 2 ? 1 : 2;  // Reader: the left slot may hold the right bud (left one absent)
    if (!lea_connect(1, want, "RIGHT", scan_ms)) return false;
    s_shrunk_r = false;
    just_connected = true;
  }
  if (!lea_secure(1, "RIGHT")) {
    P("[RIGHT] FAIL: the right link is not encrypted although SEC is ON\n");
    step(1, LeBudState::Failed, pairFailText(1));
    fastFallback("the right bud's encryption");
    return false;
  }
  // c.9.4 FAST: the right ACL to 2M and short TX packets, finished while it is set up (c.9.3 always needed this shrink:
  // ACL 2's 2550 us reservation overlaps CIS 1). c.9.5: only once the link is encrypted - one link-layer procedure at a
  // time, and c.9.4's PHY / data-length requests next to the encryption start lost the host the security procedure.
  if (fastNow() && just_connected && s_shrink_r == 1 && !s_shrunk_r) {
    g_cur = 1;
    s_shrunk_r = acl_shrink_start();
  }
  rememberBud(1);
  g_cur = 1;
  if (s_shrink_l == 2 && !s_shrunk_l) {
    P("[RIGHT] SHRINK L ON: left ACL to 2M + 27-octet TX\n");
    g_cur = 0;
    s_shrunk_l = acl_shrink();
    g_cur = 1;
  }
  if (s_shrink_r == 2 && !s_shrunk_r) {
    P("[RIGHT] SHRINK R ON: right ACL to 2M + 27-octet TX\n");
    s_shrunk_r = acl_shrink();
  }
  bool configured = false;
  if (fastNow() && just_connected) {
    // c.9.4 FAST: the layout needs the ACL anchors settled (c.9.3 waited 1.5 s after connecting); setting up has
    // usually taken that long already. c.9.5: the PHY / data-length change runs while the bud is set up and is waited
    // for after it (c.9.4 waited first).
    g_cur = 1;
    configured = true;
    if (!configure(1, 2, "RIGHT")) {
      fastFallback("the right bud's setup failed");
      return false;
    }
    g_cur = 1;
    acl_shrink_finish();
    while (g_conns[1].up && millis() - s_connectedAt[1] < 1500) pump_for(50);
  } else if (just_connected) {
    pump_for(1500);
  }
  int rc = cis_join_layout(1, g_conns[1].link, 0, why, sizeof(why));
  P("[RIGHT] layout: %s\n", why);
  if (rc != 0 && s_shrink_r == 1 && !s_shrunk_r) {
    P("[RIGHT] shrinking the right ACL (2M, 27-octet TX) and checking again\n");
    s_shrunk_r = acl_shrink();
    rc = cis_join_layout(1, g_conns[1].link, 0, why, sizeof(why));
    P("[RIGHT] layout after shrink: %s\n", why);
  }
  if (rc != 0 && !force) {
    P("[RIGHT] STOP at the layout check (%s); LEA RIGHT FORCE goes on anyway\n", rc > 0 ? "not decidable" : "collides");
    step(1, LeBudState::Failed, "no room next to the left bud");
    if (rc < 0) noteNoRoom("the right slot's bud");  // 4d: goRightAttempt has the group started again
    return false;
  }
  if (!g_conns[1].up) {
    step(1, LeBudState::Failed, "dropped");
    return false;
  }
  Conn &L = g_conns[0], &R = g_conns[1];
  if (!configured && !configure(1, 2, "RIGHT")) {
    if (fastNow()) fastFallback("the right bud's setup failed");
    return false;
  }
  bool same_set = L.sirk_known && R.sirk_known && memcmp(L.sirk, R.sirk, 16) == 0;
  if (L.sirk_known && R.sirk_known && !same_set) {
    P("[RIGHT] FAIL: not a member of the left bud's set\n");
    step(1, LeBudState::Failed, "not the same pair of earbuds");
    return false;
  }
  cis_set_force2(force);
  int r = start_stream(1, "RIGHT", s_enable_first_r);
  cis_set_force2(false);
  if (r == SS_OK) {
    P("[RIGHT] both buds play: stereo (left channel to the left bud, right to the right)\n");
    ramLine("Both buds streaming");
    return true;
  }
  if (r == SS_RAM) {  // CrossFade 4b: the left bud goes on playing the downmix
    step(1, LeBudState::Failed, "not enough memory to play");
    return false;
  }
  uint8_t rj = cis_lane_reject(1);
  if (r == SS_CIS && rj) {
    uint32_t mn = 0, mx = 0;
    cis_lane_offer(1, &mn, &mx);
    P("[RIGHT] the right bud rejected LL_CIS_REQ (code 0x%02x) for CIS_Offset %lu..%lu us (LEA OFS2 <min> <max> tries "
      "another"
      " window)\n",
      rj, (unsigned long)mn, (unsigned long)mx);
  }
  step(1, LeBudState::Failed, r == SS_ENABLE ? "the bud refused to start" : "the audio link did not start");
  if (fastNow()) fastFallback(r == SS_ENABLE ? "the right bud refused Enable" : "CIS 2 did not start");
  return false;
}

// CrossFade 4d (LEFT): the left slot's bud back into the group the right slot's kept running on its own - go_right's
// mirror. It may be either bud (the one the right slot does not hold). Connected, secured and configured like any; its
// ACL goes to 2M and short TX packets as the right one's does (a shorter reservation leaves more room next to CIS 2);
// then its CIS joins the running CIG where the layout leaves room, on CIS 2's left. No room: the group is started again
// (goLeftAttempt asks for the regroup; the console's LEFT does not). Nothing here touches the right slot's CIS: it plays on, the music with it.
bool go_left_join(uint32_t scan_ms) {
  if (!cis_lane_established(1)) {
    P("[LEFT] the right slot's CIS is not running - nothing to join (GO starts a new group)\n");
    return false;
  }
  if (cis_lane_established(0)) return true;
  if (cis_lane_busy(0)) {
    P("[LEFT] CIS 1 is being set up\n");
    return false;
  }
  if (g_conns[1].sirk_known) scan_set_sirk(g_conns[1].sirk);
  char why[300];
  if (!s_busy) s_stepT0 = millis();  // a rejoin on its own: its steps timed from here
  P("[LEFT] the left slot's bud back into the group CIS 2 keeps running (the right slot's bud plays on)\n");
  if (g_conns[0].up && !g_slot_lea[0]) {
    P("[LEFT] the left slot is connected through the vendor identity: letting it go first\n");
    g_cur = 0;
    conn_disconnect();
    wait_down(0, 3000);
  }
  bool just_connected = false;
  if (!g_conns[0].up) {
    const int want = leaudio::joinWantRank(0, g_conns[1].rank);  // the right slot may hold the left bud
    if (!lea_connect(0, want, "LEFT", scan_ms)) return false;
    s_shrunk_l = false;
    just_connected = true;
  }
  if (!lea_secure(0, "LEFT")) {
    P("[LEFT] FAIL: the left slot's link is not encrypted although SEC is ON\n");
    step(0, LeBudState::Failed, pairFailText(0));
    fastFallback("the left slot's encryption");
    return false;
  }
  if (just_connected && !s_shrunk_l) {  // after the encryption: one link-layer procedure at a time (c.9.5)
    g_cur = 0;
    s_shrunk_l = acl_shrink_start();
  }
  rememberBud(0);
  g_cur = 0;
  if (!configure(0, 1, "LEFT")) {
    fastFallback("the left slot's setup failed");
    return false;
  }
  g_cur = 0;
  acl_shrink_finish();
  while (g_conns[0].up && millis() - s_connectedAt[0] < 1500) pump_for(50);  // the layout needs the ACL anchors settled
  if (!g_conns[0].up) {
    step(0, LeBudState::Failed, "dropped");
    return false;
  }
  if (!cis_lane_established(1)) {  // the right slot's went meanwhile: no group left to join
    P("[LEFT] the right slot's CIS stopped meanwhile - nothing to join\n");
    return false;
  }
  int rc = cis_join_layout(0, g_conns[0].link, 0, why, sizeof(why));
  P("[LEFT] layout: %s\n", why);
  if (rc != 0 && !s_shrunk_l) {
    P("[LEFT] shrinking the left slot's ACL (2M, 27-octet TX) and checking again\n");
    g_cur = 0;
    s_shrunk_l = acl_shrink();
    rc = cis_join_layout(0, g_conns[0].link, 0, why, sizeof(why));
    P("[LEFT] layout after shrink: %s\n", why);
  }
  if (rc != 0) {
    P("[LEFT] STOP at the layout check (%s)%s\n", rc > 0 ? "not decidable" : "collides",
      rc < 0 ? ": no room next to the right slot's bud" : "; tried again later");
    step(0, LeBudState::Failed, "no room next to the right bud");
    if (rc < 0) noteNoRoom("the left slot's bud");  // goLeftAttempt has the group started again
    return false;
  }
  Conn &L = g_conns[0], &R = g_conns[1];
  if (L.sirk_known && R.sirk_known && memcmp(L.sirk, R.sirk, 16) != 0) {
    P("[LEFT] FAIL: not a member of the right slot's bud's set\n");
    step(0, LeBudState::Failed, "not the same pair of earbuds");
    return false;
  }
  int r = start_stream(0, "LEFT", s_enable_first);
  if (r == SS_OK) {
    P("[LEFT] both buds play again: stereo (the right slot's bud never stopped)\n");
    audio::log::trace("lea: the left slot's earbud joined the running stream again (stereo)");
    ramLine("Both buds streaming");
    return true;
  }
  if (r == SS_RAM) {
    step(0, LeBudState::Failed, "not enough memory to play");
    return false;
  }
  uint8_t rj = cis_lane_reject(0);
  if (r == SS_CIS && rj) {
    uint32_t mn = 0, mx = 0;
    cis_lane_offer(0, &mn, &mx);
    P("[LEFT] the bud rejected LL_CIS_REQ (code 0x%02x) for CIS_Offset %lu..%lu us\n", rj, (unsigned long)mn, (unsigned long)mx);
  }
  step(0, LeBudState::Failed, r == SS_ENABLE ? "the bud refused to start" : "the audio link did not start");
  if (fastNow()) fastFallback(r == SS_ENABLE ? "the left slot's bud refused Enable" : "CIS 1 did not join");
  return false;
}

// GO VENDOR (console only): Build B's B1/B2 path through the left bud's vendor identity ("BLE EF1100", legacy
// advertising), unencrypted. The one path that played audio before r5; kept to tell an encryption fault from others.
// Build 6: only for a product whose quirk entry names such an identity (the Zen Air Plus); its entry applies while
// this runs, whatever is chosen.
void go_vendor() {
  if (!s_hooksOk) {
    P("[GO] controller hooks are not installed (%s) - stopping\n", s_hooksWhy);
    return;
  }
  if (cis_lane_busy(0)) {
    P("[GO] CIS 1 is already %s (LEA STOP first)\n", cis_lane_established(0) ? "running" : "being set up");
    return;
  }
  const lquirk::Quirk* q = quirkNow();
  if (!q || !q->vendor_name[0]) q = lquirk::by_id(lquirk::kZenAirPlus);
  const lquirk::Quirk* const keep = g_lea_quirk;
  g_lea_quirk = q;
  g_cur = 0;
  if (!g_conns[0].up) {
    int idx = scan_find_name(q->vendor_name, nullptr);
    if (idx < 0) {
      if (!scan_active()) scan_start(true);
      P("[GO] scanning for the %s's vendor identity (\"...%s...\"), up to 60 s\n", q->label, q->vendor_name);
      uint32_t t0 = millis();
      while (idx < 0 && millis() - t0 < 60000) {
        pump_for(200);
        idx = scan_find_name(q->vendor_name, nullptr);
      }
      scan_stop();
    }
    if (idx < 0) {
      P("[GO] FAIL: no connectable advertiser named \"...%s...\" seen\n", q->vendor_name);
      g_lea_quirk = keep;
      return;
    }
    if (!conn_connect(idx, 0) || !g_conns[0].up) {
      P("[GO] FAIL: connection / probe did not complete\n");
      g_lea_quirk = keep;
      return;
    }
  }
  if (configure(0, 1, "GO VENDOR")) {
    if (!acl_fit_for_cis()) {
      P("[GO] FAIL: no room for the CIS next to the ACL\n");
    } else {
      cis_features();
      start_stream(0, "GO VENDOR", s_enable_first);
    }
  }
  g_lea_quirk = keep;
}

void stopAll(const char* why, bool disconnect) {
  P("[LEA] stopping (%s)%s\n", why, disconnect ? ", letting the earbuds go" : "");
  s_regroupWanted = false;  // 4d: a stop that was asked for ends a pending fallback too
  if (s_radioUp && s_hooksOk && cis_active()) {
    cis_request_stop(-1);
    uint32_t t0 = millis();
    while (cis_active() && millis() - t0 < 600) pump_for(20);
  }
  noteStreamEnd();
  if (!disconnect || !g_conns) return;
  for (int i = 1; i >= 0; i--) {
    if (!g_conns[i].up) continue;
    g_cur = i;
    conn_disconnect();
  }
  for (int i = 0; i < 2; i++) {
    wait_down(i, 600);
    step(i, LeBudState::Absent, why);
  }
}

// c.9.5: one attempt: FAST, and if FAST fails after a bud connected, the same step once more the sequential way.
bool goLeftAttempt(int want_rank, uint32_t scan_ms) {
  s_noRoomWho = nullptr;
  const bool wasSeq = s_attemptSeq;
  s_octRefused = false;
  bool ok = go_left(want_rank, scan_ms);
  if (!ok && !wasSeq && s_attemptSeq && !stopAsked()) {
    P("[LEA] the left bud again, the sequential way (this attempt only)\n");
    ok = go_left(want_rank, scan_ms);
  }
  // c.9.6: the first bud did not take more than 100 octets: 100 for the rest of the session (LEA OCT sets it again)
  if (!ok && s_octRefused && cis_octets() != 100 && !cis_active() && !stopAsked()) {
    P("[CIS] the bud did not take %d octets per frame: 100 for this session (LEA OCT %d tries again)\n", cis_octets(),
      cis_octets());
    if (g_conns[0].up) {  // its ASE may hold the larger size in a state the next setup would not reconfigure
      g_cur = 0;
      conn_disconnect();
      wait_down(0, 3000);
      pump_for(300);
    }
    if (!cis_set_octets(100)) ok = go_left(want_rank, scan_ms);
  }
  if (!ok && s_noRoomWho) askRegroup(s_noRoomWho);  // 4d: a returning left slot's bud with no room (go_left_join)
  return ok;
}
bool goRightAttempt(uint32_t scan_ms) {
  s_noRoomWho = nullptr;
  const bool wasSeq = s_attemptSeq;
  bool ok = go_right(false, false, scan_ms);
  if (!ok && !wasSeq && s_attemptSeq && cis_lane_established(0) && !stopAsked()) {
    P("[LEA] the right bud again, the sequential way (this attempt only)\n");
    ok = go_right(false, false, scan_ms);
  }
  if (!ok && s_noRoomWho) askRegroup(s_noRoomWho);  // 4d: no room next to the left slot's
  return ok;
}

// Build 6: why the last attempt could not use the chosen device, for the screen (audio::LeRefusal).
void noteRefusal() {
  audio::LeRefusal r = audio::LeRefusal::None;
  const bool failed = s_step[0] == LeBudState::Failed && !(g_conns && g_conns[0].up && cis_lane_established(0));
  if (failed) {
    const auto pf = static_cast<lcaps::PairFail>(g_pair_fail[0]);
    if (pf == lcaps::PairFail::Passkey) r = audio::LeRefusal::Passkey;
    else if (pf == lcaps::PairFail::NotPairable) r = audio::LeRefusal::NotPairable;
    else
      switch (static_cast<lsel::CfgWhy>(g_lea_cfg_refused)) {
        case lsel::CfgWhy::NoLc3:
          r = audio::LeRefusal::NoLc3;
          break;
        case lsel::CfgWhy::No48k:
          r = audio::LeRefusal::No48k;
          break;
        case lsel::CfgWhy::No10ms:
          r = audio::LeRefusal::No10ms;
          break;
        case lsel::CfgWhy::Octets:
          r = audio::LeRefusal::FrameSize;
          break;
        case lsel::CfgWhy::Ok:
          break;
      }
  }
  s_refusal = static_cast<uint8_t>(r);
  if (r != audio::LeRefusal::None) {
    static const char* const kWhy[] = {"", "it offers no LC3 sink configuration", "it does not take 48 kHz (the reader sends LC3 at 48 kHz only)",
                                       "it does not take 10 ms frames (the reader sends 10 ms frames only)",
                                       "it does not take a frame size the reader sends (100 / 120 / 155 octets)",
                                       "it wants a passkey or a stronger pairing than Just Works, the only method the reader has",
                                       "it does not accept pairing now (put it in pairing mode)"};
    P("[LEA] NOT SUPPORTED / not usable: \"%s\": %s\n", deviceName(), kWhy[static_cast<uint8_t>(r)]);
    audio::log::trace("lea: \"%s\" not usable: %s", deviceName(), kWhy[static_cast<uint8_t>(r)]);
  }
}

// Build 6: nothing is chosen, so there is nothing to connect: the screen offers the list (until build 6 a Zen Air
// Plus pair was looked for by its maker's address block whatever had been chosen).
bool nothingChosen(const char* what) {
  peekDevice();  // (the radio may never have been started: what is remembered is read from NVS here)
  if (s_have) return false;
  P("[LEA] %s: no LE Audio device is chosen (Settings > Audio lists them; LEA DEVICES, then LEA CHOOSE <n>)\n", what);
  audio::log::trace("lea: %s: no device chosen", what);
  step(0, LeBudState::Absent, "no device chosen");
  step(1, LeBudState::Absent, "");
  return true;
}

// c.9.6 (L6): LE Audio devices nearby for the list: 8 s of extended scanning, every connectable advertiser with ASCS /
// CAS / PACS in its adverts, ranked and set members merged (lea_select.h). Build 6: listed after the remembered ones.
void discoverDevices() {
  if (!ensureRadio() || s_busy) return;
  s_discovering = true;
  s_scanAllDone = false;
  refreshStatus();
  P("[LEA] looking for LE Audio devices (8 s)\n");
  xscan_set_background(false);
  xscan_reset();
  xscan_clear_excludes();
  xscan_set_policy(false, nullptr, 0);
  if (xscan_start(false, 0)) {
    const uint32_t t0 = millis();
    while (millis() - t0 < 8000 && !stopAsked()) pump_for(200);
    xscan_stop();
  }
  s_bgScan = false;  // a background search for a missing bud starts afresh
  static lsel::Dev(&devs)[48] = lea_psram<lsel::Dev[48]>();
  const int n = xscan_list_lea(devs, 48);
  lsel::Entry e[8];
  const int k = lsel::build_list(devs, n, e, 8);
  for (int i = 0; i < k; i++) {
    const lsel::Dev& d = devs[e[i].dev];
    ListDev& o = s_list[i];
    memcpy(o.addr.val, d.addr, 6);
    o.addr.type = d.addr_type;
    memcpy(o.name, d.name, sizeof(o.name));
    o.name[sizeof(o.name) - 1] = 0;
    o.pair = e[i].pair;
    const lquirk::Quirk* q = lquirk::by_advert(d.addr, d.name);
    o.quirk = q ? q->id : 0;
  }
  s_nlist = k;
  syncCurrent();
  buildRows();
  P("[LEA] %d LE Audio device(s) heard, %d remembered:\n", k, lknown::count(s_known));
  for (int i = 0; i < s_nrows; i++) {
    const lknown::Row& r = s_rows[i];
    const lquirk::Quirk* q = r.near >= 0 ? lquirk::by_id(s_list[r.near].quirk) : r.known >= 0 ? lquirk::by_id(s_known.dev[r.known].quirk) : nullptr;
    char as[32] = "";
    if (r.near >= 0) fmt_addr(as, s_list[r.near].addr);
    P("[LEA] device %d: \"%s\"%s%s%s%s%s%s%s\n", i, r.name, r.pair ? " (a pair)" : "", r.chosen ? " CHOSEN" : "",
      r.saved ? " remembered" : "", r.nearby ? " heard: " : " not heard", as, q ? " | quirk entry: " : "", q ? q->label : "");
  }
  if (!k) P("[LEA] no LE Audio device heard (is it on and in pairing mode? LEA SCAN ALL lists every advertiser)\n");
  s_discovering = false;
  refreshStatus();
}

void deleteBondsOf(const lknown::Device& d, const char* why);

// c.9.6 (L6): remember list entry i and connect it. Build 6: the list is the remembered devices and those heard;
// choosing another device leaves the one before remembered (its addresses, its SIRK, its bonds).
void chooseDevice(int i) {
  if (i < 0 || i >= s_nrows) {
    P("[LEA] CHOOSE %d: no such entry (LEA DEVICES lists %d)\n", i, s_nrows);
    return;
  }
  const lknown::Row row = s_rows[i];
  stopAll("a device chosen", true);
  syncCurrent();
  int target = row.known;
  if (target < 0 && row.near >= 0) {
    const ListDev d = s_list[row.near];
    bool evicted = false;
    lknown::Device old{};
    target = lknown::place(s_known, &evicted, &old);
    if (evicted) {
      P("[LEA] %d devices are remembered at most: \"%s\" (chosen longest ago) is forgotten to make room\n", lknown::kMax, old.name);
      deleteBondsOf(old, "its place was needed");
    }
    lknown::Device& nd = s_known.dev[target];
    nd.used = 1;
    nd.quirk = d.quirk;
    nd.pair = d.pair ? 1 : 0;
    copyText(nd.name, sizeof(nd.name), d.name);
    nd.chosen = toKnown(d.addr);
    if (!nd.quirk) {  // the search prefers the advertiser that was picked (a quirk entry's device is found its own way)
      nd.addr[0] = nd.chosen;
      nd.haveAddr[0] = 1;
    }
  }
  if (target < 0) return;
  if (row.near >= 0 && row.known >= 0) {  // a remembered device heard again: its name and kind as advertised now
    lknown::Device& kd = s_known.dev[target];
    if (!kd.name[0]) copyText(kd.name, sizeof(kd.name), s_list[row.near].name);
    if (s_list[row.near].pair) kd.pair = 1;
  }
  s_known.dev[target].stamp = lknown::next_stamp(s_known);
  s_known.current = static_cast<int8_t>(target);
  s_openNoBond = false;  // 6f
  loadCurrent();
  applyPolicy();
  if (s_radioUp) applySirk();
  s_refusal = 0;
  g_lea_cfg_refused = 0;
  saveSettings();
  buildRows();
  const lquirk::Quirk* q = quirkNow();
  P("[LEA] device chosen: \"%s\" (%s%s)\n", deviceName(), q ? "quirk entry: " : "no quirk entry: everything from what it reports",
    q ? q->label : "");
  s_cmdConnect = true;
}

// c.9.7: what an attempt ended with, for the route trace (the file the next failure is read from).
void traceAttemptEnd(const char* what) {
  audio::log::trace("lea: %s ended: left %s%s%s, right %s%s%s | internal RAM free %u, largest %u", what,
                    g_conns && g_conns[0].up ? "connected" : "not connected", s_detail[0][0] ? " - " : "", s_detail[0],
                    g_conns && g_conns[1].up ? "connected" : "not connected", s_detail[1][0] ? " - " : "", s_detail[1],
                    (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                    (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
}

// CrossFade 4c: does this device have a second bud to wait for (the pair, or a chosen coordinated-set member)?
// 4d: a set member in either slot says so (the left slot's may be the one that went).
bool expectTwo() {
  const bool member = g_conns && ((g_conns[0].up && g_conns[0].rank >= 1) || (g_conns[1].up && g_conns[1].rank >= 1));
  const lquirk::Quirk* q = quirkNow();
  // Build 6: a device with a quirk entry that says so (the Zen Air Plus: always, as before), a connected set member,
  // or - while nothing is connected - a device that was listed as a pair.
  const bool anyUp = g_conns && (g_conns[0].up || g_conns[1].up);
  return (q && q->always_pair) || member || (!anyUp && s_have && s_dev.pair);
}
// One bud plays and its partner did not come: it is looked for next to the playing one, for a limited time
// (reconnect_pure.h, "Other"). After a connection, and again at every play. 4d: either slot's may be the one playing.
void lookForOther() {
  if (!s_radioUp || !s_hooksOk || s_userDisconnected || stopAsked()) return;
  if (lanePlays(0) != lanePlays(1) && expectTwo()) s_rc.lost(millis(), true, s_autoMs);
}

// Build 6: one way for every device. What differs for a product is its quirk entry (lea_quirks.h): which set member
// is connected first and given CIS 1 (the Zen Air Plus: rank 1, the left one, then the right one alone if it does not
// answer), and whether a partner is looked for when no set rank could be read. A device without an entry: whichever
// member answers on CIS 1, and its partner only if it says it is a set member (a CSIS rank) and can be identified.
void connectBoth(uint32_t scan_ms, bool user) {
  s_doing = user ? "connecting the earbuds" : "looking for the earbuds again";
  s_wifiStopped = false;
  if (user) {
    s_rc.cancel();
    s_regroup.reset();  // 4d: a Connect from the screen may use the fallback again at once
  }
  if (nothingChosen(user ? "Connect" : "a play")) return;
  if (!ensureRadio()) {
    step(0, LeBudState::Failed, s_hooksWhy);
    step(1, LeBudState::Absent, "");
    audio::log::trace("lea: Connect cannot start: %s", s_hooksWhy);
    return;
  }
  const lquirk::Quirk* const q = quirkNow();
  const int firstRank = q ? q->first_rank : 0;
  audio::log::trace("lea: connecting \"%s\" (%s, %s%s)%s", deviceName(), user ? "from the screen" : "again after a loss",
                    q ? "quirk entry " : "no quirk entry", q ? q->label : "",
                    audio::Output::get().usbHostStarted() ? ", USB host running" : "");
  s_busy = true;
  s_userDisconnected = false;
  s_stepT0 = millis();
  s_attemptSeq = false;  // c.9.5: every attempt starts fast (LEA CONN FAST)
  s_refusal = 0;
  g_lea_cfg_refused = 0;
  if (firstRank)
    P("[LEA] connecting the earbuds (%s, %s connection): left first, then the right one into the same group\n",
      user ? "from the screen" : "again after a loss", fastNow() ? "fast" : "sequential");
  else
    P("[LEA] connecting \"%s\" (%s, %s connection): whichever member answers first, then its partner if it is one of a set\n",
      deviceName(), user ? "from the screen" : "again after a loss", fastNow() ? "fast" : "sequential");
  if (!g_conns[0].up && g_conns[1].up && !cis_lane_established(0) && !cis_lane_established(1)) {
    // Reader: the left slot creates the group; a bud left alone in the right slot with no stream is let go and found
    // again, so it can take the left slot if its partner does not come back. (4d: one that streams on its own keeps
    // playing, and the left slot's bud joins it - go_left does that.)
    P("[LEA] the left slot is empty and the right bud has no group to join: letting it go to start again\n");
    g_cur = 1;
    conn_disconnect();
    wait_down(1, 3000);
    pump_for(300);
  }
  bool left = cis_lane_established(0) || goLeftAttempt(firstRank, scan_ms);  // 4d: a join when the right slot's plays alone
  if (firstRank && !left && !g_conns[0].up && s_step[0] == LeBudState::Failed && !stopAsked() && !cis_lane_established(1)) {
    // Reader: no left bud: the right one alone (CIS 1, the downmix).
    P("[LEA] no left bud: trying the right one alone (it plays the stereo downmix)\n");
    left = goLeftAttempt(0, scan_ms / 2);
  }
  bool partner = left && q && q->always_pair;
  if (left && !(q && q->always_pair)) {
    // Build 6: is there a partner, and how is it found? (lea_caps.h partner_plan)
    const Conn& c = g_conns[0];
    const lcaps::PartnerIn in{c.rank >= 1, static_cast<lcaps::Sirk>(c.sirk_state), c.sirk_known || s_set.haveSirk != 0,
                              s_dev.name[0] != 0};
    const lcaps::Partner plan = lcaps::partner_plan(in);
    P("[LEA] \"%s\": %s\n", deviceName(), lcaps::partner_text(in));
    if (c.set_size > 2) P("[LEA] a set of %u: two of its members are played, the others are not connected\n", c.set_size);
    partner = plan == lcaps::Partner::ByRsi || plan == lcaps::Partner::ByName;
    if (plan == lcaps::Partner::Unknown)
      audio::log::trace("lea: \"%s\" plays alone: its partner cannot be identified (no usable SIRK, no name)", deviceName());
  }
  if (partner && !stopAsked()) {
    const bool both = goRightAttempt(scan_ms / 2);
    if (!both && !q && !stopAsked() && g_conns[0].up && !g_conns[1].up)
      P("[LEA] \"%s\" plays alone for now: no partner was found (%s); it is looked for again while this one plays\n", deviceName(),
        g_conns[0].sirk_known ? "no advertiser's RSI resolved with its SIRK" : "no other advertiser with its name and LE Audio data");
  }
  s_busy = false;
  noteRefusal();
  lookForOther();
  traceAttemptEnd("connect");
}

// CrossFade 4d.1: one bud plays and nothing looks for the other: the log says why (reconnect_pure.h whyNotLooking), once
// the reason has held for 2 s (a CIS still stopping right after a loss is normal), then every 5 s, every 60 s after a
// minute of the same reason. The 4d hardware run stayed silent about it for 45 and 54 s.
const char* s_nlWhy = nullptr;
uint32_t s_nlSince = 0, s_nlLast = 0;
bool s_nlSaid = false;
void noteNotLooking(const int missing, const char* why, const uint32_t now) {
  if (!why) {
    if (s_nlWhy && s_nlSaid) P("[LEA] the missing bud is looked for again (or nothing is missing any more)\n");
    s_nlWhy = nullptr;
    s_nlSaid = false;
    return;
  }
  if (why != s_nlWhy) {
    s_nlWhy = why;
    s_nlSince = now;
    s_nlSaid = false;
  }
  const uint32_t held = now - s_nlSince;
  if (held < 2000) return;
  if (s_nlSaid && now - s_nlLast < (held < 60000 ? 5000u : 60000u)) return;
  if (!s_nlSaid)
    audio::log::trace("lea: not looking for the %s slot's earbud while the other plays: %s", slot_name(missing), why);
  s_nlSaid = true;
  s_nlLast = now;
  P("[LEA] NOT looking for the %s slot's bud while the other plays (for %lu s): %s\n", slot_name(missing),
    (unsigned long)(held / 1000), why);
}

// CrossFade 4d fallback: a bud that came back found no room next to the one that plays (its new link landed where its
// CIS cannot go; the layout check said "collides"). The group is started again as it was before 4d after a left bud
// came back: both CISes stop, the right slot's bud is let go, CIS 1 starts afresh on the left slot's bud and the other
// one joins it (its new link then lands next to the left slot's only, the arrangement every run so far had). A few
// seconds of silence, at most once per Regroup::kGapMs; inside that time the one bud goes on playing alone.
void regroup() {
  const uint32_t now = millis();
  const char* who = s_regroupWho;
  if (!g_conns[0].up || !(cis_lane_established(0) || cis_lane_established(1))) {
    P("[LEA] 4d: no regroup: %s\n", !g_conns[0].up ? "the left slot's bud is gone" : "nothing plays any more");
    return;
  }
  if (!s_regroup.allowed(now)) {
    P("[LEA] 4d: %s has no room next to the bud that plays; the group was started again %lu s ago, so not now (the other "
      "plays on alone, the next try asks again)\n", who, (unsigned long)s_regroup.secondsSince(now));
    audio::log::trace("lea: fallback not taken (%s had no room; group restarted %lu s ago)", who,
                      (unsigned long)s_regroup.secondsSince(now));
    return;
  }
  s_regroup.taken(now);
  P("[LEA] FALLBACK (4d): %s has no room next to the bud that plays: the group starts again as before 4d (both stop, "
    "the right slot's bud is let go and joins again; a few seconds of silence)\n", who);
  audio::log::trace("lea: fallback: the earbud group starts again (%s had no room next to the playing one)", who);
  s_doing = "starting the earbud group again";
  if (cis_active()) {
    cis_request_stop(-1);
    // up to 2 s for each LL_CIS_TERMINATE_IND to be acknowledged (cis.cpp); go_left refuses while CIS 1 is busy
    const uint32_t t0 = millis();
    while (cis_active() && millis() - t0 < 4500) pump_for(20);
    if (cis_active()) P("[LEA] regroup: the CISes did not all stop within 4.5 s; going on (the left slot may refuse)\n");
  }
  // Only now, with nothing streaming: the hold's clock must start from the new CIS 1, not the one just stopped.
  s_joinFirstMs = 0;
  s_joining = true;  // sound waits for both again, as at any start (4c.2)
  noteStreamEnd();
  if (g_conns[1].up) {
    g_cur = 1;
    conn_disconnect();
    wait_down(1, 3000);
    pump_for(300);
  }
  connectBoth(kScanAutoMs, false);
  const bool stillJoining = s_joining.exchange(false);  // false: the hold already ended (and moved autoStreams)
  if (cis_lane_established(0)) {
    if (stillJoining) s_autoStreams++;  // the player that the stop left waiting goes on
    const bool both = cis_lane_established(1);
    P("[LEA] regroup: the earbuds stream again (%s)\n", both ? "both" : "the left slot's; the other is looked for");
    audio::log::trace("lea: group started again: %s", both ? "both earbuds" : "one earbud");
  } else if (!stopAsked() && !s_userDisconnected) {
    P("[LEA] regroup: the left slot's bud did not start: the earbuds are looked for again\n");
    s_rc.lost(millis(), false, s_autoMs);
  }
}

// CrossFade: the Bluetooth page turner's remotes (its chosen one and those with a button table), so Forget keeps
// their bonds. Addresses are kept there as "aa:bb:cc:dd:ee:ff" text, most significant octet first.
bool pageTurnerHasRemotes() { return SETTINGS.ble.peerAddr[0] != '\0' || SETTINGS.ble.remoteCount > 0; }
bool sameAddressText(const char* text, const ble_addr_t& a) {
  unsigned v[6];
  if (!text || sscanf(text, "%2x:%2x:%2x:%2x:%2x:%2x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6) return false;
  for (int i = 0; i < 6; i++)
    if (a.val[5 - i] != (uint8_t)v[i]) return false;
  return true;
}
bool pageTurnerAddress(const ble_addr_t& a) {
  if (sameAddressText(SETTINGS.ble.peerAddr, a)) return true;
  for (uint8_t i = 0; i < SETTINGS.ble.remoteCount && i < bleturner::kMaxRemotes; i++)
    if (sameAddressText(SETTINGS.ble.remotes[i].addr, a)) return true;
  return false;
}

// CrossFade (stage 4a): the link on its own. Finds both earbuds, connects them and pairs / encrypts each link. 6d: it
// then sets each one up for a play (prepareAtConnect: volume, Config Codec, Config QoS) and stops there: no CIS (that
// is what GO, or a play on the Bluetooth LE output, goes on to do from these same connections). What it uses of the controller hooks is the feature bits the
// earbuds read; nothing is hand-scheduled and no LLCP PDU is injected. A link lost afterwards is not looked for
// again (no reconnect window): Connect asks again.
// 6d: the set-up a play used to begin with, done at Connect: the GATT description (from the cache), the volume (low
// first), Config Codec and Config QoS, and for the second member its ACL to 2M and short TX packets. The 6c log: a
// play on two connected, encrypted earbuds took 10.3 s to sound, 5.9 s of it these steps, one bud after the other. A
// play now finds each Sink ASE QoS Configured and goes on to Enable and the CIS (configure and lea_setup_bud skip what
// is done; an ASE the earbud let go of meanwhile is configured again there). Nothing here can make sound and no CIS is
// started. A step that fails leaves the link as Connect always left it: the play does it then.
void prepareAtConnect(int slot, int cis_id, const char* tag) {
  if (stopAsked() || !g_conns[slot].up || !g_conns[slot].encrypted) return;
  const bool shrink = slot == 1 && s_shrink_r == 1 && !s_shrunk_r;
  g_cur = slot;
  if (shrink && fastNow()) s_shrunk_r = acl_shrink_start();
  // A refusal here is not the play's: whether to fall back to the smaller frame is decided by a play, as before.
  const bool octRefused = s_octRefused;
  const bool ok = configure(slot, cis_id, tag);
  s_octRefused = octRefused;
  g_cur = slot;
  if (shrink && g_conns[slot].up) {
    if (fastNow()) acl_shrink_finish();
    else s_shrunk_r = acl_shrink();
  }
  if (!ok)
    P("[%s] %s bud: the set-up ahead of a play did not finish (%s); a play does it\n", tag, slot_name(slot),
      g_conns[slot].up ? "connected still" : "the link dropped");
}

// 6f: the chosen device has a bond in NimBLE's store (under any address it is remembered by; the stack must be up).
bool chosenBonded() {
  if (!s_have) return false;
  ble_addr_t peers[MYNEWT_VAL(BLE_STORE_MAX_BONDS)];
  int n = 0;
  if (ble_store_util_bonded_peers(peers, &n, MYNEWT_VAL(BLE_STORE_MAX_BONDS)) != 0) return false;
  for (int i = 0; i < n; i++) {
    const lknown::Addr a = toKnown(peers[i]);
    if (lknown::addr_same(toKnown(s_dev.addr), a)) return true;
    for (int k = 0; k < 2; k++)
      if (s_set.haveAddr[k] && lknown::addr_same(toKnown(s_set.addr[k]), a)) return true;
  }
  return false;
}

// 6f: open - the same for an audio player that opened (connectOnOpen): tagged [OPEN] on serial, only for a device
// bonded before, and quiet when the radio cannot start (nobody asked; the next play or Connect tries again and says
// why).
void pairBoth(uint32_t scan_ms, const bool open = false) {
  const char* const tag = open ? "OPEN" : "PAIR";
  s_doing = "connecting and pairing the earbuds";  // also for an open player: Settings may show it as "Busy: ..."
  if (nothingChosen("Connect")) return;
  if (!ensureRadio()) {
    if (open) {
      audio::log::trace("lea: connect on open not started: %s", s_hooksWhy);
      if (s_radioRetry) {  // memory, or the page turner still on: not a refusal for good, and not shown
        s_radioTried = false;
        copyText(s_hooksWhy, sizeof(s_hooksWhy), "the radio has not been started");
      }
      return;
    }
    step(0, LeBudState::Failed, s_hooksWhy);
    step(1, LeBudState::Absent, "");
    audio::log::trace("lea: Connect cannot start: %s", s_hooksWhy);
    return;
  }
  if (open && !chosenBonded()) {
    s_openNoBond = true;
    P("[OPEN] \"%s\" has no stored bond: not connected for an open player (Connect in Settings > Audio pairs it)\n",
      deviceName());
    audio::log::trace("lea: a player opened: \"%s\" has no stored bond, not connecting", deviceName());
    return;
  }
  if (open)
    audio::log::trace("lea: a player opened: connecting \"%s\" in the background (set-up for play, no stream)",
                      deviceName());
  else
    audio::log::trace("lea: connecting and pairing (set-up for play, no stream)");
  s_busy = true;
  s_userDisconnected = true;  // no reconnect window after this
  s_rc.cancel();
  s_wifiStopped = false;
  s_stepT0 = millis();
  s_attemptSeq = false;
  if (open)
    P("[OPEN] a player opened: connecting the earbuds in the background, left first (volume, codec and QoS set "
      "here; no CIS - a play starts the stream; search %lu s)\n", (unsigned long)(scan_ms / 1000));
  else
    P("[PAIR] connecting and pairing the earbuds, left first (6d: volume, codec and QoS set here; no CIS - a play or "
      "LEA GO starts the stream)\n");
  auto asked = [] { return stopAsked(); };
  // Build 6: as connectBoth - the first member by the device's quirk entry (the Zen Air Plus: the left one), else
  // whichever answers; a second one only for a set.
  const lquirk::Quirk* const q = quirkNow();
  const int firstRank = q ? q->first_rank : 0;
  s_refusal = 0;
  g_lea_cfg_refused = 0;
  const bool hadFirst = g_conns[0].up;
  bool first = hadFirst || lea_connect(0, firstRank, tag, scan_ms);
  if (firstRank && !first && !g_conns[0].up && s_step[0] == LeBudState::Failed && !asked()) {
    P("[%s] no left bud: looking for either one\n", tag);
    first = lea_connect(0, 0, tag, scan_ms / 2);
  }
  if (first && g_conns[0].up) {
    if (!hadFirst) s_shrunk_l = false;  // a new link
    if (lea_secure(0, tag)) {
      rememberBud(0);
      prepareAtConnect(0, 1, tag);
      if (g_conns[0].up) step(0, LeBudState::Connected, "connected and paired");
    } else {
      step(0, LeBudState::Failed, pairFailText(0));
    }
    P("[%s] RESULT %s bud: connected %d, encrypted %d, bonded %d, key size %u\n", tag, g_conns[0].rank == 2 ? "right" : "left",
      g_conns[0].up, g_conns[0].encrypted, g_conns[0].bonded, g_conns[0].key_size);
  }
  if (first && g_conns[0].up && g_conns[0].encrypted && !asked() && ((q && q->always_pair) || g_conns[0].rank >= 1)) {
    const int want = g_conns[0].rank == 2 ? 1 : 2;  // the first slot may hold the right bud (left one absent)
    if (g_conns[0].sirk_known) scan_set_sirk(g_conns[0].sirk);
    const bool hadSecond = g_conns[1].up;
    if (hadSecond || lea_connect(1, want, tag, scan_ms / 2)) {
      if (!hadSecond) s_shrunk_r = false;  // a new link: its ACL is as the controller made it
      if (lea_secure(1, tag)) {
        rememberBud(1);
        prepareAtConnect(1, 2, tag);
        if (g_conns[1].up) step(1, LeBudState::Connected, "connected and paired");
      } else {
        step(1, LeBudState::Failed, pairFailText(1));
      }
      P("[%s] RESULT %s bud: connected %d, encrypted %d, bonded %d, key size %u\n", tag, want == 2 ? "right" : "left",
        g_conns[1].up, g_conns[1].encrypted, g_conns[1].bonded, g_conns[1].key_size);
    }
  }
  P("[%s] done: %s\n", tag,
    g_conns[0].up && g_conns[1].up   ? "both earbuds connected"
    : g_conns[0].up || g_conns[1].up ? "one earbud connected"
                                     : "no earbud connected");
  ramLine("After pairing");
  s_busy = false;
  noteRefusal();
  traceAttemptEnd(open ? "connect on open" : "connect and pair");
}

// 6f: an audio player opened (open_connect_pure.h): Connect's connect-and-prepare, in the background, with a search
// of OpenConnect::kSearchMs. A play asked meanwhile has joined it and goes on from it in this same pass of the loop.
// Nothing found and nothing asked: the radio goes off again, and the buds' state goes back to "not connected" (no
// "Could not connect" for what nobody asked for).
void connectOnOpen() {
  s_open.begin();
  pairBoth(leaudio::OpenConnect::kSearchMs, true);
  noteOpenPlay();
  const bool any = s_radioUp && g_conns && (g_conns[0].up || g_conns[1].up);
  const bool otherAsked = s_cmdConnect.load() || s_cmdPair.load() || s_cmdChoose.load() >= 0 || s_cmdDiscover.load();
  switch (s_open.end(static_cast<uint32_t>(millis()), any, s_cmdStart.load(), otherAsked)) {
    case leaudio::OpenConnect::After::Play:
      P("[OPEN] the play that joined goes on from here\n");
      break;
    case leaudio::OpenConnect::After::Keep:
      if (any)
        P("[OPEN] ready for a play; the radio goes off %lu s after the player is left without one\n",
          (unsigned long)(leaudio::OpenConnect::kLeftOffMs / 1000));
      break;
    case leaudio::OpenConnect::After::Off: {
      const char* const why = stopAsked()     ? "a player opened, the connect was stopped"
                              : s_openNoBond ? "a player opened, no stored bond"
                                             : "a player opened, no earbuds found";
      step(0, LeBudState::Absent, "");
      step(1, LeBudState::Absent, "");
      audio::log::trace("lea: connect on open ended (%s): the radio goes off again", why);
      radioOff(why);
      break;
    }
  }
}

// Build 6: the bonds of one remembered device (both earbuds of a pair), and no other's. Needs the stack up.
void deleteBondsOf(const lknown::Device& d, const char* why) {
  if (!s_radioUp) {
    P("[SEC] the bonds of \"%s\" stay (%s): the radio is not up, so they cannot be told from the others'\n", d.name, why);
    return;
  }
  ble_addr_t peers[MYNEWT_VAL(BLE_STORE_MAX_BONDS)];
  int npeers = 0, gone = 0;
  if (ble_store_util_bonded_peers(peers, &npeers, MYNEWT_VAL(BLE_STORE_MAX_BONDS)) == 0)
    for (int i = 0; i < npeers; i++) {
      if (pageTurnerAddress(peers[i]) || !lknown::owns(d, toKnown(peers[i]))) continue;
      if (ble_store_util_delete_peer(&peers[i]) == 0) gone++;
    }
  P("[SEC] %d bond(s) of \"%s\" cleared (%s); %d other bond(s) kept\n", gone, d.name, why, npeers - gone);
}

// Build 6: Forget takes the chosen device only: its bonds, its addresses and SIRK, its place in the list. The other
// remembered devices and the page turner's remotes keep theirs. (Until build 6 every bond that was not a page
// turner remote's went.)
void forgetBuds() {
  s_userDisconnected = true;
  s_rc.cancel();
  s_wifiStopped = false;
  peekDevice();
  if (!s_have) {
    P("[LEA] Forget: no device is chosen\n");
    return;
  }
  syncCurrent();
  lknown::Device gone = s_known.dev[s_known.current];
  // also under the addresses it is connected by right now
  for (int i = 0; i < 2 && g_conns && s_radioUp; i++)
    if (g_conns[i].up && !gone.haveAddr[i]) {
      gone.addr[i] = toKnown(g_conns[i].peer);
      gone.haveAddr[i] = 1;
    }
  // One device's bonds can only be told from the others' with the stack up: it is started for this (Forget in
  // Settings > Audio works whatever the link is doing) and shut down after.
  if (!s_radioUp && !s_wifiBlock.load()) {
    P("[SEC] starting the radio to clear this device's bonds and keep the others'\n");
    ensureRadio();
  }
  stopAll("forgetting the device", true);
  if (s_radioUp) {
    deleteBondsOf(gone, "forgotten");
  } else {
    P("[SEC] bonds NOT cleared: the radio could not be started (%s). The device is forgotten all the same; its bonds stay "
      "until the store needs their place\n", s_wifiBlock.load() ? "Wi-Fi is on" : s_hooksWhy);
    audio::log::trace("lea: Forget: the bonds stay (the radio could not be started); what the link remembers is cleared");
  }
  P("[LEA] \"%s\" forgotten; %d other device(s) stay remembered\n", gone.name, lknown::count(s_known) - 1);
  lknown::remove(s_known, s_known.current);
  s_openNoBond = false;  // 6f
  loadCurrent();  // none chosen now
  applyPolicy();
  if (s_radioUp) applySirk();
  s_refusal = 0;
  saveSettings();
  buildRows();
  step(0, LeBudState::Absent, "forgotten");
  step(1, LeBudState::Absent, "forgotten");
  audio::log::trace("lea: device forgotten");
  // 4c: the link goes off as after Disconnect (the page turner may have the radio).
  radioOff("Forget");
}

void applyVolume() {
  if (!s_volumeDirty.exchange(false) || !g_conns) return;
  int want = s_wantVcs.load();
  if (want < 0) return;
  int keep = g_cur;
  for (int i = 0; i < 2; i++) {
    // Only on buds whose volume was already set low on this connection: the first write is the connect's.
    if (!g_conns[i].up || !g_conns[i].vol_ok || s_vol[i] == want) continue;
    g_cur = i;
    vol_set((uint8_t)want);  // Build 6: VCS, or the software gain of a device without it
  }
  g_cur = keep;
}

// ---------------------------------------------------------------------------------------------
// Status for the engine and the screens
void refreshStatus() {
  LeLinkStatus st;
  st.available = !s_radioTried || s_hooksOk;
  st.radio = true;
  st.saved = deviceSaved();
  copyText(st.name, sizeof(st.name), deviceName());
  copyText(st.why, sizeof(st.why), s_hooksOk || !s_radioTried ? "" : s_hooksWhy);
  copyText(st.startRefused, sizeof(st.startRefused), s_startRefused);  // CrossFade 4b
  st.single = !expectTwo();  // c.9.6 (4d: a set member in either slot)
  st.discovering = s_discovering;
  st.refusal = static_cast<audio::LeRefusal>(s_refusal.load());  // Build 6
  st.softVolume = lea_soft_volume(0) >= 0 || lea_soft_volume(1) >= 0;
  if (leaudio::needsRestart()) {
    st.available = false;
    copyText(st.why, sizeof(st.why), "Restart the Picco to start Bluetooth");
  }
  for (int i = 0; i < 2; i++) {
    LeBudStatus& b = st.bud[i];
    const bool up = g_conns && g_conns[i].up;
    LeBudState s = s_step[i];
    if (up) {
      LaneView v;
      bool lane = s_hooksOk && cis_lane_view(i, &v) && v.audio;
      if (lane && g_conns[i].vol_ok)
        s = LeBudState::Streaming;
      else if (s_hooksOk && (cis_lane_busy(i) || ascs_sink_state(i) == ASE_ENABLING))
        s = LeBudState::Starting;
      else if (s == LeBudState::Absent || s == LeBudState::Searching || s == LeBudState::Failed ||
               s == LeBudState::Streaming)
        s = LeBudState::Connected;
      b.security = g_conns[i].encrypted ? LeSecurity::Encrypted : LeSecurity::None;
      b.volumeSet = g_conns[i].vol_ok;
      b.rank = (int8_t)g_conns[i].rank;
      // Build 6: the side from the device's own Sink Audio Locations (the rank only when they name none)
      b.side = (int8_t)lcaps::side_of(g_conns[i].sink_loc, g_conns[i].sink_loc_known, g_conns[i].rank);
    } else if (s == LeBudState::Connected || s == LeBudState::Starting || s == LeBudState::Streaming ||
               s == LeBudState::Securing || s == LeBudState::Configuring) {
      s = LeBudState::Absent;
    }
    b.state = s;
    b.notSeen = s == LeBudState::Failed && s_notSeen[i];
    b.volume = s_vol[i];
    b.volumeChanges = s_volChanges[i];
    b.volumeByBud = s_volByBud[i];
    copyText(b.detail, sizeof(b.detail), s_detail[i]);
  }
  if (s_rc.active() && !(g_conns && (g_conns[0].up || g_conns[1].up))) {
    for (auto& b : st.bud)
      if (b.state == LeBudState::Absent) copyText(b.detail, sizeof(b.detail), "looking for them again");
  }
  // CrossFade 4c: what the screens make their short words from.
  st.reconnect = s_rc.active() ? audio::LeReconnect::Looking
                               : s_rc.gaveUp() ? audio::LeReconnect::GaveUp : audio::LeReconnect::None;
  st.lowMemory = s_startRefused[0] != '\0' || (s_radioTried && !s_hooksOk && strstr(s_hooksWhy, "emory") != nullptr);
  st.wifiStopped = s_wifiStopped.load();
  if (s_joining.load()) {  // 4c.2
    const uint32_t nowMs = static_cast<uint32_t>(millis());
    if (!s_joinFirstMs && (lanePlays(0) || lanePlays(1))) s_joinFirstMs = nowMs ? nowMs : 1;
    // 4d: the second earbud is the slot that does not stream (the left one when the right slot's plays alone)
    const int second = !lanePlays(0) && lanePlays(1) ? 0 : 1;
    const bool otherThere = g_conns && g_conns[second].up;
    const uint32_t waited = s_joinFirstMs ? nowMs - s_joinFirstMs : 0;
    if (waited > kJoinWaitMs || (waited > kJoinAbsentMs && !otherThere)) {
      s_joining = false;
      s_autoStreams++;
      P("[LEA] the second earbud %s after %u ms: sound starts on the one that streams\n",
        otherThere ? "is not streaming" : "is not there", (unsigned)waited);
    }
  }
  st.joining = s_joining.load();
  st.autoStreams = s_autoStreams.load();
  if (s_wifiBlock.load()) {  // c.9.7: the screen says so (c.9.6 dropped the Connect silently)
    st.available = false;
    st.wifi = true;
    copyText(st.why, sizeof(st.why), kWifiBlockWhy);
  }
  {
    // c.9.7: every change of what Settings > Audio shows goes to the route trace.
    static audio::LeLine lastLine = audio::LeLine::NotConnected;
    static char lastReason[48] = "";
    static bool first = true;
    const audio::LeLine line = audio::leStatusLine(st);
    const char* reason = audio::leStatusReason(st, line);
    if (first || line != lastLine || strcmp(reason, lastReason) != 0) {
      first = false;
      lastLine = line;
      copyText(lastReason, sizeof(lastReason), reason);
      static const char* const kNames[] = {"Bluetooth is not available", "Not connected",     "Looking for the earbuds",
                                           "Connecting",                 "Connected",         "Connected (left)",
                                           "Connected (right)",          "Could not connect", "Off while Wi-Fi is on",
                                           "Reconnecting",               "Not found"};
      const unsigned i = static_cast<unsigned>(line);
      audio::log::trace("lea: status line \"%s\"%s%s", i < 11 ? kNames[i] : "?", reason[0] ? ": " : "", reason);
    }
  }
  auto same = [](const LeBudStatus& a, const LeBudStatus& b) {
    return a.state == b.state && a.security == b.security && a.volumeSet == b.volumeSet && a.volume == b.volume &&
           a.volumeChanges == b.volumeChanges && a.rank == b.rank && a.side == b.side && strcmp(a.detail, b.detail) == 0;
  };
  portENTER_CRITICAL(&s_mux);
  bool changed = !same(st.bud[0], s_status.bud[0]) || !same(st.bud[1], s_status.bud[1]) ||
                 st.available != s_status.available || strcmp(st.why, s_status.why) != 0 ||
                 strcmp(st.startRefused, s_status.startRefused) != 0 ||
                 st.single != s_status.single || st.discovering != s_status.discovering ||
                 st.refusal != s_status.refusal || st.softVolume != s_status.softVolume ||
                 st.wifi != s_status.wifi || st.wifiStopped != s_status.wifiStopped ||
                 st.lowMemory != s_status.lowMemory || st.reconnect != s_status.reconnect ||
                 st.autoStreams != s_status.autoStreams || st.joining != s_status.joining ||
                 strcmp(st.name, s_status.name) != 0;
  st.version = s_status.version + (changed ? 1 : 0);
  if (changed) s_status = st;
  portEXIT_CRITICAL(&s_mux);
}

// ---------------------------------------------------------------------------------------------
// Console ("LEA <command>" on the serial line). Build B3 r5's commands that make sense inside the reader.
void help() {
  P("[HELP] Bluetooth earbuds console (type LEA <command>):\n"
    "[HELP]   PAIR        find, connect and pair both buds, no stream set-up - what Connect in Settings > Audio does\n"
    "[HELP]   GO          the same and then volume, codec, QoS and the CISes - what a play on Bluetooth LE does\n"
    "[HELP]   GO VENDOR   diagnostic (Zen Air Plus only): the left bud through its vendor identity, unencrypted\n"
    "[HELP]   RIGHT [FORCE] [NEW]   the right bud into the running group;  STOP / RSTOP  end both CISes / the right "
    "one\n"
    "[HELP]   D           let the buds go (the link stays up);  OFF  shut the earbud link down (the page turner may "
    "use Bluetooth again)\n"
    "[HELP]   F           forget the chosen device (its bonds only);  VOL <0..255>  volume on both buds\n"
    "[HELP]   XFIND [s]   what is advertising (candidates);  XSCAN [s] every advertiser;  I  status;  CS  CIS status\n"
    "[HELP]   RAMMIN <bytes>  the radio's start check (internal RAM free; 0: none; this session only)\n");
  // c.9.4: a second call (P's buffer holds 1024 characters)
  P("[HELP]   CONN FAST|SEQ  fast connection (cached GATT, one search, background rejoin) or c.9.3's path\n"
    "[HELP]   DEVICES  remembered LE Audio devices and those nearby (8 s);  CHOOSE <n>  choose entry n and connect it\n"
    "[HELP]   SCAN ALL [s]  every advertiser heard (name, address type, connectable, LE Audio services);  CONNECT <n>  connect\n"
    "[HELP]                 one of them unpaired and report whether it has ASCS / PACS over GATT, then let it go\n"
    "[HELP]   ENC SPLIT|ONE  LC3 lanes on both cores / one core (default SPLIT);  ENC BENCH  encoder speed test\n"
    "[HELP]   SEC ON|OFF  BOND ON|OFF  ADDR PUBLIC|RANDOM  AUTO <s>  SHRINK L|R ON|AUTO|OFF  OFS2 <min> <max>  CIG "
    "SEQ|INT\n"
    "[HELP]   ORDER [R] ENABLE|CIS  FT <1..10>  V 0|1|2 (per-event logging)  BAL <-100..100> (balance, not kept)\n"
    "[HELP]   OCT 100|120|155  LC3 octets per frame from the next connect (kept; default 155, 100 if refused)\n");
  // CrossFade 4d
  P("[HELP]   LEFT        the left slot's bud into the group the right slot's runs alone;  LSTOP  end CIS 1 alone (CIS 2 "
    "plays on)\n"
    "[HELP]   JOINAT FIRST|LAST  a joining CIS at the first room or the last 200 us of it (default since 4d.2; this session)\n");
}

void info() {
  for (int i = 0; i < 2 && g_conns; i++) {
    Conn& c = g_conns[i];
    if (c.up) {
      char as[32];
      fmt_addr(as, c.peer);
      P("[INFO] %s slot: %s %s, rank %u, encrypted %d bonded %d, volume set %d (%d/255), ASE %s, CIS %s\n",
        slot_name(i), as, g_slot_lea[i] ? "LE Audio identity" : "vendor identity", c.rank, c.encrypted, c.bonded,
        c.vol_ok, s_vol[i], ase_state_short(ascs_sink_state(i)), cis_lane_established(i) ? "up" : "down");
    } else {
      P("[INFO] %s slot: not connected (%s)\n", slot_name(i), s_detail[i]);
    }
  }
  P("[INFO] connection %s (LEA CONN)%s | reconnect %s (try %u, %lu s left)\n", s_connFast ? "FAST" : "SEQ",
    s_bgScan ? ", background scan on" : "", s_rc.active() ? "looking" : s_rc.gaveUp() ? "stopped at its limit" : "off",
    s_rc.tries(), (unsigned long)s_rc.secondsLeft(millis()));
  P("[INFO] radio %s | SEC %s BOND %s ADDR %s AUTO %lu s | internal RAM free %u, PSRAM free %u\n",
    s_radioUp ? (s_hooksOk ? "ready" : s_hooksWhy) : "not started", g_sec_on ? "ON" : "OFF",
    ble_hs_cfg.sm_bonding ? "ON" : "OFF", g_lea_own_addr ? "RANDOM" : "PUBLIC", (unsigned long)(s_autoMs / 1000),
    (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
  if (s_radioUp) {
    listBonds();
    xscan_status();
  }
}

// Build 6 (LEA SCAN ALL): every advertiser heard, not only LE Audio ones - for a device that does not appear in the
// list: is it advertising at all, connectable, and with which LE Audio services? Nothing is connected.
void scanAll(int secs) {
  if (s_busy || (g_conns && (g_conns[0].up || g_conns[1].up))) {
    P("[SCANALL] not while a device is connected or being connected (LEA D first)\n");
    return;
  }
  if (secs < 3 || secs > 120) secs = 15;
  P("[SCANALL] listening for every advertiser for %d s (active scan, 1M then also Coded)\n", secs);
  xscan_set_background(false);
  xscan_reset();
  xscan_clear_excludes();
  xscan_set_policy(false, nullptr, 0);
  s_scanAllDone = false;
  if (!xscan_start(false, 0)) return;
  const uint32_t t0 = millis();
  bool coded = false;
  while (millis() - t0 < (uint32_t)secs * 1000u && !stopAsked()) {
    pump_for(200);
    if (!coded && millis() - t0 > (uint32_t)secs * 600u) {  // the last 40 %: the Coded PHY's primary channels too
      coded = true;
      xscan_stop();
      if (!xscan_start(true, 0)) break;
    }
  }
  xscan_stop();
  xscan_print_all();
  s_scanAllDone = true;
}

// Build 6 (LEA CONNECT n): connect advertiser n of the last LEA SCAN ALL, unpaired, list its services and say
// whether ASCS and PACS are among them, then let it go. Nothing is remembered, no bond is made, no value is read.
void connectDiag(int n) {
  XTarget t;
  if (!s_scanAllDone || !xscan_get(n, &t)) {
    P("[CONNECT] no advertiser %d (LEA SCAN ALL first; its list is kept until the next search)\n", n);
    return;
  }
  if (s_busy || g_conns[0].up || g_conns[1].up || cis_active()) {
    P("[CONNECT] not while a device is connected or being connected (LEA D first)\n");
    return;
  }
  if (!t.connectable) {
    P("[CONNECT] advertiser %d (\"%s\") is not connectable\n", n, t.name);
    return;
  }
  s_busy = true;
  s_userDisconnected = true;
  s_rc.cancel();
  g_lea_diag = true;
  char as[32];
  fmt_addr(as, t.addr);
  P("[CONNECT] advertiser %d: \"%s\" %s, %s advertising - connecting without pairing\n", n, t.name, as, t.legacy ? "legacy" : "extended");
  if (conn_connect_addr(t.addr, t.name, 0, false, t.legacy ? 0 : (t.coded ? 2 : 1)) && g_conns[0].up) {
    g_cur = 0;
    probe_services();
    if (g_conns[0].up) {
      g_cur = 0;
      conn_disconnect();
      wait_down(0, 3000);
    }
  } else {
    P("[CONNECT] RESULT: the connection did not complete (see [CONN])\n");
  }
  scan_stop_quiet();
  g_lea_diag = false;
  step(0, LeBudState::Absent, "");
  s_busy = false;
}

void handle(char* line) {
  while (*line == ' ') line++;
  size_t n = strlen(line);
  while (n && line[n - 1] == ' ') line[--n] = 0;
  for (size_t i = 0; i < n; i++) line[i] = (char)toupper((unsigned char)line[i]);
  P("> LEA %s\n", line);
  if (!n || !strcmp(line, "?") || !strcmp(line, "HELP")) {
    help();
    return;
  }
  if (!strcmp(line, "OFF")) {  // CrossFade: links down, NimBLE and the controller stopped
    radioOff("console OFF");
    return;
  }
  // Settings that do not need the radio
  if (!strcmp(line, "ADDR PUBLIC") || !strcmp(line, "ADDR RANDOM")) {
    s_set.ownAddr = line[5] == 'R' ? 1 : 0;
    g_lea_own_addr = s_set.ownAddr;
    saveSettings();
    P("[LEA] connecting from the %s address from the next connection\n",
      s_set.ownAddr ? "random static (Build B)" : "public");
    return;
  }
  // 6c: what searches, connects or starts the radio is refused while the wired output is chosen.
  const auto refused = [](const leaudio::LinkAsk ask) {
    if (!refusedForWired(ask, s_wiredChosen.load())) return false;
    P("[LEA] refused: the wired USB-C output is chosen (Settings > Audio)\n");
    return true;
  };
  if (!strcmp(line, "DEVICES")) {  // c.9.6 (L6)
    if (!refused(leaudio::LinkAsk::Search)) discoverDevices();
    return;
  }
  if (!strncmp(line, "CHOOSE ", 7)) {  // c.9.6 (L6)
    if (!refused(leaudio::LinkAsk::Choose)) chooseDevice(atoi(line + 7));
    return;
  }
  if (!strcmp(line, "CONN") || !strcmp(line, "CONN FAST") || !strcmp(line, "CONN SEQ")) {  // c.9.4 L1
    if (line[4]) {
      s_connFast = line[5] == 'F';
      audio::LeStream::setGapFixes(s_connFast);  // item 7's pause / resume / loss fixes go with FAST
    }
    P("[LEA] connection: %s (LEA CONN FAST|SEQ; FAST: cached GATT, one search, background rejoin; SEQ: c.9.3's path)\n",
      s_connFast ? "FAST" : "SEQ");
    return;
  }
  if (!strncmp(line, "RAMMIN", 6) && (line[6] == ' ' || line[6] == 0)) {  // c.9.2
    s_ramMin = line[6] ? (uint32_t)strtoul(line + 7, nullptr, 10) : kRadioNeedDefault;
    P("[LEA] radio start check: %u bytes of internal RAM%s and a %u-byte block (default %u; this session only)\n",
      (unsigned)s_ramMin, s_ramMin ? "" : " - no check at all,", (unsigned)kRadioLargestNeed,
      (unsigned)kRadioNeedDefault);
    ramLine("Now");
    return;
  }
  // ---- c.9.4 L3: LEA ENC SPLIT|ONE|BENCH (the encoder across both cores) ----
  if (!strcmp(line, "ENC") || !strncmp(line, "ENC ", 4)) {
    audio::Lc3Encoder& lc3 = audio::leDefaultLc3();
    if (!strcmp(line, "ENC SPLIT") || !strcmp(line, "ENC ONE")) {
      const bool split = line[4] == 'S';
      if (!lc3.choose(split)) {
        P("[LEA] ENC SPLIT: the core-0 helper task could not be started (no memory); still ONE\n");
        return;
      }
      P("[LEA] ENC %s: %s (from the next stereo block; this session only)%s\n", split ? "SPLIT" : "ONE",
        split ? "lane 1 (right) encodes on core 0 next to lane 0 on core 1"
              : "both lanes encode on core 1, as until 5i",
        split ? (audio::Lc3Encoder::helperStackInternal() ? " | helper stack in internal RAM"
                                                          : " | helper stack in PSRAM")
              : "");
    } else if (!strcmp(line, "ENC BENCH")) {
      P("[LEA] ENC BENCH: 300 frames of a 440 Hz tone and of a speech-like signal on core 1; the result follows as an "
        "[AUDIO] line (run it while paused)\n");
      audio::Lc3Encoder::bench();
    } else {
      P("[LEA] ENC %s now (LEA ENC SPLIT|ONE|BENCH)\n", lc3.split() ? "SPLIT" : "ONE");
    }
    return;
  }
  // ---- end c.9.4 L3 ----
  // ---- Reader c.9.4 (L2): LEA OCT 100|120|155 - LC3 octets per frame from the next connect (session only) ----
  if (!strcmp(line, "OCT") || !strncmp(line, "OCT ", 4)) {
    if (line[3] == ' ' && g_conns && (g_conns[0].up || g_conns[1].up)) {
      // c.9.4 review: a bud whose ASE is still Enabling / Streaming would skip the new Config Codec / QoS; with both
      // let go, the next Connect configures them afresh at the new size.
      P("[CIS] OCT %s: Disconnect first (an earbud is connected); still %d octets\n", line + 4, cis_octets());
    } else if (line[3] == ' ') {
      const char* why = cis_set_octets(atoi(line + 4));
      if (why) {
        P("[CIS] OCT %s: %s; still %d octets\n", line + 4, why, cis_octets());
      } else {
        s_octStored = (uint8_t)cis_octets();  // c.9.6: kept across restarts
        saveSettings();
        P("[CIS] OCT %d: LC3 %d octets per 10 ms frame (%d kbit/s per bud) from the next connect (Disconnect, then "
          "Connect), kept;"
          " Sub_Interval %lu us, LLCP buffer 0x%04x\n",
          cis_octets(), cis_octets(), cis_octets() * 8 / 10, (unsigned long)oct_sub_itvl(cis_octets(), cis_phy()),
          llcp_inj_buf());
      }
    } else {
      P("[CIS] OCT: %d octets per frame set, %d on air now (LEA OCT 100|120|155; not while a CIS runs)\n", cis_octets(),
        cis_octets_active());
    }
    return;
  }
  // ---- end Reader c.9.4 (L2) ----
  if (!strncmp(line, "AUTO ", 5)) {
    int s = atoi(line + 5);
    if (s < 10 || s > 900) {
      P("[LEA] AUTO <10..900> seconds of looking for the buds after a loss (now %lu)\n",
        (unsigned long)(s_autoMs / 1000));
      return;
    }
    s_autoMs = s_set.autoMs = (uint32_t)s * 1000;
    saveSettings();
    P("[LEA] after a link loss the buds are looked for %d s\n", s);
    return;
  }
  if (!strcmp(line, "I")) {
    info();
    return;
  }
  if (!strcmp(line, "F")) {  // works without the radio too (clears NimBLE's NVS store directly)
    forgetBuds();
    return;
  }
  if (refused(leaudio::LinkAsk::Console)) return;
  if (!ensureRadio()) {
    P("[LEA] the radio is not available: %s\n", s_hooksWhy);
    return;
  }
  if (!strncmp(line, "SCAN ALL", 8) && (line[8] == 0 || line[8] == ' ')) {  // Build 6
    scanAll(line[8] ? atoi(line + 9) : 15);
  } else if (!strncmp(line, "CONNECT ", 8)) {  // Build 6
    connectDiag(atoi(line + 8));
  } else if (!strcmp(line, "PAIR"))
    pairBoth(kScanUserMs);
  else if (!strcmp(line, "GO"))
    connectBoth(kScanUserMs, true);
  else if (!strcmp(line, "GO VENDOR")) {
    s_userDisconnected = false;
    go_vendor();
  } else if (!strncmp(line, "RIGHT", 5) && (line[5] == 0 || line[5] == ' '))
    go_right(strstr(line, "FORCE") != nullptr, strstr(line, "NEW") != nullptr, kScanUserMs);
  else if (!strcmp(line, "LEFT")) {  // CrossFade 4d
    s_userDisconnected = false;
    go_left_join(kScanUserMs);
  } else if (!strcmp(line, "STOP"))
    cis_request_stop(-1);
  else if (!strcmp(line, "RSTOP"))
    cis_request_stop(1);
  else if (!strcmp(line, "LSTOP")) {  // CrossFade 4d: CIS 1 alone, CIS 2 plays on
    if (!cis_lane_established(1)) P("[CIS] LSTOP: CIS 2 is not running (STOP ends CIS 1)\n");
    else cis_request_stop_alone(0);
  } else if (!strcmp(line, "JOINAT FIRST") || !strcmp(line, "JOINAT LAST") || !strcmp(line, "JOINAT")) {
    if (line[6]) cis_set_join_at(line[7] == 'L');
    P("[CIS] a joining CIS goes to the %s of the room the layout leaves (LEA JOINAT FIRST|LAST, this session)\n",
      cis_join_at_last() ? "last 200 us" : "first position");
  }
  else if (!strcmp(line, "D")) {
    s_userDisconnected = true;
    s_rc.cancel();
    stopAll("console D", true);
  } else if (!strncmp(line, "VOL ", 4)) {
    int v = atoi(line + 4);
    if (v < 0 || v > 255)
      P("[VCS] VOL <0..255>\n");
    else {
      s_wantVcs = v;
      s_volumeDirty = true;
    }
  } else if (!strcmp(line, "SEC ON") || !strcmp(line, "SEC OFF")) {
    g_sec_on = !strcmp(line, "SEC ON");
    P("[SEC] security on LE Audio identity connections: %s\n", g_sec_on ? "ON" : "OFF (Security Requests dropped)");
  } else if (!strcmp(line, "BOND ON") || !strcmp(line, "BOND OFF")) {
    bool on = !strcmp(line, "BOND ON");
    ble_hs_cfg.sm_bonding = on ? 1 : 0;
    ble_hs_cfg.sm_our_key_dist = on ? (BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID) : 0;
    ble_hs_cfg.sm_their_key_dist = on ? (BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID) : 0;
    P("[SEC] bonding %s for the next pairing\n", on ? "ON" : "OFF");
  } else if (!strncmp(line, "XSCAN", 5) || !strncmp(line, "XFIND", 5)) {
    bool all = line[1] == 'S';
    int secs = line[5] == ' ' ? atoi(line + 6) : 20;
    if (secs <= 0 || secs > 600) secs = 20;
    xscan_reset();
    xscan_set_policy(false, s_set.addr, 2);
    if (xscan_start(!strstr(line, "1M"), all ? 1 : 0)) {
      pump_for((uint32_t)secs * 1000u);
      xscan_stop();
      xscan_summary();
    }
  } else if (!strncmp(line, "SHRINK ", 7)) {
    char side = line[7];
    const char* v = line + 8;
    while (*v == ' ') v++;
    int m = !strcmp(v, "ON") ? 2 : !strcmp(v, "AUTO") ? 1 : !strcmp(v, "OFF") ? 0 : -1;
    if ((side != 'L' && side != 'R') || m < 0 || (side == 'L' && m == 1))
      P("[ACL] SHRINK L ON|OFF  /  SHRINK R ON|AUTO|OFF\n");
    else if (side == 'L')
      s_shrink_l = m;
    else
      s_shrink_r = m;
  } else if (!strncmp(line, "OFS2", 4)) {
    unsigned long mn = 0, mx = 0;
    if (sscanf(line + 4, "%lu %lu", &mn, &mx) == 2 && (mn == 0 || (mn >= 500 && mx >= mn && mx < 50000)))
      cis_set_ofs2(mn, mx);
    else
      P("[CIS] OFS2 <min> <max> in us (500..49999), OFS2 0 0 = computed\n");
  } else if (!strcmp(line, "CIG SEQ") || !strcmp(line, "CIG INT")) {
    if (!cis_set_arrangement(line[4] == 'I')) P("[CIS] CIG arrangement is fixed while a CIS runs (STOP first)\n");
  } else if (!strcmp(line, "ORDER R ENABLE") || !strcmp(line, "ORDER R CIS")) {
    s_enable_first_r = !strcmp(line, "ORDER R ENABLE");
  } else if (!strcmp(line, "ORDER ENABLE") || !strcmp(line, "ORDER CIS")) {
    s_enable_first = s_enable_first_r = !strcmp(line, "ORDER ENABLE");
  } else if (!strcmp(line, "PHY") || !strncmp(line, "PHY ", 4)) {
    // 6j 1M test: LEA PHY 1|2 - the audio stream's radio speed from the next connect (this start only; 2M at start).
    const int want = line[3] ? atoi(line + 4) : 0;
    if (want != 1 && want != 2) {
      P("[CIS] PHY: %s set (LEA PHY 1|2; from the next connect, not kept; 1M needs OCT 100)\n",
        cis_phy() == 2 ? "2M" : "1M");
    } else if (g_conns && (g_conns[0].up || g_conns[1].up)) {
      P("[CIS] PHY %d: Disconnect first (an earbud is connected); still %s\n", want, cis_phy() == 2 ? "2M" : "1M");
    } else if (!cis_set_phy(static_cast<uint8_t>(want))) {
      P("[CIS] PHY %d: refused (%d octets set; 1M runs at 100 octets only: LEA OCT 100 first); still %s\n", want,
        cis_octets(), cis_phy() == 2 ? "2M" : "1M");
    } else {
      P("[CIS] PHY %d: the audio stream runs on LE %s from the next connect; Sub_Interval %lu us at %d octets\n", want,
        want == 2 ? "2M" : "1M", (unsigned long)oct_sub_itvl(cis_octets(), cis_phy()), cis_octets());
    }
  } else if (!strncmp(line, "FT ", 3)) {
    if (!cis_set_ft((uint8_t)atoi(line + 3))) P("[CIS] FT 1..10, and not while a CIS runs; now %u\n", cis_ft());
  } else if (line[0] == 'V' && (line[1] == 0 || line[1] == ' ')) {
    cis_set_verbose(line[1] ? atoi(line + 2) : (cis_verbose() ? 0 : 1));
    P("[CIS] verbosity %d\n", cis_verbose());
  } else if (!strcmp(line, "CS"))
    cis_status();
  else if (!strncmp(line, "BAL", 3) && (line[3] == ' ' || line[3] == 0)) {
    int b = line[3] ? atoi(line + 4) : 0;
    audio::Output::get().leStream().setBalance(b);
    P("[AUDIO] balance %d (-100 left only .. 0 centre .. +100 right only; both buds only)\n",
      audio::Output::get().leStream().balance());
  } else
    P("[HELP] unknown command \"%s\" (LEA ? for help)\n", line);
}

// ---------------------------------------------------------------------------------------------
// 5i: a stream with frames still waiting in a lane's ring is playing, whatever the clocks say
bool framesWaiting() { return cis_lane_frames_queued(0) + cis_lane_frames_queued(1) > 0; }

void managerTask(void*) {
  static char line[96];
  peekDevice();  // Build 6: what is remembered, before the first status
  for (;;) {
    s_beatMs = millis();
    s_doing = "idle";
    while (s_lines && xQueueReceive(s_lines, line, 0) == pdTRUE) {
      line[sizeof(line) - 1] = 0;
      s_doing = "a console command";
      s_open.takenOver();  // 6f: a test session has the link as it is
      handle(line);
    }
    pump_events();
    if (s_cmdShutdown.load() == 1) {
      s_doing = "letting the earbuds go (sleep / Wi-Fi)";
      s_userDisconnected = true;
      s_rc.cancel();
      s_inShutdown = true;  // c.9.8: the waits below do not run this again from pump_for
      stopAll("sleep / Wi-Fi", true);
      s_inShutdown = false;
      if (s_setDirty) saveSettings();
      radioOff("sleep / Wi-Fi");  // CrossFade: the stack too (its RAM goes back before Wi-Fi; nothing is up in sleep)
      s_cmdConnect = false;
      s_cmdOff = false;
      s_connectAskedMs = 0;
      s_cmdShutdown = 2;
    }
    if (s_radioUp && !s_inShutdown && s_cmdShutdown.load() != 1) {  // 4c.1: off by itself when there is nothing to do
      const uint32_t nowMs = static_cast<uint32_t>(millis());
      if (s_rc.active() || s_cmdConnect.load() || s_cmdStart.load()) s_lastSoundMs = nowMs;
      const bool stream = s_hooksOk && cis_active();
      const char* off = nullptr;
      if (s_rc.gaveUp() && !stream) off = "no earbuds found";
      else if (leaudio::idleOffDue(nowMs, s_lastSoundMs.load(), kIdleOffMs, stream && framesWaiting()))
        off = "nothing played for 10 minutes";
      else if (s_open.leftOffDue(nowMs, s_playerOpen.load(), stream))  // 6f
        off = "the player was left without a play";
      if (off) {
        s_doing = "switching the earbud radio off by itself";
        P("[LEA] earbud radio off by itself: %s\n", off);
        audio::log::trace("lea: earbud radio off by itself: %s", off);
        s_userDisconnected = true;
        s_rc.cancel();
        stopAll(off, true);
        if (s_setDirty) saveSettings();
        radioOff(off);
        s_cmdConnect = false;
        s_connectAskedMs = 0;
      }
    }
    bool linkOffThisPass = false;
    if (s_cmdOff.exchange(false)) {  // CrossFade: Disconnect from Settings, or the wired route chosen
      linkOffThisPass = true;
      s_doing = "shutting the earbud link down";
      audio::log::trace("lea: link off picked up");
      s_userDisconnected = true;
      s_rc.cancel();
      s_wifiStopped = false;
      stopAll("Disconnect", true);
      if (s_setDirty) saveSettings();
      radioOff("Disconnect");
      s_cmdConnect = false;
      s_cmdDisconnect = false;
      s_connectAskedMs = 0;
    }
    if (s_cmdDisconnect.exchange(false)) {
      s_doing = "letting the earbuds go";
      audio::log::trace("lea: Disconnect picked up");
      s_open.takenOver();  // 6f
      s_userDisconnected = true;
      s_rc.cancel();
      stopAll("Disconnect", true);
      s_cmdConnect = false;
      s_connectAskedMs = 0;
    }
    if (s_cmdForget.exchange(false)) {
      s_doing = "forgetting the earbuds";
      forgetBuds();
    }
    // 6c: a search, a choice or a Connect asked before the wired output was chosen is refused here too.
    if (s_cmdDiscover.exchange(false) && !refusedForWired(leaudio::LinkAsk::Search, s_wiredChosen.load())) {
      s_doing = "looking for LE Audio devices";
      s_open.takenOver();  // 6f
      discoverDevices();
    }
    {
      const int c = s_cmdChoose.exchange(-1);
      if (c >= 0 && !refusedForWired(leaudio::LinkAsk::Choose, s_wiredChosen.load())) {
        s_doing = "connecting the chosen device";
        s_open.takenOver();  // 6f
        chooseDevice(c);
      }
    }
    if (s_setDirty && !(s_radioUp && s_hooksOk && cis_active())) saveSettings();  // c.9.4: once the stream has stopped
    if (s_cmdConnect.exchange(false)) {
      s_open.takenOver();  // 6f: the link follows a Connect's rules from here
      const uint32_t asked = s_connectAskedMs.exchange(0);
      const bool wired = refusedForWired(leaudio::LinkAsk::Connect, s_wiredChosen.load());  // 6c (logged there)
      if (!wired && s_wifiBlock.load()) {
        // c.9.7: c.9.6 dropped this Connect without a word; the status line now says why (refreshStatus).
        audio::log::trace("lea: Connect not started: Wi-Fi is on (the earbud link is off until Wi-Fi has stopped)");
      } else if (!wired) {
        audio::log::trace("lea: Connect picked up after %lu ms", asked ? (unsigned long)(millis() - asked) : 0UL);
        connectBoth(kScanUserMs, true);
      }
    }
    if (s_cmdPair.exchange(false)) {
      s_open.takenOver();  // 6f
      s_connectAskedMs = 0;
      const bool wired = refusedForWired(leaudio::LinkAsk::Connect, s_wiredChosen.load());  // 6c (logged there)
      if (!wired && s_wifiBlock.load())
        audio::log::trace("lea: Connect not started: Wi-Fi is on (the earbud link is off until Wi-Fi has stopped)");
      else if (!wired)
        pairBoth(kScanUserMs);
    }
    // 6f: a player opened: once kStartDelayMs have gone and a player is still open, its earbuds are connected and set
    // up in the background (open_connect_pure.h). A play asked meanwhile joins that connect and goes on from it below.
    if (s_cmdOpen.exchange(false)) s_open.playerOpened(static_cast<uint32_t>(millis()));
    if (s_open.startDue(static_cast<uint32_t>(millis()), s_playerOpen.load())) {
      leaudio::OpenAsk a;
      a.earbudsOutput = !s_wiredChosen.load();
      a.remembered = rememberedNow() && !s_openNoBond;
      a.wifi = s_wifiBlock.load();
      a.refused = s_radioTried && !s_hooksOk && !s_radioRetry;
      a.linkInUse = s_radioUp || s_claim.load() || s_busy;
      a.asked = s_cmdConnect.load() || s_cmdPair.load() || s_cmdStart.load() || s_cmdChoose.load() >= 0 ||
                s_cmdDiscover.load() || s_cmdForget.load() || stopAsked();
      const leaudio::OpenWhy why = leaudio::openWhy(a);
      if (why == leaudio::OpenWhy::Go)
        connectOnOpen();
      else if (why != leaudio::OpenWhy::InUse)  // in use: going from one player to another (not worth a trace line)
        audio::log::trace("lea: a player opened: not connecting (%s)", leaudio::openWhyText(why));
    }
    if (s_cmdStop.exchange(false) && s_radioUp && s_hooksOk) cis_request_stop(-1);
    const bool startRaw = s_cmdStart.exchange(false);
    // 6f: a play that joined the connect begun for an open player: whether it still searches itself (its own search
    // time not used up by that connect). From here the link follows the play's rules.
    const bool openJoined = startRaw && s_open.joined();
    const bool playSearches = s_open.playSearchesAgain(static_cast<uint32_t>(millis()), kScanUserMs);
    if (startRaw) s_open.takenOver();
    const bool startAsked = leaudio::playAskStands(startRaw, s_wiredChosen.load(), linkOffThisPass);
    if (startRaw && !startAsked) {
      s_connectAskedMs = 0;
      audio::log::trace("lea: play on the earbuds dropped: %s",
                        s_wiredChosen.load() ? "the wired output is chosen" : "the link was just shut down");
    }
    if (startAsked && s_wifiBlock.load()) {
      s_connectAskedMs = 0;
      audio::log::trace("lea: play on the earbuds not started: Wi-Fi is on");
    } else if (startAsked && s_radioTried && !s_hooksOk && !s_radioRetry) {
      s_connectAskedMs = 0;  // the radio refused for good: the line already says why
    } else if (startAsked) {  // c.9.7: a RAM refusal checks again
      s_connectAskedMs = 0;
      // A play on the Bluetooth route (also the first one after a restart): whatever is connected streams again;
      // nothing connected: look for the buds (the play itself holds its place until they are there).
      // CrossFade 4c: a stream this play brought up counts (LeLinkStatus::autoStreams): the player that could not
      // wait for it goes on by itself. And a bud still missing is looked for again from here.
      // 4d: either slot's bud may be the one streaming (the right slot's alone after the left slot's went)
      const bool had0 = lanePlays(0);
      const bool had1 = lanePlays(1);
      const bool hadStream = had0 || had1;
      const bool hadBoth = hadStream && ((had0 && had1) || !expectTwo());
      s_joinFirstMs = 0;
      s_joining = !hadBoth;  // 4c.2: sound waits until this is done (or kJoinWaitMs after the first earbud streams)
      s_wifiStopped = false;
      if (!s_radioUp || (!g_conns[0].up && !had1)) {  // 4d: the right slot's streaming alone is not "none"
        s_rc.cancel();
        if (playSearches) {
          P("[LEA] a play asked for the earbuds and none is connected: looking for them\n");
          connectBoth(kScanUserMs, false);
        } else {  // 6f: the connect it joined searched for as long as the play's own search would have
          P("[LEA] the play joined the connect begun when the player opened, which found no earbuds in the play's own "
            "search time: not looking again (a play or Connect asks again)\n");
          audio::log::trace("lea: the play that joined the connect on open: no earbuds found, no second search");
        }
      } else {
        if (openJoined) P("[LEA] the play goes on from the connect begun when the player opened\n");
        s_userDisconnected = false;
        s_attemptSeq = false;
        if (!cis_lane_established(0)) goLeftAttempt(firstRankNow(), kScanAutoMs);  // 4d: a join if the right slot's plays alone
        if (cis_lane_established(0) && g_conns[1].up && !cis_lane_established(1)) goRightAttempt(kScanAutoMs);
        lookForOther();
      }
      const bool wasJoining = s_joining.exchange(false);  // false: the hold already ended on its time limit
      if ((!hadStream || (wasJoining && !hadBoth)) && s_radioUp && s_hooksOk &&
          (cis_lane_established(0) || cis_lane_established(1))) {
        s_autoStreams++;
        P("[LEA] the earbuds stream for the play that asked for them\n");
      }
    }
    applyVolume();
    // CrossFade 4d: a bud that came back with no room next to the playing one asked for the group to start again
    if (s_regroupWanted) {
      s_regroupWanted = false;
      if (s_radioUp && s_hooksOk && !s_userDisconnected && !s_wifiBlock.load() && !stopAsked()) regroup();
    }
    const unsigned long now = millis();
    // c.9.4 FAST (L1 item 4): while one bud plays, the other is looked for continuously in the background (30 ms of
    // every 300 ms, no window, no gaps); heard, it joins at once. The table restarts every 10 s so it never fills.
    // 4d: either slot's bud may be the one that plays; the missing slot is the other one.
    const bool lane0Now = lanePlays(0);  // 4d.1: ACL-aware (see lanePlays)
    const bool lane1Now = lanePlays(1);
    const bool onePlaysNow = lane0Now != lane1Now;
    const int missingSlot = lane0Now ? 1 : 0;
    // the stored address of the bud that slot is missing (the left slot may hold the right bud, and the other way round)
    const int missingIx = g_conns ? leaudio::joinAddrIndex(missingSlot, g_conns[missingSlot ^ 1].rank) : 1;
    // CrossFade 4c: only while the reconnect says so (10 minutes after the bud went or was last asked for); until 4b
    // it went on until Disconnect.
    const bool bgWanted = s_connFast && onePlaysNow && !s_userDisconnected && !s_wifiBlock.load() && s_rc.active() &&
                          !stopAsked() && !cis_lane_busy(missingSlot) && !g_conns[missingSlot].up &&
                          s_set.haveAddr[missingIx];
    if (bgWanted) {
      if (!s_bgScan || !xscan_active() || (long)(now - s_bgRestart) >= 0) {
        xscan_set_background(true);
        xscan_stop();
        xscan_reset();
        xscan_clear_excludes();
        xscan_set_policy(true, &s_set.addr[missingIx], 1);
        s_bgScan = xscan_start(false, 0);
        s_bgRestart = now + 10000;
        if (!s_bgSaid) {
          P("[LEA] looking for the %s bud in the background while the other plays (30 ms of every 300 ms, for up to"
            " %lu s)\n", missingIx ? "right" : "left", (unsigned long)s_rc.secondsLeft(now));
          s_bgSaid = true;
        }
      }
      XTarget t;
      if (s_bgScan && xscan_find_addr(s_set.addr[missingIx], 1000, &t)) {
        xscan_stop();
        xscan_set_background(false);
        s_bgScan = false;
        s_bgSaid = false;
        P("[LEA] the %s bud is back (heard by the background scan, rssi %d): joining%s\n", missingIx ? "right" : "left",
          t.rssi, missingSlot == 0 ? " the left slot, next to the one that plays (4d)" : "");
        s_attemptSeq = false;
        if (missingSlot == 1) goRightAttempt(kScanAutoMs);
        else goLeftAttempt(firstRankNow(), kScanAutoMs);  // go_left joins next to the right slot's
      }
    } else if (s_bgScan) {
      xscan_stop();
      xscan_set_background(false);
      s_bgScan = false;
      s_bgSaid = false;
    }
    // Reader (C2): looking for the buds again after a loss, and the right bud back next to a playing left one.
    // CrossFade 4c: reconnect_pure.h says when to try and when to stop.
    if (s_radioUp && s_hooksOk && !s_userDisconnected && !s_wifiBlock.load() && !stopAsked()) {
      // 4d.1: ACL-aware. The CIS-level state lags a loss, and the first poll after one (this same pass) saw both buds
      // playing and ended the search it had just started (4d hardware run 2).
      const bool leftPlays = lanePlays(0);
      const bool rightPlays = lanePlays(1);
      const bool somePlays = leftPlays || rightPlays;  // 4d: the right slot's may play alone
      const auto todo = s_rc.poll(now, somePlays, (leftPlays && rightPlays) || (somePlays && !expectTwo()));
      if (todo == leaudio::Reconnect::Do::TryAll && !cis_lane_busy(0)) {
        // Nothing streams (both gone; until 4d also the left one alone: CIS 2 stopped with CIS 1).
        P("[LEA] reconnect: looking for the earbuds again (try %u of %u, %lu s left)\n", s_rc.tries() + 1,
          leaudio::Reconnect::kMaxTries, (unsigned long)s_rc.secondsLeft(now));
        s_joinFirstMs = 0;
        s_joining = true;  // 4c.2
        connectBoth(kScanAutoMs, false);
        s_joining = false;
        if (cis_lane_established(0) || cis_lane_established(1)) {
          s_autoStreams++;
          const bool both = cis_lane_established(0) && cis_lane_established(1);
          P("[LEA] reconnect: the earbuds are back (%s)\n", both ? "both" : "one of them");
          audio::log::trace("lea: reconnected (%s)", both ? "both earbuds" : "one earbud");
        }
        s_rc.tried(millis());
      } else if (todo == leaudio::Reconnect::Do::TryOther && !bgWanted && !cis_lane_busy(leftPlays ? 1 : 0)) {
        // The missing bud back next to the playing one (which plays the downmix meanwhile). Each try scans, which
        // costs the playing CIS a few sub-events (absorbed by the Flush Timeout in Build B3); with its address stored
        // the background scan above listens for it instead. 4d: the missing one may be the left slot's; it joins the
        // group the right slot's kept running.
        P("[LEA] reconnect: asking the other bud back into the %s slot (try %u of %u, %lu s left)\n", leftPlays ? "right" : "left",
          s_rc.tries() + 1, leaudio::Reconnect::kMaxTries, (unsigned long)s_rc.secondsLeft(now));
        s_attemptSeq = false;
        if (leftPlays) goRightAttempt(kScanAutoMs);
        else goLeftAttempt(firstRankNow(), kScanAutoMs);  // go_left joins next to the right slot's
        s_rc.tried(millis());
      } else if (todo == leaudio::Reconnect::Do::GiveUp) {
        if (somePlays) {
          P("[LEA] reconnect: stopped looking for the other bud (the one that plays goes on with the downmix; a play "
            "or Connect asks again)\n");
          audio::log::trace("lea: reconnect stopped: the other earbud stayed away");
        } else {
          P("[LEA] reconnect: stopped, the device was not found (Connect looks again)\n");
          audio::log::trace("lea: reconnect stopped: the earbuds were not found");
          step(0, LeBudState::Absent, "not found");
          step(1, LeBudState::Absent, "");
        }
      }
    }
    // CrossFade 4d.1: one bud plays and the other is not looked for: say why
    {
      const bool p0 = lanePlays(0), p1 = lanePlays(1);
      int missing = -1;
      const char* why = nullptr;
      if (p0 != p1) {
        missing = p0 ? 1 : 0;
        leaudio::LookState ls;
        ls.expectTwo = expectTwo();
        ls.userLetGo = s_userDisconnected;
        ls.wifi = s_wifiBlock.load();
        ls.stopAsked = stopAsked();
        ls.searchActive = s_rc.active();
        ls.gaveUp = s_rc.gaveUp();
        ls.missingBusy = cis_lane_busy(missing);
        why = leaudio::whyNotLooking(ls);
      }
      noteNotLooking(missing, why, static_cast<uint32_t>(now));
    }
    noteStreamEnd();
    refreshStatus();
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

std::atomic<bool> s_taskCreating{false};
void ensureTask() {
  if (s_task) return;
  bool expected = false;
  if (!s_taskCreating.compare_exchange_strong(expected, true)) {  // another task is creating it (called from several)
    for (int i = 0; i < 100 && !s_task; i++) vTaskDelay(pdMS_TO_TICKS(2));
    return;
  }
  if (!s_lines) s_lines = xQueueCreate(4, 96);
  refreshStatus();
  // Core 1 like Build B's loop task, above the reader's main loop and screen (1), below the LC3 encoder (5). It mostly
  // waits on GATT answers; P() and the procedures' buffers are static.
  // CrossFade: the stack stays in internal RAM. This task reaches NVS (its settings, NimBLE's bond store), and a
  // flash operation from a PSRAM stack aborts; the tree this came from moved it to PSRAM behind a flash-call guard
  // that this tree does not carry (internal RAM is not short here).
  // 6t-2: 6 KB, was 8 KB. The 6t-1 census saw at most 3.6 KB used through a connect, pairing and a stream.
  xTaskCreatePinnedToCore(managerTask, "lea_mgr", 6144, nullptr, 2, &s_task, 1);
}

// c.9.7: a Connect (or a play on the earbuds) asked from the screen: when, and what the manager was doing then.
void traceAsk(const char* what) {
  const uint32_t now = millis();
  uint32_t expected = 0;
  s_connectAskedMs.compare_exchange_strong(expected, now ? now : 1);  // the first unanswered ask counts
  const uint32_t beat = s_beatMs.load();
  audio::log::trace("lea: %s asked (manager: %s, last pass %lu ms ago%s%s) | internal RAM free %u, largest %u", what,
                    s_doing.load(), beat ? (unsigned long)(now - beat) : 0UL, s_wifiBlock.load() ? ", Wi-Fi block" : "",
                    audio::Output::get().usbHostStarted() ? ", USB host running" : "",
                    (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                    (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
}

// c.9.7: the note under "Not connected" when the manager has not picked up a Connect: busy with something it says,
// or not answering at all (no pass for kStuckSayMs). Empty otherwise.
void busyNote(char* out, size_t cap) {
  out[0] = '\0';
  if (!s_task) return;
  const uint32_t now = millis();
  const uint32_t beat = s_beatMs.load();
  if (beat && now - beat >= kStuckSayMs) {
    copyText(out, cap, "Bluetooth stopped answering: restart the Picco");
    return;
  }
  const uint32_t asked = s_connectAskedMs.load();
  if (asked && now - asked >= kBusySayMs) snprintf(out, cap, "Busy: %s", s_doing.load());
}

// ---------------------------------------------------------------------------------------------
// The audio engine's link
class RadioLink final : public audio::LeLink {
 public:
  void connect() override {
    if (refusedForWired(leaudio::LinkAsk::Connect, wiredChosenNow())) return;  // 6c
    ensureTask();
    traceAsk("Connect");
    s_cmdConnect = true;
  }
  void disconnect() override {
    if (!s_task) return;  // never started: nothing to let go (no task for nothing)
    audio::log::trace("lea: Disconnect asked (manager: %s)", s_doing.load());
    s_cmdDisconnect = true;
  }
  void startStream() override {
    ensureTask();
    if (!s_cmdStart.load()) traceAsk("a play on the earbuds");
    s_cmdStart = true;
  }
  void stopStream() override {
    if (!s_task) return;
    s_cmdStop = true;
  }
  void forget() override {
    ensureTask();
    s_cmdForget = true;
  }
  void requestVolume(uint8_t vcs) override {
    s_wantVcs = vcs;
    s_volumeDirty = true;
  }
  void discover() override {  // c.9.6 (L6)
    if (refusedForWired(leaudio::LinkAsk::Search, wiredChosenNow())) return;  // 6c
    ensureTask();
    s_cmdDiscover = true;
  }
  int devices(audio::LeDevice* out, int max) const override {  // c.9.6 (L6); build 6: remembered ones first
    if (!s_task) peekDevice();
    portENTER_CRITICAL(&s_mux);
    const int n = s_nrows < max ? s_nrows : max;
    for (int i = 0; i < n; i++) {
      memcpy(out[i].name, s_rows[i].name, sizeof(out[i].name));
      out[i].pair = s_rows[i].pair;
      out[i].chosen = s_rows[i].chosen;
      out[i].saved = s_rows[i].saved;
      out[i].nearby = s_rows[i].nearby;
    }
    portEXIT_CRITICAL(&s_mux);
    return n;
  }
  void choose(int index) override {  // c.9.6 (L6)
    if (refusedForWired(leaudio::LinkAsk::Choose, wiredChosenNow())) return;  // 6c
    ensureTask();
    s_cmdChoose = index;
  }
  void status(LeLinkStatus& out) const override {
    if (!s_task) {
      out = LeLinkStatus{};
      out.available = !leaudio::needsRestart();
      out.radio = true;
      peekDevice();
      out.saved = deviceSaved();
      copyText(out.name, sizeof(out.name), deviceName());
      out.single = !(quirkNow() && quirkNow()->always_pair) && !s_dev.pair;
      if (!out.available) copyText(out.why, sizeof(out.why), "Restart the Picco to start Bluetooth");
      out.wifiStopped = s_wifiStopped.load();
      if (s_wifiBlock.load()) {  // c.9.7: Wi-Fi ran before the radio was ever asked for
        out.available = false;
        out.wifi = true;
        copyText(out.why, sizeof(out.why), kWifiBlockWhy);
      }
      out.version = (out.wifi ? 1u : 0u) | (out.wifiStopped ? 2u : 0u);  // 4c: the screen follows Wi-Fi going
      return;
    }
    portENTER_CRITICAL(&s_mux);
    out = s_status;
    portEXIT_CRITICAL(&s_mux);
    // c.9.7: the manager's own status cannot say that it is stuck or busy; this does, from the UI's side.
    char note[48];
    busyNote(note, sizeof(note));
    if (note[0] && out.available && !out.why[0]) {
      out.stuck = strncmp(note, "Busy", 4) != 0;  // 4c
      copyText(out.why, sizeof(out.why), note);
      out.version += 0x10000;  // the screen redraws for it (the manager's own count moves by 1)
    }
  }
  bool clock(uint32_t& eventNow) const override { return s_hooksOk && cis_engine_now(&eventNow); }
  audio::LeLaneView lane(int lane) const override {
    audio::LeLaneView r;
    LaneView v;
    if (!s_hooksOk || lane < 0 || lane > 1 || !cis_lane_view(lane, &v) || !v.audio) return r;
    const uint32_t from = (int32_t)(v.pn - v.from) > 0 ? v.pn : v.from;
    r.streaming = true;
    r.firstEvent = cis_lane_base(lane) + from;
    // Reader: the channel follows the bud, not the slot (the right bud may hold the left slot).
    // Build 6: by the device's own Sink Audio Locations; its set rank only when they name no side (lea_caps.h).
    if (g_conns) {
      const Conn& c = g_conns[lane];
      r.channel = static_cast<int8_t>(lcaps::channel_of(c.sink_loc, c.sink_loc_known, c.rank));
      const int soft = lea_soft_volume(lane);  // a device without a Volume Control Service: the volume is a gain here
      if (soft >= 0) r.gainQ15 = lcaps::soft_gain_q15(soft);
    }
    return r;
  }
  void putFrame(int lane, uint32_t event, const uint8_t* lc3) override {
    LaneView v;
    if (!s_hooksOk || lane < 0 || lane > 1 || !cis_lane_view(lane, &v) || !v.audio) return;
    const uint32_t pn = event - cis_lane_base(lane);
    const uint32_t from = (int32_t)(v.pn - v.from) > 0 ? v.pn : v.from;
    if ((int32_t)(pn - from) < 0) return;    // its event has gone
    if ((int32_t)(pn - v.pn) >= 14) return;  // too far ahead: the 16-frame ring still holds payloads in flight
    cis_lane_put_frame(lane, pn, lc3);
    s_lastSoundMs.store(static_cast<uint32_t>(millis()), std::memory_order_relaxed);  // 4c.1
  }
  void dropUnsent() override {
    if (!s_hooksOk) return;
    cis_lane_drop_unsent(0);
    cis_lane_drop_unsent(1);
  }
  uint32_t framesQueued() const override {
    if (!s_hooksOk) return 0;
    uint32_t a = cis_lane_frames_queued(0), b = cis_lane_frames_queued(1);
    return a > b ? a : b;
  }
  // Reader c.9.4 (L2): the octets per frame the running CIG carries (LEA OCT), so the encoder makes frames that size.
  int frameOctets() const override { return cis_octets_active(); }
  void memMark(const char* phase) override { ramLine(phase); }  // CrossFade 4b: the engine's [MEM] phases
  // CrossFade 4c: also "up" while a start is under way, so the encoders are not given back under it.
  bool radioUp() const override { return s_radioUp || s_claim.load(); }
};

RadioLink g_radio;

// Stop and wait for the manager (main task: sleep, Wi-Fi).
// True when the link is down on return (or was never up).
bool shutdownAndWait(const char* why, const uint32_t waitMs = 4000) {
  if (!s_task || !(s_radioUp || s_claim.load())) return true;
  // CrossFade: also with nothing connected: the stack itself is shut down (radioOff), which takes up to about 2 s
  // more than letting the buds go.
  audio::log::line("earbud link: shut down before %s", why);
  s_cmdShutdown = 1;
  const unsigned long t0 = millis();
  while (s_cmdShutdown.load() != 2 && millis() - t0 < waitMs) vTaskDelay(pdMS_TO_TICKS(10));
  const bool down = s_cmdShutdown.load() == 2;
  if (!down) audio::log::line("earbud link: NOT down after %u ms (%s)", (unsigned)waitMs, s_doing.load());
  else audio::log::line("earbud link: down in %lu ms", millis() - t0);
  // Not done in time (a procedure was waiting on the buds): the request stays pending; pump_for and the task loop act
  // on it as soon as they run.
  return down;
}

}  // namespace

// The Picco build's link for the audio engine (overrides the null link's weak default in AudioOutputLe.cpp).
audio::LeLink* audio::defaultLeLink() { return &g_radio; }

namespace leaudio {

// Choosing the wired USB-C output shuts the earbud link down first (c.9.5 let the earbuds go so the radio's streams
// and their CPU and memory were not running next to the USB host; CrossFade: the stack too, so the page turner may
// use Bluetooth again). Waits up to 4 s. Choosing the earbuds again needs Connect (or a play).
void routeChanged(bool earbuds) {
  s_wiredChosen = !earbuds;
  if (earbuds || !s_task) return;
  if (!s_radioUp && !s_claim.load()) return;
  s_cmdOff = true;
  const unsigned long t0 = millis();
  for (int i = 0; i < 200 && (s_radioUp || s_cmdOff.load()); i++) vTaskDelay(pdMS_TO_TICKS(20));
  audio::log::trace("lea: earbud link shut down for the wired route in %lu ms%s (manager: %s)", millis() - t0,
                    s_radioUp ? ", NOT down after 4 s" : "", s_doing.load());
}

bool needsRestart() { return false; }  // c.9.2: never (the Bluetooth RAM is kept at start)

void beforeSleep() { shutdownAndWait("sleep"); }

namespace {
bool beforeWifiWait(uint32_t waitMs);
}
void beforeWifi() { beforeWifiWait(4000); }
namespace {
bool beforeWifiWait(const uint32_t waitMs) {
  // No CIS was ever run next to Wi-Fi: the link is off for as long as Wi-Fi is on. c.9.7: the status line says so,
  // and a Connect meanwhile is traced instead of dropped without a word.
  // CrossFade 4c: until 4b the link then stayed off until a restart, as in the tree this came from. That tree never
  // stopped its controller and had no word of Wi-Fi stopping; here the stack is started afresh at every Connect
  // (its self-checks and its memory check with it), so the link is available again once Wi-Fi has stopped.
  const bool inUse = s_task && (s_radioUp || s_claim.load());
  s_wifiRan = true;
  if (!s_wifiBlock.exchange(true))
    audio::log::trace("lea: Wi-Fi starting: the earbud link is off until Wi-Fi has stopped%s",
                      inUse ? " (it was in use: shut down now)" : "");
  if (inUse) {
    s_wifiStopped = true;
    s_wifiStoppedRtc = kWifiStoppedMark;
  }
  return shutdownAndWait("Wi-Fi", waitMs);
}
}  // namespace

// CrossFade 4c: Wi-Fi has stopped (esp_wifi_stop or esp_wifi_deinit returned, or its start failed).
void afterWifi(const char* how) {
  if (s_wifiBlock.exchange(false))
    audio::log::trace("lea: Wi-Fi off (%s): the earbuds can be connected again | internal RAM free %u, largest %u", how,
                      (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                      (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
}

void consoleLine(const char* line) {
  wiredChosenNow();  // 6c: what the console asks is refused while the wired output is chosen (handle())
  ensureTask();
  char buf[96];
  copyText(buf, sizeof(buf), line ? line : "");
  if (s_lines) xQueueSend(s_lines, buf, 0);
}

bool radioClaimed() { return s_claim.load(); }
bool wifiRanSinceStart() { return s_wifiRan.load(); }

// 7a-11 (main task): see streamRamOrAsk(). An answer lands only while the ask still stands (it may have timed out).
void memoryHeld(const bool canGiveBack) { s_memHeld.store(canGiveBack); }
bool memoryAsked() { return s_memAsk.load() == kMemAsked; }
void memoryGivenBack(const bool freed) {
  uint8_t asked = kMemAsked;
  s_memAsk.compare_exchange_strong(asked, freed ? kMemGiven : kMemNotGiven);
}
void pageTurnerDown(const bool down) { s_pageTurnerDown = down; }
bool busy() { return s_busy || s_discovering; }

void connectAndPair() {
  if (refusedForWired(leaudio::LinkAsk::Connect, wiredChosenNow())) return;  // 6c
  ensureTask();
  traceAsk("Connect (pair only)");
  s_cmdPair = true;
}
void off() {
  if (!s_task) return;
  audio::log::trace("lea: link off asked (manager: %s)", s_doing.load());
  s_cmdOff = true;
}

// 6f: whether an audio player's screen is open (apps/AudioApps.cpp, from the UI task). Never blocks. The checks that
// need no radio are made here, so a player that could not connect anything does not create the manager task (its
// stack is 6 KB of internal RAM for good); the manager decides the rest (open_connect_pure.h).
void playerScreen(const bool open) {
  s_playerOpen = open;
  if (!open || wiredChosenNow() || s_wifiBlock.load()) return;
  if (!s_task) {
    peekDevice();  // NVS, once per start-up (as Settings > Audio's status does before the task exists)
    if (!rememberedNow()) return;
  }
  ensureTask();
  s_cmdOpen = true;
}


// Settings > Audio > Earbud link (the UI task). Nothing running: the next radio start applies it (loadSettings).
void linkModeChanged() {
  if (!s_task || (!s_radioUp && !s_claim.load())) {
    audio::log::trace("lea: earbud link mode %u kept for the next connect", audio::settings().earbudLink);
    return;
  }
  const bool wasConnected = s_radioUp && g_conns && (g_conns[0].up || g_conns[1].up);
  s_cmdOff = true;
  const unsigned long t0 = millis();
  for (int i = 0; i < 200 && (s_radioUp || s_cmdOff.load()); i++) vTaskDelay(pdMS_TO_TICKS(20));
  audio::log::trace("lea: earbud link shut down for the link mode in %lu ms%s; %s", millis() - t0,
                    s_radioUp ? ", NOT down after 4 s" : "", wasConnected ? "connecting again" : "nothing was connected");
  // The radio's next start reads the setting (loadSettings); connecting again starts it.
  if (wasConnected && !s_radioUp) connectAndPair();
}

// 6j test command (main.cpp, CMD:TXPWR): the earbud links' transmit power in dBm, until the next restart.
bool setTxPower(const int dbm) {
  int level = -1;
  for (int l = ESP_PWR_LVL_N0; l <= ESP_PWR_LVL_P20; l++)
    if (link_txpwr_dbm(l) == dbm) level = l;
  if (level < 0) return false;
  s_txLevel.store(static_cast<uint8_t>(level));
  if (s_radioUp) applyTxLevel("by CMD:TXPWR");
  return true;
}
}  // namespace leaudio

#if CF_DEV_TOOLS
// 6t test (network/WifiEarbudTest.cpp, CMD:WIFITEST): Wi-Fi beside a running earbud link. While set, the wraps below
// leave the link up, skip the memory floor, and give Wi-Fi Espressif's smallest buffer set for a chip with PSRAM, its
// own allocations PSRAM first (what CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP does, here at run time). Buffers Wi-Fi hands
// to its DMA come from its _malloc_internal and stay internal.
namespace {
std::atomic<bool> s_wifiBeside{false};
std::atomic<int> s_wifiTestCore{-1};  // 6t-5: -1 = as the framework sets it
wifi_osi_funcs_t* s_psramFirstOsi = nullptr;  // internal RAM: Wi-Fi calls through it from IRAM code; kept once made
// 7a-18 TEST (radio/FastWifiTest.cpp, CMD:RADIO FAST): shown the set-up below once the 6t values are in, and may
// change it for a Wi-Fi the radio joins with the earbud link not in use. It changes nothing until the console sets
// something there.
void (*s_wifiInitTest)(void* cfg, const void* given) = nullptr;

void* IRAM_ATTR psramFirstMalloc(size_t size) {
  return heap_caps_malloc_prefer(size, 2, MALLOC_CAP_DEFAULT | MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT | MALLOC_CAP_INTERNAL);
}
void* IRAM_ATTR psramFirstRealloc(void* ptr, size_t size) {
  return heap_caps_realloc_prefer(ptr, size, 2, MALLOC_CAP_DEFAULT | MALLOC_CAP_SPIRAM,
                                  MALLOC_CAP_DEFAULT | MALLOC_CAP_INTERNAL);
}
void* IRAM_ATTR psramFirstCalloc(size_t n, size_t size) {
  return heap_caps_calloc_prefer(n, size, 2, MALLOC_CAP_DEFAULT | MALLOC_CAP_SPIRAM,
                                 MALLOC_CAP_DEFAULT | MALLOC_CAP_INTERNAL);
}
void* IRAM_ATTR psramFirstZalloc(size_t size) { return psramFirstCalloc(1, size); }
}  // namespace
namespace leaudio {
void setWifiBesideLink(const bool on) { s_wifiBeside.store(on); }
void setWifiTestCore(const int core) { s_wifiTestCore.store(core); }
void setWifiInitTest(void (*hook)(void* cfg, const void* given)) { s_wifiInitTest = hook; }
}  // namespace leaudio
#endif

// The earbud link is shut down before Wi-Fi starts, whoever starts it (-Wl,--wrap=esp_wifi_start).
extern "C" esp_err_t __real_esp_wifi_start(void);
extern "C" esp_err_t __wrap_esp_wifi_start(void) {
#if CF_DEV_TOOLS
  if (!s_wifiBeside.load())
#endif
    leaudio::beforeWifi();
  const esp_err_t rc = __real_esp_wifi_start();
  if (rc != ESP_OK) leaudio::afterWifi("it did not start");
  return rc;
}
// CrossFade 4d.3: Wi-Fi takes its memory in esp_wifi_init, before esp_wifi_start. With the earbuds streaming there
// were 32 KB of internal RAM left and the init failed (ESP_ERR_NO_MEM, seen on hardware: the music played on and no
// network was found). The link goes before the init too (-Wl,--wrap=esp_wifi_init).
extern "C" esp_err_t __real_esp_wifi_init(const void* config);
// 6m: with the link down there can still be too little (6l on hardware: about 70 KB free after music on the
// earbuds, the init passed and the network interface made straight after it aborted the firmware). Under the floor
// the init is refused instead (ESP_ERR_NO_MEM, which Wi-Fi's callers take as "did not start"), and
// leaudio::wifiRefusedForMemory() says why, for the screen to offer a restart. 87860 free / 34804 largest joined
// on hardware (NetPlan.h); a clean start has 114424 / 69620.
namespace {
constexpr uint32_t kWifiInitMinFree = 76000;
constexpr uint32_t kWifiInitMinLargest = 26000;
std::atomic<bool> s_wifiRefused{false};
// 6n: prepareForWifi() found enough just now: the set-up that follows is not measured a second time (the network
// layer has taken its share by then, and the floors were measured before it).
std::atomic<bool> s_wifiCleared{false};
}  // namespace
namespace leaudio {
bool wifiRefusedForMemory() { return s_wifiRefused.load(); }

// 6n: the same check before Wi-Fi is touched at all (network/WifiStart.h). The link is given 8 s to go (a search
// for the earbuds ends at its next wait); the memory is read once it has.
bool prepareForWifi() {
  const bool down = beforeWifiWait(8000);
  const uint32_t freeNow = static_cast<uint32_t>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
  const uint32_t largest = static_cast<uint32_t>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
  const bool enough = freeNow >= kWifiInitMinFree && largest >= kWifiInitMinLargest;
  audio::log::trace("lea: Wi-Fi wanted, link %s | internal RAM free %u, largest %u%s", down ? "down" : "NOT down",
                    (unsigned)freeNow, (unsigned)largest, enough ? "" : ": too little, not started (a restart frees it)");
  s_wifiRefused.store(!enough);
  s_wifiCleared.store(enough);
  if (!enough) afterWifi("too little memory to start it");
  return enough;
}
}  // namespace leaudio
#if CF_DEV_TOOLS
namespace {
// 6t: the set-up beside the link. The log lines give the internal RAM Wi-Fi's set-up took.
esp_err_t wifiInitBesideLink(const wifi_init_config_t* given) {
  wifi_init_config_t cfg = *given;
  // Wi-Fi guide, "Wi-Fi buffer usage", the minimum rank with PSRAM: static RX 4, static TX 4, RX block-ack (AMPDU RX)
  // off (under 6 static RX buffers it must be off).
  const int rxWas = cfg.static_rx_buf_num;
  const int txWas = cfg.static_tx_buf_num;
  cfg.static_rx_buf_num = 2;  // 6t-3: the least the driver takes; a radio stream is about 16 KB/s
  cfg.static_tx_buf_num = 4;
  cfg.ampdu_rx_enable = 0;
  // 6t-5: only when CMD:WIFITEST CORE asked. Core 0 holds the controller and the right lane's encoder.
  const int coreWas = cfg.wifi_task_core_id;
  if (s_wifiTestCore.load() >= 0) cfg.wifi_task_core_id = s_wifiTestCore.load();
  if (!s_psramFirstOsi) {
    s_psramFirstOsi = static_cast<wifi_osi_funcs_t*>(
        heap_caps_malloc(sizeof(wifi_osi_funcs_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    if (s_psramFirstOsi) {
      *s_psramFirstOsi = *given->osi_funcs;
      s_psramFirstOsi->_wifi_malloc = psramFirstMalloc;
      s_psramFirstOsi->_wifi_realloc = psramFirstRealloc;
      s_psramFirstOsi->_wifi_calloc = psramFirstCalloc;
      s_psramFirstOsi->_wifi_zalloc = psramFirstZalloc;
    }
  }
  if (s_psramFirstOsi) cfg.osi_funcs = s_psramFirstOsi;
  if (s_wifiInitTest) s_wifiInitTest(&cfg, given);  // 7a-18 TEST: as set above unless the console asked otherwise
  const uint32_t freeBefore = static_cast<uint32_t>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
  const uint32_t largestBefore = static_cast<uint32_t>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
  audio::log::trace("lea: Wi-Fi set-up BESIDE the earbud link (6t test): static RX %d -> %d, TX %d -> %d, AMPDU RX %s, "
                    "Wi-Fi task core %d -> %d, Wi-Fi memory %s | internal RAM free %u, largest %u",
                    rxWas, cfg.static_rx_buf_num, txWas, cfg.static_tx_buf_num, cfg.ampdu_rx_enable ? "on" : "off",
                    coreWas, cfg.wifi_task_core_id,
                    cfg.osi_funcs != given->osi_funcs ? "PSRAM first"
                    : s_psramFirstOsi                 ? "as usual"
                                                      : "as usual (no room for the table)",
                    (unsigned)freeBefore, (unsigned)largestBefore);
  s_wifiRefused.store(false);
  const esp_err_t rc = __real_esp_wifi_init(&cfg);
  const uint32_t freeAfter = static_cast<uint32_t>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
  audio::log::trace("lea: Wi-Fi set-up beside the link: %s | internal RAM free %u (took %ld), largest %u",
                    rc == ESP_OK ? "done" : esp_err_to_name(rc), (unsigned)freeAfter,
                    static_cast<long>(freeBefore) - static_cast<long>(freeAfter),
                    (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
  return rc;
}
}  // namespace
#endif
extern "C" esp_err_t __wrap_esp_wifi_init(const void* config) {
#if CF_DEV_TOOLS
  if (s_wifiBeside.load()) return wifiInitBesideLink(static_cast<const wifi_init_config_t*>(config));
#endif
  leaudio::beforeWifi();
  const uint32_t freeNow = static_cast<uint32_t>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
  const uint32_t largest = static_cast<uint32_t>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
  const bool cleared = s_wifiCleared.exchange(false);
  const bool enough = cleared || (freeNow >= kWifiInitMinFree && largest >= kWifiInitMinLargest);
  audio::log::trace("lea: Wi-Fi set-up asked | internal RAM free %u, largest %u%s", (unsigned)freeNow,
                    (unsigned)largest, enough ? "" : ": too little, refused (a restart frees it)");
  s_wifiRefused.store(!enough);
  if (!enough) {
    leaudio::afterWifi("too little memory to set it up");
    return ESP_ERR_NO_MEM;
  }
  const esp_err_t rc = __real_esp_wifi_init(config);
  if (rc != ESP_OK) leaudio::afterWifi("it could not be set up");
  return rc;
}
// CrossFade 4c: and it may be started again once Wi-Fi has stopped (-Wl,--wrap=esp_wifi_stop, =esp_wifi_deinit).
extern "C" esp_err_t __real_esp_wifi_stop(void);
extern "C" esp_err_t __wrap_esp_wifi_stop(void) {
  const esp_err_t rc = __real_esp_wifi_stop();
  if (rc == ESP_OK) leaudio::afterWifi("stopped");
  return rc;
}
extern "C" esp_err_t __real_esp_wifi_deinit(void);
extern "C" esp_err_t __wrap_esp_wifi_deinit(void) {
  const esp_err_t rc = __real_esp_wifi_deinit();
  if (rc == ESP_OK) leaudio::afterWifi("shut down");
  return rc;
}

// lib/BlePageTurner/src/SdkRadio.cpp asks before it starts its stack.
extern "C" bool crossfadeLeRadioClaimed(void) { return s_claim.load(); }

// Hooks elsewhere (AudioPlayer, the main loop's background services), set before setup() runs.
extern void (*audioEarbudsRouteHook)(bool earbuds);
namespace {
// Auto-sleep and the idle CPU slow-down wait while a procedure runs (a search, a connection being set up). A link
// that is up and idle does not hold the device awake: sleep shuts it down (beforeSleep).
bool keepsAwake() { return s_busy || s_discovering; }
struct HookSetup {
  HookSetup() {
    // 4c: Wi-Fi shut the link down before the firmware's own restart: Settings > Audio still says so.
    if (s_wifiStoppedRtc == kWifiStoppedMark) s_wifiStopped = true;
    s_wifiStoppedRtc = 0;
    audioEarbudsRouteHook = &leaudio::routeChanged;
    background::add({nullptr, &keepsAwake, &leaudio::beforeSleep});
  }
} s_hookSetup;
}  // namespace

#endif  // CROSSFADE_AUDIO && CROSSFADE_AUDIO_LE
