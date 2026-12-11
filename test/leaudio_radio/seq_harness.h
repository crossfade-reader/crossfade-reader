// The sequence tests' stand-in for the rest of src/leaudio: the firmware's own ascs.cpp, vcs.cpp and setup.cpp run
// against a scripted GATT server (zen_fixture.h), and every ATT read and write they make is recorded in order.
// Included by exactly one test file per binary.
#pragma once
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../../src/leaudio/app.h"
#include "../../src/leaudio/cis_pure.h"
#include "zen_fixture.h"

// ---------------------------------------------------------------------------------------------
// What the firmware files need from the rest of src/leaudio
static Conn s_conns[2];
Conn *g_conns = s_conns;
volatile int g_cur = 0;
volatile bool g_lea_quick = false;
const lquirk::Quirk *volatile g_lea_quirk = nullptr;
volatile uint8_t g_pair_fail[2] = {0, 0};
volatile uint8_t g_lea_cfg_refused = 0;

static unsigned long s_now = 1000;
unsigned long millis() { return s_now; }
static bool s_verbose = false;
void P(const char *fmt, ...) {
  if (!s_verbose) return;
  va_list ap;
  va_start(ap, fmt);
  vprintf(fmt, ap);
  va_end(ap);
}
void print_sb(const Sb &s) {
  if (s_verbose) fwrite(s.b, 1, s.n, stdout);
}
void print_err(const char *tag, const char *what, int rc) { P("%s %s failed: rc %d\n", tag, what, rc); }
bool rc_is_security(int) { return false; }
const Chr *find_chr(uint16_t u, int nth) {
  for (int i = 0; i < g_conn.nchr; i++)
    if (g_conn.chr[i].uuid.u.type == BLE_UUID_TYPE_16 && g_conn.chr[i].uuid.u16.value == u && nth-- == 0)
      return &g_conn.chr[i];
  return nullptr;
}
static int s_octets = 155;
int cis_octets() { return s_octets; }
uint8_t cis_phy() { return 0x02; }
static std::string s_rec;  // the recorded sequence
static void rec(const char *fmt, ...) {
  char b[400];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(b, sizeof(b), fmt, ap);
  va_end(ap);
  s_rec += b;
  s_rec += '\n';
}
void cis_lane_audio(int lane, bool on) { rec("%s lane audio %s", slot_tag(lane), on ? "on" : "off"); }
void audio_lane_start(int) {}
void audio_lane_stop(int) {}
static int s_reported[2] = {-1, -1};
void lea_volume_report(int slot, uint8_t vol, uint8_t, bool) { s_reported[slot] = vol; }

// ---------------------------------------------------------------------------------------------
// The scripted server
static zen::Server s_srv[2];
struct Note {
  int slot;
  uint16_t handle;
  uint8_t d[64];
  size_t n;
};
static std::vector<Note> s_notes;
static void notify(int slot, uint16_t h, const uint8_t *d, size_t n) {
  Note x;
  x.slot = slot;
  x.handle = h;
  x.n = n;
  memcpy(x.d, d, n);
  s_notes.push_back(x);
}
void pump_for(uint32_t ms) {
  s_now += ms;
  std::vector<Note> take;
  take.swap(s_notes);
  for (const Note &x : take) {
    if (ascs_on_notify(x.slot, x.handle, x.d, x.n)) continue;
    if (x.handle == zen::kVolState) vcs_on_notify(x.slot, x.d, x.n);
  }
}
static void hexline(char *out, size_t cap, const uint8_t *d, size_t n) {
  size_t o = 0;
  out[0] = 0;
  for (size_t i = 0; i < n && o + 4 < cap; i++) o += (size_t)snprintf(out + o, cap - o, "%s%02x", i ? " " : "", d[i]);
}
int gatt_read(uint16_t h, uint8_t *buf, size_t cap, size_t *len) {
  const int slot = g_cur;
  uint8_t v[64];
  const size_t n = s_srv[slot].read(h, v);
  *len = n < cap ? n : cap;
  memcpy(buf, v, *len);
  rec("%s R %04x", slot_tag(slot), h);
  return 0;
}
int gatt_write(uint16_t h, const uint8_t *d, size_t n) {
  const int slot = g_cur;
  char hx[300];
  hexline(hx, sizeof(hx), d, n);
  rec("%s W %04x %s", slot_tag(slot), h, hx);
  s_srv[slot].write(h, d, n, [slot](uint16_t nh, const uint8_t *nd, size_t nn) { notify(slot, nh, nd, nn); });
  return 0;
}
int gatt_subscribe(const Chr &c) {
  if (!c.cccd) return BLE_HS_ENOENT;
  const uint8_t v[2] = {0x01, 0x00};
  return gatt_write(c.cccd, v, 2);
}

// ---------------------------------------------------------------------------------------------
static int s_pass = 0, s_fail = 0;
[[maybe_unused]] static void expect_seq(const char *name, const std::string &want) {
  if (s_rec == want) {
    s_pass++;
  } else {
    s_fail++;
    printf("FAIL %s\n--- expected ---\n%s--- got ---\n%s", name, want.c_str(), s_rec.c_str());
  }
}
static void check(const char *name, bool ok) {
  if (ok) s_pass++;
  else {
    s_fail++;
    printf("FAIL %s\n", name);
  }
}

static void connect(int slot, bool right, const zen::Traits &t = zen::Traits()) {
  memset((void *)&s_conns[slot], 0, sizeof(Conn));
  s_srv[slot] = zen::Server(right, t);
  zen::fill_conn(s_conns[slot], right, t);
  s_conns[slot].up = true;
  g_cur = slot;
  ascs_reset();
}

