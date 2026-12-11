// ASCS (E4 / Build A, per connection slot in Build B): ASE discovery, notification subscription, state decoding,
// Config Codec (CFG), Config QoS (QOS), Enable, Disable.
// Build B configures one Sink ASE per bud (the first Sink ASE: ASE_ID 1 on the left bud in E4/Build A): left -> CIG 1
// CIS 1, right -> CIG 1 CIS 2. Every ASE / control point notification is logged with the bud it came from.
// Build 6: still one Sink ASE, one channel, per connection. Headphones (one device with a left and a right side)
// therefore get the mono mix: stereo for them needs either a second CIS on the same ACL (cis.cpp ties each CIS lane
// to its own ACL slot) or one CIS carrying two frames per SDU (cis_pure.h's timing and the frame rings are sized
// for one frame of 100 / 120 / 155 octets). See README.md "Headphones".
// The client never writes Receiver Start Ready for a Sink ASE (ASCS 1.0 5.4: the server, as Audio Sink, initiates it
// autonomously; a client write for a Sink ASE is answered 0x05 Invalid ASE direction).
#include "../audio/AudioConfig.h"

#if CROSSFADE_AUDIO && CROSSFADE_AUDIO_LE

#include "app.h"
#include "cis_pure.h"
#include "lea_caps.h"
#include "lea_select.h"

namespace {
struct Ase {
  const Chr *c;
  bool sink;
  bool have;            // raw holds a value
  uint8_t id;
  uint8_t raw[128];
  uint8_t len;
  uint8_t cc_raw[128];  // last Codec Configured value (QOS reads the server's preferences from it)
  uint8_t cc_len;
  uint16_t cfg_octets;  // octets per frame we asked for in CFG
};
struct Ctx {
  Ase ase[8];
  int nase;
  const Chr *cp;
  volatile bool cp_resp_seen;
  volatile int last_state;  // ASE_State of the configured Sink ASE (index 'use'), -1 unknown
  int use;                  // index of the Sink ASE Build B configures, -1 none
};
Ctx (&s_ctx)[2] = lea_psram<Ctx[2]>();  // Reader (c.9): PSRAM
uint8_t s_buf[256];
char (&s_text)[4096] = lea_psram<char[4096]>();  // Reader (c.9): PSRAM

Ctx &C() { return s_ctx[g_cur]; }

void store(Ctx &x, Ase &a, int idx, const uint8_t *d, size_t n) {
  if (n > sizeof(a.raw)) n = sizeof(a.raw);
  memcpy(a.raw, d, n);
  a.len = (uint8_t)n;
  a.have = n >= 2;
  if (n >= 1) a.id = d[0];
  if (n >= 2 && d[1] == ASE_CODEC_CONFIGURED) {
    memcpy(a.cc_raw, d, n);
    a.cc_len = (uint8_t)n;
  }
  if (idx == x.use && n >= 2) x.last_state = d[1];
}

void print_ase(int slot, const char *what, const Ase &a, int idx) {
  char tag[12];
  snprintf(tag, sizeof(tag), "[ASCS-%s]", slot_tag(slot));
  Sb s(s_text, sizeof(s_text));
  s.f("%s %s %s ASE #%d (val 0x%04x, %u bytes): ", tag, what, a.sink ? "Sink" : "Source", idx, a.c->val, a.len);
  s.hex(a.raw, a.len);
  s.f("\n");
  fmt_ase(s, tag, a.raw, a.len);
  print_sb(s);
}

// Pump events until the control point answered (plus a little longer for the ASE notifications). c.9.5 quick (FAST):
// the little longer ends as soon as the ASE reached the state the operation leads to (at most the same 500 ms).
void wait_cp(uint32_t ms, int expect = -1, int expect2 = -1) {
  uint32_t t0 = millis();
  while (!C().cp_resp_seen && millis() - t0 < ms && g_conn.up) pump_for(20);
  if (!C().cp_resp_seen) P("[ASCS-%s] no control point notification within %lu ms\n", slot_tag(g_cur), (unsigned long)ms);
  if (g_lea_quick && expect >= 0) {
    const uint32_t t1 = millis();
    while (C().last_state != expect && C().last_state != expect2 && millis() - t1 < 500 && g_conn.up) pump_for(20);
    return;
  }
  pump_for(500);
}

bool check_ready(const char *cmd) {
  if (!g_conn.up) {
    P("[ASCS-%s] %s: not connected\n", slot_tag(g_cur), cmd);
    return false;
  }
  if (!C().cp) {
    P("[ASCS-%s] %s: no ASE Control Point discovered\n", slot_tag(g_cur), cmd);
    return false;
  }
  return true;
}

bool cp_write(const char *name, const uint8_t *out, size_t len, int expect = -1, int expect2 = -1) {
  Sb s(s_text, sizeof(s_text));
  s.f("[ASCS-%s] %s write (%u bytes): ", slot_tag(g_cur), name, (unsigned)len);
  s.hex(out, len);
  s.f("\n");
  print_sb(s);
  C().cp_resp_seen = false;
  int rc = gatt_write(C().cp->val, out, len);
  if (rc) {
    char what[48];
    snprintf(what, sizeof(what), "%s control point write", name);
    print_err("[ASCS]", what, rc);
    if (rc_is_security(rc))
      P("[ASCS-%s] RESULT: the earbud wants an encrypted link for ASCS - Build B stays unencrypted and stops here\n", slot_tag(g_cur));
    return false;
  }
  P("[ASCS-%s] %s write acknowledged, waiting for notifications\n", slot_tag(g_cur), name);
  wait_cp(3000, expect, expect2);
  return true;
}
}  // namespace

