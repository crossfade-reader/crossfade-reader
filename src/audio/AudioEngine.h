#pragma once

#include <cstdint>

// The decode side of playback: one file at a time (plus the next one queued for
// a gapless change), decoded on its own task (core 0 on the Picco) through
// AudioCore's Pipeline (speed, resampling, mono to stereo) into the output's
// ring buffer. The main task sends commands and reads status(); nothing here
// knows about books or albums (that is the Player).
namespace audio {

struct EngineStatus {
  bool loaded = false;      // a file is open (or its tail is still playing)
  bool running = false;     // sound is flowing (not paused)
  bool ended = false;       // the last file finished and its sound has played out
  bool failed = false;      // the file could not be opened or decoded, or no output
  bool stalled = false;     // the output would not run (earphones out or busy): stopped, place kept
  uint32_t serial = 0;      // which file is audible: play() starts one, each gapless change adds 1
  uint32_t positionMs = 0;  // audible position in that file (the start or seek target until sound flows)
  uint32_t durationMs = 0;
  uint32_t fileRate = 0;
  uint32_t outRate = 0;
  char error[64] = {};
};

class Engine {
 public:
  static Engine& get();

  // Device: starts the decode task (once). Simulator: nothing (pump() runs from tick()).
  void begin();
  // c.9.5: the decode task's stack went to PSRAM (it was started on the earbuds route); it stays there for the session.
  static bool decoderStackInPsram();

  // Main task. play() replaces whatever plays (ring flushed) and returns the serial
  // of the new file; "tone:" plays the test sound.
  uint32_t play(const char* path, uint32_t startMs, float speed, bool running);
  // The file to continue with when the current one ends (gapless when the rate
  // matches). nullptr/"" clears it.
  void setNext(const char* path);
  void pause();
  void resume();
  void stop();
  void seek(uint32_t ms);
  void setSpeed(float speed);
  void status(EngineStatus& out) const;

  // The decode work: device task loop, or the simulator's main loop.
  // Returns true when it did something (the task sleeps otherwise).
  bool pump();

 private:
  Engine() = default;
};

// 7a-20: the sound under strain: a decode chunk over 100 ms, or earbud frames that went out late (7a-19: twelve slow
// chunks and "late 2" while Find's covers came in over a station). Work beside the sound (the covers) holds back for a
// while after one. Any task.
void noteStrain();
uint32_t sinceStrainMs();  // since the last strain; 0xFFFFFFFF: none since the start-up

}  // namespace audio
