#include "RecentMerge.h"

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO || defined(CF_HOST_TEST)

#include <cstdint>
#include <cstring>

namespace cf::recent {

namespace {

const Item& at(const Item* books, const int bookCount, const Item* audio, const int i) {
  return i < bookCount ? books[i] : audio[i - bookCount];
}

}  // namespace

int mergeOrder(const Item* books, int bookCount, const Item* audio, int audioCount, const bool booksOnly, int* order,
               const int max) {
  if (bookCount < 0) bookCount = 0;
  if (audioCount < 0 || booksOnly) audioCount = 0;
  const int total = bookCount + audioCount;
  int n = 0;
  // Pass 1: every stamped item, largest stamp first (stable: equal stamps keep list order, books first).
  // Selection by repeated scan: the lists hold a few dozen items at most.
  uint32_t ceiling = UINT32_MAX;
  bool ceilingOpen = true;  // the first round takes stamps <= UINT32_MAX
  while (n < max) {
    uint32_t best = 0;
    for (int i = 0; i < total; ++i) {
      const uint32_t s = at(books, bookCount, audio, i).stamp;
      if (s == 0) continue;
      if (ceilingOpen ? s > ceiling : s >= ceiling) continue;
      if (s > best) best = s;
    }
    if (best == 0) break;
    for (int i = 0; i < total && n < max; ++i) {
      const Item& item = at(books, bookCount, audio, i);
      if (item.stamp != best) continue;
      bool dup = false;
      for (int j = 0; j < n && !dup; ++j) dup = strcmp(at(books, bookCount, audio, order[j]).key, item.key) == 0;
      if (!dup) order[n++] = i;
    }
    ceiling = best;
    ceilingOpen = false;
  }
  // Pass 2: the unstamped ones in list order, books first.
  for (int i = 0; i < total && n < max; ++i) {
    const Item& item = at(books, bookCount, audio, i);
    if (item.stamp != 0) continue;
    bool dup = false;
    for (int j = 0; j < n && !dup; ++j) dup = strcmp(at(books, bookCount, audio, order[j]).key, item.key) == 0;
    if (!dup) order[n++] = i;
  }
  return n;
}

int merge(const Item* books, const int bookCount, const Item* audio, const int audioCount, const bool booksOnly,
          Item* out, const int max) {
  constexpr int kMaxOrder = 64;
  int order[kMaxOrder];
  const int n = mergeOrder(books, bookCount, audio, audioCount, booksOnly, order, max < kMaxOrder ? max : kMaxOrder);
  for (int i = 0; i < n; ++i) out[i] = at(books, bookCount > 0 ? bookCount : 0, audio, order[i]);
  return n;
}

}  // namespace cf::recent

#endif  // CROSSFADE_AUDIO || CF_HOST_TEST