const char *ase_state_short(int st) {
  switch (st) {
    case ASE_IDLE: return "Idle";
    case ASE_CODEC_CONFIGURED: return "Codec Configured";
    case ASE_QOS_CONFIGURED: return "QoS Configured";
    case ASE_ENABLING: return "Enabling";
    case ASE_STREAMING: return "Streaming";
    case ASE_DISABLING: return "Disabling";
    case ASE_RELEASING: return "Releasing";
  }
  return "unknown";
}

void ascs_reset() {
  Ctx &x = C();
  x.nase = 0;
  x.cp = nullptr;
  x.use = -1;
  x.last_state = -1;
}

void ascs_read_all() {
  if (!g_conn.up) {
    P("[ASCS-%s] not connected\n", slot_tag(g_cur));
    return;
  }
  Ctx &x = C();
  for (int i = 0; i < x.nase; i++) {
    size_t n;
    int rc = gatt_read(x.ase[i].c->val, s_buf, sizeof(s_buf), &n);
    if (rc) {
      char what[48];
      snprintf(what, sizeof(what), "read ASE val 0x%04x", x.ase[i].c->val);
      print_err("[ASCS]", what, rc);
      continue;
    }
    store(x, x.ase[i], i, s_buf, n);
    print_ase(g_cur, "read", x.ase[i], i);
  }
}

