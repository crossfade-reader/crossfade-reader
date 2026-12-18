#include "FastDownload.h"

#include "RadioTypes.h"

#if CF_RADIO

#include <Arduino.h>
#include <WiFi.h>
#include <esp_bt.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <atomic>
#include <cstddef>

#include "FastWifiTest.h"
#include "leaudio/LeAudioRadio.h"

#if CF_FAST_WIFI_WRAPS
#include "lwip/api.h"
#include "lwip/opt.h"
#include "lwip/priv/tcp_priv.h"
#include "lwip/sys.h"
#include "lwip/tcp.h"
#endif

namespace radio::fast {
namespace {

// The task whose new connections are a fast download's (Scope), and whether the power saving is off for it.
std::atomic<void*> g_fastTask{nullptr};
std::atomic<bool> g_psOff{false};

// The radio's usual power saving once joined: modem sleep, unless the console asked for another (FastWifiTest.h).
wifi_ps_type_t usualPs() { return static_cast<wifi_ps_type_t>(sleepMode(WIFI_PS_MIN_MODEM)); }

}  // namespace

// The lwIP wraps' side (below).
void forgetConnections();
void* fastTask() { return g_fastTask.load(); }

bool bluetoothOn() {
  return esp_bt_controller_get_status() == ESP_BT_CONTROLLER_STATUS_ENABLED || leaudio::radioClaimed();
}

bool controllerOn() { return esp_bt_controller_get_status() == ESP_BT_CONTROLLER_STATUS_ENABLED; }

dl::Mode modeNow() { return dl::modeFor(controllerOn(), leaudio::radioClaimed()); }

void bluetoothOff() { leaudio::off(); }

Scope::Scope(const dl::Mode mode) : fast_(mode == dl::Mode::Fast) {
  if (!fast_) return;
  g_fastTask.store(xTaskGetCurrentTaskHandle());
  g_psOff.store(true);
  // Modem sleep makes the station wait for the access point's beacon before it takes what is buffered for it:
  // measured, power saving off alone took the same file from 30 KB/s to 56 (the wide window then to 377).
  if (WiFi.status() == WL_CONNECTED) WiFi.setSleep(WIFI_PS_NONE);
}

Scope::~Scope() {
  if (!fast_) return;
  g_fastTask.store(nullptr);
  g_psOff.store(false);
  forgetConnections();
  if (WiFi.status() == WL_CONNECTED) WiFi.setSleep(usualPs());
}

void applyPowerSaving() { WiFi.setSleep(g_psOff.load() ? WIFI_PS_NONE : usualPs()); }

}  // namespace radio::fast

#if CF_FAST_WIFI_WRAPS
// ---- lwIP, at run time (-Wl,--wrap=tcp_recved,--wrap=sys_mbox_new in the picco env) ----
// lwIP's receive window is TCP_WND (5760) for every connection, built into the prebuilt library, and the most data a
// connection may have on its way is one window per round trip. These two wraps give a fast download's connections a
// 64 KB window and room in their receive mailbox for that many segments, without a rebuilt framework. Every other
// connection (a station, Find, a download beside Bluetooth, anything with Bluetooth on) passes straight through. The
// console's settings (FastWifiTest.h, CMD:RADIO FAST wnd/mbox) apply to every connection instead, as they did in the
// 7a-18 tests.
namespace {
constexpr int kFastWindow = 65535;
constexpr int kFastMbox = 64;

// A fast download's connections (their netconn, found from the mailbox lwIP made for them on the download's task),
// and whether each one's window has been opened. A few at a time (a download's redirects); cleared when its Scope ends.
struct FastConn {
  const void* conn;
  bool opened;
};
FastConn g_conns[4] = {};
portMUX_TYPE g_connsLock = portMUX_INITIALIZER_UNLOCKED;

// The console's settings (every connection): whether this connection's window was opened already (once each, at its
// first read). A few at a time, under lwIP's core lock as the 7a-18 tests had it.
struct Opened {
  const void* pcb;
  u16_t local;
  u16_t remote;
};
Opened g_opened[8] = {};
int g_openedNext = 0;

bool consoleFirstRead(const struct tcp_pcb* pcb) {
  for (const Opened& o : g_opened)
    if (o.pcb == pcb && o.local == pcb->local_port && o.remote == pcb->remote_port) return false;
  g_opened[g_openedNext] = {pcb, pcb->local_port, pcb->remote_port};
  g_openedNext = (g_openedNext + 1) % 8;
  return true;
}

void remember(const void* conn) {
  taskENTER_CRITICAL(&g_connsLock);
  int slot = 0;
  for (int i = 0; i < 4; i++) {
    if (g_conns[i].conn == nullptr) {
      slot = i;
      break;
    }
  }
  // All taken: the oldest connection of this download has long been closed (a redirect's).
  g_conns[slot] = {conn, false};
  taskEXIT_CRITICAL(&g_connsLock);
}

// -1: not a fast download's connection; 0: one whose window is open already; 1: one whose window opens now.
int fastConnection(const void* conn) {
  int r = -1;
  taskENTER_CRITICAL(&g_connsLock);
  for (FastConn& c : g_conns) {
    if (c.conn != conn || conn == nullptr) continue;
    r = c.opened ? 0 : 1;
    c.opened = true;
  }
  taskEXIT_CRITICAL(&g_connsLock);
  return r;
}
}  // namespace

