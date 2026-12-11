// Compact binary music index ("PMIX") written once after a scan and read with random access.
//
// Layout (little endian): 64-byte header, then in order: tracks (72 B each; the track id is the position in
// (directory, file name) order, which is what findTrackByPath binary-searches), albums (40 B, sorted by album sort
// key), artists (24 B, sorted by artist sort key), songsByTitle u32[tracks] (track ids), albumTrackList u32[tracks],
// artistAlbumList u32[albums], string pool (NUL terminated strings in 16 KB blocks). A path is stored as a shared
// directory string plus the file name, so paths passed to addTrack must contain a '/'.
//
// Writer memory: records, strings and sort tables are held in hook memory until finish(), with no growth
// copies (paged arrays). Measured by the host test: ~0.93 MB (190 bytes per track) for 5,000 tracks, ~3.6 MB for the
// 20,000 cap, in PSRAM on the device (see README). Reader memory: a few hundred bytes.
#pragma once
#include <cstddef>
#include <cstdint>

#include "AudioFile.h"
#include "TrackInfo.h"

namespace audio {

class ByteSink {
 public:
  virtual ~ByteSink() = default;
  virtual bool write(const void* p, uint32_t n) = 0;
  virtual bool seek(uint64_t pos) = 0;
};

constexpr uint32_t kIndexMaxTracks = 20000;
constexpr uint32_t kIndexNone = 0xFFFFFFFFu;

struct IndexTrack {
  char path[256];
  char title[96];
  char artist[64];
  char albumArtist[64];
  char album[96];
  uint16_t trackNo, trackTotal, discNo, year;
  uint32_t durationMs;
  Format format;
  CoverType coverType;
  uint64_t coverOffset;
  uint32_t coverLength;
  uint32_t fileSize, mtime;
  uint32_t albumIdx;   // sorted album position
  uint32_t artistIdx;  // sorted artist position
};

struct IndexAlbum {
  char name[96];
  char artist[64];
  uint16_t year;
  uint32_t trackCount;
  uint32_t firstTrack;  // track id of the first track in disc/track order
  uint32_t coverTrack;  // track id whose cover to use, kIndexNone if no art
  uint32_t artistIdx;
};

struct IndexArtist {
  char name[64];
  uint32_t albumCount, trackCount;
};

class IndexWriter {
 public:
  explicit IndexWriter(ByteSink& sink) : sink_(sink) {}
  IndexWriter(const IndexWriter&) = delete;
  IndexWriter& operator=(const IndexWriter&) = delete;
  ~IndexWriter();
  // false when the 20,000 track cap, a 255-char path limit or an allocation failure is hit.
  bool addTrack(const char* path, const TrackInfo& info, uint32_t fileSize, uint32_t mtime);
  bool finish();
  uint32_t trackCount() const { return count_; }

 private:
  struct Impl;
  ByteSink& sink_;
  Impl* impl_ = nullptr;
  uint32_t count_ = 0;
  bool failed_ = false;
};

class IndexReader {
 public:
  bool open(AudioFile* f);  // does not own f
  uint32_t trackCount() const { return nTracks_; }
  uint32_t albumCount() const { return nAlbums_; }
  uint32_t artistCount() const { return nArtists_; }
  // Songs by title sort key.
  bool getTrack(uint32_t sortedPos, IndexTrack& out);
  uint32_t trackIdAt(uint32_t sortedPos);           // kIndexNone on error
  bool getTrackById(uint32_t id, IndexTrack& out);  // ids are path-sorted positions
  bool getAlbum(uint32_t i, IndexAlbum& out);
  bool getArtist(uint32_t i, IndexArtist& out);
  // Track ids of an album in disc/track/filename order. Returns the count written.
  int albumTracks(uint32_t albumIdx, uint32_t* outIds, int max, uint32_t skip = 0);
  // Album indexes of an artist by year then name.
  int artistAlbums(uint32_t artistIdx, uint32_t* outAlbums, int max, uint32_t skip = 0);
  // Path -> track id, or -1 (binary search).
  int64_t findTrackByPath(const char* path);
  // True if the stored size and mtime match (change detection).
  bool trackUnchanged(uint32_t id, uint32_t fileSize, uint32_t mtime);

 private:
  bool rd(uint64_t off, void* dst, uint32_t n);
  bool readString(uint32_t poolOff, char* dst, size_t cap);
  uint32_t u32At(uint64_t off);
  AudioFile* f_ = nullptr;
  uint32_t nTracks_ = 0, nAlbums_ = 0, nArtists_ = 0, poolSize_ = 0;
  uint32_t offTracks_ = 0, offAlbums_ = 0, offArtists_ = 0, offSongs_ = 0, offAlbumList_ = 0, offArtistList_ = 0,
           offPool_ = 0;
};

}  // namespace audio
