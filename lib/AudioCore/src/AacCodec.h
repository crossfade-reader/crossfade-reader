// The AAC frame decoder behind AacDecoder (internal). AacDecoder.cpp reads the MP4 container and hands over one
// raw AAC access unit at a time; the codec turns it into PCM. On the device that is AacCodecEspressif.cpp; the host
// tests (CROSSFADE_AAC_HOST_TEST, see Decoder.h) link a stand-in from test/audio_core instead.
#pragma once
#include <cstdint>

#include "Alloc.h"

namespace audio {

// Most PCM one access unit gives: 1024 core samples, doubled by SBR, two channels.
constexpr int kAacMaxFrames = 2048;
constexpr int kAacPcmSamples = kAacMaxFrames * 2;

class AacCodec : public HookAllocated {
 public:
  virtual ~AacCodec() = default;
  // Raw AAC-LC blocks (no ADTS headers) at the core sample rate and channel configuration (1 or 2) of the
  // AudioSpecificConfig. False when the codec cannot take the stream or has no memory. plain: without SBR and
  // parametric stereo, so HE-AAC gives only its AAC-LC core (1024 frames at the core rate, v2 in mono) in less time
  // per frame; the radio's ADTS decoder falls back to it when full decode cannot keep up. The MP4 decoder opens with
  // the default, full decode.
  virtual bool open(uint32_t coreRate, int channels, bool plain = false) = 0;
  // Decodes one access unit into pcm (room for kAacPcmSamples samples, interleaved). False: the unit could not
  // be decoded and is to be skipped. On success frames (per channel, may be 0), channels (1 or 2) and the
  // output rate are set; rate is twice the core rate when SBR is active.
  virtual bool decode(uint8_t* in, uint32_t size, int16_t* pcm, int& frames, int& channels, uint32_t& rate) = 0;
  // Forgets the overlap and SBR history (after a seek).
  virtual void flush() = 0;
};

AacCodec* newAacCodec();  // nullptr on allocation failure

}  // namespace audio
