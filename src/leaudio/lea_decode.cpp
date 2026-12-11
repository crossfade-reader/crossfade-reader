// E4 pure decoders / encoders (see lea_decode.h). Built for the ESP32-S3 and for the host test.
#include "../audio/AudioConfig.h"

#if CROSSFADE_AUDIO && CROSSFADE_AUDIO_LE

#include "lea_decode.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

void Sb::f(const char *fmt, ...) {
  if (n + 1 >= cap) return;
  va_list ap;
  va_start(ap, fmt);
  int w = vsnprintf(b + n, cap - n, fmt, ap);
  va_end(ap);
  if (w < 0) return;
  n += (size_t)w;
  if (n >= cap) n = cap - 1;
}

void Sb::hex(const uint8_t *p, size_t len, char sep) {
  for (size_t i = 0; i < len; i++) {
    if (sep && i) f("%c%02x", sep, p[i]);
    else f("%02x", p[i]);
  }
}

// ---------------------------------------------------------------------------------------------
struct Name16 {
  uint16_t u;
  const char *n;
};
static const Name16 NAMES16[] = {
    {0x1800, "GAP"}, {0x1801, "GATT"}, {0x180A, "Device Information"}, {0x180F, "Battery"},
    {0x1812, "HID"}, {0x184C, "Telephone Bearer"}, {0x184B, "Generic Telephone Bearer"},
    {0x1848, "Media Control"}, {0x1849, "Generic Media Control"}, {0x1843, "AICS"}, {0x1844, "VCS"},
    {0x1845, "VOCS"}, {0x1846, "CSIS"}, {0x1847, "Device Time"}, {0x184D, "MICS"}, {0x184E, "ASCS"},
    {0x184F, "BASS"}, {0x1850, "PACS"}, {0x1851, "Basic Audio Announcement"},
    {0x1852, "Broadcast Audio Announcement"}, {0x1853, "CAS"}, {0x1854, "HAS"}, {0x1855, "TMAS"},
    {0x1856, "Public Broadcast Announcement"}, {0x1858, "GMAS"},
    {0x2A00, "Device Name"}, {0x2A01, "Appearance"}, {0x2A04, "PPCP"}, {0x2A05, "Service Changed"},
    {0x2AA6, "Central Address Resolution"}, {0x2AC9, "RPA Only"}, {0x2B29, "Client Supported Features"},
    {0x2B2A, "Database Hash"}, {0x2B3A, "Server Supported Features"}, {0x2A19, "Battery Level"},
    {0x2A29, "Manufacturer Name"}, {0x2A24, "Model Number"}, {0x2A25, "Serial Number"},
    {0x2A26, "Firmware Revision"}, {0x2A27, "Hardware Revision"}, {0x2A28, "Software Revision"},
    {0x2A23, "System ID"}, {0x2A50, "PnP ID"},
    {0x2B7D, "Volume State"}, {0x2B7E, "Volume Control Point"}, {0x2B7F, "Volume Flags"},
    {0x2B84, "Set Identity Resolving Key"}, {0x2B85, "Coordinated Set Size"}, {0x2B86, "Set Member Lock"},
    {0x2B87, "Set Member Rank"}, {0x2B51, "TMAP Role"}, {0x2BC3, "Mute"},
    {0x2BC4, "Sink ASE"}, {0x2BC5, "Source ASE"}, {0x2BC6, "ASE Control Point"},
    {0x2BC7, "Broadcast Audio Scan CP"}, {0x2BC8, "Broadcast Receive State"},
    {0x2BC9, "Sink PAC"}, {0x2BCA, "Sink Audio Locations"}, {0x2BCB, "Source PAC"},
    {0x2BCC, "Source Audio Locations"}, {0x2BCD, "Available Audio Contexts"},
    {0x2BCE, "Supported Audio Contexts"}, {0x2B77, "Audio Input State"}, {0x2B78, "Gain Settings"},
    {0x2B79, "Audio Input Type"}, {0x2B7A, "Audio Input Status"}, {0x2B7B, "Audio Input CP"},
    {0x2B7C, "Audio Input Description"}, {0x2B80, "Volume Offset State"}, {0x2B81, "Audio Location"},
    {0x2B82, "Volume Offset CP"}, {0x2B83, "Audio Output Description"},
    {0x2BDA, "Hearing Aid Features"}, {0x2BDB, "Hearing Aid Preset CP"}, {0x2BDC, "Active Preset Index"},
    {0x2C00, "GMAP Role"},
    {0x2900, "Ext Properties"}, {0x2901, "User Description"}, {0x2902, "CCCD"}, {0x2903, "SCCD"},
    {0x2904, "Presentation Format"},
};

const char *uuid16_name(uint16_t u) {
  for (const auto &e : NAMES16)
    if (e.u == u) return e.n;
  return "";
}

const char *att_err_name(uint8_t e) {
  switch (e) {
    case 0x01: return "Invalid Handle";
    case 0x02: return "Read Not Permitted";
    case 0x03: return "Write Not Permitted";
    case 0x04: return "Invalid PDU";
    case 0x05: return "Insufficient Authentication";
    case 0x06: return "Request Not Supported";
    case 0x07: return "Invalid Offset";
    case 0x08: return "Insufficient Authorization";
    case 0x09: return "Prepare Queue Full";
    case 0x0A: return "Attribute Not Found";
    case 0x0B: return "Attribute Not Long";
    case 0x0C: return "Insufficient Encryption Key Size";
    case 0x0D: return "Invalid Attribute Value Length";
    case 0x0E: return "Unlikely Error";
    case 0x0F: return "Insufficient Encryption";
    case 0x10: return "Unsupported Group Type";
    case 0x11: return "Insufficient Resources";
    case 0x12: return "Database Out Of Sync";
    case 0x13: return "Value Not Allowed";
    case 0xFC: return "Write Request Rejected";
    case 0xFD: return "CCCD Improperly Configured";
    case 0xFE: return "Procedure Already In Progress";
    case 0xFF: return "Out Of Range";
  }
  return (e >= 0x80 && e <= 0x9F) ? "Application Error" : "?";
}

