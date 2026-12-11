#include "AudioConfig.h"

#if CROSSFADE_AUDIO

#include <HalStorage.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <vector>

#include "AudioPlayer.h"
#include "ListenRules.h"
#include "MusicLibrary.h"
#include "RecentAudio.h"
#include "apps/AppStorage.h"

namespace audio::recent {

namespace {

constexpr uint32_t kMagic = 0x31434552;  // "REC1"

Words g_words;  // setWords()

struct RecentFile {
  uint32_t magic = kMagic;
  uint32_t counter = 0;
  Item items[kMaxItems];
};

// Heap (PSRAM on the device: over the 4 KB line), for the length of one call.
RecentFile* loadFile() {
  auto* f = static_cast<RecentFile*>(malloc(sizeof(RecentFile)));
  if (!f) return nullptr;
  new (f) RecentFile();
  if (!apps::storage::load("audio", "recent.bin", f, sizeof(RecentFile)) || f->magic != kMagic) {
    new (f) RecentFile();
  }
  for (Item& it : f->items) {
    it.title[sizeof(it.title) - 1] = '\0';
    it.subtitle[sizeof(it.subtitle) - 1] = '\0';
    it.by[sizeof(it.by) - 1] = '\0';
    it.path[sizeof(it.path) - 1] = '\0';
    it.folder[sizeof(it.folder) - 1] = '\0';
    it.cover.path[sizeof(it.cover.path) - 1] = '\0';
    it.current = false;
    it.playing = false;
  }
  return f;
}

bool sameThing(const Item& a, const Item& b) {
  if (a.kind != b.kind || a.kind == Kind::None) return false;
  switch (a.kind) {
    case Kind::Audiobook:
      return strcmp(a.path, b.path) == 0;
    case Kind::Podcast:
      return a.id == b.id && strcmp(a.folder, b.folder) == 0;
    case Kind::Album:
      return strcmp(a.title, b.title) == 0 && strcmp(a.by, b.by) == 0;
    case Kind::None:
      break;
  }
  return false;
}

void copy(char* out, const size_t cap, const char* s) { snprintf(out, cap, "%s", s ? s : ""); }

// What the player has open, as an item (false: nothing worth keeping).
bool fromPlayer(Item& it) {
  NowPlaying np;
  Player::get().snapshot(np);
  it = Item{};
  if (np.source == Source::Book) {
    it.kind = Kind::Audiobook;
    copy(it.title, sizeof(it.title), np.title);
    copy(it.by, sizeof(it.by), np.artist);
    copy(it.path, sizeof(it.path), np.bookPath);
    it.positionMs = np.bookPositionMs;
    it.durationMs = np.bookDurationMs;
    const uint16_t speed = static_cast<uint16_t>(np.speed * 100.0f + 0.5f);
    bookSubtitle(np.index, rules::listeningLeftMs(np.bookPositionMs, np.bookDurationMs, speed), it.subtitle,
                 sizeof(it.subtitle));
  } else if (np.source == Source::Podcast) {
    it.kind = Kind::Podcast;
    copy(it.title, sizeof(it.title), np.title);
    copy(it.by, sizeof(it.by), np.artist);
    copy(it.path, sizeof(it.path), np.bookPath);
    copy(it.folder, sizeof(it.folder), np.podcastFolder);
    it.id = np.episodeId;
    it.published = np.published;
    it.positionMs = np.positionMs;
    it.durationMs = np.durationMs;
    episodeSubtitle(np.positionMs, np.durationMs, np.played, it.subtitle, sizeof(it.subtitle));
  } else if (np.source == Source::Music) {
    it.kind = Kind::Album;
    copy(it.title, sizeof(it.title), np.album[0] ? np.album : np.title);
    copy(it.by, sizeof(it.by), np.artist);
    copy(it.path, sizeof(it.path), np.bookPath);
    it.positionMs = np.positionMs;
    it.durationMs = np.durationMs;
    it.trackNo = static_cast<uint16_t>(np.index + 1);
    it.trackCount = static_cast<uint16_t>(np.count);
    albumSubtitle(np.index + 1, np.count, it.subtitle, sizeof(it.subtitle));
  } else {
    return false;
  }
  it.cover = np.cover;
  it.current = true;
  it.playing = np.state == PlayState::Playing;
  return it.path[0] != '\0';
}

}  // namespace

void setWords(const Words& words) { g_words = words; }

void bookSubtitle(const int chapterIndex, const uint32_t leftMs, char* out, const size_t cap) {
  char left[64];
  rules::timeLeftLabel(leftMs, left, sizeof(left), g_words.duration);
  char chapter[32];
  snprintf(chapter, sizeof(chapter), g_words.chapter, chapterIndex + 1);
  if (left[0]) {
    snprintf(out, cap, "%s \xC2\xB7 %s", chapter, left);
  } else {
    snprintf(out, cap, "%s", chapter);
  }
}

void episodeSubtitle(const uint32_t positionMs, const uint32_t durationMs, const bool played, char* out,
                     const size_t cap) {
  if (played) {
    snprintf(out, cap, "%s", g_words.played);
    return;
  }
  if (durationMs == 0) {
    if (cap) out[0] = '\0';
    return;
  }
  rules::timeLeftLabel(positionMs < durationMs ? durationMs - positionMs : 0, out, cap, g_words.duration);
}

void albumSubtitle(const int trackNo, const int trackCount, char* out, const size_t cap) {
  if (trackCount > 0) {
    snprintf(out, cap, "Track %d of %d", trackNo, trackCount);
  } else {
    snprintf(out, cap, "Track %d", trackNo);
  }
}

void noteFromPlayer() {
  Item now;
  if (!fromPlayer(now)) return;
  RecentFile* f = loadFile();
  if (!f) return;
  now.current = false;
  now.playing = false;
  now.order = ++f->counter;
  // The same album, book or episode moves to the front; the oldest goes when the list is full.
  int at = -1;
  for (int i = 0; i < kMaxItems; i++) {
    if (sameThing(f->items[i], now)) at = i;
  }
  if (at < 0) {
    at = 0;
    for (int i = 1; i < kMaxItems; i++) {
      if (f->items[i].kind == Kind::None) {
        at = i;
        break;
      }
      if (f->items[at].kind != Kind::None && f->items[i].order < f->items[at].order) at = i;
    }
    if (f->items[0].kind == Kind::None) at = 0;
  }
  f->items[at] = now;
  apps::storage::save("audio", "recent.bin", f, sizeof(RecentFile));
  free(f);
}

int list(Item* out, const int max, const Kind kind) {
  RecentFile* f = loadFile();
  if (!f) return 0;
  // What plays now is read live (its place, its subtitle) and marked current.
  Item live;
  if (fromPlayer(live) && live.current) {
    int at = -1;
    for (int i = 0; i < kMaxItems; i++) {
      if (sameThing(f->items[i], live)) at = i;
    }
    if (at < 0) {
      at = 0;
      for (int i = 1; i < kMaxItems; i++) {
        if (f->items[i].order < f->items[at].order) at = i;
      }
    }
    live.order = UINT32_MAX;
    f->items[at] = live;
  }
  std::sort(f->items, f->items + kMaxItems, [](const Item& a, const Item& b) { return a.order > b.order; });
  int n = 0;
  for (int i = 0; i < kMaxItems && n < max; i++) {
    const Item& it = f->items[i];
    if (it.kind == Kind::None || (kind != Kind::None && it.kind != kind)) continue;
    out[n++] = it;
  }
  free(f);
  return n;
}

const char* appId(const Kind kind) {
  switch (kind) {
    case Kind::Album:
      return "music";
    case Kind::Audiobook:
      return "audiobooks";
    case Kind::Podcast:
      return "podcasts";
    case Kind::None:
      break;
  }
  return nullptr;
}

bool resume(const Item& item) {
  Player& p = Player::get();
  switch (item.kind) {
    case Kind::Audiobook:
      return Storage.exists(item.path) && p.playBook(item.path);
    case Kind::Podcast: {
      if (!Storage.exists(item.path)) return false;  // the download was removed
      auto* e = static_cast<EpisodeToPlay*>(malloc(sizeof(EpisodeToPlay)));
      if (!e) return false;
      new (e) EpisodeToPlay();
      copy(e->path, sizeof(e->path), item.path);
      copy(e->title, sizeof(e->title), item.title);
      copy(e->show, sizeof(e->show), item.by);
      copy(e->folder, sizeof(e->folder), item.folder);
      e->published = item.published;
      e->id = item.id;
      e->durationMs = item.durationMs;
      e->cover = item.cover;
      const bool ok = p.playEpisode(*e);
      free(e);
      return ok;
    }
    case Kind::Album: {
      MusicLibrary& lib = MusicLibrary::get();
      if (!lib.isOpen() && !lib.open()) return false;
      IndexReader& idx = lib.index();
      auto* t = static_cast<IndexTrack*>(malloc(sizeof(IndexTrack)));
      if (!t) return false;
      bool started = false;
      IndexAlbum al;
      for (uint32_t a = 0; a < idx.albumCount() && !started; a++) {
        if (!idx.getAlbum(a, al) || strcmp(al.name, item.title) != 0) continue;
        std::vector<uint32_t> ids(al.trackCount);
        ids.resize(static_cast<size_t>(std::max(0, idx.albumTracks(a, ids.data(), static_cast<int>(al.trackCount)))));
        for (size_t k = 0; k < ids.size(); k++) {
          if (!lib.track(ids[k], *t) || strcmp(t->path, item.path) != 0) continue;
          p.playSongs(ids, static_cast<int>(k), false);
          if (item.positionMs > 5000) p.seekInItem(item.positionMs);
          started = true;
          break;
        }
      }
      free(t);
      return started;
    }
    case Kind::None:
      break;
  }
  return false;
}

}  // namespace audio::recent

#endif  // CROSSFADE_AUDIO
