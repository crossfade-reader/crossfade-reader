// Concrete decoders (internal; makeDecoder() is the public way to get one).
#pragma once
#include "Decoder.h"

namespace audio {
Decoder* newMp3Decoder();
Decoder* newAacDecoder();
Decoder* newFlacDecoder();
}  // namespace audio