void ascs_probe() {
  Ctx &x = C();
  x.nase = 0;
  x.use = -1;
  x.last_state = -1;
  int nsink = 0, nsrc = 0;
  for (int nth = 0; x.nase < 8; nth++) {
    const Chr *c = find_chr(CHR_SINK_ASE, nth);
    if (!c) break;
    memset(&x.ase[x.nase], 0, sizeof(Ase));
    x.ase[x.nase].c = c;
    x.ase[x.nase].sink = true;
    if (x.use < 0) x.use = x.nase;
    x.nase++;
    nsink++;
  }
  for (int nth = 0; x.nase < 8; nth++) {
    const Chr *c = find_chr(CHR_SRC_ASE, nth);
    if (!c) break;
    memset(&x.ase[x.nase], 0, sizeof(Ase));
    x.ase[x.nase].c = c;
    x.ase[x.nase].sink = false;
    x.nase++;
    nsrc++;
  }
  x.cp = find_chr(CHR_ASE_CP);
  if (!x.nase && !x.cp) {
    P("[ASCS-%s] no ASCS characteristics (no Sink/Source ASE, no ASE Control Point)\n", slot_tag(g_cur));
    return;
  }
  P("[ASCS-%s] %d Sink ASE(s), %d Source ASE(s), ASE Control Point %s", slot_tag(g_cur), nsink, nsrc, x.cp ? "" : "MISSING\n");
  if (x.cp) {
    char pr[64];
    Sb ps(pr, sizeof(pr));
    fmt_props(ps, x.cp->props);
    P("val 0x%04x props %s cccd 0x%04x\n", x.cp->val, pr, x.cp->cccd);
  }
  // Subscribe first, so state changes caused by anyone are seen. c.9.6 quick (FAST, c5.log: 2.1 s after a cache hit):
  // only the Sink ASE in use and the control point; the Source ASEs (the microphone) are never used here.
  for (int i = 0; i < x.nase; i++) {
    if (g_lea_quick && i != x.use) continue;
    int rc = gatt_subscribe(*x.ase[i].c);
    if (rc) {
      char what[64];
      snprintf(what, sizeof(what), "subscribe %s ASE #%d (cccd 0x%04x)", x.ase[i].sink ? "Sink" : "Source", i, x.ase[i].c->cccd);
      print_err("[ASCS]", what, rc);
    } else {
      P("[ASCS-%s] subscribed %s ASE #%d (cccd 0x%04x <- 01 00)\n", slot_tag(g_cur), x.ase[i].sink ? "Sink" : "Source", i,
        x.ase[i].c->cccd);
    }
    if (!g_conn.up) return;
  }
  if (x.cp) {
    int rc = gatt_subscribe(*x.cp);
    if (rc) print_err("[ASCS]", "subscribe ASE Control Point", rc);
    else P("[ASCS-%s] subscribed ASE Control Point (cccd 0x%04x <- 01 00)\n", slot_tag(g_cur), x.cp->cccd);
  }
  if (g_lea_quick && x.use >= 0) {
    // c.9.6 quick: the state of the Sink ASE in use only
    size_t n = 0;
    int rc = g_conn.up ? gatt_read(x.ase[x.use].c->val, s_buf, sizeof(s_buf), &n) : BLE_HS_ENOTCONN;
    if (rc == 0) {
      store(x, x.ase[x.use], x.use, s_buf, n);
      print_ase(g_cur, "read", x.ase[x.use], x.use);
    } else {
      print_err("[ASCS]", "read the Sink ASE in use", rc);
    }
    return;
  }
  ascs_read_all();
}

bool ascs_on_notify(int slot, uint16_t h, const uint8_t *d, size_t n) {
  if (slot < 0 || slot > 1) return false;
  Ctx &x = s_ctx[slot];
  if (x.cp && h == x.cp->val) {
    char tag[12];
    snprintf(tag, sizeof(tag), "[ASCS-%s]", slot_tag(slot));
    Sb s(s_text, sizeof(s_text));
    s.f("%s CP notify (%u bytes): ", tag, (unsigned)n);
    s.hex(d, n);
    s.f("\n");
    fmt_cp_resp(s, tag, d, n);
    print_sb(s);
    x.cp_resp_seen = true;
    return true;
  }
  for (int i = 0; i < x.nase; i++)
    if (x.ase[i].c->val == h) {
      int before = x.last_state;
      store(x, x.ase[i], i, d, n);
      print_ase(slot, "notify", x.ase[i], i);
      if (i == x.use && n >= 2 && before != d[1]) {
        P("[ASCS-%s] Sink ASE_ID %u: %s -> %s\n", slot_tag(slot), x.ase[i].id, ase_state_short(before), ase_state_short(d[1]));
        // Audio follows the ASE: LC3 frames only while Streaming (BAP 5.6.3.2: the client should not transmit audio
        // data for a Sink ASE until the server moved it to Streaming); zero-length SDUs otherwise.
        if (d[1] == ASE_STREAMING && !g_conns[slot].vol_ok) {
          P("[AUDIO] %s: ASE Streaming, but the volume was not set low on this bud - NOT playing (VOL <n> first; zero-length"
            " SDUs meanwhile)\n", slot_name(slot));
        } else if (d[1] == ASE_STREAMING) {
          cis_lane_audio(slot, true);
          audio_lane_start(slot);
        } else if (before == ASE_STREAMING) {
          audio_lane_stop(slot);
          cis_lane_audio(slot, false);
        }
      }
      return true;
    }
  return false;
}

int ascs_sink_count(int slot) {
  if (slot < 0 || slot > 1) return 0;
  int n = 0;
  for (int i = 0; i < s_ctx[slot].nase; i++) n += s_ctx[slot].ase[i].sink ? 1 : 0;
  return n;
}
bool ascs_has_cp(int slot) { return slot >= 0 && slot <= 1 && s_ctx[slot].cp != nullptr; }

