#pragma once

#include <AudioFile.h>
#include <Decoder.h>

// 6t-8 TEST ONLY: a live AAC stream as the engine's source. Engine::play("radio:") opens the decoder below on the
// byte source set here (network/WifiEarbudTest.cpp fills it with ADTS frames taken out of the station's pieces).
namespace audio {

// Setting a source clears the probe below.
void setRadioSource(AudioFile* source);
AudioFile* radioSource();
// 7a-13: how much of the station's sound waits in the source, in ms, for the AAC decoder's fallback rule
// (AacDryRule.h). The radio sets a function that reads its ring's counters (lock-free: it runs on the decode task);
// none set, or none since the last setRadioSource(): 0.
void setRadioBufferedProbe(uint32_t (*probe)());
uint32_t radioBufferedMs();

// AAC-LC in ADTS frames, read front to back: no length, no seeking. decode() returns 0 when the source ends.
Decoder* newAdtsStreamDecoder();
// 7a: MP3 the same way (lib/AudioCore Mp3StreamDecoder.cpp). Engine::play("radio:mp3") opens it; "radio:" and
// "radio:aac" open the AAC one.
Decoder* newMp3StreamDecoder();

}  // namespace audio
