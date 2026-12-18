#pragma once

// Recent items for the CrossFade Home carousel: books (CrossPoint's recent books) next to what was played lately in
// the audio apps (albums and radio stations, audiobooks, podcast episodes).
//
// Each audio app supplies its items through an AudioProvider registered at start (addProvider, from a static
// initialiser as AudioApps.cpp registers its service). Home asks every provider when it opens, merges the lists with
// the books (RecentMerge.h) and calls the provider's resume() when the centre cover is tapped.
//
// Order across books and audio comes from the recent ledger (RecentLedger.h): a counter stamped on an item when it
// is used. A provider fills Item::stamp from ledger().stampOf(key) and calls ledger().touch(key) when its item
// starts playing.
//
// Plain data, no firmware types: the merge and the host tests use it as it is.

#include <cstdint>
#include <cstring>

namespace cf::recent {

enum class Kind : uint8_t { Book, Album, Audiobook, Episode };

// The Music app's provider gives every entry as an Album. Most are albums ("album\x1fartist": an album, artist or
// playlist picked in the Music app adds the album of the song it started on); these keys are its other entries.
// Shuffle Songs' one entry:
constexpr char kShuffleKey[] = "\x01shuffle-songs";
// 7a-5, the radio: a station looked for by name or kept as a favourite is "\x02radio:" and its id; the one entry of
// the station last chosen from a list to look around in (Popular, a genre, a country) is kRadioBrowseKey.
constexpr char kRadioKeyStart[] = "\x02radio";
constexpr char kRadioBrowseKey[] = "\x02radio-browse";

// The picture: a book's thumbnail BMP template (the firmware's "[HEIGHT]" form), or an audio picture (the fields of
// audio::CoverRef: a whole image file when length is 0, else `length` bytes at `offset` inside an audio file).
struct Cover {
  char path[256] = {};
  uint64_t offset = 0;
  uint32_t length = 0;
  uint8_t type = 0;  // audio::CoverType (0 = none); unused for books
};

struct Item {
  Kind kind = Kind::Book;
  char key[256] = {};       // identity: the book or audiobook path, "album\x1fartist", an episode's file or guid
  char title[96] = {};      // the line under the carousel
  char subtitle[96] = {};   // the grey line: "Patti Smith · 34%", "Artist", "Chapter 3 · 12 min left"
  char resumeRef[256] = {};  // what resume() needs (a track path for an album); provider-owned
  Cover cover;
  uint32_t stamp = 0;  // ledger order, larger = used more recently; 0 = not known (after every known one)
};

// A radio station (either kind of station entry): Home draws the radio sign for one without a logo.
inline bool isStation(const Item& item) {
  return item.kind == Kind::Album && strncmp(item.key, kRadioKeyStart, sizeof(kRadioKeyStart) - 1) == 0;
}

// A source of recent audio items. Calls come from the main task.
class AudioProvider {
 public:
  virtual ~AudioProvider() = default;
  virtual Kind kind() const = 0;
  // False while the app is not in this build or the device cannot play (its items are left out).
  virtual bool available() const { return true; }
  // Up to max items, most recent first. Home calls it when it opens; a short SD read is fine.
  virtual int list(Item* out, int max) = 0;
  // Carry on with the item: continue playback where it was and open the app's player, or start it. True when the
  // request was taken (Home then leaves to the app's screen or stays, as resume() decided).
  virtual bool resume(const Item& item) = 0;
};

// Up to kMaxProviders, registered before main() runs. False when full.
constexpr int kMaxProviders = 4;
bool addProvider(AudioProvider* provider);
int providerCount();
AudioProvider* provider(int index);
// The provider of this kind, or nullptr.
AudioProvider* providerFor(Kind kind);

}  // namespace cf::recent
