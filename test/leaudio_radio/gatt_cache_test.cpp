// Reader (c.9.4): host tests of the GATT cache container (src/leaudio/gatt_cache.h).
#include "../../src/leaudio/gatt_cache.h"

#include <cstdio>
#include <vector>

static int g_fail = 0, g_pass = 0;
#define CHECK(c)                                              \
  do {                                                        \
    if (c) {                                                  \
      g_pass++;                                               \
    } else {                                                  \
      g_fail++;                                               \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);     \
    }                                                         \
  } while (0)

struct Rec {
  uint16_t a, b;
  uint8_t c[12];
};

int main() {
  const uint8_t peer[6] = {0x01, 0x00, 0x10, 0x3c, 0x02, 0x00};
  const uint8_t other[6] = {0x02, 0x00, 0x10, 0x3c, 0x02, 0x00};
  const uint32_t layout = gcache::layoutWord(sizeof(Rec), 28, 24, 64);
  Rec recs[5];
  for (int i = 0; i < 5; i++) {
    recs[i].a = static_cast<uint16_t>(0x10 + i);
    recs[i].b = static_cast<uint16_t>(0x100 * i);
    memset(recs[i].c, i, sizeof(recs[i].c));
  }
  uint8_t extras[7] = {1, 2, 3, 4, 5, 6, 7};
  const gcache::Section sec[3] = {{recs, sizeof(recs)}, {nullptr, 0}, {extras, sizeof(extras)}};

  // CRC-32 against the standard check value ("123456789" -> 0xCBF43926).
  CHECK(gcache::crc32(reinterpret_cast<const uint8_t*>("123456789"), 9) == 0xCBF43926u);

  std::vector<uint8_t> buf(gcache::packedSize(sec, 3));
  const size_t n = gcache::pack(buf.data(), buf.size(), peer, 0, layout, sec, 3);
  CHECK(n == buf.size());
  CHECK(gcache::check(buf.data(), n, peer, layout, 3) == gcache::Check::Ok);

  // Round trip: every section comes back byte for byte, an empty one stays empty.
  uint32_t len = 0;
  const uint8_t* p = gcache::section(buf.data(), 0, &len);
  CHECK(len == sizeof(recs) && memcmp(p, recs, len) == 0);
  p = gcache::section(buf.data(), 1, &len);
  CHECK(len == 0);
  p = gcache::section(buf.data(), 2, &len);
  CHECK(len == sizeof(extras) && memcmp(p, extras, len) == 0);

  // Refusals: another bud, another build's record sizes, another section count, a flipped byte, a cut file, junk.
  CHECK(gcache::check(buf.data(), n, other, layout, 3) == gcache::Check::Peer);
  CHECK(gcache::check(buf.data(), n, peer, layout + 1, 3) == gcache::Check::Layout);
  CHECK(gcache::check(buf.data(), n, peer, layout, 4) == gcache::Check::Sections);
  std::vector<uint8_t> bad = buf;
  bad[n - 3] ^= 0x40;
  CHECK(gcache::check(bad.data(), n, peer, layout, 3) == gcache::Check::Crc);
  CHECK(gcache::check(buf.data(), n - 1, peer, layout, 3) == gcache::Check::Sections);
  CHECK(gcache::check(buf.data(), 10, peer, layout, 3) == gcache::Check::Short);
  std::vector<uint8_t> junk(n, 0x5a);
  CHECK(gcache::check(junk.data(), n, peer, layout, 3) == gcache::Check::Magic);

  // pack() refuses what does not fit and a section count out of range.
  CHECK(gcache::pack(buf.data(), n - 1, peer, 0, layout, sec, 3) == 0);
  CHECK(gcache::pack(buf.data(), buf.size(), peer, 0, layout, sec, 0) == 0);
  CHECK(gcache::pack(buf.data(), buf.size(), peer, 0, layout, sec, gcache::kMaxSections + 1) == 0);

  printf("gatt_cache_test: %d passed, %d failed\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
