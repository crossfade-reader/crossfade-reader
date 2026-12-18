// 6t-5 TEST ONLY (CROSSFADE_AUDIO_LE && CF_DEV_TOOLS): the radio-sharing timetables for Wi-Fi beside the earbud
// stream. libcoexist.a picks a fixed table by state; its tables are weak symbols, so these replace them at link time.
// They start with the library's own bytes, so nothing changes until CMD:WIFITEST COEX rewrites one.
//
// Format, from the disassembly of coexist_scheme.o (picco-radio-research/WIFI-BESIDE-EARBUDS-STUDY-2026-12-13.md):
// byte 0 the number of phases, byte 1 the period, then 4 bytes per phase: its share in percent, 3 or 2 = Wi-Fi's turn
// (0 = Bluetooth's), two bytes of 0. coex_schm_change_phase sets each phase's timer to period x share x a unit held
// in coex_schm_env, so the period byte scales the whole cycle: 1 when connected, 25 while joining, 30 while scanning.
//
// 6t-4 put ten phases in all three tables and the reader froze as Wi-Fi started. Here a table has at most four
// phases (the library's own go up to five), and only what a command asks for changes.
#include "CoexTables.h"

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO_LE && CF_DEV_TOOLS && !defined(SIMULATOR)

#include <esp_attr.h>
#include <esp_wifi.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <strings.h>

#include "audio/AudioLog.h"

extern "C" {
constexpr size_t kCoexTableBytes = 2 + 4 * 4;
// 6t-6: the 6t-5 run showed the chip counts the earbud link as "Bluetooth idle", so those are the tables in use
// (the library's: 50 % each, periods 1, 20 and 24). 6t-7: they start at 20 % Wi-Fi, which the 6t-6 runs showed
// loses nothing once connected and under 0.6 % while joining (50 %: 7 % and 33 %). COEX LIB gives the library's. The "default" three stay ours too, in case another state picks them.
DRAM_ATTR uint8_t coex_schm_ble_default_bt_idle_wifi_conn[kCoexTableBytes] = {2, 0x01, 20, 3, 0, 0, 80, 0, 0, 0};
DRAM_ATTR uint8_t coex_schm_ble_default_bt_idle_wifi_connecting[kCoexTableBytes] = {2, 0x14, 20, 2, 0, 0, 80, 0, 0, 0};
DRAM_ATTR uint8_t coex_schm_ble_default_bt_idle_wifi_scan[kCoexTableBytes] = {2, 0x18, 20, 2, 0, 0, 80, 0, 0, 0};
DRAM_ATTR uint8_t coex_schm_ble_default_bt_default_wifi_conn[kCoexTableBytes] = {2, 0x01, 40, 3, 0, 0, 60, 0, 0, 0};
DRAM_ATTR uint8_t coex_schm_ble_default_bt_default_wifi_connecting[kCoexTableBytes] = {2, 0x19, 40, 2, 0, 0,
                                                                                      60, 0,    0,  0};
DRAM_ATTR uint8_t coex_schm_ble_default_bt_default_wifi_scan[kCoexTableBytes] = {2, 0x1e, 40, 2, 0, 0, 60, 0, 0, 0};
extern uint8_t coex_schm_env[0x40];  // libcoexist: +0 the table in use, +4 the phase index, +12 the time unit
}

