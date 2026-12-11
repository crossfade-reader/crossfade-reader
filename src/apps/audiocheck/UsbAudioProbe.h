#pragma once

/**
 * The USB side of Audio Check (Picco only): switches the ESP32-S3's shared USB
 * PHY from USB-Serial-JTAG to the OTG controller in host mode, enumerates what
 * is plugged in (through a powered splitter: the Picco cannot supply VBUS),
 * describes every device and its audio interfaces, and plays test sounds
 * through Espressif's UAC host driver (lib/UsbHostUac: 1.0 upstream, 2.0 added
 * by CrossInk).
 *
 * There is no way back to USB-Serial-JTAG short of a restart, so start() is a
 * one-way door: the app restarts the Picco when it closes. Everything runs on
 * its own FreeRTOS tasks; the app polls snapshot() from its tick().
 *
 * In the simulator (and anywhere without the OTG host) start() reports that
 * USB host mode is not available and nothing else happens.
 */

#include <cstdint>
#include <string>

namespace apps::audiocheck {

enum class ProbePhase : uint8_t {
  Idle,     // start() not called
  Failed,   // the host stack did not start
  Waiting,  // host running, nothing (or nothing playable) found yet
  Ready,    // a UAC 1.0 or 2.0 output is open and can play
  Playing,  // a test sound is streaming
};

enum class ProbeSound : uint8_t { Tone, Sweep };

struct ProbeSnapshot {
  ProbePhase phase = ProbePhase::Idle;
  uint32_t version = 0;       // bumps whenever anything below changes
  int devices = 0;            // devices currently enumerated (a hub counts)
  bool sawAudio = false;      // some device has an Audio class interface
  bool deviceVolume = false;  // the output's volume control works
  int volumePercent = 0;      // earbud volume, when deviceVolume
  int toneDb = 0;             // test sound level, dBFS
  bool described = false;     // some device was set up and read (even if since unplugged)
  bool enumFailed = false;    // a plugged-in device failed USB setup (enumeration)
  std::string report;         // the full text, also written to the SD card
  std::string raw;            // descriptor bytes in hex, for the SD card file only
  std::string problem;        // why the earbuds could not be opened or played, in plain words
  uint32_t saveRequest = 0;   // the probe waits for the report file before a risky step
};

class UsbAudioProbe {
 public:
  static UsbAudioProbe& instance();

  // Starts host mode once; later calls do nothing. Returns false when host
  // mode cannot run here (the reason is in the report).
  bool start();
  bool started() const;

  // Copies the current state; cheap when version matches `knownVersion`
  // (the report is then left empty).
  void snapshot(ProbeSnapshot& out, uint32_t knownVersion) const;

  // The app wrote /audio-check.txt from a snapshot carrying `saveRequest`.
  void reportSaved(uint32_t saveRequest);

  void play(ProbeSound sound);
  void louder();
  void quieter();

 private:
  UsbAudioProbe() = default;
};

}  // namespace apps::audiocheck
