// A scripted GATT server that answers as a Creative Zen Air Plus earbud did on hardware (values from
// run-logs/buildC/crossfade-4a-run1.log's full probe and crossfade-5l-run1.log), for the host tests that pin what
// the reader sends such a device. Also the building blocks for other made-up devices (capabilities_test.cpp).
#pragma once

#include <cstdint>
#include <cstring>
#include <functional>

#include "../../src/leaudio/app.h"

namespace zen {

// Handles as the earbud reported them.
constexpr uint16_t kSinkAse0 = 0x000c, kSinkAse1 = 0x000f, kSrcAse = 0x0012, kAseCp = 0x0015;
constexpr uint16_t kVolState = 0x005b, kVolCp = 0x005e, kVolFlags = 0x0060;

// Sink PAC as read (35 bytes): 1 record, LC3, 8/16/24/32/48 kHz, 7.5 + 10 ms (10 preferred), 1 or 2 channels,
// 0..155 octets, 1 frame per SDU; metadata: preferred and streaming contexts 0x0027.
constexpr uint8_t kSinkPac[35] = {0x01, 0x06, 0x00, 0x00, 0x00, 0x00, 0x13, 0x03, 0x01, 0xb5, 0x00, 0x02,
                                  0x02, 0x23, 0x02, 0x03, 0x03, 0x05, 0x04, 0x00, 0x00, 0x9b, 0x00, 0x02,
                                  0x05, 0x01, 0x08, 0x03, 0x01, 0x27, 0x00, 0x03, 0x02, 0x27, 0x00};

// The LE Audio identity's advertising data as received (84 bytes; the RSI is one the log happened to hold).
constexpr uint8_t kAdvert[84] = {
    0x02, 0x01, 0x1e, 0x03, 0x19, 0x41, 0x09, 0x11, 0x09, 0x5a, 0x65, 0x6e, 0x20, 0x41, 0x69, 0x72, 0x20,
    0x50, 0x6c, 0x75, 0x73, 0x2d, 0x4c, 0x45, 0x41, 0x05, 0x16, 0x55, 0x18, 0x2a, 0x00, 0x04, 0x16, 0x53,
    0x18, 0x00, 0x11, 0x16, 0x4e, 0x18, 0x01, 0x27, 0x00, 0x27, 0x00, 0x08, 0x03, 0x01, 0x27, 0x00, 0x03,
    0x02, 0x27, 0x00, 0x03, 0x16, 0x4f, 0x18, 0x07, 0x2e, 0x41, 0xe4, 0xb7, 0x3c, 0x7e, 0x40, 0x11, 0x02,
    0x4e, 0x18, 0x50, 0x18, 0x46, 0x18, 0x4d, 0x18, 0x44, 0x18, 0x45, 0x18, 0x43, 0x18, 0x4f, 0x18};
// Made-up public addresses in the product's block for the two earbuds (least significant octet first).
constexpr uint8_t kAddrLeft[6] = {0x01, 0x00, 0x10, 0x3c, 0x02, 0x00};
constexpr uint8_t kAddrRight[6] = {0x02, 0x00, 0x10, 0x3c, 0x02, 0x00};

using NotifyFn = std::function<void(uint16_t handle, const uint8_t *d, size_t n)>;

// What the server prefers in its Codec Configured state, and how it treats requests. The defaults are the Zen's.
struct Traits {
  uint8_t framing = 0x00, pref_phy = 0x02, pref_rtn = 10;
  uint16_t max_latency = 100;
  uint32_t pd_min = 20000, pd_max = 20000, ppd_min = 20000, ppd_max = 20000;
  bool has_vcs = true;
  uint8_t volume = 208;
  bool reject_cfg_without_alloc = false;  // answers Config Codec without an Audio_Channel_Allocation "rejected"
  // Not the Zen's: other devices for capabilities_test / device_sequence_test.
  bool custom_loc = false;
  uint32_t sink_loc = 0;
  const uint8_t *pac = nullptr;  // another Sink PAC value
  size_t pac_len = 0;
  int rank = -1;  // -1: 1 left / 2 right as the Zen; 0: no CSIS
};

class Server {
 public:
  Server() = default;
  explicit Server(bool right, const Traits &t = Traits()) : t_(t), right_(right) {
    for (int i = 0; i < 3; i++) {
      ase_[i][0] = (uint8_t)(i + 1);
      ase_[i][1] = 0x00;  // Idle
      len_[i] = 2;
    }
    vol_[0] = t.volume;
    vol_[1] = 0;
    vol_[2] = 0;
  }

