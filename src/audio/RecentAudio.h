#pragma once

#include <cstddef>
#include <cstdint>

#include "BookLibrary.h"  // CoverRef
#include "ListenRules.h"  // DurationWords

// Recent listening, for Home: the last few albums, audiobooks and podcast episodes, newest first, each with what a
// card shows (title, a subtitle line, who made it, its cover) and a way to go on with it. The player records each
// start, pause, stop and end (in /.crosspoint/apps/audio/recent.bin); what plays now is read live from the player.
// Main task only. CROSSFADE_AUDIO builds only.
//
// A Home provider can be a thin adapter:
//   audio::recent::Item items[3];
//   const int n = audio::recent::list(items, 3);
//   ... items[i].title, items[i].subtitle, items[i].cover (draw it with apps::audioui::cover() at any size) ...
//   on a tap: audio::recent::open(items[i], /*resumeFirst=*/true);
namespace audio::recent {

enum class Kind : uint8_t { None = 0, Album = 1, Audiobook = 2, Podcast = 3 };

struct Item {
  Kind kind = Kind::None;
  bool current = false;  // the player has it open now (playing or paused)
  bool playing = false;  // and sound is going out
  char title[96] = {};   // album, book or episode title
  // "Ch. 7 · 3 h 10 min left" (audiobook), "12 min left" (episode), "Track 4 of 12" (album).
  char subtitle[96] = {};
  char by[96] = {};    // artist, author or show
  CoverRef cover;      // invalid: no picture (draw a placeholder)
  uint32_t order = 0;  // larger = more recent
  // What resume() needs; a provider does not read these.
  char path[256] = {};    // the book, the episode's audio file, or the song
  char folder[64] = {};   // podcasts: the show's folder
  uint32_t id = 0;        // podcasts: the episode
  int64_t published = 0;  // podcasts
  uint32_t positionMs = 0;
  uint32_t durationMs = 0;
  uint16_t trackNo = 0;
  uint16_t trackCount = 0;
};

constexpr int kMaxItems = 6;

// Up to `max` items, newest first, at most one per album, book or episode; kind None: every kind.
int list(Item* out, int max, Kind kind = Kind::None);
// Plays the item again where it was left (the book's saved place, the episode's, the album's song and position).
// True when it started. Opens nothing: see open().
bool resume(const Item& item);
// The app that shows it: "music", "audiobooks" or "podcasts".
const char* appId(Kind kind);
// Opens that app on its player screen in place of the current one (from Home); resumeFirst: resume() it first.
// (AudioApps.cpp; device builds.)
void open(const Item& item, bool resumeFirst);

// The player, after a start, pause, stop or end: records what it has open.
void noteFromPlayer();

// The words the subtitle lines are written in: English until a caller sets its language's (6p: Home's providers set
// the UI language's before they list, so a Russian card no longer reads "Ch. 7 · 12 min left").
struct Words {
  rules::DurationWords duration;
  const char* chapter = "Ch. %d";
  const char* played = "Played";
};
void setWords(const Words& words);

// Pure parts, host-tested: the subtitle lines.
void bookSubtitle(int chapterIndex, uint32_t leftMs, char* out, size_t cap);
void episodeSubtitle(uint32_t positionMs, uint32_t durationMs, bool played, char* out, size_t cap);
void albumSubtitle(int trackNo, int trackCount, char* out, size_t cap);

}  // namespace audio::recent