int ascs_sink_state(int slot) {
  if (slot < 0 || slot > 1) return -1;
  return s_ctx[slot].last_state;
}

// Reader c.9.4: false when the slot's Sink ASE is QoS Configured for another SDU size than octets (LEA OCT changed
// since it was configured): it then needs Config Codec / QoS again before Enable.
bool ascs_codec_matches(int slot, int octets) {
  if (slot < 0 || slot > 1) return true;
  Ctx &x = s_ctx[slot];
  if (x.use < 0) return true;
  Ase &a = x.ase[x.use];
  AseState st;
  if (!a.have || !parse_ase(a.raw, a.len, &st) || st.state != ASE_QOS_CONFIGURED) return true;
  return st.max_sdu == octets;
}

bool ascs_wait_state(int slot, int state, uint32_t ms) {
  uint32_t t0 = millis();
  while (millis() - t0 < ms) {
    if (s_ctx[slot].last_state == state) return true;
    if (!g_conns[slot].up) return false;
    pump_for(20);
  }
  return s_ctx[slot].last_state == state;
}

bool ascs_cfg() {
  if (!check_ready("CFG")) return false;
  Ctx &x = C();
  if (x.use < 0) {
    P("[ASCS-%s] CFG: no Sink ASE\n", slot_tag(g_cur));
    return false;
  }
  Ase &a = x.ase[x.use];
  if (!a.have) {
    P("[ASCS-%s] CFG: Sink ASE #%d has no known ASE_ID (read failed?) - try R\n", slot_tag(g_cur), x.use);
    return false;
  }
  PacRecord recs[8];
  int nrec = 0;
  for (int i = 0; i < g_conn.sink_pac_n; i++) {
    int declared;
    bool bad;
    nrec += parse_pac(g_conn.sink_pac[i], g_conn.sink_pac_len[i], recs + nrec, 8 - nrec, &declared, &bad);
  }
  Lc3Choice ch = choose_lc3(recs, nrec);
  // Reader c.9.4: the octets per frame LEA OCT chose (100 unless set); the encoder and the CIS carry exactly that.
  const int want = cis_octets();
  // Reader c.9.6 (L6), build 6 for every device: it is configured only from what its own PACS offers (48 kHz, 10 ms,
  // this frame size); anything else is refused with the reason instead of guessed. The one exception is a quirk
  // entry that says so (the Zen Air Plus, which before build 6 was sent 48 kHz whatever had been read).
  g_lea_cfg_refused = 0;
  if (!(g_lea_quirk && g_lea_quirk->config_without_pac)) {
    const lsel::CfgChoice cc = lsel::choose_config(recs, nrec, want);
    if (cc.why != lsel::CfgWhy::Ok) {
      P("[ASCS-%s] CFG: refused - %s (%d PAC record(s) read; the reader sends LC3 48 kHz, 10 ms, %d octets)\n",
        slot_tag(g_cur), lsel::cfg_why_text(cc.why), nrec, want);
      g_lea_cfg_refused = (uint8_t)cc.why;
      return false;
    }
  }
  if (!ch.ok || ch.hz != 48000) {
    P("[ASCS-%s] CFG: no LC3 Sink PAC record with 48 kHz (%d record(s) read) - sending 48 kHz / %d octets anyway (the encoder"
      " only does that)\n", slot_tag(g_cur), nrec, want);
    ch.freq_code = 0x08;
    ch.hz = 48000;
    ch.octets = 100;
  } else {
    P("[ASCS-%s] CFG: LC3 48000 Hz from Sink PAC record %d%s%s\n", slot_tag(g_cur), ch.record,
      ch.dur10_listed ? "" : " WARNING: 10 ms not listed", ch.oct_in_range ? "" : " WARNING: octets outside the PAC range");
    const CodecCaps &cc = recs[ch.record].cc;
    if (want != 100 && cc.has_oct && (want < cc.oct_min || want > cc.oct_max)) {
      P("[ASCS-%s] CFG: the bud takes %u..%u octets per frame, not %d - LEA OCT 100 (or a size inside its range)\n", slot_tag(g_cur),
        cc.oct_min, cc.oct_max, want);
      return false;
    }
  }
  ch.octets = (uint16_t)want;
  if (g_conn.sink_loc_known) {
    char ls[64];
    Sb s(ls, sizeof(ls));
    fmt_locations(s, g_conn.sink_loc);
    P("[ASCS-%s] CFG: server Sink Audio Locations 0x%08lx = %s\n", slot_tag(g_cur), (unsigned long)g_conn.sink_loc, ls);
  }
  CfgCodecReq rq;
  rq.ase_id = a.id;
  rq.target_latency = 0x02;  // balanced latency / reliability
  rq.target_phy = cis_phy() == 0x01 ? 0x01 : 0x02;  // LE 2M, or 1M when LEA PHY 1 chose it (6j test)
  rq.freq_code = ch.freq_code;
  rq.dur_code = 0x01;        // 10 ms
  // Build 6: an earbud (one side) is given its own location, as before. A device with both sides or none (headphones,
  // a speaker) gets the one mono stream with no location, so it is not played into one ear only; if it refuses that,
  // once more with its first location (lea_caps.h alloc_plan).
  const lcaps::AllocPlan plan = lcaps::alloc_plan(g_conn.sink_loc, g_conn.sink_loc_known);
  rq.alloc = plan.send ? plan.alloc : 0;
  rq.no_alloc = !plan.send;
  rq.octets = ch.octets;
  a.cfg_octets = ch.octets;
  for (int attempt = 0; attempt < 2; attempt++) {
    char ls[32];
    Sb s(ls, sizeof(ls));
    fmt_locations(s, rq.alloc);
    if (rq.no_alloc)
      P("[ASCS-%s] CFG ASE_ID %u: target latency 0x02 (balanced), target PHY %s, LC3 48 kHz, 10 ms, no allocation (one"
        " channel, the device has %s), %u octets/frame, 1 channel\n", slot_tag(g_cur), a.id, rq.target_phy == 1 ? "0x01 (1M)" : "0x02 (2M)",
        lcaps::both_sides(g_conn.sink_loc, g_conn.sink_loc_known) ? "a left and a right side" : "no location", rq.octets);
    else
      P("[ASCS-%s] CFG ASE_ID %u: target latency 0x02 (balanced), target PHY %s, LC3 48 kHz, 10 ms, allocation 0x%08lx (%s),"
        " %u octets/frame, 1 channel\n", slot_tag(g_cur), a.id, rq.target_phy == 1 ? "0x01 (1M)" : "0x02 (2M)", (unsigned long)rq.alloc, ls, rq.octets);
    uint8_t out[2 + 25];
    size_t len = build_config_codec(&rq, 1, out, sizeof(out));
    if (!cp_write("CFG Config Codec (0x01)", out, len, ASE_CODEC_CONFIGURED)) return false;
    P("[ASCS-%s] CFG read-back:\n", slot_tag(g_cur));
    ascs_read_all();
    if (x.last_state == ASE_CODEC_CONFIGURED) return true;
    if (attempt || !plan.has_fallback || !g_conn.up) break;
    P("[ASCS-%s] CFG: not taken without an allocation: once more with 0x%08lx\n", slot_tag(g_cur), (unsigned long)plan.fallback_alloc);
    rq.alloc = plan.fallback_alloc;
    rq.no_alloc = false;
  }
  return false;
}

