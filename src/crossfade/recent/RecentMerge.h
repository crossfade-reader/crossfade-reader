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

}  // namespace cf::recent
