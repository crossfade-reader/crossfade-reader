// Build 6: devices that are not the Zen Air Plus, at the GATT level. The firmware's own ascs.cpp, vcs.cpp and
// setup.cpp against made-up servers (zen_fixture.h with other traits): what such a device is sent, and what it is
// refused for. None of these devices exists on the bench: this shows what the code does, not that a product works.
#include "seq_harness.h"
#include "../../src/leaudio/lea_select.h"

static bool has(const char *line) { return s_rec.find(std::string(line) + "\n") != std::string::npos; }
static bool has_part(const char *part) { return s_rec.find(part) != std::string::npos; }

static bool bring_up(int slot, int cis_id, int *setup = nullptr) {
  g_cur = slot;
  g_lea_quick = true;
  ascs_probe();
  const int rc = lea_setup_bud(slot, cis_id, VOL_DEFAULT, "TEST");
  if (setup) *setup = rc;
  if (rc != SETUP_OK) return false;
  if (!ascs_enable(0x0004)) return false;
  return ascs_wait_state(slot, ASE_STREAMING, 6000);
}
static void fresh() {
  s_rec.clear();
  s_notes.clear();
  s_octets = 155;
  s_reported[0] = s_reported[1] = -1;
  g_lea_cfg_refused = 0;
  g_lea_quirk = nullptr;  // no quirk entry: every decision from what the device reports
}

