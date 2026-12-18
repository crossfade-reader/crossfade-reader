#include "RecentMerge.h"

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO || defined(CF_HOST_TEST)

#include <cstdint>
#include <cstring>

namespace cf::recent {

namespace {

constexpr int kMaxOrder = 64;

const Item& at(const Item* books, const int bookCount, const Item* audio, const int i) {
  return i < bookCount ? books[i] : audio[i - bookCount];
}

// The merge's order over `total` items reached through item(i) (books first, then audio, in index order).
template <class ItemAt>
int orderOf(const ItemAt& item, const int total, int* order, const int max) {
  int n = 0;
  // Pass 1: every stamped item, largest stamp first (stable: equal stamps keep list order, books first).
  // Selection by repeated scan: the lists hold a few dozen items at most.
  uint32_t ceiling = UINT32_MAX;
  bool ceilingOpen = true;  // the first round takes stamps <= UINT32_MAX
  while (n < max) {
    uint32_t best = 0;
    for (int i = 0; i < total; ++i) {
      const uint32_t s = item(i).stamp;
      if (s == 0) continue;
      if (ceilingOpen ? s > ceiling : s >= ceiling) continue;
      if (s > best) best = s;
    }
    if (best == 0) break;
    for (int i = 0; i < total && n < max; ++i) {
      const Item& it = item(i);
      if (it.stamp != best) continue;
      bool dup = false;
      for (int j = 0; j < n && !dup; ++j) dup = strcmp(item(order[j]).key, it.key) == 0;
      if (!dup) order[n++] = i;
    }
    ceiling = best;
    ceilingOpen = false;
  }
  // Pass 2: the unstamped ones in list order, books first.
  for (int i = 0; i < total && n < max; ++i) {
    const Item& it = item(i);
    if (it.stamp != 0) continue;
    bool dup = false;
    for (int j = 0; j < n && !dup; ++j) dup = strcmp(item(order[j]).key, it.key) == 0;
    if (!dup) order[n++] = i;
  }
  return n;
}

// pickAudio's choice as indexes into audio, in list order.
int pickAudioOrder(const Item* audio, const int audioCount, int* order, const int max) {
  int best[kAudioPlaces];
  for (int& b : best) b = -1;
  for (int i = 0; i < audioCount; ++i) {
    const int p = static_cast<int>(placeOf(audio[i]));
    if (p >= kAudioPlaces) continue;
    // The latest used: a larger stamp wins; on equal stamps (none known, say) the first in the list stays.
    if (best[p] < 0 || audio[i].stamp > audio[best[p]].stamp) best[p] = i;
  }
  int n = 0;
  for (int i = 0; i < audioCount && n < max; ++i) {
    for (const int b : best) {
      if (b == i) {
        order[n++] = i;
        break;
      }
    }
  }
  return n;
}

}  // namespace

int mergeOrder(const Item* books, int bookCount, const Item* audio, int audioCount, const bool booksOnly, int* order,
               const int max) {
  if (bookCount < 0) bookCount = 0;
  if (audioCount < 0 || booksOnly) audioCount = 0;
  return orderOf([&](const int i) -> const Item& { return at(books, bookCount, audio, i); }, bookCount + audioCount,
                 order, max);
}

int merge(const Item* books, const int bookCount, const Item* audio, const int audioCount, const bool booksOnly,
          Item* out, const int max) {
  int order[kMaxOrder];
  const int n = mergeOrder(books, bookCount, audio, audioCount, booksOnly, order, max < kMaxOrder ? max : kMaxOrder);
  for (int i = 0; i < n; ++i) out[i] = at(books, bookCount > 0 ? bookCount : 0, audio, order[i]);
  return n;
}

Place placeOf(const Item& item) {
  switch (item.kind) {
    case Kind::Audiobook:
      return Place::Audiobook;
    case Kind::Episode:
      return Place::Podcast;
    case Kind::Album:
      if (strcmp(item.key, kRadioBrowseKey) == 0) return Place::BrowsedStation;
      if (isStation(item)) return Place::Station;
      if (strcmp(item.key, kShuffleKey) == 0) return Place::Shuffle;
      return Place::Album;
    case Kind::Book:
    default:
      return Place::None;
  }
}

int pickAudio(const Item* audio, const int audioCount, Item* out, const int max) {
  int order[kAudioPlaces];
  const int n = pickAudioOrder(audio, audioCount, order, max < kAudioPlaces ? max : kAudioPlaces);
  for (int i = 0; i < n; ++i) out[i] = audio[order[i]];
  return n;
}

int homeList(const Item* books, int bookCount, const Item* audio, int audioCount, const bool booksOnly, Item* out,
             int max) {
  if (bookCount < 0) bookCount = 0;
  if (audioCount < 0 || booksOnly) audioCount = 0;
  if (max > kMaxOrder) max = kMaxOrder;
  if (max <= 0) return 0;
  // The chosen items by address: the books first, then the audio (merge()'s order puts books first on equal
  // stamps). Nothing is copied until the end (an Item is about 1 KB).
  const Item* chosen[kMaxOrder];
  int audioOrder[kAudioPlaces];
  const int na = pickAudioOrder(audio, audioCount, audioOrder, max < kAudioPlaces ? max : kAudioPlaces);
  // The books for the places audio leaves: the ones merge() would put first.
  int bookOrder[kMaxOrder];
  const int nb = mergeOrder(books, bookCount, nullptr, 0, true, bookOrder, max - na);
  int n = 0;
  for (int i = 0; i < nb; ++i) chosen[n++] = &books[bookOrder[i]];
  for (int i = 0; i < na; ++i) chosen[n++] = &audio[audioOrder[i]];
  // Both together in merge() order; n <= max, so nothing more is cut.
  int order[kMaxOrder];
  const int count = orderOf([&](const int i) -> const Item& { return *chosen[i]; }, n, order, max);
  for (int i = 0; i < count; ++i) out[i] = *chosen[order[i]];
  return count;
}

}  // namespace cf::recent

#endif  // CROSSFADE_AUDIO || CF_HOST_TEST
