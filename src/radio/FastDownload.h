#pragma once

#include "DownloadRules.h"

// 7a-18: a download's fast mode (DownloadRules.h): which settings its connection gets now, and Bluetooth turned off
// for it when the user asks ("Download faster · disconnects Bluetooth"). Product code of the radio's builds (CF_RADIO);
// the simulator has a stand-in (CF_RADIO_SIM: SIM_BLUETOOTH=1 starts it with Bluetooth on); other builds have no
// downloads and say Bluetooth is off. The console's switches for measuring it are radio/FastWifiTest.h.
namespace radio::fast {

// Bluetooth is on: its controller is enabled (the earbud link's or the page turner's), or the earbud link holds or
// wants the radio. Any task.
bool bluetoothOn();
// 7a-19: Bluetooth's controller is enabled (the earbud link's or the page turner's). Any task.
bool controllerOn();
// The settings a download's connection gets now (dl::modeFor()). Any task.
dl::Mode modeNow();
// Bluetooth off the way Settings > Audio's Disconnect turns it off (leaudio::off(): the earbuds are let go, the stack
// and the controller stop, in a second or so, on the earbud link's own task). Main task. Never blocks.
void bluetoothOff();

// While one lives, the connections this task opens are a download's in `mode`. Fast: Wi-Fi's power saving is off, and
// lwIP gives each connection opened meanwhile a 64 KB window and a 64-segment receive mailbox (the wraps in
// FastDownload.cpp); at the end the power saving goes back to the radio's usual. Beside Bluetooth: nothing changes.
// One at a time (the radio's network is taken under its lease, RadioDevice.cpp fetchStream()).
class Scope {
 public:
  explicit Scope(dl::Mode mode);
  ~Scope();
  Scope(const Scope&) = delete;
  Scope& operator=(const Scope&) = delete;

 private:
  bool fast_ = false;
};

// The radio's join has just joined (RadioDevice.cpp join()): the power saving the open scope wants, else the usual.
void applyPowerSaving();

}  // namespace radio::fast
