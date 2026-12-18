#pragma once

#include "RadioTypes.h"

// The radio service: the station lists, the favourites, and the station that plays. One instance; main task only.
// On the device it owns Wi-Fi while it is used (joined beside the earbud link, off again a few minutes after the
// last use) and reads the station's stream into the engine's byte source on a task of its own (RadioDevice.cpp);
// loop() joins Wi-Fi and drives the player from what it reads. The simulator has a stand-in
// with made-up lists and no network or sound, so the screens can be drawn.
namespace radio {

enum class Phase : uint8_t { Idle, Connecting, Buffering, Live, Failed };

class Service {
 public:
  static Service& get();
  // This build has radio (a private device build, or the simulator's stand-in).
  static bool available();

  // Main loop, every pass.
  void loop();

  // --- The directory. These wait for the network (a join can take 15 s): call from a tick after the screen has
  // shown that it is busy. False: lastError() says why in a few words.
  bool popular(StationList& out);
  bool byGenre(const char* tag, StationList& out);
  bool byCountry(const char* code, StationList& out);
  bool search(const char* text, StationList& out);
  bool countries(NamedList& out);
  const char* lastError() const { return error_; }
  // The built-in genres (no network).
  static int genreCount();
  static const Named& genre(int i);

  // --- Favourites (on the card) ---
  int favouriteCount();
  const Station& favourite(int i);
  int favouriteIndex(const Station& s);  // -1: not one
  void toggleFavourite(const Station& s);

  // --- Playing ---
  // Plays the station: the player's source becomes Radio at once; the join (loop()), the logo and the stream follow.
  // from: the list it was chosen in (Forward and Back step through it); nullptr: the favourites.
  // browsed: chosen from a list to look around in (Popular, a genre, a country), not looked for by name or kept as
  // a favourite. Home's recently played keeps one entry for all browsed stations and one each for the others.
  void play(const Station& s, const StationList* from = nullptr, bool browsed = false);
  bool browsed() const { return browsed_; }
  // The station loaded in the player (nullptr: none since start-up).
  const Station* current() const { return hasCurrent_ ? &current_ : nullptr; }
  Phase phase() const { return phase_; }
  // A radio screen is open: Wi-Fi, once on, is kept for a few minutes after the last call.
  void browsing();

 private:
  Service() = default;
  void loadFavourites();
  void saveFavourites();
  void tellPlayer();  // the station's name, song, logo and favourite mark to the player
  void startStation(const Station& s);
  const StationList& around();              // the list Forward and Back step through
  void place(int& index, int& count);       // the station's place in it (count 0: not in it)
  void setError(const char* what);
  void hookStart();
  void hookStop();
  void hookSkip(int direction);
  void postLogosAhead();  // 7a-13
  friend struct ServiceHooks;

  StationList favourites_;
  StationList context_;          // 7a-2: the list the station was chosen in, when not the favourites
  bool contextFavourites_ = true;
  bool browsed_ = false;
  bool favouritesLoaded_ = false;
  Station current_;
  bool hasCurrent_ = false;
  Phase phase_ = Phase::Idle;
  char error_[64] = {};
  char song_[160] = {};
};

// 7a-13: the stations in Home's recently played, the latest first, added to `out` (src/crossfade/recent: their
// logos are fetched ahead of time with the Favorites').
void recentStations(StationList& out);

}  // namespace radio