const char *ase_state_name(uint8_t s) {
  static const char *N[] = {"Idle", "Codec Configured", "QoS Configured", "Enabling", "Streaming", "Disabling", "Releasing"};
  return s < 7 ? N[s] : "RFU";
}

const char *cp_opcode_name(uint8_t op) {
  static const char *N[] = {"?", "Config Codec", "Config QoS", "Enable", "Receiver Start Ready", "Disable",
                            "Receiver Stop Ready", "Update Metadata", "Release"};
  return op < 9 ? N[op] : "RFU";
}

const char *cp_resp_code_name(uint8_t c) {
  static const char *N[] = {"Success", "Unsupported Opcode", "Invalid Length", "Invalid ASE_ID",
                            "Invalid ASE State Machine Transition", "Invalid ASE Direction", "Unsupported Audio Capabilities",
                            "Unsupported Configuration Parameter Value", "Rejected Configuration Parameter Value",
                            "Invalid Configuration Parameter Value", "Unsupported Metadata", "Rejected Metadata",
                            "Invalid Metadata", "Insufficient Resources", "Unspecified Error"};
  return c < 15 ? N[c] : "RFU";
}

const char *cp_reason_name(uint8_t r) {
  static const char *N[] = {"-", "Codec_ID", "Codec_Specific_Configuration", "SDU_Interval", "Framing", "PHY",
                            "Maximum_SDU_Size", "Retransmission_Number", "Max_Transport_Latency", "Presentation_Delay",
                            "Invalid_ASE_CIS_Mapping"};
  return r < 11 ? N[r] : "RFU";
}

const char *appearance_name(uint16_t a) {
  switch (a) {
    case 0x0940: return "Wearable Audio Device";
    case 0x0941: return "Earbud";
    case 0x0942: return "Headset";
    case 0x0943: return "Headphones";
    case 0x0944: return "Neck Band";
    case 0x0840: return "Generic Audio Sink";
    case 0x0841: return "Standalone Speaker";
    case 0x0A40: return "Hearing aid";
    case 0x0A41: return "In-ear hearing aid";
    case 0x0040: return "Phone";
    case 0x0080: return "Computer";
    case 0x00C0: return "Watch";
  }
  switch (a >> 6) {
    case 0x25: return "Audio Sink";
    case 0x26: return "Audio Source";
    case 0x29: return "Wearable Audio Device";
    case 0x0F: return "HID";
  }
  return "";
}

static const uint32_t FREQ_HZ[] = {8000, 11025, 16000, 22050, 24000, 32000, 44100, 48000, 88200, 96000, 176400, 192000, 384000};
uint32_t cfg_freq_hz(uint8_t code) { return (code >= 1 && code <= 13) ? FREQ_HZ[code - 1] : 0; }
uint32_t cap_freq_bit_hz(int bit) { return (bit >= 0 && bit < 13) ? FREQ_HZ[bit] : 0; }

static void fmt_hz(Sb &s, uint32_t hz) {
  if (hz % 1000 == 0) s.f("%luk", (unsigned long)(hz / 1000));
  else s.f("%lu.%03luk", (unsigned long)(hz / 1000), (unsigned long)(hz % 1000));
}

void fmt_freq_bits(Sb &s, uint16_t bits) {
  bool any = false;
  for (int i = 0; i < 16; i++)
    if (bits & (1u << i)) {
      if (any) s.f("|");
      uint32_t hz = cap_freq_bit_hz(i);
      if (hz) fmt_hz(s, hz);
      else s.f("bit%d", i);
      any = true;
    }
  if (!any) s.f("none");
}

static const char *LOC_N[] = {"FL", "FR", "FC", "LFE1", "BL", "BR", "FLC", "FRC", "BC", "LFE2", "SL", "SR", "TFL", "TFR",
                              "TFC", "TC", "TBL", "TBR", "TSL", "TSR", "TBC", "BFC", "BFL", "BFR", "FLW", "FRW", "LS", "RS"};
void fmt_locations(Sb &s, uint32_t loc) {
  if (!loc) { s.f("none (mono)"); return; }
  bool any = false;
  for (int i = 0; i < 32; i++)
    if (loc & (1u << i)) {
      if (any) s.f("|");
      if (i < 28) s.f("%s", LOC_N[i]);
      else s.f("bit%d", i);
      any = true;
    }
}

static const char *CTX_N[] = {"Unspecified", "Conversational", "Media", "Game", "Instructional", "VoiceAssistants",
                              "Live", "SoundEffects", "Notifications", "Ringtone", "Alerts", "EmergencyAlarm"};
void fmt_contexts(Sb &s, uint16_t ctx) {
  if (!ctx) { s.f("none"); return; }
  bool any = false;
  for (int i = 0; i < 16; i++)
    if (ctx & (1u << i)) {
      if (any) s.f("|");
      if (i < 12) s.f("%s", CTX_N[i]);
      else s.f("bit%d", i);
      any = true;
    }
}

