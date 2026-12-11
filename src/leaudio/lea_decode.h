// E4 pure decoders / encoders for LE Audio GATT and advertising data.
// No Arduino / NimBLE dependencies: compiled into the firmware and into hosttest/lea_test.cpp.
#pragma once
#include <stddef.h>
#include <stdint.h>

// ---------------------------------------------------------------------------------------------
// Small fixed-buffer string builder (never overflows, always NUL-terminated).
struct Sb {
  char *b;
  size_t cap, n;
  Sb(char *buf, size_t c) : b(buf), cap(c), n(0) { if (cap) b[0] = 0; }
  void f(const char *fmt, ...) __attribute__((format(printf, 2, 3)));
  void hex(const uint8_t *p, size_t len, char sep = ' ');
  void clear() { n = 0; if (cap) b[0] = 0; }
};

// ---------------------------------------------------------------------------------------------
// Assigned numbers
enum : uint16_t {
  UUID_AICS = 0x1843, UUID_VCS = 0x1844, UUID_VOCS = 0x1845, UUID_CSIS = 0x1846, UUID_MICS = 0x184D,
  UUID_ASCS = 0x184E, UUID_BASS = 0x184F, UUID_PACS = 0x1850, UUID_BASIC_AUDIO_ANN = 0x1851,
  UUID_BCAST_AUDIO_ANN = 0x1852, UUID_CAS = 0x1853, UUID_HAS = 0x1854, UUID_TMAS = 0x1855,
  UUID_PUBLIC_BCAST_ANN = 0x1856, UUID_GMAS = 0x1858, UUID_DIS = 0x180A,
  // PACS
  CHR_SINK_PAC = 0x2BC9, CHR_SINK_LOC = 0x2BCA, CHR_SRC_PAC = 0x2BCB, CHR_SRC_LOC = 0x2BCC,
  CHR_AVAIL_CTX = 0x2BCD, CHR_SUPP_CTX = 0x2BCE,
  // ASCS
  CHR_SINK_ASE = 0x2BC4, CHR_SRC_ASE = 0x2BC5, CHR_ASE_CP = 0x2BC6,
  // CSIS
  CHR_SIRK = 0x2B84, CHR_SET_SIZE = 0x2B85, CHR_SET_LOCK = 0x2B86, CHR_SET_RANK = 0x2B87,
  // VCS
  CHR_VOL_STATE = 0x2B7D, CHR_VOL_CP = 0x2B7E, CHR_VOL_FLAGS = 0x2B7F,
  // TMAS
  CHR_TMAP_ROLE = 0x2B51,
  // DIS
  CHR_MANUF = 0x2A29, CHR_MODEL = 0x2A24, CHR_SERIAL = 0x2A25, CHR_FW_REV = 0x2A26, CHR_HW_REV = 0x2A27,
  CHR_SW_REV = 0x2A28, CHR_PNP_ID = 0x2A50,
  DSC_CCCD = 0x2902,
};

// LE Audio indicator bits (advertising)
enum : uint32_t {
  LEA_ASCS = 1u << 0, LEA_BASS = 1u << 1, LEA_PACS = 1u << 2, LEA_CAS = 1u << 3, LEA_CSIS = 1u << 4,
  LEA_VCS = 1u << 5, LEA_BCAST_ANN = 1u << 6, LEA_TMAS = 1u << 7, LEA_RSI = 1u << 8, LEA_HAS = 1u << 9,
  LEA_PBA = 1u << 10, LEA_GMAS = 1u << 11, LEA_BASIC_ANN = 1u << 12,
};

const char *uuid16_name(uint16_t u);  // services, characteristics, descriptors we care about; "" if unknown
const char *att_err_name(uint8_t e);
const char *ase_state_name(uint8_t s);
const char *cp_opcode_name(uint8_t op);
const char *cp_resp_code_name(uint8_t c);
const char *cp_reason_name(uint8_t r);
const char *appearance_name(uint16_t a);
// Codec Configuration sampling frequency code (1..13) -> Hz, 0 if unknown
uint32_t cfg_freq_hz(uint8_t code);
// PACS Supported_Sampling_Frequencies bit (0..12) -> Hz
uint32_t cap_freq_bit_hz(int bit);

