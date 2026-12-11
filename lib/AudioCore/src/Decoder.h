#pragma once
#include <cstdint>

#include "Alloc.h"
#include "AudioFile.h"
#include "TrackInfo.h"

// Build switch: 0 leaves AAC decoding out of the build. MP4 files (.m4a, .m4b) are then recognised and their tags
// can still be read, but they cannot be played: formatSupported() is false for them and makeDecoder() returns nullptr.
#ifndef CROSSFADE_AAC
#define CROSSFADE_AAC 1
#endif

// With CROSSFADE_AAC the decoder is Espressif's prebuilt esp_audio_codec library (Espressif chips only; fetched at
// build time by aac_switch.py, never in the repository). ESP32-S3 device builds only. The host tests define
// CROSSFADE_AAC_HOST_TEST=1 instead: AacCodecEspressif.cpp is then left out and test/audio_core supplies a stand-in
// AacCodec that outputs a fixed pattern, so the MP4 container, cursor and seek code run on the Mac.
#ifndef CROSSFADE_AAC_HOST_TEST
#define CROSSFADE_AAC_HOST_TEST 0
#endif
#define CROSSFADE_AAC_ESPRESSIF (CROSSFADE_AAC && !CROSSFADE_AAC_HOST_TEST)

namespace audio {

class Decoder : public HookAllocated {
 public:
  virtual ~Decoder() = default;
  virtual bool open(AudioFile* f) = 0;                  // does not own f
  virtual int decode(int16_t* out, int maxFrames) = 0;  // interleaved; frames, 0 = end, <0 = error
  virtual uint32_t sampleRate() const = 0;
  virtual uint8_t channels() const = 0;  // 1 or 2
  virtual bool seekMs(uint32_t ms) = 0;
  virtual uint32_t positionMs() const = 0;  // of the next frame decode() returns
  virtual uint32_t durationMs() const = 0;
};

// True when this build can decode the format (see CROSSFADE_AAC).
bool formatSupported(Format fmt);
// The decoder this build uses for the format, for the log ("AAC, Espressif esp_audio_codec"); "none" if unsupported.
const char* decoderName(Format fmt);
Decoder* makeDecoder(Format fmt);  // nullptr on allocation failure, or an unknown or unsupported format
void destroyDecoder(Decoder*);

}  // namespace audio
