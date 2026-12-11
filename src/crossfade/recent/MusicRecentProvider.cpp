// Recent albums for the Home carousel, from what the Music app plays today: the player's now-playing info
// (audio::Player) and the music index (audio::MusicLibrary). A background tick notices a new album starting and
// remembers it - only what was started on purpose: an album, artist or playlist picked in the Music app adds the
// album of the song it started on, and the songs that follow by themselves add nothing. Shuffle Songs has one
// entry of its own, which shows the latest shuffled song and starts the shuffle again from it. (the last kMaxAlbums, in /.crosspoint/crossfade/music-recent.bin); resume() plays the album again
// from the song that was playing (the player keeps no position inside a song for music), or un-pauses it when it
// is the one loaded.

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <Arduino.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Logging.h>
#include <esp_heap_caps.h>

#include <cstdio>
#include <cstring>
#include <new>
#include <vector>

#include "RecentItems.h"
#include "RecentLedger.h"
#include "audio/AudioDevice.h"
#include "audio/AudioPlayer.h"
#include "audio/CoverArt.h"
#include "audio/MusicLibrary.h"
#include "util/BackgroundService.h"

namespace cf::recent {

namespace {

constexpr const char* kDir = "/.crosspoint/crossfade";
constexpr const char* kPath = "/.crosspoint/crossfade/music-recent.bin";
constexpr uint32_t kFileMagic = 0x31524643;  // "CFR1"
constexpr int kMaxAlbums = 8;
constexpr unsigned long kTickMs = 2000;
constexpr uint32_t kMaxAlbumTracks = 400;

struct AlbumRec {
  char key[160];
  char album[96];
  char artist[64];
  char track[256];  // the song that was playing: the album is found again from it
  Cover cover;
};

// PSRAM: the list (7 KB) and the two large lookups the tick needs (a NowPlaying is about 1 KB, an IndexTrack 700 B).
struct State {
  AlbumRec recs[kMaxAlbums];
  int count = 0;
  bool loaded = false;
  bool dirty = false;
  uint32_t seenVersion = 0;
  uint32_t seenStart = 0;  // audio::Player::songStarts() of the start already recorded
  audio::NowPlaying np;
  audio::IndexTrack track;
};
State* state = nullptr;

State* get() {
  if (state) return state;
  void* mem = heap_caps_calloc(1, sizeof(State), MALLOC_CAP_SPIRAM);
  if (!mem) return nullptr;
  state = new (mem) State();
  return state;
}

void albumKey(const char* album, const char* artist, char* out, const size_t cap) {
  snprintf(out, cap, "%s\x1f%s", album, artist);
}

void load(State& s) {
  if (s.loaded) return;
  s.loaded = true;
  HalFile f;
  if (!Storage.exists(kPath) || !Storage.openFileForRead("CFREC", kPath, f)) return;
  uint32_t header[2] = {0, 0};
  if (f.read(header, sizeof(header)) == sizeof(header) && header[0] == kFileMagic && header[1] <= kMaxAlbums) {
    const int n = static_cast<int>(header[1]);
    if (f.read(s.recs, sizeof(AlbumRec) * n) == static_cast<int>(sizeof(AlbumRec) * n)) s.count = n;
  }
  f.close();
}

void save(State& s) {
  if (!s.dirty) return;
  Storage.mkdir(kDir);
  HalFile f;
  if (!Storage.openFileForWrite("CFREC", kPath, f)) return;
  const uint32_t header[2] = {kFileMagic, static_cast<uint32_t>(s.count)};
  f.write(header, sizeof(header));
  f.write(s.recs, sizeof(AlbumRec) * s.count);
  f.close();
  s.dirty = false;
}

// Shuffle Songs' one entry.
constexpr char kShuffleKey[] = "\x01shuffle-songs";

// An album was started (or, shuffled: the shuffle moved on to this song): put it first.
void remember(State& s, const bool shuffled) {
  const audio::NowPlaying& np = s.np;
  const char* album = shuffled ? np.title : np.album[0] ? np.album : np.title;
  char key[160];
  if (shuffled) {
    snprintf(key, sizeof(key), "%s", kShuffleKey);
  } else {
    albumKey(album, np.artist, key, sizeof(key));
  }
  if (!shuffled && s.count > 0 && strcmp(s.recs[0].key, key) == 0) return;
  int existing = -1;
  for (int i = 0; i < s.count; ++i) {
    if (strcmp(s.recs[i].key, key) == 0) existing = i;
  }
  const int last = existing >= 0 ? existing : (s.count < kMaxAlbums ? s.count++ : kMaxAlbums - 1);
  memmove(&s.recs[1], &s.recs[0], sizeof(AlbumRec) * last);
  // Built in place (an AlbumRec is 850 bytes: not the task stack).
  AlbumRec& rec = s.recs[0];
  memset(&rec, 0, sizeof(rec));
  snprintf(rec.key, sizeof(rec.key), "%s", key);
  snprintf(rec.album, sizeof(rec.album), "%s", album);
  if (shuffled) {
    // "Shuffle · Artist": the grey line says what the entry is.
    snprintf(rec.artist, sizeof(rec.artist), "%s \xC2\xB7 %s", tr(STR_MUSIC_SHUFFLE), np.artist);
  } else {
    snprintf(rec.artist, sizeof(rec.artist), "%s", np.artist);
  }
  const uint32_t id = audio::Player::get().currentTrack();
  if (id != audio::kIndexNone && audio::MusicLibrary::get().track(id, s.track)) {
    snprintf(rec.track, sizeof(rec.track), "%s", s.track.path);
  }
  snprintf(rec.cover.path, sizeof(rec.cover.path), "%s", np.cover.path);
  rec.cover.offset = np.cover.offset;
  rec.cover.length = np.cover.length;
  rec.cover.type = static_cast<uint8_t>(np.cover.type);
  s.dirty = true;
  ledger().touch(key);
}

void tick() {
  static unsigned long lastTick = 0;
  if (millis() - lastTick < kTickMs) return;
  lastTick = millis();
  static const bool supported = audio::deviceSupported();
  if (!supported) return;
  audio::Player& player = audio::Player::get();
  State* s = state;
  if (player.version() != (s ? s->seenVersion : 0) && player.playing()) {
    s = get();
    if (!s) return;
    s->seenVersion = player.version();
    player.snapshot(s->np);
    if (s->np.source == audio::Source::Music && s->np.state == audio::PlayState::Playing) {
      const uint32_t start = player.songStarts();
      const bool shuffled = player.everySong();
      // Shuffle Songs: its entry follows the song. Anything else: once, when it was started.
      if (shuffled || start != s->seenStart) {
        load(*s);
        remember(*s, shuffled);
      }
      s->seenStart = start;
    }
  }
  // Card writes wait until the audio ring has room for them (the cover maker's rule).
  if (s && (s->dirty || ledger().dirty()) && audio::cover::cardWorkAllowed()) {
    save(*s);
    saveLedger();
  }
}

void shutdown() {
  if (!state) return;
  save(*state);
  saveLedger();
}

class MusicProvider final : public AudioProvider {
 public:
  Kind kind() const override { return Kind::Album; }
  bool available() const override { return audio::deviceSupported(); }

