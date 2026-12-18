#pragma once

// 7a: internet radio inside Music. The station directory is Radio Browser (a free public one, plain http); the
// stream goes to the earbuds beside Wi-Fi with the 6t sharing set-up. Built with the radio's feature set
// (CF_DEV_TOOLS, audio/AudioConfig.h): the development envs and, since 1.0.1, the audio readers' release envs.

#include <cstddef>
#include <cstdint>

#include "audio/AudioConfig.h"

#ifndef CF_DEV_TOOLS
#define CF_DEV_TOOLS 0
#endif
#if defined(SIMULATOR)
#define CF_RADIO 0
#define CF_RADIO_SIM (CROSSFADE_AUDIO)
#elif CROSSFADE_AUDIO && CROSSFADE_AUDIO_LE && CF_DEV_TOOLS
#define CF_RADIO 1
#define CF_RADIO_SIM 0
#else
#define CF_RADIO 0
#define CF_RADIO_SIM 0
#endif

namespace radio {

struct Station {
  char id[40] = {};     // the directory's id for it
  char name[72] = {};
  char url[300] = {};   // the stream, plain http
  char logo[220] = {};  // its picture's address, or ""
  char tags[48] = {};   // "jazz" (the first of its tags)
  char country[40] = {};
  char codec[8] = {};   // "MP3", "AAC", "AAC+"
  uint16_t bitrate = 0;
  bool hls = false;
};

// A genre or a country to list stations of.
struct Named {
  char name[48] = {};
  char key[40] = {};  // the tag, or the country's two letters
};

constexpr int kMaxList = 60;
constexpr int kMaxFavourites = 40;
constexpr int kMaxNamed = 80;

// A list of stations in memory that is not the small internal heap (PSRAM on the device).
class StationList {
 public:
  ~StationList();
  StationList() = default;
  StationList(const StationList&) = delete;
  StationList& operator=(const StationList&) = delete;
  bool reserve(int cap);
  void clear() { count_ = 0; }
  int count() const { return count_; }
  const Station& at(const int i) const { return items_[i]; }
  Station& at(const int i) { return items_[i]; }
  bool add(const Station& s);
  void removeAt(int i);

 private:
  Station* items_ = nullptr;
  int cap_ = 0;
  int count_ = 0;
};

class NamedList {
 public:
  ~NamedList();
  NamedList() = default;
  NamedList(const NamedList&) = delete;
  NamedList& operator=(const NamedList&) = delete;
  bool reserve(int cap);
  void clear() { count_ = 0; }
  int count() const { return count_; }
  const Named& at(const int i) const { return items_[i]; }
  bool add(const Named& n);

 private:
  Named* items_ = nullptr;
  int cap_ = 0;
  int count_ = 0;
};

// Memory for the lists and buffers: PSRAM first on the device.
void* bigAlloc(size_t bytes);
void bigFree(void* p);

// "Jazz · France" from a station's first tag and its country.
void stationLine(const Station& s, char* out, size_t cap);

}  // namespace radio