void fmt_tmap_role(Sb &s, uint16_t role) {
  static const char *N[] = {"CallGateway", "CallTerminal", "UnicastMediaSender", "UnicastMediaReceiver",
                            "BroadcastMediaSender", "BroadcastMediaReceiver"};
  if (!role) { s.f("none"); return; }
  bool any = false;
  for (int i = 0; i < 16; i++)
    if (role & (1u << i)) {
      if (any) s.f("|");
      if (i < 6) s.f("%s", N[i]);
      else s.f("bit%d", i);
      any = true;
    }
}

void fmt_props(Sb &s, uint8_t p) {
  static const char *N[] = {"bcast", "read", "wnr", "write", "notify", "indicate", "signed", "ext"};
  bool any = false;
  for (int i = 0; i < 8; i++)
    if (p & (1u << i)) {
      if (any) s.f("|");
      s.f("%s", N[i]);
      any = true;
    }
  if (!any) s.f("-");
}

// ---------------------------------------------------------------------------------------------
int ltv_next(const uint8_t *p, size_t n, size_t *off, Ltv *out) {
  if (*off >= n) return 0;
  uint8_t l = p[*off];
  if (l == 0 || *off + 1 + l > n) return -1;
  out->len = (uint8_t)(l - 1);
  out->type = p[*off + 1];
  out->val = p + *off + 2;
  *off += 1 + l;
  return 1;
}

void decode_codec_caps(const uint8_t *p, size_t n, CodecCaps *c) {
  memset(c, 0, sizeof(*c));
  size_t off = 0;
  Ltv t;
  int r;
  while ((r = ltv_next(p, n, &off, &t)) == 1) {
    switch (t.type) {
      case 0x01: if (t.len >= 2) { c->has_freq = true; c->freqs = le16(t.val); } else c->malformed = true; break;
      case 0x02: if (t.len >= 1) { c->has_dur = true; c->durs = t.val[0]; } else c->malformed = true; break;
      case 0x03: if (t.len >= 1) { c->has_chan = true; c->chans = t.val[0]; } else c->malformed = true; break;
      case 0x04:
        if (t.len >= 4) { c->has_oct = true; c->oct_min = le16(t.val); c->oct_max = le16(t.val + 2); }
        else c->malformed = true;
        break;
      case 0x05: if (t.len >= 1) { c->has_fps = true; c->max_fps = t.val[0]; } else c->malformed = true; break;
      default: c->unknown++;
    }
  }
  if (r < 0) c->malformed = true;
}

int parse_pac(const uint8_t *p, size_t n, PacRecord *recs, int max, int *declared, bool *malformed) {
  *malformed = false;
  *declared = 0;
  if (n < 1) { *malformed = true; return 0; }
  int cnt = p[0];
  *declared = cnt;
  size_t off = 1;
  int stored = 0;
  for (int i = 0; i < cnt; i++) {
    if (off + 6 > n) { *malformed = true; break; }
    PacRecord r;
    memcpy(r.codec, p + off, 5);
    r.caps_len = p[off + 5];
    off += 6;
    if (off + r.caps_len + 1 > n) { *malformed = true; break; }
    r.caps = p + off;
    off += r.caps_len;
    r.meta_len = p[off];
    off += 1;
    if (off + r.meta_len > n) { *malformed = true; break; }
    r.meta = p + off;
    off += r.meta_len;
    decode_codec_caps(r.caps, r.caps_len, &r.cc);
    if (stored < max) recs[stored++] = r;
  }
  return stored;
}

void fmt_codec_id(Sb &s, const uint8_t c[5]) {
  s.f("%02x %04x %04x", c[0], le16(c + 1), le16(c + 3));
  if (c[0] == 0x06) s.f(" (LC3)");
  else if (c[0] == 0xFF) s.f(" (vendor: company 0x%04x codec 0x%04x)", le16(c + 1), le16(c + 3));
  else if (c[0] == 0x03) s.f(" (transparent)");
  else if (c[0] == 0x02) s.f(" (CVSD)");
  else if (c[0] == 0x05) s.f(" (mSBC)");
}

void fmt_codec_caps(Sb &s, const char *ind, const uint8_t *p, size_t n) {
  size_t off = 0;
  Ltv t;
  int r;
  while ((r = ltv_next(p, n, &off, &t)) == 1) {
    s.f("%s", ind);
    switch (t.type) {
      case 0x01:
        if (t.len >= 2) { s.f("Supported_Sampling_Frequencies 0x%04x = ", le16(t.val)); fmt_freq_bits(s, le16(t.val)); }
        else s.f("Supported_Sampling_Frequencies (short)");
        break;
      case 0x02:
        if (t.len >= 1) {
          uint8_t d = t.val[0];
          s.f("Supported_Frame_Durations 0x%02x =%s%s%s%s", d, (d & 1) ? " 7.5ms" : "", (d & 2) ? " 10ms" : "",
              (d & 0x10) ? " (7.5ms preferred)" : "", (d & 0x20) ? " (10ms preferred)" : "");
        } else s.f("Supported_Frame_Durations (short)");
        break;
      case 0x03:
        if (t.len >= 1) {
          s.f("Supported_Audio_Channel_Counts 0x%02x =", t.val[0]);
          for (int i = 0; i < 8; i++)
            if (t.val[0] & (1u << i)) s.f(" %d", i + 1);
        } else s.f("Supported_Audio_Channel_Counts (short)");
        break;
      case 0x04:
        if (t.len >= 4) s.f("Supported_Octets_Per_Codec_Frame min %u max %u", le16(t.val), le16(t.val + 2));
        else s.f("Supported_Octets_Per_Codec_Frame (short)");
        break;
      case 0x05:
        if (t.len >= 1) s.f("Supported_Max_Codec_Frames_Per_SDU %u", t.val[0]);
        else s.f("Supported_Max_Codec_Frames_Per_SDU (short)");
        break;
      default:
        s.f("type 0x%02x len %u: ", t.type, t.len);
        s.hex(t.val, t.len);
    }
    s.f("\n");
  }
  if (r < 0) s.f("%s(malformed LTV at offset %u)\n", ind, (unsigned)off);
}

