// MP4 / M4A / M4B demuxer, tag and chapter reader (internal; exposed for tests).
// No sample table is ever loaded into RAM: stts/stsc/stsz/stco|co64 are read through small cached windows.
#pragma once
#include "TrackInfo.h"

namespace audio {

constexpr uint32_t fourcc(char a, char b, char c, char d) {
  return (static_cast<uint32_t>(static_cast<uint8_t>(a)) << 24) |
         (static_cast<uint32_t>(static_cast<uint8_t>(b)) << 16) |
         (static_cast<uint32_t>(static_cast<uint8_t>(c)) << 8) | static_cast<uint8_t>(d);
}

struct Mp4Atom {
  uint32_t type;
  uint64_t start, dataOff, end;
};
// Reads the atom header at pos (handles 64-bit and to-EOF sizes). False when there is no valid atom.
bool mp4NextAtom(AudioFile& f, uint64_t pos, uint64_t parentEnd, Mp4Atom& a);

// Table locations of one trak (offsets of the entry arrays inside the file).
struct Mp4Trak {
  uint32_t trackId;
  uint32_t handler;    // 'soun', 'text', ...
  uint32_t entryType;  // first sample entry type, 'mp4a' for AAC
  uint32_t timescale;
  uint64_t duration;  // in timescale units
  uint32_t chapRef;   // track id referenced by tref/chap, 0 if none
  uint16_t channels;
  uint32_t sampleRate;
  uint8_t objectType;  // esds objectTypeIndication
  uint32_t avgBitrate;
  uint8_t asc[40];
  uint8_t ascLen;
  uint64_t sttsOff, stscOff, stszOff, stcoOff;
  uint32_t sttsCount, stscCount, stszCount, stcoCount;
  uint32_t constSampleSize;
  bool co64;
};

struct Mp4Parsed {
  static constexpr int kMaxTraks = 8;
  Mp4Trak traks[kMaxTraks];
  int ntraks;
  int audioIdx;  // first trak with an 'mp4a' entry, -1 if none
};

// Parses moov. Tags go into ti, Nero chpl chapters into chapters (either may be null).
bool mp4Parse(AudioFile& f, Mp4Parsed& out, TrackInfo* ti, Chapter* chapters, int maxChapters, int* chapterCount);

// Sequential / seekable cursor over the samples of one trak.
class Mp4Samples {
 public:
  bool init(AudioFile* f, const Mp4Trak& t);
  uint32_t sampleCount() const { return t_.stszCount; }
  bool seekSample(uint32_t n);     // n >= sampleCount() parks at the end (valid() false)
  bool seekTicks(uint64_t ticks);  // sample containing the media time
  bool valid() const { return valid_; }
  uint32_t index() const { return sample_; }
  uint64_t ticks() const { return time_; }  // decode time of the current sample
  bool current(uint64_t& offset, uint32_t& size);
  bool advance();
  uint64_t totalTicks();  // sum of stts durations

 private:
  struct Table {
    AudioFile* f = nullptr;
    uint64_t off = 0;
    uint32_t count = 0, base = 0, n = 0;
    uint8_t es = 4;
    uint8_t win[252];
    void init(AudioFile* file, uint64_t o, uint32_t c, uint8_t e) {
      f = file;
      off = o;
      count = c;
      es = e;
      base = 0;
      n = 0;
    }
    const uint8_t* entry(uint32_t i);
  };
  static uint32_t rd32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) | p[3];
  }
  bool loadRun(uint32_t run);
  bool enterChunk(uint32_t chunk);
  bool sizeOf(uint32_t sample, uint32_t& size);
  bool loadStts(uint32_t idx);

  AudioFile* f_ = nullptr;
  Mp4Trak t_{};
  Table stts_, stsc_, stsz_, stco_;
  bool valid_ = false;
  uint32_t sample_ = 0;
  uint32_t chunk_ = 0, run_ = 0, runFirst_ = 0, runSpc_ = 1, runEnd_ = 0, idxInChunk_ = 0;
  uint64_t chunkOff_ = 0, offInChunk_ = 0;
  uint32_t sttsIdx_ = 0, sttsLeft_ = 0, delta_ = 0;
  uint64_t time_ = 0;
};

// Parses AudioSpecificConfig: object type (core type for SBR), core rate, channel config.
bool parseAsc(const uint8_t* d, int n, int& aot, uint32_t& rate, int& chanCfg);

}  // namespace audio
