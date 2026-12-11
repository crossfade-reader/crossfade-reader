#include "BookProgress.h"

#include <Epub.h>
#include <FsHelpers.h>
#include <HalStorage.h>
#include <Logging.h>
#include <Memory.h>
#include <Xtc.h>

#include <Arduino.h>

#include <algorithm>
#include <mutex>

#include "BookProgressCache.h"

namespace {
uint32_t readLe32(const uint8_t* p) {
  return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

// 5j: the remembered percents, in RTC memory (kept across restarts and deep sleep; no card write).
RTC_NOINIT_ATTR bookprogress::Table g_cache;
std::mutex g_cacheMutex;  // Home asks on the main task; the reader saves places from its own

int cached(const std::string& path, const uint8_t* place, const size_t size) {
  std::lock_guard<std::mutex> lock(g_cacheMutex);
  return bookprogress::find(g_cache, path.c_str(), place, size);
}

void remember(const std::string& path, const uint8_t* place, const size_t size, const int percent) {
  std::lock_guard<std::mutex> lock(g_cacheMutex);
  bookprogress::put(g_cache, path.c_str(), place, size, percent);
}

// The percent for a saved EPUB place, from a loaded book. -1: the place or the book gives none.
int epubPercent(const Epub& epub, const uint8_t* data, const size_t size) {
  if (size != 4 && size != 6 && size != 10) return -1;
  const int spine = data[0] | (data[1] << 8);
  const int page = data[2] | (data[3] << 8);
  const int total = size >= 6 ? data[4] | (data[5] << 8) : 0;
  if (epub.getSpineItemsCount() <= 0 || epub.getBookSize() == 0) return -1;
  if (spine == epub.getSpineItemsCount()) return 100;
  if (spine > epub.getSpineItemsCount()) return -1;
  const float fraction = total > 0 && page != UINT16_MAX ? std::clamp(float(page) / total, 0.0f, 1.0f) : 0;
  return std::clamp(static_cast<int>(epub.calculateProgress(spine, fraction) * 100 + 0.5f), 0, 100);
}

int xtcPercent(const Xtc& xtc, const uint8_t* data) {
  const uint32_t page = readLe32(data);
  if (xtc.getPageCount() == 0) return -1;
  if (page >= xtc.getPageCount()) return 100;
  return xtc.calculateProgress(page);
}
}  // namespace

namespace {
enum class Lookup : uint8_t { Remember, RememberedOnly, OpenNotRemember };

int lookupProgress(const std::string& path, const Lookup how) {
  uint8_t data[10]{};
  // The Library asks for books never opened: a missing file is not worth a log line there.
  const auto openPlace = [how](const std::string& place, HalFile& file) {
    if (how != Lookup::Remember && !Storage.exists(place.c_str())) return false;
    return Storage.openFileForRead("HOME", place, file);
  };
  if (FsHelpers::hasReflowableBookExtension(path)) {
    // Metadata objects exceed the stack budget. The constructor only derives the cache path.
    auto epub = makeUniqueNoThrow<Epub>(path, "/.crosspoint");
    if (!epub) {
      LOG_ERR("HOME", "OOM: progress metadata");
      return -1;
    }
    HalFile file;
    if (!openPlace(epub->getCachePath() + "/progress.bin", file)) return -1;
    const int size = file.read(data, sizeof(data));
    file.close();
    if (size != 4 && size != 6 && size != 10) return -1;
    const int known = cached(path, data, static_cast<size_t>(size));
    if (known >= 0) return known;
    if (how == Lookup::RememberedOnly) return kProgressNotRemembered;
    // Not remembered for this place: the book is opened for its spine and sizes, once.
    if (!epub->load(false, true)) return -1;
    const int percent = epubPercent(*epub, data, static_cast<size_t>(size));
    LOG_DBG("HOME", "progress worked out: %d%% for %s", percent, path.c_str());
    if (how == Lookup::Remember) remember(path, data, static_cast<size_t>(size), percent);
    return percent;
  }
  if (FsHelpers::hasXtcExtension(path)) {
    auto xtc = makeUniqueNoThrow<Xtc>(path, "/.crosspoint");
    if (!xtc) {
      LOG_ERR("HOME", "OOM: XTC progress metadata");
      return -1;
    }
    HalFile file;
    if (!openPlace(xtc->getCachePath() + "/progress.bin", file) || file.read(data, 4) != 4) return -1;
    file.close();
    const int known = cached(path, data, 4);
    if (known >= 0) return known;
    if (how == Lookup::RememberedOnly) return kProgressNotRemembered;
    if (!xtc->load()) return -1;
    const int percent = xtcPercent(*xtc, data);
    LOG_DBG("HOME", "progress worked out: %d%% for %s", percent, path.c_str());
    if (how == Lookup::Remember) remember(path, data, 4, percent);
    return percent;
  }
  return -1;
}
}  // namespace

int loadBookProgress(const std::string& path) { return lookupProgress(path, Lookup::Remember); }

int loadBookProgress(const std::string& path, const ProgressLookup how) {
  return lookupProgress(path, how == ProgressLookup::RememberedOnly ? Lookup::RememberedOnly : Lookup::OpenNotRemember);
}

void noteBookProgressSaved(const Epub& epub, const uint8_t* place, const size_t size) {
  remember(epub.getPath(), place, size, epubPercent(epub, place, size));
}

void noteBookProgressSaved(const std::string& path, const Xtc& xtc, const uint8_t* place, const size_t size) {
  if (size == 4) remember(path, place, size, xtcPercent(xtc, place));
}