void fmt_metadata(Sb &s, const char *ind, const uint8_t *p, size_t n) {
  size_t off = 0;
  Ltv t;
  int r;
  while ((r = ltv_next(p, n, &off, &t)) == 1) {
    s.f("%s", ind);
    switch (t.type) {
      case 0x01:
      case 0x02:
        if (t.len >= 2) {
          s.f("%s 0x%04x = ", t.type == 1 ? "Preferred_Audio_Contexts" : "Streaming_Audio_Contexts", le16(t.val));
          fmt_contexts(s, le16(t.val));
        } else s.f("contexts (short)");
        break;
      case 0x03: s.f("Program_Info \"%.*s\"", t.len, (const char *)t.val); break;
      case 0x04: s.f("Language \"%.*s\"", t.len, (const char *)t.val); break;
      case 0x05: s.f("CCID_List "); s.hex(t.val, t.len); break;
      case 0x06: s.f("Parental_Rating "); s.hex(t.val, t.len); break;
      case 0x07: s.f("Program_Info_URI \"%.*s\"", t.len, (const char *)t.val); break;
      case 0x08: s.f("Audio_Active_State "); s.hex(t.val, t.len); break;
      case 0x09: s.f("Broadcast_Audio_Immediate_Rendering_Flag"); break;
      case 0xFE: s.f("Extended_Metadata "); s.hex(t.val, t.len); break;
      case 0xFF:
        if (t.len >= 2) { s.f("Vendor_Specific company 0x%04x: ", le16(t.val)); s.hex(t.val + 2, t.len - 2); }
        else { s.f("Vendor_Specific "); s.hex(t.val, t.len); }
        break;
      default: s.f("type 0x%02x len %u: ", t.type, t.len); s.hex(t.val, t.len);
    }
    s.f("\n");
  }
  if (r < 0) s.f("%s(malformed metadata LTV at offset %u)\n", ind, (unsigned)off);
}

void fmt_pac(Sb &s, const char *tag, const uint8_t *p, size_t n) {
  PacRecord recs[8];
  int declared;
  bool bad;
  int k = parse_pac(p, n, recs, 8, &declared, &bad);
  s.f("%s   %d PAC record(s)%s\n", tag, declared, bad ? " (MALFORMED: value ends early)" : "");
  char ind[48];
  snprintf(ind, sizeof(ind), "%s       ", tag);
  for (int i = 0; i < k; i++) {
    const PacRecord &r = recs[i];
    s.f("%s   record %d: codec ", tag, i);
    fmt_codec_id(s, r.codec);
    s.f(", caps %u bytes, metadata %u bytes\n", r.caps_len, r.meta_len);
    s.f("%s     caps raw: ", tag);
    s.hex(r.caps, r.caps_len);
    s.f("\n");
    fmt_codec_caps(s, ind, r.caps, r.caps_len);
    if (r.meta_len) {
      s.f("%s     metadata raw: ", tag);
      s.hex(r.meta, r.meta_len);
      s.f("\n");
      fmt_metadata(s, ind, r.meta, r.meta_len);
    }
  }
  if (declared > k) s.f("%s   (%d record(s) not decoded)\n", tag, declared - k);
}

// ---------------------------------------------------------------------------------------------
void decode_codec_cfg(const uint8_t *p, size_t n, CodecCfg *c) {
  memset(c, 0, sizeof(*c));
  size_t off = 0;
  Ltv t;
  int r;
  while ((r = ltv_next(p, n, &off, &t)) == 1) {
    switch (t.type) {
      case 0x01: if (t.len >= 1) { c->has_freq = true; c->freq_code = t.val[0]; } else c->malformed = true; break;
      case 0x02: if (t.len >= 1) { c->has_dur = true; c->dur_code = t.val[0]; } else c->malformed = true; break;
      case 0x03: if (t.len >= 4) { c->has_alloc = true; c->alloc = le32(t.val); } else c->malformed = true; break;
      case 0x04: if (t.len >= 2) { c->has_oct = true; c->octets = le16(t.val); } else c->malformed = true; break;
      case 0x05: if (t.len >= 1) { c->has_blocks = true; c->blocks = t.val[0]; } else c->malformed = true; break;
      default: c->unknown++;
    }
  }
  if (r < 0) c->malformed = true;
}

