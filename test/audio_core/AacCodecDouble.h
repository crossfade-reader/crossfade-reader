// Test stand-in for the AAC codec (host tests only). Espressif's esp_audio_codec is Xtensa code and cannot run on
// the Mac, so the host build links this AacCodec instead (CROSSFADE_AAC_HOST_TEST, see lib/AudioCore/src/Decoder.h).
// It does not look at the AAC bytes: every access unit gives 1024 frames per channel (2048 with SBR at twice the core
// rate) of a deterministic pattern, so the MP4 container, the sample cursor, seeking, positions and the engine's
// timing run for real; what the audio sounds like is not tested here.
#pragma once
#include <cstdint>

namespace audiotest {

// Makes the double behave like an SBR decoder (output rate and frames per unit doubled) for HE-AAC tests.
// Tests that set it put it back to false.
void aacDoubleSetSbr(bool on);
// Access units decoded since the last flush() of the most recent codec (a seek resets it to 0).
uint32_t aacDoubleUnitsSinceFlush();
// The value every sample of the unit with that number (counted from the last flush) has.
int16_t aacDoubleSampleValue(uint32_t unit);

}  // namespace audiotest
