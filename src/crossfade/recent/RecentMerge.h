#pragma once

// The carousel's order (pure; host-tested in test/crossfade_ui).
//
// Items with a ledger stamp come first, most recent first. Items without one keep their own list's order after
// them, books before audio (a book never opened since this firmware started still sits where CrossPoint's recents
// put it). An item whose key appeared earlier is dropped. booksOnly (Settings > Library > Home carousel) leaves the
// audio out.

#include "RecentItems.h"

namespace cf::recent {

// Writes up to max items to out. Returns the count.
int merge(const Item* books, int bookCount, const Item* audio, int audioCount, bool booksOnly, Item* out, int max);

// The order alone, as indexes: index < bookCount is books[index], else audio[index - bookCount]. Returns the count.
int mergeOrder(const Item* books, int bookCount, const Item* audio, int audioCount, bool booksOnly, int* order,
               int max);

// --- what Home lists (7a) ---
//
// Ten places, the most recently used first, every kind mixed. Audio has one place of each kind below at most, the
// latest used of that kind: six in all. Books have the rest: four, and every audio place not in use (nothing played
// yet: ten books). booksOnly: ten books, no audio. The lists the providers keep can be longer (six stations
// remembered, say); only what Home shows is cut.
constexpr int kHomePlaces = 10;
constexpr int kAudioPlaces = 6;

// The kinds of audio place. Music: an album (also what an artist or a playlist started) and Shuffle Songs' entry;
// the radio: a station chosen by name or as a favourite, and the browsed station (RecentItems.h has the keys).
enum class Place : uint8_t { Album, Shuffle, Station, BrowsedStation, Audiobook, Podcast, None };
Place placeOf(const Item& item);

// One item of each audio place, the latest used (the largest stamp; without stamps, the first in the list), in
// their list's order. Writes up to max items to out. Returns the count (at most kAudioPlaces). The same items come
// out whether it is given one provider's list at a time or all of them, as no two providers give the same place.
int pickAudio(const Item* audio, int audioCount, Item* out, int max);

// Home's list, in merge() order: pickAudio's items, and for the rest of the max places the books that come first
// in merge() order. The cut is made here, before the merge, so books never push audio out.
int homeList(const Item* books, int bookCount, const Item* audio, int audioCount, bool booksOnly, Item* out, int max);

}  // namespace cf::recent
