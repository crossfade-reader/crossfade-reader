#include "FastWifiTest.h"

#include "RadioTypes.h"

#if CF_RADIO

#include <Arduino.h>
#include <WiFi.h>
#include <esp_bt.h>
#include <esp_heap_caps.h>
#include <esp_wifi.h>
#include <strings.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "audio/AudioLog.h"
#include "leaudio/LeAudioRadio.h"

#if CF_FAST_WIFI_WRAPS
#include "lwip/opt.h"
#include "lwip/priv/tcp_priv.h"
#include "lwip/sys.h"
#include "lwip/tcp.h"
#endif

// 7a-18 TEST ONLY: see FastWifiTest.h. Every setting starts at -1 ("as the code has it") and stays there until the
// console sets it, so a build with this file behaves as one without it until then.
namespace radio::fast {
namespace {

enum Index : int {
  kPs,
  kSrx,
  kDrx,
  kTxBuf,
  kStx,
  kDtx,
  kCtx,
  kAmpduRx,
  kRxWin,
  kAmpduTx,
  kPsram,
  kCore,
  kWnd,
  kMbox,
  kChunk,
  kWait,
  kCardW,
  kCount
};

struct Setting {
  const char* name;
  int lo;
  int hi;
  bool setup;  // part of the Wi-Fi set-up (esp_wifi_init): applies at the next Wi-Fi start
};

// Espressif's limit for dynamic RX buffers: 128, or 1024 with a framework built with TCP window scaling.
#if CF_FAST_WIFI_WRAPS && LWIP_WND_SCALE
constexpr int kDrxMax = 1024;
#else
constexpr int kDrxMax = 128;
#endif

constexpr Setting kSettings[kCount] = {
    {"ps", 0, 2, false},        {"srx", 2, 25, true},     {"drx", 0, kDrxMax, true},   {"txbuf", 0, 1, true},
    {"stx", 0, 64, true},       {"dtx", 1, 128, true},    {"ctx", 1, 64, true},    {"ampdurx", 0, 1, true},
    {"rxwin", 2, 32, true},     {"ampdutx", 0, 1, true},  {"psram", 0, 1, true},   {"core", 0, 1, true},
    {"wnd", 5760, 65535, false}, {"mbox", 6, 64, false},  {"chunk", 256, 32768, false},
    {"wait", 0, 50, false},     {"cardw", 512, 32768, false},
};

// Main task (the console) writes; the Wi-Fi set-up runs on the main task too (inside the radio's join). wnd and mbox
// are read by lwIP's wraps on other tasks: atomics.
std::atomic<int> g_value[kCount];
struct ValuesInit {
  ValuesInit() {
    for (auto& v : g_value) v.store(-1);
  }
} g_valuesInit;

int get(const Index i) { return g_value[i].load(std::memory_order_relaxed); }

// The join that is running: 0 none, 1 the radio's with the earbud link not in use, 2 the radio's beside the link.
int g_join = 0;

// The Wi-Fi set-up as the last start made it (written in the hook).
struct Applied {
  bool seen = false;
  bool changed = false;  // the console's settings went in
  bool refused = false;  // settings were set but the earbud link was in use: not applied
  int srx = 0, drx = 0, txbuf = 0, stx = 0, dtx = 0, ctx = 0, ampduRx = 0, rxWin = 0, ampduTx = 0, core = 0;
  bool psramFirst = false;
} g_applied;
bool g_setupSinceStart = false;  // a set-up setting changed after that start

bool anySetupSet() {
  for (int i = 0; i < kCount; i++)
    if (kSettings[i].setup && get(static_cast<Index>(i)) >= 0) return true;
  return false;
}

// Called by the esp_wifi_init wrap (src/leaudio/manager.cpp, 6t set-up) after the 6t values are in.
void initHook(void* c, const void* g) {
  auto* cfg = static_cast<wifi_init_config_t*>(c);
  const auto* given = static_cast<const wifi_init_config_t*>(g);
  g_applied.changed = false;
  g_applied.refused = false;
  if (anySetupSet()) {
    if (g_join == 1) {
      const auto take = [&](const Index i, int& field) {
        const int v = get(i);
        if (v >= 0) field = v;
      };
      take(kSrx, cfg->static_rx_buf_num);
      take(kDrx, cfg->dynamic_rx_buf_num);
      take(kTxBuf, cfg->tx_buf_type);
      take(kStx, cfg->static_tx_buf_num);
      take(kDtx, cfg->dynamic_tx_buf_num);
      take(kCtx, cfg->cache_tx_buf_num);
      take(kAmpduRx, cfg->ampdu_rx_enable);
      take(kRxWin, cfg->rx_ba_win);
      take(kAmpduTx, cfg->ampdu_tx_enable);
      take(kCore, cfg->wifi_task_core_id);
      // psram 0: Wi-Fi's own allocator table back (the 6t set-up's PSRAM-first one is not used). psram 1: the 6t
      // set-up already gives it (when it had room for its table).
      if (get(kPsram) == 0) cfg->osi_funcs = given->osi_funcs;
      g_applied.changed = true;
    } else if (g_join == 2) {
      g_applied.refused = true;
    }
  }
  g_applied.seen = true;
  g_applied.srx = cfg->static_rx_buf_num;
  g_applied.drx = cfg->dynamic_rx_buf_num;
  g_applied.txbuf = cfg->tx_buf_type;
  g_applied.stx = cfg->static_tx_buf_num;
  g_applied.dtx = cfg->dynamic_tx_buf_num;
  g_applied.ctx = cfg->cache_tx_buf_num;
  g_applied.ampduRx = cfg->ampdu_rx_enable;
  g_applied.rxWin = cfg->rx_ba_win;
  g_applied.ampduTx = cfg->ampdu_tx_enable;
  g_applied.core = cfg->wifi_task_core_id;
  g_applied.psramFirst = cfg->osi_funcs != given->osi_funcs;
  g_setupSinceStart = false;
  if (g_applied.changed) {
    audio::log::line("radio fast test: set-up from the console: sRX %d dRX %d TX %s (s%d d%d c%d) | AMPDU RX %s win %d, "
                     "TX %s | %s | core %d",
                     cfg->static_rx_buf_num, cfg->dynamic_rx_buf_num, cfg->tx_buf_type ? "dyn" : "static",
                     cfg->static_tx_buf_num, cfg->dynamic_tx_buf_num, cfg->cache_tx_buf_num,
                     cfg->ampdu_rx_enable ? "on" : "off", cfg->rx_ba_win, cfg->ampdu_tx_enable ? "on" : "off",
                     g_applied.psramFirst ? "PSRAM first" : "as usual", cfg->wifi_task_core_id);
    if (cfg->dynamic_rx_buf_num != 0 && cfg->dynamic_rx_buf_num < cfg->static_rx_buf_num)
      audio::log::line("radio fast test: note: dynamic RX (%d) under static RX (%d): Espressif asks for at least as many",
                       cfg->dynamic_rx_buf_num, cfg->static_rx_buf_num);
    if (cfg->ampdu_rx_enable && cfg->rx_ba_win > cfg->static_rx_buf_num)
      audio::log::line("radio fast test: note: AMPDU RX window %d over static RX %d: Espressif advises static RX >= window",
                       cfg->rx_ba_win, cfg->static_rx_buf_num);
  } else if (g_applied.refused) {
    audio::log::line("radio fast test: Wi-Fi set-up settings NOT applied: the earbud link is in use");
  }
}

const char* psName(const int v) { return v == 0 ? "off" : v == 1 ? "min" : v == 2 ? "max" : "?"; }

int parseValue(const Index i, const char* word) {
  if (i == kPs) {
    if (strncasecmp(word, "off", 3) == 0 || strncasecmp(word, "none", 4) == 0) return 0;
    if (strncasecmp(word, "min", 3) == 0) return 1;
    if (strncasecmp(word, "max", 3) == 0) return 2;
  }
  if (strncasecmp(word, "on", 2) == 0 && kSettings[i].hi == 1) return 1;
  if (strncasecmp(word, "off", 3) == 0 && kSettings[i].hi == 1) return 0;
  char* end = nullptr;
  const long v = strtol(word, &end, 10);
  if (end == word) return -2;
  return static_cast<int>(v);
}

void show() {
  char line[200];
  describeNow(line, sizeof(line));
  audio::log::line("radio fast test: %s", line);
  describeSetup(line, sizeof(line));
  audio::log::line("radio fast test: %s", line);
  size_t n = 0;
  line[0] = '\0';
  for (int i = 0; i < kCount && n + 1 < sizeof(line); i++) {
    if (!kSettings[i].setup) continue;
    const int v = get(static_cast<Index>(i));
    const int w = v < 0 ? snprintf(line + n, sizeof(line) - n, "%s - ", kSettings[i].name)
                        : snprintf(line + n, sizeof(line) - n, "%s %d ", kSettings[i].name, v);
    if (w < 0) break;
    n += static_cast<size_t>(w);
  }
  audio::log::line("radio fast test: next start (- = code's): %s%s", line,
                   g_setupSinceStart ? "| changed since the last start" : "");
}

}  // namespace

void command(const char* args) {
  while (*args == ' ') args++;
  if (!*args) {
    show();
    return;
  }
  if (strncasecmp(args, "RESET", 5) == 0) {
    for (auto& v : g_value) v.store(-1);
    g_setupSinceStart = true;
    audio::log::line("radio fast test: every setting back to the code's (the set-up's at the next Wi-Fi start)");
    show();
    return;
  }
  char buf[160];
  snprintf(buf, sizeof(buf), "%s", args);
  char* save = nullptr;
  for (char* name = strtok_r(buf, " ", &save); name; name = strtok_r(nullptr, " ", &save)) {
    char* word = strtok_r(nullptr, " ", &save);
    int i = 0;
    while (i < kCount && strcasecmp(name, kSettings[i].name) != 0) i++;
    if (i == kCount || !word) {
      audio::log::line("radio fast test: not a setting, or no value: %s", name);
      return;
    }
    const Index idx = static_cast<Index>(i);
    int v = word[0] == '-' && word[1] == '\0' ? -1 : parseValue(idx, word);
    if (v != -1 && (v < kSettings[i].lo || v > kSettings[i].hi)) {
      audio::log::line("radio fast test: %s %s: out of range (%d to %d, or -)", name, word, kSettings[i].lo,
                       kSettings[i].hi);
      return;
    }
#if !CF_FAST_WIFI_WRAPS
    if (idx == kWnd || idx == kMbox) {
      audio::log::line("radio fast test: %s needs a build with CF_FAST_WIFI_WRAPS (the picco env)", name);
      return;
    }
#endif
    g_value[idx].store(v);
    if (kSettings[i].setup) g_setupSinceStart = true;
    if (idx == kPs && v >= 0 && WiFi.status() == WL_CONNECTED) {
      WiFi.setSleep(static_cast<wifi_ps_type_t>(v));
      audio::log::line("radio fast test: power saving %s now", psName(v));
    }
  }
  show();
}

void beforeJoin(const bool linkInUse) {
  leaudio::setWifiInitTest(&initHook);
  g_join = linkInUse ? 2 : 1;
}

void afterJoin() { g_join = 0; }

int sleepMode(const int usual) {
  const int v = get(kPs);
  return v >= 0 ? v : usual;
}

size_t readChunk(const size_t usual) {
  const int v = get(kChunk);
  return v > 0 ? static_cast<size_t>(v) : usual;
}

uint32_t idleWaitMs(const uint32_t usual) {
  const int v = get(kWait);
  return v >= 0 ? static_cast<uint32_t>(v) : usual;
}

size_t cardWrite(const size_t usual) {
  const int v = get(kCardW);
  return v > 0 ? static_cast<size_t>(v) : usual;
}

int consoleWindow() { return get(kWnd); }
int consoleMbox() { return get(kMbox); }

void setPowerSaving(const bool on) {
  g_value[kPs].store(on ? -1 : 0);
  if (WiFi.status() == WL_CONNECTED) WiFi.setSleep(on ? WIFI_PS_MIN_MODEM : WIFI_PS_NONE);
  audio::log::line("radio fast test: power saving %s (CMD:RADIO PS)", on ? "as the radio has it" : "off");
}

void describeSetup(char* out, const size_t cap) {
  if (!g_applied.seen) {
    snprintf(out, cap, "Wi-Fi set-up: not seen yet (the radio's next Wi-Fi start shows it)");
    return;
  }
  const Applied& a = g_applied;
  snprintf(out, cap,
           "set-up at the last start (%s): sRX %d dRX %d TX %s s%d d%d c%d | AMPDU RX %s win %d, TX %s | %s | core %d%s",
           a.changed ? "console's" : a.refused ? "code's: link in use" : "code's", a.srx, a.drx,
           a.txbuf ? "dyn" : "static", a.stx, a.dtx, a.ctx, a.ampduRx ? "on" : "off", a.rxWin, a.ampduTx ? "on" : "off",
           a.psramFirst ? "PSRAM first" : "memory as usual", a.core, g_setupSinceStart ? " | newer asked" : "");
}

void describeNow(char* out, const size_t cap) {
  wifi_ps_type_t ps = WIFI_PS_NONE;
  const bool psKnown = esp_wifi_get_ps(&ps) == ESP_OK;
  wifi_bandwidth_t bw = WIFI_BW_HT20;
  const bool bwKnown = esp_wifi_get_bandwidth(WIFI_IF_STA, &bw) == ESP_OK;
  const esp_bt_controller_status_t bt = esp_bt_controller_get_status();
  const int wnd = get(kWnd);
  const int mbox = get(kMbox);
  (void)wnd;
  (void)mbox;
  snprintf(out, cap, "PS %s%s, %s | TCP wnd %d%s, mbox %d%s | chunk %d, wait %d ms, cardw %d | BT ctrl %s",
           psKnown ? psName(static_cast<int>(ps)) : "?", get(kPs) >= 0 ? " (console)" : "",
           !bwKnown ? "bw ?" : bw == WIFI_BW_HT40 ? "HT40" : "HT20",
#if CF_FAST_WIFI_WRAPS
           // The wraps only ever widen lwIP's own values (a framework built with wider ones keeps those). Without the
           // console's: lwIP's own for everything but a fast download's connections (FastDownload.cpp).
           wnd > static_cast<int>(TCP_WND) ? wnd : static_cast<int>(TCP_WND),
           wnd > static_cast<int>(TCP_WND) ? " (console)" : " (65535 for fast downloads)",
           mbox > DEFAULT_TCP_RECVMBOX_SIZE ? mbox : DEFAULT_TCP_RECVMBOX_SIZE,
           mbox > DEFAULT_TCP_RECVMBOX_SIZE ? " (console)" : " (64 for fast downloads)",
#else
           5760, " (fixed)", 6, " (fixed)",
#endif
           static_cast<int>(readChunk(2048)), static_cast<int>(idleWaitMs(2)),
           static_cast<int>(cardWrite(8192)),
           bt == ESP_BT_CONTROLLER_STATUS_ENABLED ? "on"
           : bt == ESP_BT_CONTROLLER_STATUS_INITED ? "set up, not on"
                                                    : "off");
}

}  // namespace radio::fast

#endif  // CF_RADIO
