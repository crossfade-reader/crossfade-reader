#pragma once

#include <cstdint>

// Settings › Sound and the Music app's look, saved in
// /.crosspoint/apps/audio/settings.bin (not in the reader's settings file).
namespace audio {

struct AudioSettings {
  uint32_t magic = 0x31535041;   // "APS1"
  uint8_t bookStartVolume = 20;  // percent; 10, 20 or 30 in the volume sheet
  uint8_t musicStartVolume = 25;
  uint8_t wheel = 1;            // Music: the touch wheel (1) or full-screen lists (0)
  uint8_t shuffle = 0;          // Music, remembered
  uint8_t repeat = 1;           // Music: 0 off, 1 all, 2 one
  // c.9: 0 USB-C earphones, 1 Bluetooth earbuds (was reserved: 0 in older files). 6p round 7: a fresh start (no
  // settings.bin) begins on the earbuds; a saved file keeps its choice. A build without the earbuds route plays on
  // USB-C whatever this says (Output::earbudsFor()), one without USB-C on the earbuds.
  uint8_t output = 1;
  uint8_t sleepHintsShown = 0;  // c.9.10.2: screen sleeps that showed the button hints (was reserved: 0 in older files)
  // 6j: the earbud link. 0 Indoor (best sound: LE 2M, full quality), 1 Outdoor (more reliable: LE 1M at 100 octets,
  // which reaches the far-side earbud through a body about 4 dB better). Was reserved: 0 in older files.
  uint8_t earbudLink = 0;
};

AudioSettings& settings();
void loadSettings();
void saveSettings();

// The playback speed, remembered separately for audiobooks (every book) and podcasts (every episode), in
// /.crosspoint/apps/audio/speeds.bin. x100: 100 = 1.0x.
struct ListenSpeeds {
  uint32_t magic = 0x31445053;  // "SPD1"
  uint16_t bookX100 = 100;
  uint16_t podcastX100 = 100;
};

ListenSpeeds& speeds();
void saveSpeeds();

}  // namespace audio