void fmt_codec_cfg(Sb &s, const char *ind, const uint8_t *p, size_t n) {
  size_t off = 0;
  Ltv t;
  int r;
  while ((r = ltv_next(p, n, &off, &t)) == 1) {
    s.f("%s", ind);
    switch (t.type) {
      case 0x01:
        if (t.len >= 1) {
          s.f("Sampling_Frequency 0x%02x = ", t.val[0]);
          if (cfg_freq_hz(t.val[0])) { fmt_hz(s, cfg_freq_hz(t.val[0])); s.f("Hz"); }
          else s.f("?");
        }
        break;
      case 0x02: if (t.len >= 1) s.f("Frame_Duration 0x%02x = %s", t.val[0], t.val[0] == 0 ? "7.5ms" : t.val[0] == 1 ? "10ms" : "?"); break;
      case 0x03:
        if (t.len >= 4) { s.f("Audio_Channel_Allocation 0x%08lx = ", (unsigned long)le32(t.val)); fmt_locations(s, le32(t.val)); }
        break;
      case 0x04: if (t.len >= 2) s.f("Octets_Per_Codec_Frame %u", le16(t.val)); break;
      case 0x05: if (t.len >= 1) s.f("Codec_Frame_Blocks_Per_SDU %u", t.val[0]); break;
      default: s.f("type 0x%02x len %u: ", t.type, t.len); s.hex(t.val, t.len);
    }
    s.f("\n");
  }
  if (r < 0) s.f("%s(malformed LTV at offset %u)\n", ind, (unsigned)off);
}

bool parse_ase(const uint8_t *p, size_t n, AseState *a) {
  memset(a, 0, sizeof(*a));
  if (n < 2) return false;
  a->id = p[0];
  a->state = p[1];
  const uint8_t *q = p + 2;
  size_t m = n - 2;
  switch (a->state) {
    case ASE_IDLE:
    case ASE_RELEASING:
      a->ok = true;
      break;
    case ASE_CODEC_CONFIGURED:
      if (m < 23) return false;
      a->framing = q[0];
      a->pref_phy = q[1];
      a->pref_rtn = q[2];
      a->max_latency = le16(q + 3);
      a->pd_min = le24(q + 5);
      a->pd_max = le24(q + 8);
      a->ppd_min = le24(q + 11);
      a->ppd_max = le24(q + 14);
      memcpy(a->codec, q + 17, 5);
      a->cfg_len = q[22];
      if (m < 23u + a->cfg_len) return false;
      a->cfg = q + 23;
      decode_codec_cfg(a->cfg, a->cfg_len, &a->cc);
      a->ok = true;
      break;
    case ASE_QOS_CONFIGURED:
      if (m < 15) return false;
      a->cig = q[0];
      a->cis = q[1];
      a->sdu_interval = le24(q + 2);
      a->q_framing = q[5];
      a->phy = q[6];
      a->max_sdu = le16(q + 7);
      a->rtn = q[9];
      a->q_latency = le16(q + 10);
      a->pd = le24(q + 12);
      a->ok = true;
      break;
    case ASE_ENABLING:
    case ASE_STREAMING:
    case ASE_DISABLING:
      if (m < 3) return false;
      a->cig = q[0];
      a->cis = q[1];
      a->meta_len = q[2];
      if (m < 3u + a->meta_len) return false;
      a->meta = q + 3;
      a->ok = true;
      break;
    default:
      return false;
  }
  return true;
}

static void fmt_phy(Sb &s, uint8_t phy) {
  bool any = false;
  if (phy & 1) { s.f("1M"); any = true; }
  if (phy & 2) { s.f("%s2M", any ? "|" : ""); any = true; }
  if (phy & 4) { s.f("%sCoded", any ? "|" : ""); any = true; }
  if (!any) s.f("none");
}

void fmt_ase(Sb &s, const char *tag, const uint8_t *p, size_t n) {
  AseState a;
  bool ok = parse_ase(p, n, &a);
  if (n < 2) { s.f("%s   ASE value too short (%u bytes)\n", tag, (unsigned)n); return; }
  s.f("%s   ASE_ID %u state %u %s%s\n", tag, a.id, a.state, ase_state_name(a.state), ok ? "" : " (MALFORMED/short)");
  if (!ok) return;
  switch (a.state) {
    case ASE_CODEC_CONFIGURED: {
      s.f("%s     framing 0x%02x (%s)\n", tag, a.framing,
          a.framing == 0 ? "unframed ISOAL PDUs supported" : a.framing == 1 ? "unframed NOT supported (framed only)" : "RFU");
      s.f("%s     preferred PHY 0x%02x (", tag, a.pref_phy);
      fmt_phy(s, a.pref_phy);
      s.f("), preferred retransmission number %u, max transport latency %u ms\n", a.pref_rtn, a.max_latency);
      s.f("%s     presentation delay min %lu us max %lu us; preferred min %lu us max %lu us%s\n", tag,
          (unsigned long)a.pd_min, (unsigned long)a.pd_max, (unsigned long)a.ppd_min, (unsigned long)a.ppd_max,
          (a.ppd_min == 0 && a.ppd_max == 0) ? " (no preference)" : "");
      s.f("%s     codec ", tag);
      fmt_codec_id(s, a.codec);
      s.f(", config %u bytes: ", a.cfg_len);
      s.hex(a.cfg, a.cfg_len);
      s.f("\n");
      char ind[48];
      snprintf(ind, sizeof(ind), "%s       ", tag);
      fmt_codec_cfg(s, ind, a.cfg, a.cfg_len);
      break;
    }
    case ASE_QOS_CONFIGURED:
      s.f("%s     CIG %u CIS %u SDU interval %lu us framing %s PHY ", tag, a.cig, a.cis, (unsigned long)a.sdu_interval,
          a.q_framing == 0 ? "unframed" : a.q_framing == 1 ? "framed" : "RFU");
      fmt_phy(s, a.phy);
      s.f(" max SDU %u RTN %u max transport latency %u ms presentation delay %lu us\n", a.max_sdu, a.rtn, a.q_latency,
          (unsigned long)a.pd);
      break;
    case ASE_ENABLING:
    case ASE_STREAMING:
    case ASE_DISABLING: {
      s.f("%s     CIG %u CIS %u metadata %u bytes: ", tag, a.cig, a.cis, a.meta_len);
      s.hex(a.meta, a.meta_len);
      s.f("\n");
      char ind[48];
      snprintf(ind, sizeof(ind), "%s       ", tag);
      fmt_metadata(s, ind, a.meta, a.meta_len);
      break;
    }
  }
}

