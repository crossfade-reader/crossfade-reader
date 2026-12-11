// Recent audiobooks and podcast episodes for the Home carousel: a thin adapter over audio::recent (RecentAudio.h),
// which the Audiobooks and Podcasts apps keep up to date. Albums come from MusicRecentProvider.cpp.

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <I18n.h>

#include <cstdio>
#include <cstring>
#include <memory>
#include <new>

#include "RecentItems.h"
#include "RecentLedger.h"
#include "audio/RecentAudio.h"

namespace cf::recent {

namespace {

constexpr int kMost = 6;

// The app's list, on the heap (about 800 bytes an item: over the PSRAM threshold, so not on the internal heap).
std::unique_ptr<audio::recent::Item[]> fetch(const audio::recent::Kind kind, int& count) {
  // 6p: the cards' grey lines in the UI language ("Гл. 7 · осталось 12 мин"), not English.
  audio::recent::Words words;
  words.duration = {tr(STR_CF_TILE_MIN_FORMAT), tr(STR_CF_TILE_HOURS_FORMAT), tr(STR_AUDIO_LEFT_FORMAT)};
  words.chapter = tr(STR_AUDIO_CHAPTER_SHORT_FORMAT);
  words.played = tr(STR_PODCAST_PLAYED);
  audio::recent::setWords(words);
  std::unique_ptr<audio::recent::Item[]> buf(new (std::nothrow) audio::recent::Item[kMost]);
  count = buf ? audio::recent::list(buf.get(), kMost, kind) : 0;
  return buf;
}

class ListenProvider final : public AudioProvider {
 public:
  ListenProvider(const Kind kind, const audio::recent::Kind from) : kind_(kind), from_(from) {}
  Kind kind() const override { return kind_; }
  bool available() const override { return true; }
  int list(Item* out, const int max) override {
    int n = 0;
    auto src = fetch(from_, n);
    int made = 0;
    for (int i = 0; i < n && made < max; i++) {
      const audio::recent::Item& a = src[i];
      if (!a.path[0]) continue;
      // Podcasts: one entry a show, its episode played last (the list is newest first).
      if (kind_ == Kind::Episode) {
        bool sameShow = false;
        for (int k = 0; k < i && !sameShow; k++) {
          sameShow = src[k].path[0] && (a.folder[0] ? strcmp(src[k].folder, a.folder) == 0 : strcmp(src[k].by, a.by) == 0);
        }
        if (sameShow) continue;
      }
      Item& item = out[made++];
      item = Item{};
      item.kind = kind_;
      snprintf(item.key, sizeof(item.key), "%s", a.path);
      snprintf(item.resumeRef, sizeof(item.resumeRef), "%s", a.path);
      snprintf(item.title, sizeof(item.title), "%s", a.title);
      if (a.by[0] && a.subtitle[0]) {
        snprintf(item.subtitle, sizeof(item.subtitle), "%s \xC2\xB7 %s", a.by, a.subtitle);
      } else {
        snprintf(item.subtitle, sizeof(item.subtitle), "%s", a.by[0] ? a.by : a.subtitle);
      }
      snprintf(item.cover.path, sizeof(item.cover.path), "%s", a.cover.path);
      item.cover.offset = a.cover.offset;
      item.cover.length = a.cover.length;
      item.cover.type = static_cast<uint8_t>(a.cover.type);
      // The carousel's order across books and audio is the ledger's: what is open in the player now counts as used.
      if (a.current) ledger().touch(item.key);
      item.stamp = ledger().stampOf(item.key);
    }
    return made;
  }
  bool resume(const Item& item) override {
    int n = 0;
    auto src = fetch(from_, n);
    for (int i = 0; i < n; i++) {
      if (strcmp(src[i].path, item.resumeRef) == 0) {
        ledger().touch(item.key);
        return audio::recent::resume(src[i]);
      }
    }
    return false;
  }

 private:
  Kind kind_;
  audio::recent::Kind from_;
};

ListenProvider audiobooks(Kind::Audiobook, audio::recent::Kind::Audiobook);
ListenProvider podcasts(Kind::Episode, audio::recent::Kind::Podcast);

const bool registered = [] {
  addProvider(&audiobooks);
  addProvider(&podcasts);
  return true;
}();

}  // namespace

}  // namespace cf::recent

#endif  // CROSSFADE_AUDIO
