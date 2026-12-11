// Host test for the E4 pure decoders. Build + run: hosttest/run.sh
#include <stdio.h>
#include <string.h>

#include "../../src/leaudio/lea_decode.h"

static int g_fail = 0, g_pass = 0;
#define CHECK(c)                                                         \
  do {                                                                   \
    if (c) g_pass++;                                                     \
    else { g_fail++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } \
  } while (0)

static bool contains(const Sb &s, const char *needle) { return strstr(s.b, needle) != nullptr; }

int main() {
  static char buf[8192];
  Sb s(buf, sizeof(buf));

  // ---- LTV iteration incl. malformed ----
  {
    const uint8_t ok[] = {0x02, 0x01, 0x08, 0x03, 0x04, 0x64, 0x00};
    size_t off = 0;
    Ltv t;
    CHECK(ltv_next(ok, sizeof(ok), &off, &t) == 1 && t.type == 1 && t.len == 1 && t.val[0] == 8);
    CHECK(ltv_next(ok, sizeof(ok), &off, &t) == 1 && t.type == 4 && t.len == 2 && le16(t.val) == 100);
    CHECK(ltv_next(ok, sizeof(ok), &off, &t) == 0);
    const uint8_t bad[] = {0x05, 0x01, 0x08};
    off = 0;
    CHECK(ltv_next(bad, sizeof(bad), &off, &t) == -1);
  }

  // ---- Sink PAC: two LC3 records ----
  const uint8_t pac[] = {
      0x02,                                // 2 records
      0x06, 0x00, 0x00, 0x00, 0x00,        // LC3
      0x13,                                // caps length 19
      0x03, 0x01, 0xA4, 0x00,              //   freqs 16k|32k|48k
      0x02, 0x02, 0x22,                    //   10 ms + 10 ms preferred
      0x02, 0x03, 0x01,                    //   1 channel
      0x05, 0x04, 0x28, 0x00, 0x78, 0x00,  //   octets 40..120
      0x02, 0x05, 0x01,                    //   1 frame per SDU
      0x04,                                // metadata length 4
      0x03, 0x01, 0x06, 0x00,              //   preferred contexts Conversational|Media
      0x06, 0x00, 0x00, 0x00, 0x00,        // LC3
      0x04, 0x03, 0x01, 0x10, 0x00,        // caps: 24k only
      0x00,                                // no metadata
  };
  {
    PacRecord r[4];
    int declared;
    bool bad;
    int k = parse_pac(pac, sizeof(pac), r, 4, &declared, &bad);
    CHECK(k == 2 && declared == 2 && !bad);
    CHECK(r[0].codec[0] == 0x06 && r[0].cc.has_freq && r[0].cc.freqs == 0x00A4);
    CHECK(r[0].cc.has_dur && r[0].cc.durs == 0x22);
    CHECK(r[0].cc.has_chan && r[0].cc.chans == 1);
    CHECK(r[0].cc.has_oct && r[0].cc.oct_min == 40 && r[0].cc.oct_max == 120);
    CHECK(r[0].cc.has_fps && r[0].cc.max_fps == 1 && !r[0].cc.malformed);
    CHECK(r[0].meta_len == 4 && r[1].caps_len == 4 && r[1].cc.freqs == 0x0010);

    Lc3Choice c = choose_lc3(r, 2);
    CHECK(c.ok && c.freq_code == 0x08 && c.octets == 100 && c.hz == 48000 && c.record == 0 && c.dur10_listed && c.oct_in_range);
    Lc3Choice c2 = choose_lc3(r + 1, 1);
    CHECK(c2.ok && c2.freq_code == 0x05 && c2.octets == 60 && c2.hz == 24000);
    r[1].cc.freqs = 0x0004;
    Lc3Choice c3 = choose_lc3(r + 1, 1);
    CHECK(c3.ok && c3.freq_code == 0x03 && c3.octets == 40);
    r[1].cc.freqs = 0x0001;  // 8k only
    Lc3Choice c4 = choose_lc3(r + 1, 1);
    CHECK(!c4.ok && c4.record == -1);

    s.clear();
    fmt_pac(s, "[PACS]", pac, sizeof(pac));
    printf("%s", s.b);
    CHECK(contains(s, "2 PAC record(s)"));
    CHECK(contains(s, "16k|32k|48k"));
    CHECK(contains(s, "10ms (10ms preferred)"));
    CHECK(contains(s, "min 40 max 120"));
    CHECK(contains(s, "Conversational|Media"));
    CHECK(contains(s, "(LC3)"));

    // truncated PAC
    int d2;
    bool b2;
    CHECK(parse_pac(pac, 10, r, 4, &d2, &b2) == 0 && b2);
  }

  // ---- ASE: Codec Configured ----
  const uint8_t ase_cc[] = {
      0x01, 0x01,                    // ASE 1, Codec Configured
      0x00, 0x02, 0x02, 0x0A, 0x00,  // unframed ok, pref PHY 2M, RTN 2, latency 10 ms
      0x20, 0x4E, 0x00,              // pd min 20000
      0x60, 0xEA, 0x00,              // pd max 60000
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x06, 0x00, 0x00, 0x00, 0x00,  // LC3
      0x10,                          // cfg length 16
      0x02, 0x01, 0x08, 0x02, 0x02, 0x01, 0x05, 0x03, 0x01, 0x00, 0x00, 0x00, 0x03, 0x04, 0x64, 0x00,
  };
  {
    AseState a;
    CHECK(parse_ase(ase_cc, sizeof(ase_cc), &a) && a.ok);
    CHECK(a.id == 1 && a.state == ASE_CODEC_CONFIGURED && a.framing == 0 && a.pref_phy == 2 && a.pref_rtn == 2);
    CHECK(a.max_latency == 10 && a.pd_min == 20000 && a.pd_max == 60000 && a.ppd_min == 0 && a.ppd_max == 0);
    CHECK(a.cfg_len == 16 && a.cc.has_freq && a.cc.freq_code == 8 && a.cc.dur_code == 1 && a.cc.alloc == 1 && a.cc.octets == 100);
    CHECK(!parse_ase(ase_cc, sizeof(ase_cc) - 1, &a));  // short codec config
    s.clear();
    fmt_ase(s, "[ASCS]", ase_cc, sizeof(ase_cc));
    printf("%s", s.b);
    CHECK(contains(s, "Codec Configured"));
    CHECK(contains(s, "max transport latency 10 ms"));
    CHECK(contains(s, "presentation delay min 20000 us max 60000 us"));
    CHECK(contains(s, "Sampling_Frequency 0x08 = 48kHz"));
    CHECK(contains(s, "= FL"));
    CHECK(contains(s, "Octets_Per_Codec_Frame 100"));
  }

  // ---- ASE: QoS Configured / Streaming / Idle ----
  {
    const uint8_t q[] = {0x02, 0x02, 0x01, 0x02, 0x10, 0x27, 0x00, 0x00, 0x02, 0x64, 0x00, 0x02, 0x0A, 0x00, 0x40, 0x9C, 0x00};
    AseState a;
    CHECK(parse_ase(q, sizeof(q), &a) && a.state == ASE_QOS_CONFIGURED);
    CHECK(a.cig == 1 && a.cis == 2 && a.sdu_interval == 10000 && a.q_framing == 0 && a.phy == 2 && a.max_sdu == 100);
    CHECK(a.rtn == 2 && a.q_latency == 10 && a.pd == 40000);
    s.clear();
    fmt_ase(s, "[ASCS]", q, sizeof(q));
    printf("%s", s.b);
    CHECK(contains(s, "CIG 1 CIS 2 SDU interval 10000 us framing unframed PHY 2M max SDU 100"));
    const uint8_t st[] = {0x03, 0x04, 0x01, 0x01, 0x04, 0x03, 0x02, 0x04, 0x00};
    CHECK(parse_ase(st, sizeof(st), &a) && a.state == ASE_STREAMING && a.meta_len == 4);
    const uint8_t idle[] = {0x05, 0x00};
    CHECK(parse_ase(idle, 2, &a) && a.ok && a.id == 5 && a.state == ASE_IDLE);
    CHECK(!parse_ase(idle, 1, &a));
  }

  // ---- Control point response ----
  {
    const uint8_t r[] = {0x01, 0x02, 0x01, 0x00, 0x00, 0x02, 0x09, 0x02};
    CpResp c;
    CHECK(parse_cp_resp(r, sizeof(r), &c) && c.opcode == 1 && c.n == 2);
    CHECK(c.e[0].ase_id == 1 && c.e[0].code == 0 && c.e[1].ase_id == 2 && c.e[1].code == 9 && c.e[1].reason == 2);
    s.clear();
    fmt_cp_resp(s, "[ASCS]", r, sizeof(r));
    printf("%s", s.b);
    CHECK(contains(s, "Invalid Configuration Parameter Value, reason 0x02 Codec_Specific_Configuration"));
    const uint8_t ff[] = {0x09, 0xFF, 0x00, 0x01, 0x00};
    CHECK(parse_cp_resp(ff, sizeof(ff), &c) && c.n == 0xFF);
  }

  // ---- Builders ----
  {
    CfgCodecReq rq[2] = {{1, 0x02, 0x02, 0x08, 0x01, 0x00000001, 100}, {2, 0x02, 0x02, 0x08, 0x01, 0x00000002, 100}};
    uint8_t out[128];
    size_t n = build_config_codec(rq, 2, out, sizeof(out));
    const uint8_t exp1[] = {0x01, 0x02, 0x01, 0x02, 0x02, 0x06, 0x00, 0x00, 0x00, 0x00, 0x10, 0x02, 0x01, 0x08, 0x02,
                            0x02, 0x01, 0x05, 0x03, 0x01, 0x00, 0x00, 0x00, 0x03, 0x04, 0x64, 0x00};
    CHECK(n == 2 + 2 * 25);
    CHECK(memcmp(out, exp1, sizeof(exp1)) == 0);
    CHECK(out[27] == 2 && out[27 + 17] == 0x02);  // second ASE id, its allocation LSB (FR)
    CHECK(build_config_codec(rq, 2, out, 20) == 0);

    QosReq q = {1, 1, 1, 10000, 0x00, 0x02, 100, 2, 20, 40000};
    n = build_config_qos(&q, 1, out, sizeof(out));
    const uint8_t exp2[] = {0x02, 0x01, 0x01, 0x01, 0x01, 0x10, 0x27, 0x00, 0x00, 0x02, 0x64, 0x00, 0x02, 0x14, 0x00, 0x40, 0x9C, 0x00};
    CHECK(n == sizeof(exp2) && memcmp(out, exp2, n) == 0);
  }

  // ---- Choosers ----
  CHECK(choose_pd(20000, 60000, 0, 0) == 40000);
  CHECK(choose_pd(50000, 80000, 0, 0) == 50000);
  CHECK(choose_pd(10000, 30000, 0, 0) == 30000);
  CHECK(choose_pd(50000, 90000, 60000, 70000) == 60000);
  CHECK(choose_pd(10000, 30000, 15000, 25000) == 25000);
  CHECK(choose_alloc(0, 0, false) == 1);
  CHECK(choose_alloc(1, 0, false) == 2);
  CHECK(choose_alloc(0, 0x2, true) == 2);  // a right earbud that only renders FR
  CHECK(choose_alloc(1, 0x3, true) == 2);
  CHECK(choose_alloc(0, 0x3, true) == 1);

  // ---- Advertising ----
  {
    const uint8_t adv[] = {
        0x02, 0x01, 0x1A,                                      // flags
        0x05, 0x03, 0x4E, 0x18, 0x50, 0x18,                    // ASCS, PACS
        0x04, 0x16, 0x53, 0x18, 0x01,                          // CAS targeted announcement
        0x09, 0x16, 0x4E, 0x18, 0x00, 0x06, 0x00, 0x00, 0x00, 0x00,  // BAP general, sink ctx Conversational|Media
        0x07, 0x2E, 0xA1, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6,        // RSI
        0x03, 0x19, 0x41, 0x09,                                // appearance earbud
        0x05, 0xFF, 0x5D, 0x00, 0x01, 0x02,                    // manufacturer
        0x0D, 0x09, 'Z', 'e', 'n', ' ', 'A', 'i', 'r', ' ', 'P', 'l', 'u', 's',
    };
    AdvInfo a;
    parse_adv(adv, sizeof(adv), &a);
    CHECK(!a.malformed && a.has_flags && a.flags == 0x1A);
    CHECK(a.n_uuid16 == 2 && a.uuid16[0] == 0x184E && a.uuid16[1] == 0x1850);
    CHECK(a.n_sd == 2 && a.sd[0].uuid == 0x1853 && a.sd[0].len == 1 && a.sd[1].uuid == 0x184E && a.sd[1].len == 6);
    CHECK(a.has_rsi && a.rsi[0] == 0xA1 && a.has_appearance && a.appearance == 0x0941);
    CHECK(a.mfr_len == 4 && le16(a.mfr) == 0x005D);
    CHECK(a.has_name && a.name_complete && strcmp(a.name, "Zen Air Plus") == 0);
    CHECK((a.lea & (LEA_ASCS | LEA_PACS | LEA_CAS | LEA_RSI)) == (LEA_ASCS | LEA_PACS | LEA_CAS | LEA_RSI));
    CHECK(name_is_candidate(a.name) && name_is_candidate("CREATIVE something") && !name_is_candidate("Pixel Buds"));
    s.clear();
    fmt_adv(s, a);
    printf("%s", s.b);
    CHECK(contains(s, "CAP announcement: Targeted"));
    CHECK(contains(s, "BAP announcement: General, available sink ctx 0x0006 = Conversational|Media"));
    CHECK(contains(s, "appearance 0x0941 Earbud"));
    CHECK(contains(s, "CSIS RSI (AD 0x2E): a1 a2 a3 a4 a5 a6"));
    const uint8_t bad[] = {0x02, 0x01, 0x06, 0x09, 0x09, 'x'};
    parse_adv(bad, sizeof(bad), &a);
    CHECK(a.malformed && a.has_flags);
  }

  // ---- Small formatters ----
  s.clear();
  fmt_locations(s, 0x3);
  CHECK(strcmp(s.b, "FL|FR") == 0);
  s.clear();
  fmt_tmap_role(s, 0x0028);
  CHECK(strcmp(s.b, "UnicastMediaReceiver|BroadcastMediaReceiver") == 0);
  CHECK(cfg_freq_hz(0x08) == 48000 && cfg_freq_hz(0x05) == 24000 && cfg_freq_hz(0x03) == 16000);

  printf("\n%d passed, %d failed\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