int main(int argc, char **argv) {
  s_verbose = argc > 1 && !strcmp(argv[1], "-v");

  // ---- no Volume Control Service: nothing is written for volume, the software volume starts low ----
  {
    fresh();
    zen::Traits t;
    t.has_vcs = false;
    connect(0, false, t);
    int rc = -1;
    check("no VCS: the device is set up and streams", bring_up(0, 1, &rc) && rc == SETUP_OK);
    check("no VCS: no write to a Volume Control Point, no Volume State read", !has_part("W 005e") && !has_part("R 005b") && !has_part("W 005c"));
    check("no VCS: volume in software, at the low first value", lea_soft_volume(0) == VOL_DEFAULT && s_conns[0].vol_ok && s_conns[0].vol_soft);
    check("no VCS: the player is told the volume", s_reported[0] == VOL_DEFAULT);
    check("no VCS: the codec is configured after the volume",
          has("L W 0015 01 01 01 02 02 06 00 00 00 00 10 02 01 08 02 02 01 05 03 01 00 00 00 03 04 9b 00"));
    g_cur = 0;
    check("no VCS: the player's volume goes to the software gain", vol_set(102) && lea_soft_volume(0) == 102 && s_reported[0] == 102);
    check("no VCS: still nothing written for it", !has_part("W 005e"));
    s_conns[0].up = false;
    check("no VCS: gone with the connection", lea_soft_volume(0) == -1);
  }
  // ---- a device WITH the service is never switched to software volume (the Zen), also when its service list is empty ----
  {
    fresh();
    connect(0, false);
    check("VCS present: not absent", !vcs_absent());
    bring_up(0, 1);
    check("VCS present: volume through the service", has("L W 005e 04 00 28") && lea_soft_volume(0) == -1);
    fresh();
    zen::Traits t;
    t.has_vcs = false;
    connect(0, false, t);
    s_conns[0].nsvc = 0;  // nothing was discovered (a failed probe): that is not "no VCS"
    check("nothing discovered: not taken for a device without VCS", !vcs_absent());
    int rc = -1;
    check("nothing discovered: no sound (the volume could not be set)", !bring_up(0, 1, &rc) && rc == SETUP_VOLUME);
  }
  // ---- headphones: one device with a left and a right side, mono without a location ----
  {
    fresh();
    zen::Traits t;
    t.custom_loc = true;
    t.sink_loc = 0x3;
    t.rank = 0;
    connect(0, false, t);
    check("headphones: set up and streaming", bring_up(0, 1));
    // codec configuration: frequency, duration, octets; no Audio_Channel_Allocation (LTV type 0x03)
    check("headphones: Config Codec without an allocation",
          has("L W 0015 01 01 01 02 02 06 00 00 00 00 0a 02 01 08 02 02 01 03 04 9b 00"));
    check("headphones: one Config Codec only", s_rec.find("L W 0015 01 ") == s_rec.rfind("L W 0015 01 "));
    check("headphones: QoS as any device (CIG 1, CIS 1, 155-octet SDU)", has("L W 0015 02 01 01 01 01 10 27 00 00 02 9b 00 0a 64 00 20 4e 00"));
  }
  {
    fresh();
    zen::Traits t;
    t.custom_loc = true;
    t.sink_loc = 0x3;
    t.rank = 0;
    t.reject_cfg_without_alloc = true;
    connect(0, false, t);
    check("headphones refusing that: set up on the second try", bring_up(0, 1));
    const size_t a = s_rec.find("L W 0015 01 01 01 02 02 06 00 00 00 00 0a 02 01 08 02 02 01 03 04 9b 00\n");
    const size_t b = s_rec.find("L W 0015 01 01 01 02 02 06 00 00 00 00 10 02 01 08 02 02 01 05 03 01 00 00 00 03 04 9b 00\n");
    check("headphones refusing that: first without, then Front Left", a != std::string::npos && b != std::string::npos && a < b);
  }
  // ---- a device that offers no 48 kHz: refused before anything is written to its control point ----
  {
    fresh();
    static uint8_t pac[35];
    memcpy(pac, zen::kSinkPac, sizeof(pac));
    pac[9] = 0x34;  // 16 / 24 / 32 kHz
    zen::Traits t;
    t.pac = pac;
    t.pac_len = sizeof(pac);
    connect(0, false, t);
    int rc = -1;
    check("no 48 kHz: not set up", !bring_up(0, 1, &rc) && rc == SETUP_CODEC);
    check("no 48 kHz: the reason is kept for the screen", g_lea_cfg_refused == (uint8_t)lsel::CfgWhy::No48k);
    check("no 48 kHz: no Config Codec was sent", !has_part("W 0015 01 "));
    // the same report from a device with the Zen's quirk entry: sent 48 kHz anyway, as before build 6
    fresh();
    g_lea_quirk = lquirk::by_id(lquirk::kZenAirPlus);
    connect(0, false, t);
    check("the Zen's entry: configured even so (its behaviour before build 6)", bring_up(0, 1) && has_part("W 0015 01 "));
  }
  // ---- 7.5 ms only, and a 48 kHz device that stops at 100 octets ----
  {
    fresh();
    static uint8_t pac[35];
    memcpy(pac, zen::kSinkPac, sizeof(pac));
    pac[13] = 0x01;
    zen::Traits t;
    t.pac = pac;
    t.pac_len = sizeof(pac);
    connect(0, false, t);
    check("7.5 ms only: refused", !bring_up(0, 1) && g_lea_cfg_refused == (uint8_t)lsel::CfgWhy::No10ms && !has_part("W 0015 01 "));
    fresh();
    static uint8_t pac2[35];
    memcpy(pac2, zen::kSinkPac, sizeof(pac2));
    pac2[21] = 100;
    t.pac = pac2;
    connect(0, false, t);
    check("100 octets at most: refused at 155", !bring_up(0, 1) && g_lea_cfg_refused == (uint8_t)lsel::CfgWhy::Octets);
    fresh();
    s_octets = 100;
    connect(0, false, t);
    check("100 octets at most: taken at 100 (the session's fallback)", bring_up(0, 1) && has_part("03 04 64 00"));
  }
  // ---- another server's preferences reach Config QoS (RTN, latency, presentation delay) ----
  {
    fresh();
    zen::Traits t;
    t.pref_rtn = 5;
    t.max_latency = 60;
    t.pd_min = 10000;
    t.pd_max = 60000;
    t.ppd_min = 0;
    t.ppd_max = 0;
    connect(0, false, t);
    check("other preferences: set up", bring_up(0, 1));
    // RTN 5, latency 60 ms, presentation delay 40000 us (the reader's choice inside 10..60 ms)
    check("other preferences: QoS follows the device", has("L W 0015 02 01 01 01 01 10 27 00 00 02 9b 00 05 3c 00 40 9c 00"));
  }
  printf("device_sequence_test: %d passed, %d failed\n", s_pass, s_fail);
  return s_fail ? 1 : 0;
}
