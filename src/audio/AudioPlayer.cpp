#include "AudioConfig.h"

#if CROSSFADE_AUDIO

#include <Arduino.h>
#include <Controls.h>
#include <HalStorage.h>
#include <esp_heap_caps.h>
#include <strings.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "AudioEngine.h"
#include "AudioLog.h"
#include "AudioOutput.h"
#include "AudioPlayer.h"
#include "AudioSettings.h"
#include "CoverArt.h"
#include "ListenRules.h"
#include "MusicLibrary.h"
#include "PodcastLibrary.h"
#include "RecentAudio.h"

// Told when the output route is chosen (true: Bluetooth LE Audio). The LE stage's radio sets it at start to remember
// the route across restarts; without it the pointer stays empty.
void (*audioEarbudsRouteHook)(bool earbuds) = nullptr;
// The earbuds are asked for (1: the output switched to them, 3: a play on them; net::EarbudsAsk) while the wired USB
// host holds its memory. True: the hook takes it from here (a quiet restart follows from the main loop), and the
// earbuds route is not started now. Set by apps/AudioApps.cpp.
bool (*audioWiredThenEarbudsHook)(uint8_t ask) = nullptr;

namespace audio {

// c.9.9: the song folder's picture (CoverArt.h), here so the host tests reach it (CoverArt.cpp needs the image
// decoders).
namespace cover {
namespace {

bool endsWithNoCase(const char* s, const char* suffix) {
  const size_t n = strlen(s);
  const size_t m = strlen(suffix);
  return n >= m && strcasecmp(s + n - m, suffix) == 0;
}

bool containsNoCase(const char* s, const char* part) {
  const size_t m = strlen(part);
  for (; *s; s++) {
    if (strncasecmp(s, part, m) == 0) return true;
  }
  return false;
}

CoverType imageType(const char* name) {
  if (endsWithNoCase(name, ".jpg") || endsWithNoCase(name, ".jpeg")) return CoverType::Jpeg;
  if (endsWithNoCase(name, ".png")) return CoverType::Png;
  return CoverType::None;
}

}  // namespace

bool folderImage(const char* audioPath, CoverRef& out) {
  out = CoverRef{};
  char dir[256];
  snprintf(dir, sizeof(dir), "%s", audioPath);
  char* slash = strrchr(dir, '/');
  if (!slash) return false;
  *slash = '\0';
  const char* folder = strrchr(dir, '/');
  folder = folder ? folder + 1 : dir;
  const size_t folderLen = strlen(folder);
  HalFile d = Storage.open(dir[0] ? dir : "/", O_RDONLY);
  if (!d || !d.isDirectory()) return false;
  char name[256];
  char best[256] = "";
  int bestRank = 100;
  CoverType bestType = CoverType::None;
  for (HalFile e = d.openNextFile(); e; e = d.openNextFile()) {
    if (e.isDirectory()) continue;
    e.getName(name, sizeof(name));
    if (name[0] == '.') continue;  // hidden, and macOS's "._cover.jpg" (not a picture)
    const CoverType type = imageType(name);
    if (type == CoverType::None) continue;
    int rank = 60;
    if (strncasecmp(name, "cover.", 6) == 0) {
      rank = 0;
    } else if (strncasecmp(name, "folder.", 7) == 0) {
      rank = 10;
    } else if (strncasecmp(name, "front.", 6) == 0) {
      rank = 20;
    } else if (strncasecmp(name, "albumart", 8) == 0) {
      rank = containsNoCase(name, "large") ? 30 : 40;  // Windows Media: AlbumArt_{...}_Large.jpg, AlbumArtSmall.jpg
    } else if (folderLen && strncasecmp(name, folder, folderLen) == 0 && name[folderLen] == '.') {
      rank = 50;
    }
    if (rank < bestRank) {
      bestRank = rank;
      bestType = type;
      snprintf(best, sizeof(best), "%s", name);
    }
  }
  if (bestType == CoverType::None) return false;
  snprintf(out.path, sizeof(out.path), "%s/%s", dir, best);
  out.type = bestType;
  return true;
}

}  // namespace cover

namespace {

constexpr unsigned long kSaveEveryMs = 15000;
constexpr unsigned long kAwakeAfterPauseMs = 60000;
constexpr uint32_t kRestartItemAfterMs = 3000;

IndexTrack g_track;  // the song playing (music), cached
bool g_trackValid = false;
CoverRef g_trackCover;

// A song with no picture in its tags: its folder's picture. c.9.9: any case and more names (cover.jpg, folder.jpg,
// front, AlbumArt*, the folder's own name, else the first .jpg / .png there; cover::folderImage()); until c.9.9 only
// six exact names were looked for.
void folderCover(const char* audioPath, CoverRef& out) {
  if (!cover::folderImage(audioPath, out)) {
    log::line("cover: none for %s: no picture in its tags, no .jpg or .png in its folder", audioPath);
  }
}

void stemOf(const char* path, char* out, size_t cap) {
  const char* slash = strrchr(path, '/');
  copyTrunc(out, cap, slash ? slash + 1 : path);
  char* dot = strrchr(out, '.');
  if (dot && dot != out) *dot = '\0';
}

}  // namespace

const char* sleepTimerLabel(const SleepTimer t) {
  switch (t) {
    case SleepTimer::Off:
      return "Off";
    case SleepTimer::Min15:
      return "15 min";
    case SleepTimer::Min30:
      return "30 min";
    case SleepTimer::Min45:
      return "45 min";
    case SleepTimer::Min60:
      return "60 min";
    case SleepTimer::EndOfChapter:
      return "End of chapter";
  }
  return "";
}

Player& Player::get() {
  static Player player;
  return player;
}

namespace {
// Decoders, book chapters and the music index live in PSRAM on the Picco.
void* psramAlloc(const size_t n) {
  void* p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return p ? p : malloc(n);
}
void psramFree(void* p) { free(p); }
}  // namespace

namespace {
// The route chosen last time (c.9), set once before anything starts: the earbuds route never starts the USB host.
// A saved Bluetooth LE choice in a build without that route plays on USB-C; the saved choice is kept.
void chooseRouteOnce() {
  static bool hooked = false;
  if (hooked) return;
  hooked = true;
  setAllocator(psramAlloc, psramFree);
  const bool earbuds = Output::earbudsFor(settings().output);
  Output::get().setRoute(earbuds ? OutputRoute::LeAudio : OutputRoute::Usb);
}
}  // namespace

void Player::prepareOutput() {
  chooseRouteOnce();
#if CROSSFADE_AUDIO_USB
  // 5i: opening an audio app does not start the wired USB host (it takes internal RAM a Wi-Fi session needs, and
  // USB serial with it, until a restart): the first play does. The earbuds route starts its feeder as before.
  if (Output::get().route() != OutputRoute::LeAudio) return;
#endif
  ensureOutput();  // the earbuds route, or the pretend earphones of the simulator and the host tests
}

bool Player::ensureOutput() {
  chooseRouteOnce();
  Output& out = Output::get();
  // After wired audio the earbuds' radio cannot start in this boot: a restart is on its way instead.
  const bool restarting = out.route() == OutputRoute::LeAudio && out.usbHostStarted() && audioWiredThenEarbudsHook &&
                          audioWiredThenEarbudsHook(3);
  const bool ok = restarting ? false : out.start();
  Engine::get().begin();
  return ok;
}

OutputRoute Player::outputRoute() const { return Output::get().route(); }

void Player::setOutputRoute(const OutputRoute route) {
  if (!Output::routeAvailable(route)) return;  // not in this build: nothing changes, nothing is saved
  Output& out = Output::get();
  const uint8_t want = route == OutputRoute::LeAudio ? 1 : 0;
  // c.9.7: in the route trace (/audio-trace.txt), with the memory the other route will find.
  log::trace("route: %s chosen (was %s; USB host %s) | internal RAM free %u, largest %u",
             route == OutputRoute::LeAudio ? "Bluetooth LE" : "Wired USB",
             out.route() == OutputRoute::LeAudio ? "Bluetooth LE" : "Wired USB",
             out.usbHostStarted() ? "running" : "not started",
             static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
             static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
  if (settings().output != want) {
    settings().output = want;
    saveSettings();
  }
  leWaiting_ = false;
  if (route == OutputRoute::LeAudio && out.route() != route && out.usbHostStarted() && audioWiredThenEarbudsHook &&
      audioWiredThenEarbudsHook(1)) {
    return;  // the restart makes the switch
  }
  if (audioEarbudsRouteHook) audioEarbudsRouteHook(want != 0);
  if (out.route() == route) {
    if (route == OutputRoute::LeAudio) ensureOutput();
    return;
  }
  if (state_ == PlayState::Playing) pause();
  if (source_ != Source::None && state_ != PlayState::Stopped) {
    // The stream belongs to the old route: stop it (on the decode task) before the ring changes hands. The next play
    // starts the item again where it is.
    Engine::get().stop();
    state_ = PlayState::Stopped;
    if (source_ == Source::Test) source_ = Source::None;
    EngineStatus es;
    for (int i = 0; i < 50; i++) {
      Engine::get().status(es);
      if (!es.loaded) break;
#ifdef SIMULATOR
      Engine::get().pump();
#endif
      delay(10);
    }
  }
  out.setRoute(route);
  if (route == OutputRoute::LeAudio) ensureOutput();
  // c.9.7: a route switch is a start: the Settings starting volume for what is loaded (books when nothing is), on
  // either route. The earbuds' first write on each connection stays the link's low one (le::kFirstVolumeMax).
  applyStartingVolume(source_ == Source::Music ? Source::Music : Source::Book);
  outputVersion_ = 0;  // look at the new route's status on the next tick
  bump();
}

uint32_t Player::queueTrack(const int position) const {
  if (position < 0 || position >= static_cast<int>(order_.size())) return kIndexNone;
  return queue_[order_[position]];
}

uint32_t Player::currentTrack() const { return queueTrack(queuePos_); }

// c.9.7: one rule on both routes (c.9.6 capped the earbuds at 16 % here, so Settings said 40 % and Music showed 16 %).
// A start takes the Settings starting volume of the app playing. On the earbuds the link still sets each bud low
// (at most le::kFirstVolumeMax of 255) before any audio on every connection, then gives it this volume, or the
// volume playing now when a bud rejoins.
void Player::applyStartingVolume(const Source s) {
  const AudioSettings& st = settings();
  volume_ = s == Source::Music ? st.musicStartVolume : st.bookStartVolume;
  Output::get().setVolume(volume_);
}

void Player::setVolume(const int percent) {
  volume_ = std::max(0, std::min(100, percent));
  Output::get().setVolume(volume_);
  bump();
}

void Player::volumeStep(const int delta) {
  if (volume_ < 0) volume_ = settings().bookStartVolume;
  setVolume(steppedVolume(volume_, delta));
}

// --- Books ------------------------------------------------------------------

bool Player::playBook(const char* bookPath, const bool startPaused) {
  leaveRadio();
  ensureOutput();
  if (source_ == Source::Book && book_ && strcmp(book_->path(), bookPath) == 0 && state_ != PlayState::Stopped) {
    if (state_ == PlayState::Paused && !startPaused) resume();
    return true;
  }
  saveNow();
  const bool fresh = state_ == PlayState::Stopped || volume_ < 0;
  delete book_;
  book_ = new (std::nothrow) BookMeta();
  if (!book_ || !book_->load(bookPath)) {
    log::line("book will not open: %s", bookPath);
    delete book_;
    book_ = nullptr;
    failed_ = true;
    bump();
    return false;
  }
  bookState_ = BookState{};
  loadBookState(bookPath, bookState_);
  if (bookState_.finished || bookState_.file >= book_->fileCount()) {
    bookState_.file = 0;
    bookState_.positionMs = 0;
    bookState_.finished = 0;
  }
  // One speed for every audiobook (the last one chosen in Audiobooks), not the book's own.
  speed_ = rules::validSpeed(speeds().bookX100) / 100.0f;
  sleepRequest_ = false;
  source_ = Source::Book;
  sleep_ = SleepTimer::Off;
  failed_ = false;
  queue_.clear();
  order_.clear();
  if (fresh) applyStartingVolume(Source::Book);
  setLastBook(bookPath);
  bookState_.lastPlayed = nextPlayCounter();
  log::line("book: %s, file %u at %lu ms, speed %.2f", book_->title(), bookState_.file,
            static_cast<unsigned long>(bookState_.positionMs), speed_);
  startFile(bookState_.file, bookState_.positionMs, startPaused);
  saveNow();
  noteRecent();
  return true;
}

// --- Podcasts -----------------------------------------------------------------

bool Player::playEpisode(const EpisodeToPlay& e, const bool startPaused) {
  leaveRadio();
  ensureOutput();
  if (source_ == Source::Podcast && episode_ && strcmp(episode_->path, e.path) == 0 && state_ != PlayState::Stopped) {
    if (state_ == PlayState::Paused && !startPaused) resume();
    return true;
  }
  saveNow();
  if (!episode_) {
    void* mem = psramAlloc(sizeof(EpisodeToPlay));
    if (!mem) return false;
    episode_ = new (mem) EpisodeToPlay();
  }
  const bool fresh = state_ == PlayState::Stopped || volume_ < 0;
  *episode_ = e;
  delete book_;
  book_ = nullptr;
  queue_.clear();
  order_.clear();
  podcast::EpisodeState st;
  const bool known = podcast::Library::loadPosition(e.folder, e.id, st);
  const uint32_t duration = known && st.durationMs ? st.durationMs : e.durationMs;
  const uint32_t start = rules::episodeResumeMs(known ? st.positionMs : 0, duration, known && st.played);
  if (duration) episode_->durationMs = duration;
  speed_ = rules::validSpeed(speeds().podcastX100) / 100.0f;
  sleepRequest_ = false;
  source_ = Source::Podcast;
  sleep_ = SleepTimer::Off;
  failed_ = false;
  episodePlayed_ = false;
  if (fresh) applyStartingVolume(Source::Book);  // spoken word: the audiobooks' starting volume
  log::line("episode: %s, at %lu ms, speed %.2f", e.title, static_cast<unsigned long>(start), speed_);
  startEpisode(start, startPaused);
  saveNow();
  noteRecent();
  return true;
}

void Player::startEpisode(const uint32_t positionMs, const bool paused) {
  if (!episode_) return;
  leWaiting_ = false;
  leWaitMark();
  serialBase_ = Engine::get().play(episode_->path, positionMs, speed_, !paused);
  itemAtBase_ = 0;
  item_ = 0;
  positionMs_ = positionMs;
  durationMs_ = episode_->durationMs;
  state_ = paused ? PlayState::Paused : PlayState::Playing;
  if (paused) pausedAt_ = millis();
  failed_ = false;
  queueNext();
  bump();
}

void Player::noteRecent() { recent::noteFromPlayer(); }

void Player::markEpisodePlayed(const bool played) {
  if (source_ != Source::Podcast || !episode_) return;
  episodePlayed_ = played;
  if (played) {
    if (state_ == PlayState::Playing) pause();
    Engine::get().stop();
    state_ = PlayState::Stopped;
    positionMs_ = 0;
  }
  podcast::Library::savePosition(episode_->folder, episode_->id, positionMs_, durationMs_, played);
  noteRecent();
  bump();
}

void Player::leWaitMark() {
  OutputStatus os;
  Output::get().status(os);
  leAutoSeen_ = os.leAutoStreams;
}

void Player::leWaitArm() {
  leWaiting_ = Output::get().route() == OutputRoute::LeAudio &&
               (source_ == Source::Book || source_ == Source::Music || source_ == Source::Podcast ||
                source_ == Source::Radio);
}

void Player::startFile(const int file, const uint32_t positionMs, const bool paused) {
  if (!book_) return;
  leWaiting_ = false;
  leWaitMark();
  char path[320];
  book_->filePath(file, path, sizeof(path));
  serialBase_ = Engine::get().play(path, positionMs, speed_, !paused);
  itemAtBase_ = file;
  item_ = file;
  positionMs_ = positionMs;
  durationMs_ = book_->fileDurationMs(file);
  chapter_ = book_->chapterAt(file, positionMs);
  state_ = paused ? PlayState::Paused : PlayState::Playing;
  if (paused) pausedAt_ = millis();
  failed_ = false;
  queueNext();
  bump();
}

void Player::refreshBook(const char* bookPath) {
  if (source_ != Source::Book || !book_ || !bookPath || strcmp(book_->path(), bookPath) != 0) return;
  if (state_ == PlayState::Playing) return;  // nothing downloads while a book plays
  BookMeta* fresh = new (std::nothrow) BookMeta();
  if (!fresh || !fresh->load(bookPath) || fresh->fileCount() < book_->fileCount()) {
    delete fresh;
    return;
  }
  delete book_;
  book_ = fresh;
  chapter_ = book_->chapterAt(item_, positionMs_);
  if (state_ != PlayState::Stopped) queueNext();
  log::line("book: %s now has %d of %d chapters on the card", book_->title(), book_->chaptersOnCard(),
            book_->chapterCount());
  bump();
}

void Player::playChapter(const int chapter) {
  if (!book_ || chapter < 0 || chapter >= book_->chapterCount()) return;
  if (!book_->onCard(chapter)) return;  // 7a: known from a download's list, its file not on the card yet
  const BookChapter& ch = book_->chapter(chapter);
  EngineStatus st;
  Engine::get().status(st);
  const bool paused = state_ == PlayState::Paused;
  if (ch.file == item_ && st.loaded && !st.ended && state_ != PlayState::Stopped) {
    Engine::get().seek(ch.startMs);
    positionMs_ = ch.startMs;
    chapter_ = chapter;
    bump();
    return;
  }
  startFile(ch.file, ch.startMs, paused);
  chapter_ = chapter;
}

void Player::setSpeed(const float speed) {
  speed_ = std::max(0.5f, std::min(3.0f, speed));
  Engine::get().setSpeed(speed_);
  const uint16_t x100 = static_cast<uint16_t>(speed_ * 100.0f + 0.5f);
  if (source_ == Source::Book) {
    bookState_.speedX100 = x100;
    speeds().bookX100 = x100;
    saveSpeeds();
    saveNow();
  } else if (source_ == Source::Podcast) {
    speeds().podcastX100 = x100;
    saveSpeeds();
  }
  bump();
}

void Player::setSleepTimer(const SleepTimer t) {
  sleep_ = t;
  unsigned long minutes = 0;
  switch (t) {
    case SleepTimer::Min15:
      minutes = 15;
      break;
    case SleepTimer::Min30:
      minutes = 30;
      break;
    case SleepTimer::Min45:
      minutes = 45;
      break;
    case SleepTimer::Min60:
      minutes = 60;
      break;
    case SleepTimer::Off:
    case SleepTimer::EndOfChapter:
      break;
  }
  sleepDeadline_ = millis() + minutes * 60000UL;
  log::line("sleep timer: %s", sleepTimerLabel(t));
  bump();
}

void Player::saveNow() {
  lastSave_ = millis();
  if (source_ == Source::Podcast && episode_) {
    const bool played = episodePlayed_ || rules::episodePlayed(false, positionMs_, durationMs_);
    podcast::Library::savePosition(episode_->folder, episode_->id, positionMs_, durationMs_, played);
    return;
  }
  if (source_ != Source::Book || !book_) return;
  bookState_.file = static_cast<uint16_t>(item_);
  bookState_.positionMs = positionMs_;
  bookState_.speedX100 = static_cast<uint16_t>(speed_ * 100.0f + 0.5f);
  saveBookState(book_->path(), bookState_);
}

// --- Music ------------------------------------------------------------------

void Player::playSongs(const SongIds& ids, const int start, const bool shuffle, const bool everySong) {
  if (ids.empty()) return;
  leaveRadio();
  everySong_ = everySong;
  songStarts_.fetch_add(1);
  ensureOutput();
  saveNow();
  const bool fresh = state_ == PlayState::Stopped || volume_ < 0 || source_ != Source::Music;
  delete book_;
  book_ = nullptr;
  sleepRequest_ = false;
  source_ = Source::Music;
  sleep_ = SleepTimer::Off;
  speed_ = 1.0f;
  queue_ = ids;
  shuffle_ = shuffle;
  repeat_ = static_cast<Repeat>(settings().repeat);
  const int first = std::max(0, std::min(start, static_cast<int>(ids.size()) - 1));
  order_.resize(ids.size());
  for (size_t i = 0; i < ids.size(); i++) order_[i] = static_cast<uint32_t>(i);
  if (shuffle_) {
    // The chosen song first, the rest mixed.
    std::swap(order_[0], order_[first]);
    for (size_t i = order_.size() - 1; i > 1; i--) {
      const size_t j = 1 + static_cast<size_t>(random(static_cast<long>(i)));
      std::swap(order_[i], order_[j]);
    }
    queuePos_ = 0;
  } else {
    queuePos_ = first;
  }
  if (fresh) applyStartingVolume(Source::Music);
  startSong(queuePos_, 0, false);
  noteRecent();
}

void Player::startSong(const int pos, const uint32_t positionMs, const bool paused) {
  leWaiting_ = false;
  leWaitMark();
  const uint32_t id = queueTrack(pos);
  g_trackValid = id != kIndexNone && MusicLibrary::get().track(id, g_track);
  if (!g_trackValid) {
    failed_ = true;
    state_ = PlayState::Stopped;
    bump();
    return;
  }
  if (g_track.coverType != CoverType::None && g_track.coverLength > 0) {
    copyTrunc(g_trackCover.path, sizeof(g_trackCover.path), g_track.path);
    g_trackCover.offset = g_track.coverOffset;
    g_trackCover.length = g_track.coverLength;
    g_trackCover.type = g_track.coverType;
  } else {
    folderCover(g_track.path, g_trackCover);
  }
  serialBase_ = Engine::get().play(g_track.path, positionMs, 1.0f, !paused);
  itemAtBase_ = pos;
  item_ = pos;
  queuePos_ = pos;
  positionMs_ = positionMs;
  durationMs_ = g_track.durationMs;
  state_ = paused ? PlayState::Paused : PlayState::Playing;
  if (paused) pausedAt_ = millis();
  failed_ = false;
  queueNext();
  bump();
}

void Player::setShuffle(const bool on) {
  if (source_ != Source::Music || on == shuffle_) {
    shuffle_ = on;
    settings().shuffle = on;
    saveSettings();
    bump();
    return;
  }
  shuffle_ = on;
  settings().shuffle = on;
  saveSettings();
  const uint32_t current = order_.empty() ? 0 : order_[queuePos_];
  for (size_t i = 0; i < order_.size(); i++) order_[i] = static_cast<uint32_t>(i);
  if (on) {
    std::swap(order_[0], order_[current]);
    for (size_t i = order_.size() - 1; i > 1; i--) {
      const size_t j = 1 + static_cast<size_t>(random(static_cast<long>(i)));
      std::swap(order_[i], order_[j]);
    }
    queuePos_ = 0;
  } else {
    queuePos_ = static_cast<int>(current);
  }
  // The audible song keeps playing; only what follows changes.
  itemAtBase_ = queuePos_ - static_cast<int>(item_ - itemAtBase_);
  item_ = queuePos_;
  queueNext();
  bump();
}

void Player::setRepeat(const Repeat r) {
  repeat_ = r;
  settings().repeat = static_cast<uint8_t>(r);
  saveSettings();
  if (source_ == Source::Music) queueNext();
  bump();
}

// --- Shared -------------------------------------------------------------------

// Tells the engine what follows the audible item.
void Player::queueNext() {
  char path[320];
  path[0] = '\0';
  if (source_ == Source::Book && book_) {
    if (item_ + 1 < book_->fileCount()) book_->filePath(item_ + 1, path, sizeof(path));
  } else if (source_ == Source::Music) {  // podcasts: one file, nothing follows
    int next = item_ + 1;
    if (repeat_ == Repeat::One) {
      next = item_;
    } else if (next >= static_cast<int>(order_.size())) {
      next = repeat_ == Repeat::All ? 0 : -1;
    }
    IndexTrack t;
    if (next >= 0 && MusicLibrary::get().track(queueTrack(next), t)) copyTrunc(path, sizeof(path), t.path);
  }
  Engine::get().setNext(path);
}

int Player::fileForSerial(const uint32_t serial) const {
  const int step = static_cast<int>(serial - serialBase_);
  if (source_ == Source::Book) return itemAtBase_ + step;
  if (source_ == Source::Podcast) return itemAtBase_;
  if (repeat_ == Repeat::One) return itemAtBase_;
  const int n = std::max(1, static_cast<int>(order_.size()));
  return (itemAtBase_ + step) % n;
}

void Player::togglePause() {
  if (state_ == PlayState::Playing) {
    pause();
  } else {
    resume();
  }
}

void Player::pause() {
  leWaiting_ = false;
  if (state_ != PlayState::Playing) return;
  if (source_ == Source::Radio && radioEngineOn_ && radioLive_) {
    // 7a-2: the engine waits on the stream and the service keeps buffering (radio/RadioDevice.cpp): play goes on
    // from here at once, a little behind the station.
    Engine::get().pause();
    state_ = PlayState::Paused;
    pausedAt_ = millis();
    log::line("radio: paused, the stream is kept");
    bump();
    return;
  }
  if (source_ == Source::Radio) {
    // Not playing yet: the stream ends, and play opens it again.
    Engine::get().stop();
    radioEngineOn_ = false;
    radioLive_ = false;
    state_ = PlayState::Paused;
    pausedAt_ = millis();
    if (radioHooks.stop) radioHooks.stop();
    log::line("radio: stopped");
    bump();
    return;
  }
  Engine::get().pause();
  state_ = PlayState::Paused;
  pausedAt_ = millis();
  log::line("pause at %lu ms", static_cast<unsigned long>(positionMs_));
  bump();
  if (source_ != Source::Music) {
    // A book or an episode: its place goes to the card now (a place must never be lost).
    saveNow();
    noteRecent();
    return;
  }
  // Music keeps no place; only the recent list is written, a moment later from tick(). 5b on the Picco: written
  // here, a slow card held this call (and the decoder's own reads) for 2 s, so the sound went on and the pause
  // button showed no change for 2 s; a second tap then started it again.
  pauseSaveDue_ = millis() + 1200;
  if (pauseSaveDue_ == 0) pauseSaveDue_ = 1;
}

void Player::resume() {
  pauseSaveDue_ = 0;  // playing again: the next pause, stop or periodic save writes the place
  sleepRequest_ = false;  // a sleep timer that ran out before this play is over
  leWaiting_ = false;
  leWaitMark();  // 4c.3: a resume the earbuds are not ready for waits for the link's next word, not an old one
  ensureOutput();
  if (source_ == Source::Radio && radioEngineOn_ && state_ == PlayState::Paused) {
    OutputStatus os;
    Output::get().status(os);
    EngineStatus es;
    Engine::get().status(es);
    if (os.streamRate != 0 && es.loaded && !es.failed && !es.stalled && es.serial == serialBase_) {
      Engine::get().resume();
      state_ = PlayState::Playing;
      log::line("radio: play, from the kept stream");
      bump();
      return;
    }
    Engine::get().stop();  // the output or the engine went meanwhile: the station is opened again
  }
  if (source_ == Source::Radio) {
    state_ = PlayState::Playing;
    failed_ = false;
    radioLive_ = false;
    radioEngineOn_ = false;
    if (radioHooks.start) radioHooks.start();
    log::line("radio: play");
    bump();
    return;
  }
  if (source_ == Source::Book && book_) {
    if (state_ == PlayState::Stopped) {
      startFile(item_, positionMs_, false);
      return;
    }
  } else if (source_ == Source::Music) {
    if (state_ == PlayState::Stopped) {
      startSong(queuePos_, positionMs_, false);
      return;
    }
  } else if (source_ == Source::Podcast && episode_) {
    if (state_ == PlayState::Stopped) {
      episodePlayed_ = false;
      startEpisode(positionMs_, false);
      return;
    }
  } else {
    return;
  }
  // After the earphones were unplugged the stream is gone: start the item again where it was.
  OutputStatus os;
  Output::get().status(os);
  EngineStatus es;
  Engine::get().status(es);
  if (os.streamRate == 0 || !es.loaded || es.failed || es.stalled) {
    if (source_ == Source::Book) {
      startFile(item_, positionMs_, false);
    } else if (source_ == Source::Podcast) {
      startEpisode(positionMs_, false);
    } else {
      startSong(item_, positionMs_, false);
    }
    return;
  }
  Engine::get().resume();
  state_ = PlayState::Playing;
  log::line("resume");
  bump();
}

void Player::stop() {
  leWaiting_ = false;
  if (source_ == Source::None) return;
  if (source_ == Source::Radio) {
    Engine::get().stop();
    radioEngineOn_ = false;
    radioLive_ = false;
    state_ = PlayState::Stopped;
    if (radioHooks.stop) radioHooks.stop();
    bump();
    return;
  }
  saveNow();
  Engine::get().stop();
  state_ = PlayState::Stopped;
  noteRecent();
  bump();
}

void Player::skip(const int direction) {
  if (source_ == Source::Radio) {
    if (radioHooks.skip) radioHooks.skip(direction);
    return;
  }
  if (source_ == Source::Podcast) {
    jump(direction < 0 ? -15 : 30);
    return;
  }
  if (source_ == Source::Book && book_) {
    int target = chapter_;
    const BookChapter& ch = book_->chapter(chapter_);
    const uint32_t into = ch.file == item_ && positionMs_ > ch.startMs ? positionMs_ - ch.startMs : 0;
    if (direction < 0) {
      if (into <= kRestartItemAfterMs && chapter_ > 0) target = chapter_ - 1;
    } else {
      if (chapter_ + 1 >= book_->chapterCount() || !book_->onCard(chapter_ + 1)) return;
      target = chapter_ + 1;
    }
    playChapter(target);
    return;
  }
  if (source_ != Source::Music || order_.empty()) return;
  int target = item_;
  if (direction < 0) {
    if (positionMs_ <= kRestartItemAfterMs) target = std::max(0, item_ - 1);
  } else {
    target = item_ + 1;
    if (target >= static_cast<int>(order_.size())) {
      if (repeat_ == Repeat::Off) return;
      target = 0;
    }
  }
  startSong(target, 0, state_ == PlayState::Paused);
}

void Player::jump(const int seconds) {
  if (source_ == Source::Book && book_) {
    const int64_t here = book_->bookPosition(item_, positionMs_);
    const int64_t total = book_->totalMs();
    int64_t target = here + static_cast<int64_t>(seconds) * 1000;
    target = std::max<int64_t>(0, std::min<int64_t>(target, std::max<int64_t>(0, total - 1000)));
    int file = 0;
    for (int i = 0; i < book_->fileCount(); i++) {
      if (book_->fileStartMs(i) <= static_cast<uint32_t>(target)) file = i;
    }
    const uint32_t inFile = static_cast<uint32_t>(target - book_->fileStartMs(file));
    if (file == item_ && state_ != PlayState::Stopped) {
      Engine::get().seek(inFile);
      positionMs_ = inFile;
      chapter_ = book_->chapterAt(file, inFile);
      bump();
    } else {
      startFile(file, inFile, state_ == PlayState::Paused);
    }
    return;
  }
  if (source_ == Source::Podcast) {
    if (state_ == PlayState::Stopped) {
      positionMs_ = rules::jumpLanding(positionMs_, seconds, durationMs_);
      bump();
      return;
    }
    seekInItem(rules::jumpLanding(positionMs_, seconds, durationMs_));
    return;
  }
  if (source_ == Source::Music) {
    const int64_t t = static_cast<int64_t>(positionMs_) + static_cast<int64_t>(seconds) * 1000;
    seekInItem(static_cast<uint32_t>(std::max<int64_t>(0, std::min<int64_t>(t, durationMs_ ? durationMs_ - 500 : t))));
  }
}

void Player::seekInItem(const uint32_t ms) {
  if (state_ == PlayState::Stopped) return;
  Engine::get().seek(ms);
  positionMs_ = ms;
  if (book_) chapter_ = book_->chapterAt(item_, ms);
  bump();
}

// --- Radio (7a) -------------------------------------------------------------

RadioHooks radioHooks;

namespace {
RadioNow* g_radio = nullptr;  // PSRAM, made with the first station
}

// The radio's Wi-Fi stays on for a few minutes after a station or its lists were last used, and holds about 21 KB of
// internal RAM. 7a-11: it is not let go here (earbuds that stream already need none of it, and back on the station a
// minute later the join took 17 s): an earbud stream that has to start and finds too little asks for it
// (leaudio::memoryAsked(), answered by radio::device::loop()).
void Player::leaveRadio() {
  if (source_ != Source::Radio) return;
  Engine::get().stop();
  radioEngineOn_ = false;
  radioLive_ = false;
  source_ = Source::None;
  state_ = PlayState::Stopped;
  if (radioHooks.stop) radioHooks.stop();
  log::line("radio: left for something else");
}

void Player::playRadio(const RadioNow& what) {
  if (!g_radio) {
    void* mem = psramAlloc(sizeof(RadioNow));
    if (!mem) return;
    g_radio = new (mem) RadioNow();
  }
  ensureOutput();
  if (source_ != Source::Radio) {
    saveNow();
    if (state_ == PlayState::Playing) pause();
    Engine::get().stop();
  } else {
    Engine::get().stop();
  }
  const bool fresh = volume_ < 0;
  *g_radio = what;
  source_ = Source::Radio;
  state_ = PlayState::Playing;
  sleep_ = SleepTimer::Off;
  sleepRequest_ = false;
  speed_ = 1.0f;
  failed_ = false;
  radioEngineOn_ = false;
  radioLive_ = false;
  positionMs_ = 0;
  durationMs_ = 0;
  leWaiting_ = false;
  leWaitMark();
  if (fresh) applyStartingVolume(Source::Music);
#ifdef SIMULATOR
  radioLive_ = true;  // no network or sound there: the screen as it is while a station plays
#endif
  log::line("radio: %s", what.name);
  bump();
}

void Player::radioStreamReady(const char* codec) {
  if (source_ != Source::Radio || state_ != PlayState::Playing) return;
  char path[16];
  snprintf(path, sizeof(path), "radio:%s", codec && strcmp(codec, "mp3") == 0 ? "mp3" : "aac");
  serialBase_ = Engine::get().play(path, 0, 1.0f, true);
  itemAtBase_ = 0;
  item_ = 0;
  radioEngineOn_ = true;
  radioLive_ = false;
  failed_ = false;
  bump();
}

void Player::radioInfo(const RadioNow& what) {
  if (source_ != Source::Radio || !g_radio) return;
  *g_radio = what;
  bump();
}

unsigned long Player::radioHeldMs() const { return millis() - pausedAt_; }

void Player::radioDrop() {
  if (!radioHeld()) return;
  Engine::get().stop();
  radioEngineOn_ = false;
  radioLive_ = false;
  log::line("radio: paused too long, the stream is let go");
  bump();
}

void Player::radioRebuffer(const bool waiting) {
  if (source_ != Source::Radio || state_ != PlayState::Playing || !radioEngineOn_) return;
  if (waiting) {
    Engine::get().pause();
    radioLive_ = false;
  } else {
    Engine::get().resume();
  }
  bump();
}

void Player::radioFailed() {
  if (source_ != Source::Radio) return;
  Engine::get().stop();
  radioEngineOn_ = false;
  radioLive_ = false;
  failed_ = true;
  state_ = PlayState::Paused;
  pausedAt_ = millis();
  log::line("radio: the station could not be played");
  bump();
}

// The engine on a station's stream. The stream's own trouble (a dropout, a station that goes away) is the service's:
// it fills the source again or calls radioFailed(). Here only the output's.
void Player::onRadioEngine() {
  if (!radioEngineOn_ || state_ != PlayState::Playing) return;
  EngineStatus st;
  Engine::get().status(st);
  if (st.serial != serialBase_) return;  // the play command has not reached the decode task yet
  if (st.failed || st.stalled) {
    const bool noOutput = st.stalled || strcmp(st.error, "no output") == 0;
    log::line("radio: %s", noOutput ? "no output to play into" : st.error);
    Engine::get().stop();
    radioEngineOn_ = false;
    radioLive_ = false;
    failed_ = !noOutput;
    state_ = PlayState::Paused;
    pausedAt_ = millis();
    if (radioHooks.stop) radioHooks.stop();
    // The earbuds are looked for: play goes on when they stream. 7a-11: one that comes back asks for the radio's idle
    // Wi-Fi itself if its stream start is short of internal RAM; play joins Wi-Fi again after (earbudsFirst()).
    if (noOutput) leWaitArm();
    bump();
    return;
  }
  if (st.ended) {
    // Nothing came for the decoder's wait: the service connects again and calls radioStreamReady(), or gives up.
    radioEngineOn_ = false;
    radioLive_ = false;
    bump();
    return;
  }
  positionMs_ = st.positionMs;
  if (!radioLive_ && st.running && st.positionMs > 0) {
    radioLive_ = true;
    bump();
  }
}

void Player::playTestSound() {
  leaveRadio();
  ensureOutput();
  if (source_ == Source::Test) return;
  testResume_ = active() ? source_ : Source::None;
  if (testResume_ != Source::None) {
    testResumeMs_ = positionMs_;
    testResumeItem_ = item_;
    if (state_ == PlayState::Playing) pause();
  }
  if (volume_ < 0) applyStartingVolume(Source::Book);
  serialBase_ = Engine::get().play("tone:", 0, 1.0f, true);
  itemAtBase_ = item_;
  source_ = Source::Test;
  state_ = PlayState::Playing;
  failed_ = false;
  bump();
}

// 6t-8 test: the live station of the Wi-Fi test, played as the test sound is: what was playing is paused, and comes
// back when the stream ends (Engine "radio:", audio/RadioSource.h).
void Player::playRadioTest() {
  leaveRadio();
  ensureOutput();
  if (source_ == Source::Test) return;
  testResume_ = active() ? source_ : Source::None;
  if (testResume_ != Source::None) {
    testResumeMs_ = positionMs_;
    testResumeItem_ = item_;
    if (state_ == PlayState::Playing) pause();
  }
  if (volume_ < 0) applyStartingVolume(Source::Music);
  serialBase_ = Engine::get().play("radio:", 0, 1.0f, true);
  itemAtBase_ = item_;
  source_ = Source::Test;
  state_ = PlayState::Playing;
  failed_ = false;
  bump();
}

void Player::restoreAfterTest() {
  const Source back = testResume_;
  testResume_ = Source::None;
  if (back == Source::Book && book_) {
    source_ = Source::Book;
    startFile(testResumeItem_, testResumeMs_, true);
  } else if (back == Source::Music && !order_.empty()) {
    source_ = Source::Music;
    startSong(testResumeItem_, testResumeMs_, true);
  } else if (back == Source::Podcast && episode_) {
    source_ = Source::Podcast;
    startEpisode(testResumeMs_, true);
  } else {
    source_ = Source::None;
    state_ = PlayState::Stopped;
    bump();
  }
}

bool Player::keepsAwake() const {
  if (source_ == Source::None) return false;
  if (state_ == PlayState::Playing) return true;
  return state_ == PlayState::Paused && millis() - pausedAt_ < kAwakeAfterPauseMs;
}

bool Player::takeSleepRequest() {
  const bool r = sleepRequest_;
  sleepRequest_ = false;
  return r;
}

void Player::onEngine() {
  if (source_ == Source::Radio) {
    onRadioEngine();
    return;
  }
  EngineStatus st;
  Engine::get().status(st);
  if (st.failed && !failed_ && state_ != PlayState::Stopped) {
    failed_ = true;
    log::line("playback failed: %s", st.error);
    if (source_ == Source::Test) {
      restoreAfterTest();
      return;
    }
    state_ = PlayState::Paused;
    // 4c: a play that found no earbuds connected: the link is looking for them, and play goes on when they stream.
    if (strcmp(st.error, "no output") == 0) leWaitArm();
    pausedAt_ = millis();
    bump();
    return;
  }
  if (state_ == PlayState::Stopped) return;
  if (st.serial >= serialBase_ && st.serial - serialBase_ < 1000) {
    const int now = fileForSerial(st.serial);
    if (now != item_) {
      item_ = now;
      if (source_ == Source::Music) {
        queuePos_ = now;
        g_trackValid = MusicLibrary::get().track(queueTrack(now), g_track);
        if (g_trackValid) {
          if (g_track.coverType != CoverType::None && g_track.coverLength > 0) {
            copyTrunc(g_trackCover.path, sizeof(g_trackCover.path), g_track.path);
            g_trackCover.offset = g_track.coverOffset;
            g_trackCover.length = g_track.coverLength;
            g_trackCover.type = g_track.coverType;
          } else {
            folderCover(g_track.path, g_trackCover);
          }
        }
      }
      queueNext();
      log::line("now item %d", now);
      bump();
    }
    positionMs_ = st.positionMs;
    if (st.durationMs) durationMs_ = st.durationMs;
  }
  if (st.stalled && state_ == PlayState::Playing) {
    // The engine stopped because there was nothing to play into (earphones
    // out or busy). The place is kept; play starts the item again from it.
    if (source_ == Source::Test) {
      restoreAfterTest();
      return;
    }
    log::line("paused: no output to play into, at %lu ms", static_cast<unsigned long>(positionMs_));
    state_ = PlayState::Paused;
    leWaitArm();  // 4c: on the earbuds route the link is looking for them: play goes on when they stream
    pausedAt_ = millis();
    saveNow();
    bump();
  }
  if (source_ == Source::Book && book_) {
    const int c = book_->chapterAt(item_, positionMs_);
    if (c != chapter_) {
      const bool endOfChapterTimer =
          sleep_ == SleepTimer::EndOfChapter && c == chapter_ + 1 && state_ == PlayState::Playing;
      chapter_ = c;
      bump();
      if (endOfChapterTimer) {
        log::line("sleep timer: end of chapter");
        sleep_ = SleepTimer::Off;
        pause();
        sleepRequest_ = true;
      }
    }
  }
  if (st.ended) {
    if (source_ == Source::Test) {
      restoreAfterTest();
      return;
    }
    log::line("finished");
    if (source_ == Source::Book && book_ && book_->chaptersOnCard() < book_->chapterCount()) {
      // 7a-17: the end of what is on the card of a book still coming in: not finished. The place stays at the end of
      // its last chapter there, where the next one goes on once it has come (playBook() opens it there).
      log::line("book: chapter %d of %d is not on the card yet: stopped there", book_->chaptersOnCard() + 1,
                book_->chapterCount());
      positionMs_ = durationMs_;
      state_ = PlayState::Stopped;
      saveNow();
    } else if (source_ == Source::Book && book_) {
      bookState_.finished = 1;
      item_ = 0;
      positionMs_ = 0;
      chapter_ = 0;
      state_ = PlayState::Stopped;
      saveNow();
      bookState_.finished = 1;
      saveBookState(book_->path(), bookState_);
    } else if (source_ == Source::Podcast && episode_) {
      // Played to the end: marked played, and the next play starts it from the top.
      episodePlayed_ = true;
      state_ = PlayState::Stopped;
      podcast::Library::savePosition(episode_->folder, episode_->id, 0, durationMs_, true);
      positionMs_ = 0;
    } else {
      state_ = PlayState::Stopped;
    }
    pausedAt_ = millis();
    noteRecent();
    bump();
  }
}

void Player::tick() {
  if (pauseSaveDue_ != 0 && static_cast<int32_t>(millis() - pauseSaveDue_) >= 0) {
    pauseSaveDue_ = 0;
    if (state_ == PlayState::Paused) {
      saveNow();
      noteRecent();
    }
  }
#ifdef SIMULATOR
  for (int i = 0; i < 16 && Engine::get().pump(); i++) {
  }
#endif
  // Earphones in or out.
  OutputStatus os;
  Output::get().status(os);
  if (os.version != outputVersion_) {
    outputVersion_ = os.version;
    if (os.unplugged) {
      Output::get().clearUnplugged();
      if (state_ == PlayState::Playing) {
        log::line("paused: earphones unplugged");
        pause();
        leWaitMark();  // 4c: earbuds that dropped off on their own are looked for; play goes on if they come back
        leWaitArm();
      }
    }
    outputWasReady_ = os.state == OutputState::Ready;
    // The earbuds set a volume of their own (a touch gesture): show and step from it. (The serial counts on the
    // earbuds route only: the USB status has none.)
    if (os.route == OutputRoute::LeAudio && os.deviceVolumeSerial != deviceVolumeSerial_) {
      deviceVolumeSerial_ = os.deviceVolumeSerial;
      if (os.route == OutputRoute::LeAudio && os.deviceVolume >= 0 && os.deviceVolume != volume_) {
        log::line("volume %d%% -> %d%%: set by the earbuds", volume_, os.deviceVolume);
        volume_ = os.deviceVolume;
      }
    }
    bump();
  }
  // 4c: the link brought a stream up on its own time (the earbuds a play asked for, or a reconnect): go on. A drop
  // that was asked for (Disconnect, the wired output, sleep, Wi-Fi) is not followed by one, so nothing starts.
  if (leWaiting_ && os.route == OutputRoute::LeAudio && os.leLanes != 0 && os.leAutoStreams != leAutoSeen_) {
    leWaiting_ = false;
    if (state_ == PlayState::Paused) {
      log::line("earbuds streaming: playing on from %lu ms", static_cast<unsigned long>(positionMs_));
      resume();
    }
  }
  if (source_ != Source::None) {
    onEngine();
    if (state_ == PlayState::Playing && sleep_ != SleepTimer::Off && sleep_ != SleepTimer::EndOfChapter &&
        static_cast<long>(millis() - sleepDeadline_) >= 0) {
      log::line("sleep timer ended");
      sleep_ = SleepTimer::Off;
      pause();
      sleepRequest_ = true;
    }
    if ((source_ == Source::Book || source_ == Source::Podcast) && state_ == PlayState::Playing &&
        millis() - lastSave_ >= kSaveEveryMs) {
      saveNow();
    }
  }
  if (millis() - lastLog_ >= 2000) {
    lastLog_ = millis();
    log::flush();
  }
}

void Player::snapshot(NowPlaying& out) const {
  out = NowPlaying{};
  out.source = source_ == Source::Test ? Source::None : source_;
  out.state = source_ == Source::Test ? PlayState::Stopped : state_;
  out.version = version_;
  out.speed = speed_;
  out.sleep = sleep_;
  if (sleep_ != SleepTimer::Off && sleep_ != SleepTimer::EndOfChapter) {
    const long left = static_cast<long>(sleepDeadline_ - millis());
    out.sleepLeftMs = left > 0 ? static_cast<uint32_t>(left) : 0;
  }
  out.shuffle = shuffle_;
  out.repeat = repeat_;
  out.volume = volume_ < 0 ? settings().bookStartVolume : volume_;
  out.outputReady = outputWasReady_;
  out.failed = failed_;
  if (source_ == Source::Book && book_) {
    copyTrunc(out.title, sizeof(out.title), book_->title());
    copyTrunc(out.artist, sizeof(out.artist), book_->author());
    copyTrunc(out.bookPath, sizeof(out.bookPath), book_->path());
    const int c = std::max(0, std::min(chapter_, book_->chapterCount() - 1));
    const BookChapter& ch = book_->chapter(c);
    copyTrunc(out.chapter, sizeof(out.chapter), ch.title);
    out.index = c;
    out.count = book_->chapterCount();
    out.durationMs = ch.durationMs;
    out.positionMs = ch.file == item_ && positionMs_ > ch.startMs ? positionMs_ - ch.startMs : 0;
    out.positionMs = std::min(out.positionMs, out.durationMs);
    out.bookPositionMs = book_->bookPosition(item_, positionMs_);
    out.bookDurationMs = book_->totalMs();
    out.cover = book_->cover();
    if (book_->folder()) {
      snprintf(out.formatLine, sizeof(out.formatLine), "%s folder \xC2\xB7 %d files",
               formatLabel(book_->format(), nullptr), book_->fileCount());
    } else {
      snprintf(out.formatLine, sizeof(out.formatLine), "%s \xC2\xB7 1 file",
               formatLabel(book_->format(), book_->path()));
    }
  } else if (source_ == Source::Podcast && episode_) {
    copyTrunc(out.title, sizeof(out.title), episode_->title);
    copyTrunc(out.artist, sizeof(out.artist), episode_->show);
    podcast::dateLabel(episode_->published, out.album, sizeof(out.album));
    copyTrunc(out.bookPath, sizeof(out.bookPath), episode_->path);
    copyTrunc(out.podcastFolder, sizeof(out.podcastFolder), episode_->folder);
    out.episodeId = episode_->id;
    out.published = episode_->published;
    out.played = episodePlayed_;
    out.index = 0;
    out.count = 1;
    out.positionMs = positionMs_;
    out.durationMs = durationMs_;
    out.cover = episode_->cover;
    snprintf(out.formatLine, sizeof(out.formatLine), "%s", formatLabel(formatFromPath(episode_->path), episode_->path));
  } else if (source_ == Source::Music && g_trackValid) {
    if (g_track.title[0]) {
      copyTrunc(out.title, sizeof(out.title), g_track.title);
    } else {
      stemOf(g_track.path, out.title, sizeof(out.title));
    }
    copyTrunc(out.artist, sizeof(out.artist), g_track.artist[0] ? g_track.artist : g_track.albumArtist);
    copyTrunc(out.album, sizeof(out.album), g_track.album);
    out.index = item_;
    out.count = static_cast<int>(order_.size());
    out.positionMs = positionMs_;
    out.durationMs = durationMs_;
    out.cover = g_trackCover;
    copyTrunc(out.bookPath, sizeof(out.bookPath), g_track.path);
  } else if (source_ == Source::Radio && g_radio) {
    copyTrunc(out.title, sizeof(out.title), g_radio->name);
    copyTrunc(out.artist, sizeof(out.artist), g_radio->song);
    copyTrunc(out.album, sizeof(out.album), g_radio->line);
    out.index = g_radio->index;
    out.count = g_radio->count;
    out.positionMs = positionMs_;
    out.cover = g_radio->logo;
    out.radioLive = radioLive_;
    out.radioFavourite = g_radio->favourite;
  }
}

}  // namespace audio

#endif  // CROSSFADE_AUDIO
