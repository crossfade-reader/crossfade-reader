#pragma once
#include <cstdint>

#include "AudioFile.h"

namespace audio {

enum class Format : uint8_t { Unknown, Mp3, Mp4Aac, Flac };
// .mp3 .m4a .m4b .mp4 .flac, case-insensitive. (.aac raw ADTS is not supported.)
Format formatFromPath(const char* path);

enum class CoverType : uint8_t { None, Jpeg, Png };

struct Chapter {
  uint32_t startMs;
  char title[72];  // UTF-8, truncated at a code point
};

struct TrackInfo {
  Format format;
  uint32_t sampleRate;
  uint8_t channels;
  uint32_t durationMs;
  uint32_t bitrateKbps;
  char title[96];
  char artist[64];
  char albumArtist[64];
  char album[96];
  char genre[32];
  // Who reads it (audiobooks): a narrator tag (ID3 TXXX NARRATOR / READER, MP4 ©nrt, Vorbis NARRATOR / READER),
  // else the composer, where audiobook tools put the reader (ID3 TCOM, MP4 ©wrt, Vorbis COMPOSER).
  char narrator[64];
  uint16_t trackNo, trackTotal, discNo;
  uint16_t year;
  CoverType coverType;
  uint64_t coverOffset;  // raw image bytes inside the file
  uint32_t coverLength;
};

// Cheap scan: tags, duration, chapters. chapterCount = 0 if none.
bool readTrackInfo(AudioFile& f, Format fmt, TrackInfo& out, Chapter* chapters, int maxChapters, int& chapterCount);

}  // namespace audio
