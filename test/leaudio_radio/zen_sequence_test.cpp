// The GATT sequence the reader sends a Creative Zen Air Plus, pinned.
//
// This compiles the firmware's own src/leaudio/ascs.cpp and vcs.cpp (unchanged, against stand-in headers in shim/)
// and runs them against a scripted GATT server that answers as the Zen Air Plus did on hardware. Every ATT read and
// write the code makes is recorded, in order, with its bytes. The expected sequences below were recorded from the
// code as it ran on the Picco (branch next at 9c517709) and agree, byte for byte, with the writes in the hardware log
// run-logs/buildC/crossfade-5l-run1.log (2026-12-03, both earbuds, 155 octets, fast connection):
//   [ASCS-L] CFG Config Codec (0x01) write (27 bytes): 01 01 01 02 02 06 00 00 00 00 10 02 01 08 02 02 01 05 03 01 00 00 00 03 04 9b 00
//   [ASCS-L] QOS Config QoS (0x02) write (18 bytes): 02 01 01 01 01 10 27 00 00 02 9b 00 0a 64 00 20 4e 00
//   [ASCS-L] ENABLE Enable (0x03) write (8 bytes): 03 01 01 04 03 02 04 00
//   [VCS-L] write Volume Control Point 04 00 28
//   [ASCS-R] CFG ... 03 02 00 00 00 03 04 9b 00   [ASCS-R] QOS ... 02 01 01 01 02 10 27 ...
// A change to src/leaudio that alters what such a device is sent, or the order it is sent in, fails here.
//
// What the server is made of (the same log and crossfade-4a-run1.log's full probe): Sink PAC 1 record LC3
// 8/16/24/32/48 kHz, 7.5 + 10 ms, 1 or 2 channels, 0..155 octets; Sink Audio Locations FL (left) / FR (right); two
// Sink ASEs (0x000c, 0x000f) and one Source ASE (0x0012), ASE Control Point 0x0015; Codec Configured answers
// framing 0x00, PHY 0x02, RTN 10, latency 100 ms, presentation delay 20000..20000; Volume State 0x005b at 208/255.
// The Volume Control Point's handle is not in the logs; 0x005e is a stand-in (its value bytes are what is pinned).
#include "seq_harness.h"

// One bud as manager.cpp brings it up: configure -> probe_cached -> ascs_probe; configureOnce -> lea_setup_bud
// (setup.cpp: the volume first, Config Codec, Config QoS); start_stream: Enable. (When the expected sequences were
// recorded, before build 6, this test made configureOnce's calls itself in configureOnce's order; build 6 moved that
// order into setup.cpp, and the sequences did not change.)
static bool bring_up(int slot, int cis_id, bool fast) {
  g_cur = slot;
  g_lea_quick = fast;
  ascs_probe();
  if (lea_setup_bud(slot, cis_id, VOL_DEFAULT, "TEST") != SETUP_OK) return false;
  if (!ascs_enable(0x0004)) return false;
  return ascs_wait_state(slot, ASE_STREAMING, 6000);
}

#include "zen_expected.h"

int main(int argc, char **argv) {
  s_verbose = argc > 1 && !strcmp(argv[1], "-v");
  const bool print = argc > 1 && !strcmp(argv[1], "--print");
  struct Case {
    const char *name;
    bool fast;
    int octets;
    const char *want;
  };
  const Case cases[] = {
      {"fast, 155 octets (the hardware default)", true, 155, zen::kFast155},
      {"sequential, 155 octets (LEA CONN SEQ)", false, 155, zen::kSeq155},
      {"fast, 100 octets (LEA OCT 100, and the fallback when 155 is refused)", true, 100, zen::kFast100},
      {"fast, 120 octets (LEA OCT 120)", true, 120, zen::kFast120},
  };
  // The remembered device is the Zen Air Plus pair: its quirk entry applies (lea_quirks.h), as "kind 0" did.
  g_lea_quirk = lquirk::by_id(lquirk::kZenAirPlus);
  for (const Case &c : cases) {
    s_rec.clear();
    s_notes.clear();
    s_octets = c.octets;
    connect(0, false);
    connect(1, true);
    const bool l = bring_up(0, 1, c.fast);
    const bool r = bring_up(1, 2, c.fast);
    // the player's volume once both play (hardware: 40 -> 64)
    g_cur = 0;
    vol_set(64);  // (vcs_set_volume when the sequences were recorded; vol_set goes to it for a device with VCS)
    g_cur = 1;
    vol_set(64);
    if (print) {
      printf("==== %s ====\n%s", c.name, s_rec.c_str());
      continue;
    }
    check(c.name, l && r);
    expect_seq(c.name, c.want);
  }
  if (print) return 0;
  // The same pair with no quirk entry applied (as any other device with these capabilities would be treated): the
  // same bytes. What the entry changes is how the pair is found and which earbud is connected first, not this.
  g_lea_quirk = nullptr;
  for (const Case &c : cases) {
    s_rec.clear();
    s_notes.clear();
    s_octets = c.octets;
    connect(0, false);
    connect(1, true);
    const bool l = bring_up(0, 1, c.fast);
    const bool r = bring_up(1, 2, c.fast);
    g_cur = 0;
    vol_set(64);
    g_cur = 1;
    vol_set(64);
    check(c.name, l && r);
    expect_seq((std::string(c.name) + ", without the quirk entry").c_str(), c.want);
  }
  // The hardware log's own lines (crossfade-5l-run1.log) are in the fast / 155 sequence, byte for byte.
  const std::string f155 = zen::kFast155;
  const char *const hw[] = {
      "L W 005c 01 00",
      "L W 005e 04 00 28",
      "L W 0015 01 01 01 02 02 06 00 00 00 00 10 02 01 08 02 02 01 05 03 01 00 00 00 03 04 9b 00",
      "L W 0015 02 01 01 01 01 10 27 00 00 02 9b 00 0a 64 00 20 4e 00",
      "L W 0015 03 01 01 04 03 02 04 00",
      "R W 0015 01 01 01 02 02 06 00 00 00 00 10 02 01 08 02 02 01 05 03 02 00 00 00 03 04 9b 00",
      "R W 0015 02 01 01 01 02 10 27 00 00 02 9b 00 0a 64 00 20 4e 00",
      "R W 0015 03 01 01 04 03 02 04 00",
      "L W 005e 04 01 40",
      "R W 005e 04 01 40",
  };
  size_t at = 0;
  for (const char *line : hw) {
    const size_t p = f155.find(std::string(line) + "\n", at);
    check(line, p != std::string::npos);
    if (p != std::string::npos) at = p;
  }
  printf("zen_sequence_test: %d passed, %d failed\n", s_pass, s_fail);
  return s_fail ? 1 : 0;
}