  size_t read(uint16_t h, uint8_t out[64]) const {
    const int i = ase_index(h);
    if (i >= 0) {
      memcpy(out, ase_[i], len_[i]);
      return len_[i];
    }
    if (h == kVolState && t_.has_vcs) {
      memcpy(out, vol_, 3);
      return 3;
    }
    return 0;
  }

  void write(uint16_t h, const uint8_t *d, size_t n, const NotifyFn &notify) {
    if (h == kVolCp && t_.has_vcs && n >= 2) {
      if (d[1] != vol_[2]) return;  // (the tests never send a stale change counter)
      if (d[0] == 0x04 && n >= 3) vol_[0] = d[2];
      if (d[0] == 0x05) vol_[1] = 0;
      vol_[2]++;
      notify(kVolState, vol_, 3);
      return;
    }
    if (h != kAseCp || n < 3) return;
    const uint8_t op = d[0], id = d[2];
    const int i = id >= 1 && id <= 3 ? id - 1 : -1;
    uint8_t rsp[5] = {op, 1, id, 0x00, 0x00};
    if (i < 0) {
      rsp[3] = 0x03;  // Invalid ASE_ID
      notify(kAseCp, rsp, 5);
      return;
    }
    uint8_t *a = ase_[i];
    if (op == 0x01 && n >= 11) {  // Config Codec: ase, latency, phy, codec(5), cc_len, cc
      const uint8_t cc_len = d[10];
      bool has_alloc = false;
      for (size_t o = 11; o + 1 < 11u + cc_len && o + 1 < n;) {
        if (d[o + 1] == 0x03) has_alloc = true;
        o += 1u + d[o];
      }
      if (t_.reject_cfg_without_alloc && !has_alloc) {
        rsp[3] = 0x0A;  // Rejected Configuration Parameter Value
        rsp[4] = 0x02;  // Codec_Specific_Configuration
        notify(kAseCp, rsp, 5);
        notify(handle(i), a, len_[i]);  // (the state did not change)
        return;
      }
      size_t o = 0;
      a[o++] = id;
      a[o++] = 0x01;
      a[o++] = t_.framing;
      a[o++] = t_.pref_phy;
      a[o++] = t_.pref_rtn;
      a[o++] = (uint8_t)t_.max_latency;
      a[o++] = (uint8_t)(t_.max_latency >> 8);
      const uint32_t pds[4] = {t_.pd_min, t_.pd_max, t_.ppd_min, t_.ppd_max};
      for (uint32_t pd : pds) {
        a[o++] = (uint8_t)pd;
        a[o++] = (uint8_t)(pd >> 8);
        a[o++] = (uint8_t)(pd >> 16);
      }
      memcpy(a + o, d + 5, 5);  // codec id
      o += 5;
      a[o++] = cc_len;
      memcpy(a + o, d + 11, cc_len);
      o += cc_len;
      len_[i] = o;
      notify(kAseCp, rsp, 5);
      notify(handle(i), a, o);
    } else if (op == 0x02 && n >= 18) {  // Config QoS: ase, cig, cis, sdu(3), framing, phy, max_sdu(2), rtn, lat(2), pd(3)
      a[0] = id;
      a[1] = 0x02;
      memcpy(a + 2, d + 3, 15);
      len_[i] = 17;
      cig_ = d[3];
      cis_[i] = d[4];
      notify(kAseCp, rsp, 5);
      notify(handle(i), a, 17);
    } else if (op == 0x03 && n >= 4) {  // Enable: ase, meta_len, meta
      const uint8_t ml = d[3];
      a[0] = id;
      a[1] = 0x03;
      a[2] = cig_;
      a[3] = cis_[i];
      a[4] = ml;
      memcpy(a + 5, d + 4, ml);
      len_[i] = 5u + ml;
      notify(kAseCp, rsp, 5);
      notify(handle(i), a, len_[i]);
      a[1] = 0x04;  // Receiver Start Ready by itself once the CIS is up
      notify(handle(i), a, len_[i]);
    } else {
      rsp[3] = 0x01;  // Unsupported Opcode
      notify(kAseCp, rsp, 5);
    }
  }