namespace radio::fast {
void forgetConnections() {
  taskENTER_CRITICAL(&g_connsLock);
  for (FastConn& c : g_conns) c = {nullptr, false};
  taskEXIT_CRITICAL(&g_connsLock);
}
}  // namespace radio::fast

extern "C" void __real_tcp_recved(struct tcp_pcb* pcb, u16_t len);
extern "C" void __wrap_tcp_recved(struct tcp_pcb* pcb, u16_t len) {
  if (pcb == nullptr || pcb->state == LISTEN) {
    __real_tcp_recved(pcb, len);
    return;
  }
  const int console = radio::fast::consoleWindow();
  int want = 0;
  bool first = false;
  if (console > static_cast<int>(TCP_WND)) {
    want = console;
    first = consoleFirstRead(pcb);
  } else if (!radio::fast::bluetoothOn()) {
    // With Bluetooth on (it may have come on since the connection opened: a play) lwIP's own window again: internal
    // RAM beside the earbud link has no room for 64 KB in flight.
    const int f = fastConnection(pcb->callback_arg);
    if (f >= 0) {
      want = kFastWindow;
      first = f == 1;
    }
  }
  if (want <= static_cast<int>(TCP_WND)) {
    __real_tcp_recved(pcb, len);
    return;
  }
  // As lwIP's tcp_recved(), with `want` for the window's top instead of TCP_WND. The first time a connection's data
  // is taken its window grows by the difference; after that each read gives back what it took, as lwIP's does.
  uint32_t wnd = static_cast<uint32_t>(pcb->rcv_wnd) + len;
  if (first) wnd += static_cast<uint32_t>(want - TCP_WND);
  if (wnd > static_cast<uint32_t>(want)) wnd = static_cast<uint32_t>(want);
  pcb->rcv_wnd = static_cast<tcpwnd_size_t>(wnd);
  if (tcp_update_rcv_ann_wnd(pcb) >= TCP_WND_UPDATE_THRESHOLD) {
    tcp_ack_now(pcb);
    tcp_output(pcb);
  }
}

extern "C" err_t __real_sys_mbox_new(sys_mbox_t* mbox, int size);
extern "C" err_t __wrap_sys_mbox_new(sys_mbox_t* mbox, int size) {
  // A new socket's receive mailbox: lwIP makes it in the task that opens the socket (netconn_alloc()), at
  // DEFAULT_TCP_RECVMBOX_SIZE (6) segments.
  if (size != DEFAULT_TCP_RECVMBOX_SIZE || mbox == nullptr) return __real_sys_mbox_new(mbox, size);
  const int console = radio::fast::consoleMbox();
  if (console > size) return __real_sys_mbox_new(mbox, console);
  void* const task = xTaskGetCurrentTaskHandle();
  if (task == nullptr || radio::fast::fastTask() != task || radio::fast::bluetoothOn()) {
    return __real_sys_mbox_new(mbox, size);
  }
  // The download's own socket: its netconn holds this mailbox as recvmbox (lwip/api.h), and lwIP hands that netconn
  // to tcp_recved() as the connection's callback_arg.
  const void* conn = reinterpret_cast<const char*>(mbox) - offsetof(struct netconn, recvmbox);
  remember(conn);
  return __real_sys_mbox_new(mbox, kFastMbox);
}
#else
namespace radio::fast {
void forgetConnections() {}
}  // namespace radio::fast
#endif

#elif CF_RADIO_SIM

#include <Arduino.h>

#include <atomic>
#include <cstdlib>

#include "audio/AudioLog.h"

// The simulator: no Bluetooth and no Wi-Fi. SIM_BLUETOOTH=1 starts it as if Bluetooth were on (the earbuds connected),
// so the row that turns it off and the slower speed beside it can be looked at; the row turns it off.
namespace radio::fast {
namespace {
std::atomic<int> g_simBluetooth{-1};
bool simBluetooth() {
  if (g_simBluetooth.load() < 0) {
    const char* e = getenv("SIM_BLUETOOTH");
    g_simBluetooth.store(e && e[0] == '1' ? 1 : 0);
  }
  return g_simBluetooth.load() == 1;
}
}  // namespace

bool bluetoothOn() { return simBluetooth(); }
bool controllerOn() { return simBluetooth(); }
dl::Mode modeNow() { return dl::modeFor(simBluetooth(), false); }
void bluetoothOff() {
  if (!simBluetooth()) return;
  g_simBluetooth.store(0);
  audio::log::line("download: the simulator's Bluetooth is off (the row's tap)");
}
Scope::Scope(const dl::Mode mode) : fast_(mode == dl::Mode::Fast) {}
Scope::~Scope() {}
void applyPowerSaving() {}
}  // namespace radio::fast

#else

namespace radio::fast {
bool bluetoothOn() { return false; }
bool controllerOn() { return false; }
dl::Mode modeNow() { return dl::Mode::Fast; }
void bluetoothOff() {}
Scope::Scope(const dl::Mode mode) : fast_(mode == dl::Mode::Fast) {}
Scope::~Scope() {}
void applyPowerSaving() {}
}  // namespace radio::fast

#endif