bool parse_cp_resp(const uint8_t *p, size_t n, CpResp *r) {
  memset(r, 0, sizeof(*r));
  if (n < 2) { r->malformed = true; return false; }
  r->opcode = p[0];
  uint8_t cnt = p[1];
  // Unsupported opcode / invalid length responses carry Number_of_ASEs = 0xFF and no entries.
  if (cnt == 0xFF) { r->n = 0xFF; return true; }
  size_t off = 2;
  for (int i = 0; i < cnt; i++) {
    if (off + 3 > n) { r->malformed = true; break; }
    if (r->n < 16) {
      r->e[r->n].ase_id = p[off];
      r->e[r->n].code = p[off + 1];
      r->e[r->n].reason = p[off + 2];
      r->n++;
    }
    off += 3;
  }
  return !r->malformed;
}

void fmt_cp_resp(Sb &s, const char *tag, const uint8_t *p, size_t n) {
  CpResp r;
  parse_cp_resp(p, n, &r);
  if (n < 2) { s.f("%s   control point notification too short\n", tag); return; }
  s.f("%s   CP response to opcode 0x%02x %s", tag, r.opcode, cp_opcode_name(r.opcode));
  if (r.n == 0xFF) {
    s.f(": Number_of_ASEs 0xFF");
    if (n >= 5) s.f(" -> code 0x%02x %s", p[3], cp_resp_code_name(p[3]));
    s.f("\n");
    return;
  }
  s.f(", %u ASE(s)%s\n", r.n, r.malformed ? " (MALFORMED)" : "");
  for (int i = 0; i < r.n && i < 16; i++)
    s.f("%s     ASE_ID %u: code 0x%02x %s, reason 0x%02x %s\n", tag, r.e[i].ase_id, r.e[i].code,
        cp_resp_code_name(r.e[i].code), r.e[i].reason, cp_reason_name(r.e[i].reason));
}

size_t build_config_codec(const CfgCodecReq *r, int n, uint8_t *out, size_t cap) {
  const size_t per = 1 + 1 + 1 + 5 + 1 + 16;
  if (n < 1 || 2 + per * (size_t)n > cap) return 0;
  size_t o = 0;
  out[o++] = 0x01;
  out[o++] = (uint8_t)n;
  for (int i = 0; i < n; i++) {
    out[o++] = r[i].ase_id;
    out[o++] = r[i].target_latency;
    out[o++] = r[i].target_phy;
    out[o++] = 0x06;  // LC3
    out[o++] = 0; out[o++] = 0; out[o++] = 0; out[o++] = 0;
    out[o++] = r[i].no_alloc ? 10 : 16;  // codec specific configuration length
    out[o++] = 2; out[o++] = 0x01; out[o++] = r[i].freq_code;
    out[o++] = 2; out[o++] = 0x02; out[o++] = r[i].dur_code;
    if (!r[i].no_alloc) {
      out[o++] = 5; out[o++] = 0x03;
      for (int b = 0; b < 4; b++) out[o++] = (uint8_t)(r[i].alloc >> (8 * b));
    }
    out[o++] = 3; out[o++] = 0x04;
    out[o++] = (uint8_t)r[i].octets; out[o++] = (uint8_t)(r[i].octets >> 8);
  }
  return o;
}

size_t build_config_qos(const QosReq *r, int n, uint8_t *out, size_t cap) {
  const size_t per = 16;
  if (n < 1 || 2 + per * (size_t)n > cap) return 0;
  size_t o = 0;
  out[o++] = 0x02;
  out[o++] = (uint8_t)n;
  for (int i = 0; i < n; i++) {
    out[o++] = r[i].ase_id;
    out[o++] = r[i].cig;
    out[o++] = r[i].cis;
    for (int b = 0; b < 3; b++) out[o++] = (uint8_t)(r[i].sdu_interval >> (8 * b));
    out[o++] = r[i].framing;
    out[o++] = r[i].phy;
    out[o++] = (uint8_t)r[i].max_sdu; out[o++] = (uint8_t)(r[i].max_sdu >> 8);
    out[o++] = r[i].rtn;
    out[o++] = (uint8_t)r[i].latency; out[o++] = (uint8_t)(r[i].latency >> 8);
    for (int b = 0; b < 3; b++) out[o++] = (uint8_t)(r[i].pd >> (8 * b));
  }
  return o;
}

