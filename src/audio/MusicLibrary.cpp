#include "AudioConfig.h"

#if CROSSFADE_AUDIO

#include <Arduino.h>
#include <HalStorage.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "AudioLog.h"
#include "MusicLibrary.h"

namespace audio {

namespace {

constexpr const char* kIndexPath = "/music/.picco-index/library.pmix";
constexpr const char* kIndexTmp = "/music/.picco-index/library.tmp";
constexpr const char* kSigPath = "/music/.picco-index/signature.bin";
constexpr size_t kMaxFiles = kIndexMaxTracks;

class HalSink final : public ByteSink {
 public:
  explicit HalSink(HalFile& f) : f_(f) {}
  bool write(const void* p, const uint32_t n) override { return f_.write(p, n) == n; }
  bool seek(const uint64_t pos) override { return f_.seek64(pos); }

 private:
  HalFile& f_;
};

void mixSig(uint32_t& h, const void* data, const size_t n) {
  const auto* p = static_cast<const uint8_t*>(data);
  for (size_t i = 0; i < n; i++) {
    h ^= p[i];
    h *= 16777619u;
  }
}

}  // namespace

struct MusicLibrary::Scan {
  HalFile out;
  HalSink sink{out};
  IndexWriter writer{sink};
  Chapter none[1];
};

MusicLibrary& MusicLibrary::get() {
  static MusicLibrary lib;
  return lib;
}

bool MusicLibrary::open() {
  if (open_) return true;
  if (!file_.open(kIndexPath)) return false;
  open_ = reader_.open(&file_);
  if (!open_) file_.close();
  return open_;
}

void MusicLibrary::walk(const char* dir, const int depth) {
  HalFile d = Storage.open(dir, O_RDONLY);
  if (!d || !d.isDirectory()) return;
  char name[256];
  for (HalFile e = d.openNextFile(); e; e = d.openNextFile()) {
    e.getName(name, sizeof(name));
    if (name[0] == '.') continue;
    std::string path = std::string(dir) + "/" + name;
    if (e.isDirectory()) {
      if (depth < 6) walk(path.c_str(), depth + 1);
      continue;
    }
    const Format fmt = formatFromPath(name);
    if (fmt != Format::Unknown && !formatSupported(fmt)) {
      unsupported_++;  // a format this build has no decoder for (AAC with CROSSFADE_AAC=0)
      continue;
    }
    if (fmt == Format::Unknown || found_.size() >= kMaxFiles || path.size() > 255) continue;
#if CROSSFADE_AUDIO_USB
    found_.push_back({FoundPath(path.data(), path.size()), static_cast<uint32_t>(e.fileSize()), e.modificationTime()});
#else
    found_.push_back({std::move(path), static_cast<uint32_t>(e.fileSize()), e.modificationTime()});
#endif
  }
}

uint32_t MusicLibrary::signature() const {
  uint32_t h = 2166136261u;
  for (const auto& f : found_) {
    mixSig(h, f.path.data(), f.path.size());
    mixSig(h, &f.size, 4);
    mixSig(h, &f.mtime, 4);
  }
  return h;
}

bool MusicLibrary::checkForChanges() {
  found_.clear();
  unsupported_ = 0;
  const unsigned long t0 = millis();
  walk(kMusicDir, 0);
  std::sort(found_.begin(), found_.end(), [](const Found& a, const Found& b) { return a.path < b.path; });
  const uint32_t sig = signature();
  uint32_t saved = 0;
  bool have = false;
  {
    HalFile f = Storage.open(kSigPath, O_RDONLY);
    have = f && f.read(&saved, 4) == 4;
  }
  log::line("music: %u files listed in %lu ms", static_cast<unsigned>(found_.size()), millis() - t0);
  if (unsupported_ > 0) {
    log::line("music: %u .m4a/.m4b/.mp4 files left out: unsupported in this build (no AAC decoder)",
              static_cast<unsigned>(unsupported_));
  }
  const bool changed = !(have && saved == sig && Storage.exists(kIndexPath));
  if (!changed) {
    // Nothing to scan (the usual case): give the list back. It is one string
    // per song from the internal heap (PSRAM in builds with the earbud link,
    // see MusicLibrary.h), which the USB host and Wi-Fi need; until c.8.3 it
    // stayed allocated until the next restart.
    found_.clear();
    found_.shrink_to_fit();
  }
  return changed;
}

bool MusicLibrary::beginScan() {
  delete scan_;
  scan_ = nullptr;
  scanPos_ = 0;
  scanFailed_ = false;
  Storage.mkdir(kMusicIndexDir);
  scan_ = new (std::nothrow) Scan();
  if (!scan_) {
    scanFailed_ = true;
    return false;
  }
  scan_->out = Storage.open(kIndexTmp, O_RDWR | O_CREAT | O_TRUNC);
  if (!scan_->out) {
    delete scan_;
    scan_ = nullptr;
    scanFailed_ = true;
    return false;
  }
  log::line("music: scanning %u files", static_cast<unsigned>(found_.size()));
  return true;
}

bool MusicLibrary::scanStep() {
  if (!scan_) return false;
  const unsigned long t0 = millis();
  TrackInfo info;
  while (scanPos_ < static_cast<int>(found_.size()) && millis() - t0 < 150) {
    const Found& f = found_[scanPos_++];
    HalAudioFile af;
    memset(&info, 0, sizeof(info));
    int chapters = 0;
    if (!af.open(f.path.c_str())) continue;
    if (!readTrackInfo(af, formatFromPath(f.path.c_str()), info, scan_->none, 0, chapters)) {
      // Still list it, named after the file.
      memset(&info, 0, sizeof(info));
      info.format = formatFromPath(f.path.c_str());
    }
    if (!scan_->writer.addTrack(f.path.c_str(), info, f.size, f.mtime)) break;
  }
  if (scanPos_ < static_cast<int>(found_.size())) return true;

  // Done: finish the index and put it in place.
  const bool ok = scan_->writer.finish();
  if (scan_->out.isOpen()) scan_->out.close();
  delete scan_;
  scan_ = nullptr;
  if (!ok) {
    scanFailed_ = true;
    Storage.remove(kIndexTmp);
    log::line("music: index failed");
    return false;
  }
  if (open_) {
    file_.close();
    open_ = false;
  }
  Storage.remove(kIndexPath);
  Storage.rename(kIndexTmp, kIndexPath);
  const uint32_t sig = signature();
  HalFile s = Storage.open(kSigPath, O_WRONLY | O_CREAT | O_TRUNC);
  if (s) {
    s.write(&sig, 4);
    s.close();
  }
  log::line("music: index written, %u files", static_cast<unsigned>(found_.size()));
  found_.clear();
  found_.shrink_to_fit();
  playlistsListed_ = false;
  open();
  return false;
}

void MusicLibrary::listPlaylists() {
  playlists_.clear();
  playlistsListed_ = true;
  HalFile d = Storage.open(kPlaylistDir, O_RDONLY);
  if (!d || !d.isDirectory()) return;
  char name[256];
  for (HalFile e = d.openNextFile(); e; e = d.openNextFile()) {
    e.getName(name, sizeof(name));
    if (name[0] == '.' || e.isDirectory()) continue;
    const size_t n = strlen(name);
    if (n > 4 && strcasecmp(name + n - 4, ".m3u") == 0) {
      playlists_.emplace_back(name, n - 4);
    } else if (n > 5 && strcasecmp(name + n - 5, ".m3u8") == 0) {
      playlists_.emplace_back(name, n - 5);
    }
  }
  std::sort(playlists_.begin(), playlists_.end(),
            [](const std::string& a, const std::string& b) { return naturalLess(a.c_str(), b.c_str()); });
}

int MusicLibrary::playlistCount() {
  if (!playlistsListed_) listPlaylists();
  return static_cast<int>(playlists_.size());
}

const std::string& MusicLibrary::playlistName(const int i) {
  if (!playlistsListed_) listPlaylists();
  return playlists_[i];
}

void MusicLibrary::playlistTracks(const int i, std::vector<uint32_t, psram::Allocator<uint32_t>>& ids) {
  ids.clear();
  if (!open_ || i < 0 || i >= playlistCount()) return;
  char path[300];
  snprintf(path, sizeof(path), "%s/%s.m3u", kPlaylistDir, playlists_[i].c_str());
  if (!Storage.exists(path)) snprintf(path, sizeof(path), "%s/%s.m3u8", kPlaylistDir, playlists_[i].c_str());
  HalAudioFile f;
  if (!f.open(path)) return;
  struct Ctx {
    MusicLibrary* lib;
    std::vector<uint32_t, psram::Allocator<uint32_t>>* ids;
  } ctx{this, &ids};
  parseM3u(
      f, kPlaylistDir,
      [](const char* abs, void* p) {
        auto* c = static_cast<Ctx*>(p);
        const int64_t id = c->lib->reader_.findTrackByPath(abs);
        if (id >= 0) c->ids->push_back(static_cast<uint32_t>(id));
        return c->ids->size() < kIndexMaxTracks;
      },
      &ctx);
}

}  // namespace audio

#endif  // CROSSFADE_AUDIO
