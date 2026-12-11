// Reader (c.9.4): the container format of the GATT cache (each bonded bud's GATT description kept on the SD card, so a
// later connection skips discovery). Pure code, host-tested (test/leaudio_radio/gatt_cache_test.cpp): a header naming
// the peer, the record sizes of this build and a CRC, then sections of raw bytes. gatt_probe.cpp maps the Conn fields
// (services, characteristics, descriptors, probe results) to sections and checks every count against its limits.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace gcache {

constexpr uint32_t kMagic = 0x4743414Cu;  // "LACG"
constexpr uint16_t kVersion = 1;
constexpr int kMaxSections = 8;

struct Header {
  uint32_t magic;
  uint16_t version;
  uint16_t nsections;
  uint8_t addr[6];  // peer identity address, least significant octet first (as ble_addr_t.val)
  uint8_t addr_type;
  uint8_t reserved;
  uint32_t layout;  // the writer's record sizes (sizeof Svc / Chr / Dsc / extras), packed: a different build's cache is refused
  uint32_t sec_len[kMaxSections];
  uint32_t crc;  // CRC-32 (IEEE) over all section bytes
};

inline uint32_t crc32(const uint8_t* p, size_t n, uint32_t c = 0) {
  c = ~c;
  for (size_t i = 0; i < n; i++) {
    c ^= p[i];
    for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
  }
  return ~c;
}

inline uint32_t layoutWord(size_t a, size_t b, size_t c, size_t d) {
  return static_cast<uint32_t>((a & 0xFF) | (b & 0xFF) << 8 | (c & 0xFF) << 16 | (d & 0xFF) << 24);
}

struct Section {
  const void* data;
  uint32_t len;
};

// Bytes pack() needs for these sections.
inline size_t packedSize(const Section* sec, int n) {
  size_t s = sizeof(Header);
  for (int i = 0; i < n; i++) s += sec[i].len;
  return s;
}

// Header + sections into out. Returns the bytes written, 0 if it does not fit or n is out of range.
inline size_t pack(uint8_t* out, size_t cap, const uint8_t addr[6], uint8_t addr_type, uint32_t layout,
                   const Section* sec, int n) {
  if (n < 1 || n > kMaxSections || packedSize(sec, n) > cap) return 0;
  Header h;
  memset(&h, 0, sizeof(h));
  h.magic = kMagic;
  h.version = kVersion;
  h.nsections = static_cast<uint16_t>(n);
  memcpy(h.addr, addr, 6);
  h.addr_type = addr_type;
  h.layout = layout;
  size_t o = sizeof(Header);
  uint32_t crc = 0;
  for (int i = 0; i < n; i++) {
    h.sec_len[i] = sec[i].len;
    if (sec[i].len) memcpy(out + o, sec[i].data, sec[i].len);
    crc = crc32(out + o, sec[i].len, crc);
    o += sec[i].len;
  }
  h.crc = crc;
  memcpy(out, &h, sizeof(h));
  return o;
}

enum class Check : uint8_t { Ok, Short, Magic, Version, Peer, Layout, Sections, Crc };

inline const char* checkName(Check c) {
  switch (c) {
    case Check::Ok:
      return "ok";
    case Check::Short:
      return "too short";
    case Check::Magic:
      return "not a GATT cache";
    case Check::Version:
      return "another format version";
    case Check::Peer:
      return "another device's";
    case Check::Layout:
      return "written by a build with other record sizes";
    case Check::Sections:
      return "sections do not add up";
    case Check::Crc:
      return "CRC mismatch";
  }
  return "?";
}

// Checks a cache image for this peer and layout. On Ok, sections() gives each section's bytes.
inline Check check(const uint8_t* in, size_t len, const uint8_t addr[6], uint32_t layout, int want_sections) {
  if (len < sizeof(Header)) return Check::Short;
  Header h;
  memcpy(&h, in, sizeof(h));
  if (h.magic != kMagic) return Check::Magic;
  if (h.version != kVersion) return Check::Version;
  if (memcmp(h.addr, addr, 6) != 0) return Check::Peer;
  if (h.layout != layout) return Check::Layout;
  if (h.nsections != want_sections || h.nsections > kMaxSections) return Check::Sections;
  size_t total = sizeof(Header);
  for (int i = 0; i < h.nsections; i++) total += h.sec_len[i];
  if (total != len) return Check::Sections;
  if (crc32(in + sizeof(Header), len - sizeof(Header)) != h.crc) return Check::Crc;
  return Check::Ok;
}

// Section idx of a checked image: its bytes and length.
inline const uint8_t* section(const uint8_t* in, int idx, uint32_t* len) {
  Header h;
  memcpy(&h, in, sizeof(h));
  size_t o = sizeof(Header);
  for (int i = 0; i < idx; i++) o += h.sec_len[i];
  *len = h.sec_len[idx];
  return in + o;
}

}  // namespace gcache
