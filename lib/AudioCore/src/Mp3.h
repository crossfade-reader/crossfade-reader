// MP3 frame header parsing and file scanning (internal; exposed for tests).
#pragma once
#include "TrackInfo.h"

namespace audio {

struct Mp3Header {
  uint8_t version;  // 1, 2 or 25 (MPEG 2.5)
  bool crc;         // CRC present
  uint8_t channels;
  uint32_t bitrateKbps;
  uint32_t sampleRate;
  uint32_t frameBytes;
  uint32_t samplesPerFrame;
};
// Layer III only. False for free format, reserved values and other layers.
bool parseMp3Header(const uint8_t* h, Mp3Header& out);

struct Mp3Scan {
  Mp3Header hdr;
  uint64_t firstFrame;   // first frame found (the Xing/Info/VBRI frame if there is one)
  uint64_t audioStart;   // first frame to decode (after the Xing/Info/VBRI frame)
  uint64_t audioEnd;     // before APE / ID3v1 tags
  uint32_t totalFrames;  // 0 if unknown
  uint32_t durationMs;
  uint32_t bitrateKbps;
  bool hasInfoFrame;
  enum Toc : uint8_t { TocNone, TocXing, TocVbri } toc;
  uint8_t xingToc[100];
  uint32_t tagBytes;  // audio bytes according to the Xing/VBRI frame (0 if unknown)
  uint64_t vbriTocOff;
  uint16_t vbriEntries, vbriEntrySize, vbriFramesPerEntry, vbriScale;
  uint16_t encDelay, encPadding;  // LAME, 0 if absent
};

bool scanMp3(AudioFile& f, Mp3Scan& out);
// Byte position near the frame holding time `ms` (Xing TOC, else VBRI TOC, else bitrate estimate).
uint64_t mp3SeekOffset(AudioFile& f, const Mp3Scan& s, uint32_t ms);
// First position >= from where a chain of valid frames starts. False if none before audioEnd.
bool mp3Resync(AudioFile& f, const Mp3Scan& s, uint64_t from, uint64_t& frameStart);

}  // namespace audio