  int list(Item* out, const int max) override {
    State* s = get();
    if (!s) return 0;
    load(*s);
    int n = 0;
    for (int i = 0; i < s->count && n < max; ++i) {
      const AlbumRec& rec = s->recs[i];
      Item& item = out[n++];
      item = Item{};
      item.kind = Kind::Album;
      snprintf(item.key, sizeof(item.key), "%s", rec.key);
      snprintf(item.title, sizeof(item.title), "%s", rec.album);
      snprintf(item.subtitle, sizeof(item.subtitle), "%s", rec.artist);
      snprintf(item.resumeRef, sizeof(item.resumeRef), "%s", rec.track);
      item.cover = rec.cover;
      item.stamp = ledger().stampOf(rec.key);
    }
    return n;
  }

  bool resume(const Item& item) override {
    audio::Player& player = audio::Player::get();
    State* s = get();
    if (!s) return false;
    // The album loaded now: carry on.
    if (player.active()) {
      player.snapshot(s->np);
      char key[160];
      albumKey(s->np.album[0] ? s->np.album : s->np.title, s->np.artist, key, sizeof(key));
      const bool sameShuffle = strcmp(item.key, kShuffleKey) == 0 && player.everySong();
      if (s->np.source == audio::Source::Music && (sameShuffle || strcmp(key, item.key) == 0)) {
        if (!player.playing()) player.resume();
        ledger().touch(item.key);
        return true;
      }
    }
    // Otherwise the album again, from the song that was playing.
    audio::MusicLibrary& lib = audio::MusicLibrary::get();
    if (!item.resumeRef[0] || !lib.open()) return false;
    const int64_t id = lib.index().findTrackByPath(item.resumeRef);
    if (id < 0 || !lib.track(static_cast<uint32_t>(id), s->track)) return false;
    if (strcmp(item.key, kShuffleKey) == 0) {
      // Shuffle Songs again, from the song it had reached.
      std::vector<uint32_t> all(lib.index().trackCount());
      for (size_t i = 0; i < all.size(); ++i) all[i] = static_cast<uint32_t>(i);
      if (all.empty()) return false;
      player.playSongs(all, static_cast<int>(id), true, true);
      player.setShuffle(true);
      ledger().touch(item.key);
      return true;
    }
    // The album's ids into PSRAM first; the player's list then takes only what the album has.
    auto* scratch = static_cast<uint32_t*>(heap_caps_malloc(sizeof(uint32_t) * kMaxAlbumTracks, MALLOC_CAP_SPIRAM));
    if (!scratch) return false;
    const int n = lib.index().albumTracks(s->track.albumIdx, scratch, static_cast<int>(kMaxAlbumTracks));
    std::vector<uint32_t> ids(scratch, scratch + (n > 0 ? n : 0));
    free(scratch);
    if (n <= 0) return false;
    int start = 0;
    for (int i = 0; i < n; ++i) {
      if (ids[i] == static_cast<uint32_t>(id)) start = i;
    }
    player.playSongs(ids, start, false);
    ledger().touch(item.key);
    return true;
  }
};

MusicProvider provider;

const bool registered = [] {
  addProvider(&provider);
  background::add({&tick, nullptr, &shutdown});
  return true;
}();

}  // namespace

}  // namespace cf::recent

#endif  // CROSSFADE_AUDIO
