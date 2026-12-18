#pragma once

#include <AudioCore.h>
#include <PsramAlloc.h>

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "AudioConfig.h"
#include "HalAudioFile.h"

#if CROSSFADE_AUDIO_USB
#include <esp_heap_caps.h>

#include <cstdlib>
#endif

// Songs in /music (any folders; MP3, M4A and FLAC), read once into a compact
// index on the card (/music/.picco-index/library.pmix, AudioCore's format) and
// again whenever the files change (names, sizes or dates). Playlists are M3U
// files in /music/playlists.
namespace audio {

constexpr const char* kMusicDir = "/music";
constexpr const char* kMusicIndexDir = "/music/.picco-index";
constexpr const char* kPlaylistDir = "/music/playlists";

// The index file. The screen's task reads it for list rows while the main
// task looks up the playing and the next song; HalStorage serialises single
// calls, not a seek followed by a read, so each positional read is one locked
// step here. (Without it a row could show another song's text, or the player
// be handed the wrong file.)
class IndexFile final : public HalAudioFile {
 public:
  bool readAt(const uint64_t pos, void* dst, const uint32_t n) override {
    std::lock_guard<std::mutex> lock(mutex_);
    return HalAudioFile::readAt(pos, dst, n);
  }

 private:
  std::mutex mutex_;
};

class MusicLibrary {
 public:
  static MusicLibrary& get();

  // Opens the saved index (main task). False when there is none yet.
  bool open();
  bool isOpen() const { return open_; }
  IndexReader& index() { return reader_; }

  // --- Scanning, a step at a time from an app's tick(). ---
  // Lists /music and compares with the saved index. True when a scan is needed.
  bool checkForChanges();
  // Starts a scan of the files found by checkForChanges().
  bool beginScan();
  // Reads a few files (~150 ms). Returns false when the scan is over.
  bool scanStep();
  int scanDone() const { return scanPos_; }
  int scanTotal() const { return static_cast<int>(found_.size()); }
  bool scanFailed() const { return scanFailed_; }

  // --- Playlists ---
  int playlistCount();
  const std::string& playlistName(int i);  // without .m3u
  // Track ids of the songs in playlist i that are in the library. The list is audio::SongIds (AudioPlayer.h), in
  // PSRAM, as the player's queue it is handed to.
  void playlistTracks(int i, std::vector<uint32_t, psram::Allocator<uint32_t>>& ids);

  // The index entry for a track id.
  bool track(uint32_t id, IndexTrack& out) { return open_ && reader_.getTrackById(id, out); }

 private:
  MusicLibrary() = default;
#if CROSSFADE_AUDIO_USB
  // 4b: the list of files found on the card lives in PSRAM while it exists (each time the Music app opens, about a
  // quarter of a second). Until 4b every path was a string from the internal heap: 26 KB for 267 songs, which next
  // to streaming earbuds took internal RAM down to 480 bytes free (the 4a hardware run). Nothing reads the list
  // from an interrupt or with the flash cache off: it is walked, sorted and hashed by the task that made it.
  template <class T>
  struct PsramFirst {
    using value_type = T;
    PsramFirst() = default;
    template <class U>
    PsramFirst(const PsramFirst<U>&) {}
    T* allocate(const size_t n) {
      void* p = heap_caps_malloc(n * sizeof(T), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
      if (!p) p = malloc(n * sizeof(T));
      if (!p) abort();  // what operator new does in this build (no exceptions)
      return static_cast<T*>(p);
    }
    void deallocate(T* p, size_t) { free(p); }
    template <class U>
    bool operator==(const PsramFirst<U>&) const {
      return true;
    }
    template <class U>
    bool operator!=(const PsramFirst<U>&) const {
      return false;
    }
  };
  using FoundPath = std::basic_string<char, std::char_traits<char>, PsramFirst<char>>;
#else
  using FoundPath = std::string;
#endif
  struct Found {
    FoundPath path;
    uint32_t size;
    uint32_t mtime;
  };
  void walk(const char* dir, int depth);
  void listPlaylists();
  uint32_t signature() const;

  IndexFile file_;
  IndexReader reader_;
  bool open_ = false;
#if CROSSFADE_AUDIO_USB
  std::vector<Found, PsramFirst<Found>> found_;
#else
  std::vector<Found> found_;
#endif
  uint32_t unsupported_ = 0;  // files of the last walk this build cannot decode
  int scanPos_ = 0;
  bool scanFailed_ = false;
  struct Scan;
  Scan* scan_ = nullptr;
  std::vector<std::string> playlists_;
  bool playlistsListed_ = false;
};

}  // namespace audio
