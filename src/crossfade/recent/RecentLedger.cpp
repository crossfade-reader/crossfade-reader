#include "RecentLedger.h"

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO || defined(CF_HOST_TEST)

#include <cstring>

namespace cf::recent {

uint32_t keyHash(const char* key) {
  uint32_t h = 2166136261u;
  for (const char* p = key ? key : ""; *p; ++p) {
    h ^= static_cast<uint8_t>(*p);
    h *= 16777619u;
  }
  return h ? h : 1;
}

uint32_t LedgerTable::stampOf(const char* key) const {
  const uint32_t h = keyHash(key);
  for (int i = 0; i < count_; ++i) {
    if (recs_[i].hash == h) return recs_[i].stamp;
  }
  return 0;
}

uint32_t LedgerTable::touch(const char* key) {
  const uint32_t h = keyHash(key);
  // 5j: already the most recent use: the order would not change, so nothing does (and nothing is written).
  for (int i = 0; i < count_; ++i) {
    if (recs_[i].hash == h && recs_[i].stamp + 1 == next_) return recs_[i].stamp;
  }
  const uint32_t stamp = next_++;
  dirty_ = true;
  for (int i = 0; i < count_; ++i) {
    if (recs_[i].hash == h) {
      recs_[i].stamp = stamp;
      return stamp;
    }
  }
  if (count_ < kCapacity) {
    recs_[count_++] = Rec{h, stamp};
    return stamp;
  }
  int oldest = 0;
  for (int i = 1; i < count_; ++i) {
    if (recs_[i].stamp < recs_[oldest].stamp) oldest = i;
  }
  recs_[oldest] = Rec{h, stamp};
  return stamp;
}

bool LedgerTable::touchBookIfNew(const char* path) {
  const uint32_t h = keyHash(path);
  if (h == lastBook_ && stampOf(path) != 0) return false;
  lastBook_ = h;
  touch(path);
  return true;
}

uint32_t LedgerTable::touchBookOpened(const char* path) {
  const uint32_t h = keyHash(path);
  if (h != lastBook_) {
    lastBook_ = h;
    dirty_ = true;
  }
  return touch(path);
}

size_t LedgerTable::serialize(uint8_t* out, const size_t cap) const {
  const size_t need = 12 + static_cast<size_t>(count_) * sizeof(Rec);
  if (cap < need) return 0;
  const uint32_t header[3] = {next_, lastBook_, static_cast<uint32_t>(count_)};
  memcpy(out, header, sizeof(header));
  memcpy(out + 12, recs_, static_cast<size_t>(count_) * sizeof(Rec));
  return need;
}

bool LedgerTable::parse(const uint8_t* in, const size_t len) {
  if (len < 12) return false;
  uint32_t header[3];
  memcpy(header, in, sizeof(header));
  if (header[2] > static_cast<uint32_t>(kCapacity) || len < 12 + header[2] * sizeof(Rec)) return false;
  next_ = header[0] ? header[0] : 1;
  lastBook_ = header[1];
  count_ = static_cast<int>(header[2]);
  memcpy(recs_, in + 12, static_cast<size_t>(count_) * sizeof(Rec));
  for (int i = 0; i < count_; ++i) {
    if (recs_[i].stamp >= next_) next_ = recs_[i].stamp + 1;
  }
  dirty_ = false;
  return true;
}

}  // namespace cf::recent

#endif  // CROSSFADE_AUDIO || CF_HOST_TEST

// --- The device's copy -----------------------------------------------------------------------------------------
#if CROSSFADE_AUDIO && !defined(CF_HOST_TEST)

#include <HalStorage.h>
#include <Logging.h>
#include <esp_heap_caps.h>

#include <new>

#include "audio/AudioDevice.h"

namespace cf::recent {

namespace {
constexpr const char* kDir = "/.crosspoint/crossfade";
constexpr const char* kPath = "/.crosspoint/crossfade/recent-ledger.bin";
LedgerTable* table = nullptr;
}  // namespace

LedgerTable& ledger() {
  if (table) return *table;
  // PSRAM: ~400 bytes the internal heap does not need to carry.
  void* mem = heap_caps_malloc(sizeof(LedgerTable), MALLOC_CAP_SPIRAM);
  table = mem ? new (mem) LedgerTable() : new LedgerTable();
  HalFile f;
  if (Storage.exists(kPath) && Storage.openFileForRead("CFREC", kPath, f)) {
    uint8_t buf[LedgerTable::kMaxBytes];
    const int n = f.read(buf, sizeof(buf));
    f.close();
    if (n <= 0 || !table->parse(buf, static_cast<size_t>(n))) LOG_ERR("CFREC", "recent ledger unreadable, starts empty");
  }
  return *table;
}

void saveLedger() {
  if (!table || !table->dirty()) return;
  uint8_t buf[LedgerTable::kMaxBytes];
  const size_t n = table->serialize(buf, sizeof(buf));
  const unsigned long t0 = millis();
  Storage.mkdir(kDir);
  HalFile f;
  if (n && Storage.openFileForWrite("CFREC", kPath, f)) {
    f.write(buf, n);
    f.close();
    table->clean();
    LOG_DBG("STORE", "%s written: %u bytes in %lu ms", kPath, static_cast<unsigned>(n), millis() - t0);
  }
}

void noteBookOpened(const char* path) {
  if (!path || !path[0] || !audio::deviceSupported()) return;
  ledger().touchBookOpened(path);
  saveLedger();
}

}  // namespace cf::recent

#endif
