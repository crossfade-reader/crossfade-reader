#pragma once

// Firmware updates by way of the SD card, the app's half (CardUpdatePlan.h says how the whole works): the image is
// staged on the card and checked, the installer is put in the factory slot when it is not there, the job is written,
// and the next boot is handed to the installer. Compiled in where the firmware env carries an installer
// (CF_CARD_INSTALLER, set by scripts/card_installer.py). Main task only.

#include <cstddef>
#include <cstdint>
#include <string>

#include "CardUpdatePlan.h"

namespace cardupdate {

enum class Error : uint8_t {
  None,
  NoCard,       // the card is not mounted
  NoSpace,      // not enough free space on the card for the image
  CardWrite,    // writing the card, or reading it back, failed
  Download,     // the download (or the release's checksum list) did not come
  NoSums,       // the release has a checksum list that does not name the image
  Sha256,       // the image is not the one its checksum names
  Image,        // not a whole ESP32 app image
  WrongDevice,  // built for another chip or reader
  TooLarge,     // larger than the app slot
  Installer,    // the installer could not be put in the factory slot
  BootSelect,   // the boot selection could not be erased
  NotPossible,  // this build or reader cannot update by way of the card
};

inline const char* errorName(const Error e) {
  switch (e) {
    case Error::None:
      return "none";
    case Error::NoCard:
      return "no-card";
    case Error::NoSpace:
      return "no-space";
    case Error::CardWrite:
      return "card-write";
    case Error::Download:
      return "download";
    case Error::NoSums:
      return "not-in-sums";
    case Error::Sha256:
      return "sha256";
    case Error::Image:
      return "image";
    case Error::WrongDevice:
      return "wrong-device";
    case Error::TooLarge:
      return "too-large";
    case Error::Installer:
      return "installer";
    case Error::BootSelect:
      return "boot-select";
    case Error::NotPossible:
      return "not-possible";
  }
  return "?";
}

// Where the image comes from.
struct Source {
  std::string url;       // downloaded from here ...
  std::string cardPath;  // ... or copied from this file on the card
  size_t size = 0;       // the size the release gives (0: not known)
  bool haveSha = false;  // sha is what the release's checksum list (or the console) says the image is
  uint8_t sha[kShaLen] = {};
  std::string version;  // for the job and the logs
};

enum class Phase : uint8_t {
  Download,   // the image comes in (or is copied from the card)
  Verify,     // it is read back from the card
  Installer,  // the installer is written to the factory slot
};

struct ProgressSink {
  void* ctx = nullptr;
  void (*fn)(void* ctx, Phase phase, size_t done, size_t total) = nullptr;
};

#if CF_CARD_INSTALLER
// This reader runs from its one app slot, has a factory slot, and this build's installer fits it.
bool possible();
// Everything up to the restart: stage the image and check it twice (while it comes in, then read back from the
// card), put the installer in the factory slot unless it is there already, write the job. Writing the installer
// replaces whatever the factory slot held; on the Picco the first time that is the vendor's own recovery program
// ("safeboot"), and only a backup and a computer bring it back.
Error prepare(const Source& source, const ProgressSink& progress);
// After prepare() and the last screen: erases the boot selection, so the bootloader starts the installer. The caller
// restarts next.
Error handOver();
// A prepare() that will not be handed over: the folder is cleared.
void abandon();
// At start-up, with the card mounted: what the installer left, logged; the folder is cleared.
BootReport takeBootReport();
#else
#if defined(SIMULATOR)
// The simulator has no installer: false, unless CF_SIM_UPDATE_ROW=1 asks for the update row in Settings for pictures
// (sim/host/src/simulator_ota.cpp). Nothing in the simulator installs.
bool possible();
#else
inline bool possible() { return false; }
#endif
inline Error prepare(const Source&, const ProgressSink&) { return Error::NotPossible; }
inline Error handOver() { return Error::NotPossible; }
inline void abandon() {}
inline BootReport takeBootReport() { return {}; }
#endif

}  // namespace cardupdate