Lc3Choice choose_lc3(const PacRecord *recs, int n) {
  struct Opt { int bit; uint8_t code; uint16_t oct; };
  static const Opt OPTS[] = {{7, 0x08, 100}, {4, 0x05, 60}, {2, 0x03, 40}};
  Lc3Choice c;
  memset(&c, 0, sizeof(c));
  c.record = -1;
  for (const Opt &o : OPTS)
    for (int i = 0; i < n; i++) {
      const PacRecord &r = recs[i];
      if (r.codec[0] != 0x06) continue;
      if (!r.cc.has_freq || !(r.cc.freqs & (1u << o.bit))) continue;
      c.ok = true;
      c.freq_code = o.code;
      c.hz = cap_freq_bit_hz(o.bit);
      c.octets = o.oct;
      c.dur10_listed = !r.cc.has_dur || (r.cc.durs & 0x02);
      c.oct_in_range = !r.cc.has_oct || (o.oct >= r.cc.oct_min && o.oct <= r.cc.oct_max);
      c.record = i;
      return c;
    }
  // Nothing matched: return the 48 kHz defaults, flagged not ok.
  c.freq_code = 0x08;
  c.hz = 48000;
  c.octets = 100;
  return c;
}

uint32_t choose_alloc(int ase_index, uint32_t sink_loc, bool known) {
  uint32_t want = 1u << (ase_index & 1);  // FL, FR, FL, FR ...
  if (!known || !sink_loc || (sink_loc & want)) return want;
  int bits[32], nb = 0;
  for (int i = 0; i < 32; i++)
    if (sink_loc & (1u << i)) bits[nb++] = i;
  return 1u << bits[ase_index % nb];
}

uint32_t choose_pd(uint32_t mn, uint32_t mx, uint32_t pmn, uint32_t pmx) {
  const uint32_t want = 40000;
  if (mx < mn) mx = mn;
  if (want >= mn && want <= mx) return want;
  uint32_t v = want;
  if (pmn || pmx) {
    // Closest point of the preferred range to 40 ms.
    uint32_t lo = pmn ? pmn : mn, hi = pmx ? pmx : mx;
    if (hi < lo) hi = lo;
    v = want < lo ? lo : (want > hi ? hi : want);
  }
  if (v < mn) v = mn;
  if (v > mx) v = mx;
  return v;
}

// ---------------------------------------------------------------------------------------------
static uint32_t lea_bit(uint16_t u) {
  switch (u) {
    case UUID_ASCS: return LEA_ASCS;
    case UUID_BASS: return LEA_BASS;
    case UUID_PACS: return LEA_PACS;
    case UUID_CAS: return LEA_CAS;
    case UUID_CSIS: return LEA_CSIS;
    case UUID_VCS: return LEA_VCS;
    case UUID_BCAST_AUDIO_ANN: return LEA_BCAST_ANN;
    case UUID_BASIC_AUDIO_ANN: return LEA_BASIC_ANN;
    case UUID_TMAS: return LEA_TMAS;
    case UUID_HAS: return LEA_HAS;
    case UUID_PUBLIC_BCAST_ANN: return LEA_PBA;
    case UUID_GMAS: return LEA_GMAS;
  }
  return 0;
}

void parse_adv(const uint8_t *p, size_t n, AdvInfo *a) {
  memset(a, 0, sizeof(*a));
  size_t off = 0;
  while (off < n) {
    uint8_t l = p[off];
    if (l == 0) break;  // early termination / padding
    if (off + 1 + l > n) { a->malformed = true; break; }
    uint8_t type = p[off + 1];
    const uint8_t *v = p + off + 2;
    uint8_t vl = (uint8_t)(l - 1);
    switch (type) {
      case 0x01:
        if (vl >= 1) { a->has_flags = true; a->flags = v[0]; }
        break;
      case 0x02:
      case 0x03:
        for (int i = 0; i + 1 < vl; i += 2) {
          if (a->n_uuid16 < 16) a->uuid16[a->n_uuid16++] = le16(v + i);
          a->lea |= lea_bit(le16(v + i));
        }
        break;
      case 0x06:
      case 0x07:
        for (int i = 0; i + 15 < vl; i += 16)
          if (a->n_uuid128 < 4) memcpy(a->uuid128[a->n_uuid128++], v + i, 16);
        break;
      case 0x08:
      case 0x09:
        // Complete name wins over a shortened one.
        if (!a->has_name || type == 0x09) {
          size_t k = vl < sizeof(a->name) - 1 ? vl : sizeof(a->name) - 1;
          memcpy(a->name, v, k);
          a->name[k] = 0;
          for (size_t i = 0; i < k; i++)
            if ((unsigned char)a->name[i] < 0x20) a->name[i] = '.';
          a->has_name = true;
          a->name_complete = type == 0x09;
        }
        break;
      case 0x0A:
        if (vl >= 1) { a->has_tx = true; a->tx = (int8_t)v[0]; }
        break;
      case 0x16:
        if (vl >= 2) {
          uint16_t u = le16(v);
          if (a->n_sd < 8) a->sd[a->n_sd++] = {u, v + 2, (uint8_t)(vl - 2)};
          a->lea |= lea_bit(u);
        }
        break;
      case 0x19:
        if (vl >= 2) { a->has_appearance = true; a->appearance = le16(v); }
        break;
      case 0x2E:
        if (vl >= 6) { a->has_rsi = true; memcpy(a->rsi, v, 6); a->lea |= LEA_RSI; }
        break;
      case 0xFF:
        a->mfr = v;
        a->mfr_len = vl;
        break;
      default:
        if (a->n_other < 16) a->other_types[a->n_other++] = type;
    }
    off += 1 + l;
  }
}