bool ascs_qos(int cis_id, uint8_t phy_bit) {
  if (!check_ready("QOS")) return false;
  Ctx &x = C();
  if (x.use < 0) return false;
  Ase &a = x.ase[x.use];
  AseState cur, cc;
  if (!a.have || !parse_ase(a.raw, a.len, &cur)) {
    P("[ASCS-%s] QOS: Sink ASE #%d state unknown (R to re-read)\n", slot_tag(g_cur), x.use);
    return false;
  }
  if (cur.state != ASE_CODEC_CONFIGURED && cur.state != ASE_QOS_CONFIGURED) {
    P("[ASCS-%s] QOS: ASE_ID %u is %s, needs Codec Configured (run CFG)\n", slot_tag(g_cur), cur.id, ase_state_name(cur.state));
    return false;
  }
  if (!a.cc_len || !parse_ase(a.cc_raw, a.cc_len, &cc)) {
    P("[ASCS-%s] QOS: ASE_ID %u: no Codec Configured value seen\n", slot_tag(g_cur), cur.id);
    return false;
  }
  QosReq q;
  q.ase_id = cur.id;
  q.cig = 1;
  q.cis = (uint8_t)cis_id;
  q.sdu_interval = 10000;
  q.framing = 0x00;  // unframed (the earbud supports it: framing 0x00 in Codec Configured)
  q.phy = phy_bit == 0x01 ? 0x01 : 0x02;
  q.max_sdu = (uint16_t)cis_octets();  // Reader c.9.4: = the codec's octets per frame (one frame per SDU)
  q.rtn = cc.pref_rtn;
  q.latency = cc.max_latency ? cc.max_latency : 100;
  q.pd = choose_pd(cc.pd_min, cc.pd_max, cc.ppd_min, cc.ppd_max);
  if (cc.framing == 0x01)
    P("[ASCS-%s] QOS WARNING: the server says unframed is NOT supported; Build B only does unframed - expect a reject\n", slot_tag(g_cur));
  P("[ASCS-%s] QOS ASE_ID %u: CIG 1 CIS %u, SDU interval 10000 us, unframed, PHY %s%s, max SDU %u, RTN %u (server preferred), max"
    " latency %u ms (server %u), presentation delay %lu us (server %lu..%lu)\n",
    slot_tag(g_cur), q.ase_id, q.cis, q.phy == 0x02 ? "2M" : "1M", (cc.pref_phy & q.phy) ? "" : " (NOT preferred)", q.max_sdu, q.rtn, q.latency,
    cc.max_latency, (unsigned long)q.pd, (unsigned long)cc.pd_min, (unsigned long)cc.pd_max);
  uint8_t out[2 + 16];
  size_t len = build_config_qos(&q, 1, out, sizeof(out));
  if (!cp_write("QOS Config QoS (0x02)", out, len, ASE_QOS_CONFIGURED)) return false;
  P("[ASCS-%s] QOS read-back:\n", slot_tag(g_cur));
  ascs_read_all();
  return x.last_state == ASE_QOS_CONFIGURED;
}