void fmt_locations(Sb &s, uint32_t loc);  // "FL|FR" style, "none" for 0
void fmt_contexts(Sb &s, uint16_t ctx);   // "Media|Conversational", "none" for 0
void fmt_tmap_role(Sb &s, uint16_t role);
void fmt_freq_bits(Sb &s, uint16_t bits);
void fmt_props(Sb &s, uint8_t props);     // GATT characteristic properties

// ---------------------------------------------------------------------------------------------
// LTV
struct Ltv {
  uint8_t type;
  uint8_t len;  // value length (excludes the type byte)
  const uint8_t *val;
};
// Returns 1 with *out filled, 0 at the end, -1 if malformed (length runs past the buffer / zero length).
int ltv_next(const uint8_t *p, size_t n, size_t *off, Ltv *out);

static inline uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static inline uint32_t le24(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16); }
static inline uint32_t le32(const uint8_t *p) { return le24(p) | ((uint32_t)p[3] << 24); }

// ---------------------------------------------------------------------------------------------
// PACS
struct CodecCaps {
  bool has_freq, has_dur, has_chan, has_oct, has_fps;
  uint16_t freqs;     // bit n: see cap_freq_bit_hz
  uint8_t durs;       // bit0 7.5 ms, bit1 10 ms, bit4 7.5 preferred, bit5 10 preferred
  uint8_t chans;      // bit n: n+1 channels
  uint16_t oct_min, oct_max;
  uint8_t max_fps;    // max codec frames per SDU
  int unknown;        // count of unknown LTV types
  bool malformed;
};
void decode_codec_caps(const uint8_t *p, size_t n, CodecCaps *c);

struct PacRecord {
  uint8_t codec[5];   // format, company id (LE), vendor codec id (LE)
  const uint8_t *caps;
  uint8_t caps_len;
  const uint8_t *meta;
  uint8_t meta_len;
  CodecCaps cc;
};
// Parses a Sink/Source PAC characteristic value. Returns the number of records stored (<= max);
// *declared gets Number_of_PAC_records, *malformed is set if the value ends early.
int parse_pac(const uint8_t *p, size_t n, PacRecord *recs, int max, int *declared, bool *malformed);

void fmt_codec_id(Sb &s, const uint8_t codec[5]);
void fmt_codec_caps(Sb &s, const char *indent, const uint8_t *p, size_t n);  // one line per LTV
void fmt_metadata(Sb &s, const char *indent, const uint8_t *p, size_t n);    // one line per LTV
void fmt_pac(Sb &s, const char *tag, const uint8_t *p, size_t n);           // whole characteristic

// ---------------------------------------------------------------------------------------------
// ASCS
struct CodecCfg {
  bool has_freq, has_dur, has_alloc, has_oct, has_blocks;
  uint8_t freq_code, dur_code, blocks;
  uint32_t alloc;
  uint16_t octets;
  int unknown;
  bool malformed;
};
void decode_codec_cfg(const uint8_t *p, size_t n, CodecCfg *c);
void fmt_codec_cfg(Sb &s, const char *indent, const uint8_t *p, size_t n);

enum : uint8_t {
  ASE_IDLE = 0, ASE_CODEC_CONFIGURED = 1, ASE_QOS_CONFIGURED = 2, ASE_ENABLING = 3, ASE_STREAMING = 4,
  ASE_DISABLING = 5, ASE_RELEASING = 6,
};
struct AseState {
  bool ok;            // parsed completely for its state
  uint8_t id, state;
  // Codec Configured
  uint8_t framing, pref_phy, pref_rtn;
  uint16_t max_latency;
  uint32_t pd_min, pd_max, ppd_min, ppd_max;
  uint8_t codec[5];
  const uint8_t *cfg;
  uint8_t cfg_len;
  CodecCfg cc;
  // QoS Configured
  uint8_t cig, cis, q_framing, phy, rtn;
  uint32_t sdu_interval, pd;
  uint16_t max_sdu, q_latency;
  // Enabling / Streaming / Disabling
  const uint8_t *meta;
  uint8_t meta_len;
};
bool parse_ase(const uint8_t *p, size_t n, AseState *a);
void fmt_ase(Sb &s, const char *tag, const uint8_t *p, size_t n);