  bool right() const { return right_; }

 private:
  static int ase_index(uint16_t h) { return h == kSinkAse0 ? 0 : h == kSinkAse1 ? 1 : h == kSrcAse ? 2 : -1; }
  static uint16_t handle(int i) { return i == 0 ? kSinkAse0 : i == 1 ? kSinkAse1 : kSrcAse; }
  Traits t_;
  bool right_ = false;
  uint8_t ase_[3][64] = {};
  size_t len_[3] = {};
  uint8_t vol_[3] = {};
  uint8_t cig_ = 0, cis_[3] = {};
};

inline void add_chr(Conn &c, uint16_t uuid, uint16_t val, uint16_t cccd, uint8_t props) {
  Chr &x = c.chr[c.nchr++];
  memset(&x, 0, sizeof(x));
  x.uuid.u16.u.type = BLE_UUID_TYPE_16;
  x.uuid.u16.value = uuid;
  x.def = (uint16_t)(val - 1);
  x.val = val;
  x.cccd = cccd;
  x.props = props;
}

// The connection's GATT description as the probe (or the cache) leaves it.
inline void fill_conn(Conn &c, bool right, const Traits &t = Traits()) {
  c.nsvc = 0;
  const uint16_t svcs[] = {UUID_PACS, UUID_ASCS, UUID_CAS, UUID_CSIS, UUID_VCS};
  for (uint16_t u : svcs) {
    if (u == UUID_VCS && !t.has_vcs) continue;
    if (u == UUID_CSIS && t.rank == 0) continue;
    Svc &v = c.svc[c.nsvc++];
    memset(&v, 0, sizeof(v));
    v.uuid.u16.u.type = BLE_UUID_TYPE_16;
    v.uuid.u16.value = u;
  }
  c.nchr = 0;
  add_chr(c, CHR_SINK_ASE, kSinkAse0, 0x000d, 0x12);
  add_chr(c, CHR_SINK_ASE, kSinkAse1, 0x0010, 0x12);
  add_chr(c, CHR_SRC_ASE, kSrcAse, 0x0013, 0x12);
  add_chr(c, CHR_ASE_CP, kAseCp, 0x0016, 0x1c);
  if (t.has_vcs) {
    add_chr(c, CHR_VOL_STATE, kVolState, 0x005c, 0x12);
    add_chr(c, CHR_VOL_CP, kVolCp, 0, 0x08);
    add_chr(c, CHR_VOL_FLAGS, kVolFlags, 0, 0x02);
  }
  memcpy(c.sink_pac[0], t.pac ? t.pac : kSinkPac, t.pac ? t.pac_len : sizeof(kSinkPac));
  c.sink_pac_len[0] = t.pac ? t.pac_len : sizeof(kSinkPac);
  c.sink_pac_n = 1;
  c.sink_loc = t.custom_loc ? t.sink_loc : right ? 0x2u : 0x1u;
  c.sink_loc_known = true;
  c.rank = t.rank >= 0 ? (uint8_t)t.rank : right ? 2 : 1;
  c.avail_ctx_sink = 0x0027;
}

}  // namespace zen