bool ascs_enable(uint16_t contexts) {
  if (!check_ready("ENABLE")) return false;
  Ctx &x = C();
  if (x.use < 0) return false;
  Ase &a = x.ase[x.use];
  if (x.last_state != ASE_QOS_CONFIGURED) {
    P("[ASCS-%s] ENABLE: Sink ASE_ID %u is %s, Enable needs QoS Configured (ASCS 1.0 Table 4.6)\n", slot_tag(g_cur), a.id,
      ase_state_short(x.last_state));
    return false;
  }
  char cs[64];
  Sb s(cs, sizeof(cs));
  fmt_contexts(s, contexts);
  P("[ASCS-%s] ENABLE ASE_ID %u with metadata Streaming_Audio_Contexts 0x%04x (%s); server Available Contexts (sink) 0x%04x%s\n",
    slot_tag(g_cur), a.id, contexts, cs, g_conn.avail_ctx_sink,
    (g_conn.avail_ctx_sink & contexts) ? "" : "  WARNING: not available - expect reject 0x0C Rejected_Metadata");
  uint8_t out[8];
  int len = build_ascs_enable(a.id, contexts, out);
  if (!cp_write("ENABLE Enable (0x03)", out, (size_t)len, ASE_ENABLING, ASE_STREAMING)) return false;
  return x.last_state == ASE_ENABLING || x.last_state == ASE_STREAMING;
}

bool ascs_disable() {
  if (!check_ready("DISABLE")) return false;
  Ctx &x = C();
  if (x.use < 0) return false;
  uint8_t out[3] = {0x05, 1, x.ase[x.use].id};
  return cp_write("DISABLE Disable (0x05)", out, 3);
}

bool ascs_qos_configured(int slot, uint8_t cig, uint8_t cis) {
  if (slot < 0 || slot > 1) return false;
  Ctx &x = s_ctx[slot];
  if (x.use < 0) return false;
  const Ase &a = x.ase[x.use];
  AseState st;
  if (!a.sink || !a.have || !parse_ase(a.raw, a.len, &st)) return false;
  return (st.state == ASE_QOS_CONFIGURED || st.state == ASE_ENABLING) && st.cig == cig && st.cis == cis;
}

#endif  // CROSSFADE_AUDIO && CROSSFADE_AUDIO_LE