void fmt_lea_bits(Sb &s, uint32_t lea) {
  static const char *N[] = {"ASCS", "BASS", "PACS", "CAS", "CSIS", "VCS", "BcastAudioAnn", "TMAS", "RSI", "HAS",
                            "PublicBcastAnn", "GMAS", "BasicAudioAnn"};
  bool any = false;
  for (int i = 0; i < 13; i++)
    if (lea & (1u << i)) {
      s.f("%s%s", any ? " " : "", N[i]);
      any = true;
    }
  if (!any) s.f("none");
}

static void fmt_svc_data(Sb &s, const AdvSvcData &d) {
  s.f("[SCAN]   svcdata 0x%04x", d.uuid);
  const char *nm = uuid16_name(d.uuid);
  if (*nm) s.f(" %s", nm);
  s.f(" (%u): ", d.len);
  s.hex(d.d, d.len);
  bool lea = lea_bit(d.uuid) != 0;
  if (lea) s.f("  <== LE AUDIO");
  s.f("\n");
  if (d.uuid == UUID_ASCS && d.len >= 5) {
    // BAP announcement: type, available audio contexts (sink, source), metadata
    s.f("[SCAN]     BAP announcement: %s, available sink ctx 0x%04x = ", d.d[0] == 0 ? "General" : d.d[0] == 1 ? "Targeted" : "RFU",
        le16(d.d + 1));
    fmt_contexts(s, le16(d.d + 1));
    s.f(", source ctx 0x%04x = ", le16(d.d + 3));
    fmt_contexts(s, le16(d.d + 3));
    s.f("\n");
    if (d.len >= 6 && d.d[5] && 6u + d.d[5] <= d.len) fmt_metadata(s, "[SCAN]       ", d.d + 6, d.d[5]);
  } else if (d.uuid == UUID_CAS && d.len >= 1) {
    s.f("[SCAN]     CAP announcement: %s\n", d.d[0] == 0 ? "General" : d.d[0] == 1 ? "Targeted" : "RFU");
  } else if (d.uuid == UUID_BCAST_AUDIO_ANN && d.len >= 3) {
    s.f("[SCAN]     Broadcast_ID 0x%06lx\n", (unsigned long)le24(d.d));
  } else if (d.uuid == UUID_TMAS && d.len >= 2) {
    s.f("[SCAN]     TMAP role 0x%04x = ", le16(d.d));
    fmt_tmap_role(s, le16(d.d));
    s.f("\n");
  } else if (d.uuid == UUID_PUBLIC_BCAST_ANN && d.len >= 1) {
    s.f("[SCAN]     PBP features 0x%02x\n", d.d[0]);
  } else if (d.uuid == UUID_GMAS && d.len >= 1) {
    s.f("[SCAN]     GMAP role 0x%02x\n", d.d[0]);
  }
}

void fmt_adv(Sb &s, const AdvInfo &a) {
  if (a.has_flags)
    s.f("[SCAN]   flags 0x%02x:%s%s%s%s\n", a.flags, (a.flags & 1) ? " LE-Limited" : "", (a.flags & 2) ? " LE-General" : "",
        (a.flags & 4) ? " BR/EDR-not-supported" : "", (a.flags & 8) ? " LE+BR/EDR-controller" : "");
  if (a.n_uuid16) {
    s.f("[SCAN]   uuid16:");
    for (int i = 0; i < a.n_uuid16; i++) {
      const char *nm = uuid16_name(a.uuid16[i]);
      s.f(" 0x%04x%s%s%s", a.uuid16[i], *nm ? "(" : "", nm, *nm ? ")" : "");
    }
    s.f("\n");
  }
  for (int i = 0; i < a.n_uuid128; i++) {
    s.f("[SCAN]   uuid128: ");
    for (int b = 15; b >= 0; b--) s.f("%02x%s", a.uuid128[i][b], (b == 12 || b == 10 || b == 8 || b == 6) ? "-" : "");
    s.f("\n");
  }
  for (int i = 0; i < a.n_sd; i++) fmt_svc_data(s, a.sd[i]);
  if (a.has_appearance) {
    const char *nm = appearance_name(a.appearance);
    s.f("[SCAN]   appearance 0x%04x %s\n", a.appearance, nm);
  }
  if (a.has_tx) s.f("[SCAN]   tx power %d dBm\n", a.tx);
  if (a.mfr_len) {
    s.f("[SCAN]   mfr");
    if (a.mfr_len >= 2) s.f(" company 0x%04x", le16(a.mfr));
    s.f(" (%u): ", a.mfr_len);
    s.hex(a.mfr, a.mfr_len);
    s.f("\n");
  }
  if (a.has_rsi) {
    s.f("[SCAN]   CSIS RSI (AD 0x2E): ");
    s.hex(a.rsi, 6);
    s.f("  <== LE AUDIO (coordinated set member)\n");
  }
  if (a.n_other) {
    s.f("[SCAN]   other AD types:");
    for (int i = 0; i < a.n_other; i++) s.f(" 0x%02x", a.other_types[i]);
    s.f("\n");
  }
  if (a.malformed) s.f("[SCAN]   (malformed AD structure)\n");
}

bool name_is_candidate(const char *name) {
  char low[40];
  size_t i = 0;
  for (; name[i] && i < sizeof(low) - 1; i++) low[i] = (char)tolower((unsigned char)name[i]);
  low[i] = 0;
  return strstr(low, "zen") || strstr(low, "creative");
}

#endif  // CROSSFADE_AUDIO && CROSSFADE_AUDIO_LE