namespace coextest {
namespace {

struct Table {
  const char* name;   // the command's word; it changes both families' table of that name
  const char* label;  // in the log
  uint8_t* bytes;
  uint8_t libPeriod;
  uint8_t libWifi;
  uint8_t wifiFlag;
};

const Table kTables[] = {
    {"CONN", "CONN (BT idle)", coex_schm_ble_default_bt_idle_wifi_conn, 0x01, 50, 3},
    {"JOIN", "JOIN (BT idle)", coex_schm_ble_default_bt_idle_wifi_connecting, 0x14, 50, 2},
    {"SCAN", "SCAN (BT idle)", coex_schm_ble_default_bt_idle_wifi_scan, 0x18, 50, 2},
    {"CONN", "CONN (BT default)", coex_schm_ble_default_bt_default_wifi_conn, 0x01, 40, 3},
    {"JOIN", "JOIN (BT default)", coex_schm_ble_default_bt_default_wifi_connecting, 0x19, 40, 2},
    {"SCAN", "SCAN (BT default)", coex_schm_ble_default_bt_default_wifi_scan, 0x1e, 40, 2},
};

void write(const Table& t, const int wifi, const int period, const int turns) {
  uint8_t b[kCoexTableBytes] = {};
  b[0] = static_cast<uint8_t>(turns * 2);
  b[1] = static_cast<uint8_t>(period);
  int wifiLeft = wifi;
  int btLeft = 100 - wifi;
  for (int i = 0; i < turns; i++) {
    const int w = wifiLeft / (turns - i);
    const int bt = btLeft / (turns - i);
    wifiLeft -= w;
    btLeft -= bt;
    b[2 + 8 * i] = static_cast<uint8_t>(w);
    b[3 + 8 * i] = t.wifiFlag;
    b[6 + 8 * i] = static_cast<uint8_t>(bt);
  }
  memcpy(t.bytes, b, sizeof(b));
}

void show(const Table& t) {
  char phases[64] = "";
  size_t at = 0;
  for (int i = 0; i < t.bytes[0] && i < 4 && at < sizeof(phases); i++)
    at += snprintf(phases + at, sizeof(phases) - at, "%s%u%% %s", i ? ", " : "", t.bytes[2 + 4 * i],
                   t.bytes[3 + 4 * i] ? "Wi-Fi" : "BT");
  audio::log::line("coex: %s period %u: %s%s", t.label, t.bytes[1], phases,
                   t.bytes[0] == 2 && t.bytes[1] == t.libPeriod && t.bytes[2] == t.libWifi ? " (the library's own)" : "");
}

bool wifiIsOn() {
  wifi_mode_t mode = WIFI_MODE_NULL;
  return esp_wifi_get_mode(&mode) == ESP_OK && mode != WIFI_MODE_NULL;  // not set up = ESP_ERR_WIFI_NOT_INIT
}

}  // namespace

void command(const char* args) {
  char a[64];
  snprintf(a, sizeof(a), "%s", args ? args : "");
  char* save = nullptr;
  const char* which = strtok_r(a, " ", &save);
  if (!which) {
    for (const Table& t : kTables) show(t);
    return;
  }
  if (wifiIsOn()) {
    audio::log::line("coex: Wi-Fi is on: CMD:WIFITEST STOP first");
    return;
  }
  if (strcasecmp(which, "LIB") == 0) {
    for (const Table& t : kTables) {
      write(t, t.libWifi, t.libPeriod, 1);
      show(t);
    }
    return;
  }
  const char* p1 = strtok_r(nullptr, " ", &save);
  const char* p2 = strtok_r(nullptr, " ", &save);
  const char* p3 = strtok_r(nullptr, " ", &save);
  const int wifi = p1 ? atoi(p1) : 0;
  const int turns = p3 ? atoi(p3) : 1;
  bool known = false;
  for (const Table& t : kTables) {
    if (strcasecmp(which, t.name) != 0) continue;
    known = true;
    const int period = p2 ? atoi(p2) : t.libPeriod;
    if (wifi < 10 || wifi > 60 || period < 1 || period > 40 || turns < 1 || turns > 2) {
      audio::log::line("coex: %s <wifi %% 10..60> [period 1..40] [turns 1|2]", t.name);
      return;
    }
    write(t, wifi, period, turns);
    show(t);
  }
  if (!known) audio::log::line("coex: CONN, JOIN, SCAN or LIB");
}

void describe(char* out, const size_t size) {
  uint8_t* table = nullptr;
  uint32_t unit = 0;
  memcpy(&table, coex_schm_env, sizeof(table));
  memcpy(&unit, coex_schm_env + 12, sizeof(unit));
  if (!table) {
    snprintf(out, size, "coex table none, unit %lu", static_cast<unsigned long>(unit));
    return;
  }
  const char* name = "another of the library's";
  for (const Table& t : kTables)
    if (t.bytes == table) name = t.label;
  snprintf(out, size, "coex table %s, %u phases, period %u, first %u%%, unit %lu", name, table[0], table[1], table[2],
           static_cast<unsigned long>(unit));
}

void note() {
  static uint8_t* last = nullptr;
  uint8_t* table = nullptr;
  memcpy(&table, coex_schm_env, sizeof(table));
  if (table == last) return;
  last = table;
  char what[96];
  describe(what, sizeof(what));
  audio::log::line("coex: now %s", what);
}

}  // namespace coextest

#else

namespace coextest {
void command(const char*) {}
void note() {}
void describe(char* out, const size_t size) {
  if (size) out[0] = '\0';
}
}  // namespace coextest

#endif