struct CpResp {
  uint8_t opcode, n;
  struct { uint8_t ase_id, code, reason; } e[16];
  bool malformed;
};
bool parse_cp_resp(const uint8_t *p, size_t n, CpResp *r);
void fmt_cp_resp(Sb &s, const char *tag, const uint8_t *p, size_t n);

struct CfgCodecReq {
  uint8_t ase_id, target_latency, target_phy;
  uint8_t freq_code, dur_code;
  uint32_t alloc;
  uint16_t octets;
  bool no_alloc = false;  // Build 6: leave the Audio_Channel_Allocation LTV out (one channel with no location)
};
// Config Codec (0x01) with LC3 (06 0000 0000). Returns the length, 0 if it doesn't fit.
size_t build_config_codec(const CfgCodecReq *r, int n, uint8_t *out, size_t cap);

struct QosReq {
  uint8_t ase_id, cig, cis;
  uint32_t sdu_interval;
  uint8_t framing, phy;
  uint16_t max_sdu;
  uint8_t rtn;
  uint16_t latency;
  uint32_t pd;
};
size_t build_config_qos(const QosReq *r, int n, uint8_t *out, size_t cap);

// LC3 choice from the sink PAC records: 48 kHz -> 24 kHz -> 16 kHz, 10 ms frames.
struct Lc3Choice {
  bool ok;
  uint8_t freq_code;   // codec configuration value: 0x08 48k, 0x05 24k, 0x03 16k
  uint32_t hz;
  uint16_t octets;     // 100 / 60 / 40
  bool dur10_listed;   // PAC record lists 10 ms (or has no frame-duration LTV)
  bool oct_in_range;   // octets inside the record's Supported_Octets_Per_Codec_Frame (true if not given)
  int record;          // index of the record used, -1 when no LC3 record (then 48k defaults are returned)
};
Lc3Choice choose_lc3(const PacRecord *recs, int n);
// Channel allocation for the ase_index-th sink ASE: FL for the first, FR for the second. When the
// server's Sink Audio Locations are known (sink_loc_known) and don't include that bit, use the
// ase_index-th set bit of the server's locations (wrapping) instead.
uint32_t choose_alloc(int ase_index, uint32_t sink_loc, bool sink_loc_known);
// Presentation delay inside [pd_min, pd_max]: 40000 us if in range, else the preferred range (if
// given) clamped into range, else 40000 clamped into range.
uint32_t choose_pd(uint32_t pd_min, uint32_t pd_max, uint32_t ppd_min, uint32_t ppd_max);

// ---------------------------------------------------------------------------------------------
// Advertising data
struct AdvSvcData {
  uint16_t uuid;
  const uint8_t *d;
  uint8_t len;
};
struct AdvInfo {
  char name[32];
  bool has_name, name_complete;
  bool has_flags;
  uint8_t flags;
  uint16_t uuid16[16];
  int n_uuid16;
  uint8_t uuid128[4][16];
  int n_uuid128;
  AdvSvcData sd[8];
  int n_sd;
  bool has_appearance;
  uint16_t appearance;
  const uint8_t *mfr;
  uint8_t mfr_len;
  bool has_tx;
  int8_t tx;
  bool has_rsi;
  uint8_t rsi[6];
  uint8_t other_types[16];  // AD types not decoded
  int n_other;
  uint32_t lea;             // LEA_* bits
  bool malformed;
};
void parse_adv(const uint8_t *p, size_t n, AdvInfo *a);
// Lines tagged [SCAN] (indent "  "), one per field. Name/addr/RSSI header is printed by the caller.
void fmt_adv(Sb &s, const AdvInfo &a);
void fmt_lea_bits(Sb &s, uint32_t lea);
bool name_is_candidate(const char *name);  // contains "Zen" or "Creative" (case-insensitive)
