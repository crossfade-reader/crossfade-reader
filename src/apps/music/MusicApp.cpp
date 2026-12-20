#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <Arduino.h>
#include <Controls.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Logging.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "MusicApp.h"
#include "activities/ActivityResult.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "MappedInputManager.h"
#include "apps/AudioApps.h"
#include "apps/audioui/AudioUi.h"
#include "apps/audioui/WheelUi.h"
#include "audio/AudioLog.h"
#include "audio/AudioSettings.h"
#include "audio/CoverArt.h"
#if CROSSFADE_AUDIO_LE
#include "audio/LeAudioLink.h"
#include "audio/LeStatusLine.h"
#endif
#include "audio/MusicLibrary.h"
#include "crossfade/settings/CfAudioStatus.h"

// The firmware's renderer and input, defined in main.cpp (the keyboard screen needs them).
extern GfxRenderer renderer;
extern MappedInputManager mappedInputManager;

namespace apps::music {

using namespace apps::audioui;
using audio::MusicLibrary;
using audio::Player;
using audio::PlayState;

namespace {

// The player screen (top) and the wheel (bottom), as drawn in D1-D3.
constexpr int kBarH = 50;
constexpr int kListTop = 56;
constexpr int kRowWheel = 42;
constexpr int kRowFull = 52;
// The wheel: kWheelTop, kWheelInner, wheelCx(), wheelCy() and wheelR() from WheelUi.h.
constexpr float kStepRadians = 3.14159265f / 6.0f;  // 30 degrees per row
constexpr unsigned long kPauseRedrawMs = 280;       // Now Playing: the seek once the ring rests this long
// c.9.9: while a song plays, Now Playing's times and bar move every 5 s (a fast refresh of the changed pixels; the
// render task runs below the earbuds' encoder, priority 1 against 5 on core 1, so it cannot hold the encoder up).
constexpr uint32_t kTimesEveryMs = 5000;
constexpr int kNpCover = 150;  // drawn and made at the same size

enum MenuItem : int { kPlaylists, kArtists, kAlbums, kSongs, kRadio, kShuffleSongs, kSettings, kNowPlaying, kMenuCount };
// The menu's row i as an item: without radio in the build the Radio row is left out.
int menuItem(const int i) { return !radio::Service::available() && i >= kRadio ? i + 1 : i; }
enum SettingItem : int { kSetWheel, kSetShuffle, kSetRepeat, kSetStartVolume, kSetRescan, kSettingCount };
constexpr int kStartVolumes[] = {10, 15, 20, 25, 30, 40};

// Wheel-off tap targets.
// Keys alone (8a) also: the volume row, and with the wheel its MENU and its centre (the resting place).
enum Target : int {
  kRowTarget = 1,
  kNpPrev = 40,
  kNpPlay,
  kNpNext,
  kNpShuffle,
  kNpRepeat,
  kNpFavourite,
  kNpVolume,
  kNpMenu,
  kNpWheel,
};
constexpr unsigned long kHoldMs = 650;
// Now Playing for a station: the star at the right of the "Live" line, and the room a finger gets around it.
constexpr int kStarX = 438, kStarY = 289, kStarSize = 22;
constexpr int kStarTapX = 300, kStarTapY = 270, kStarTapH = 56;

const char* menuLabel(const int i) {
  switch (i) {
    case kPlaylists:
      return tr(STR_MUSIC_PLAYLISTS);
    case kArtists:
      return tr(STR_MUSIC_ARTISTS);
    case kAlbums:
      return tr(STR_MUSIC_ALBUMS);
    case kSongs:
      return tr(STR_MUSIC_SONGS);
    case kRadio:
      return "Radio";
    case kShuffleSongs:
      return tr(STR_MUSIC_SHUFFLE_SONGS);
    case kSettings:
      return tr(STR_SETTINGS_TITLE);
    case kNowPlaying:
      return tr(STR_MUSIC_NOW_PLAYING);
    default:
      return "";
  }
}

const char* repeatLabel(const audio::Repeat r) {
  switch (r) {
    case audio::Repeat::Off:
      return tr(STR_STATE_OFF);
    case audio::Repeat::All:
      return tr(STR_MUSIC_REPEAT_ALL);
    case audio::Repeat::One:
      return tr(STR_MUSIC_REPEAT_ONE);
  }
  return "";
}

void stemOf(const char* path, char* out, const size_t cap) {
  const char* slash = strrchr(path, '/');
  snprintf(out, cap, "%s", slash ? slash + 1 : path);
  char* dot = strrchr(out, '.');
  if (dot && dot != out) *dot = '\0';
}

}  // namespace

void MusicApp::init(const int width, const int height) {
  width_ = width;
  height_ = height;
  wheel_ = audio::settings().wheel != 0;
  keys_.focusOn(restingKey());  // keys alone: Now Playing opens with the ring on its resting place
  stack_[0] = Frame{Level::Menu, 0, 0, 0};
  depth_ = 0;
  Player::get().prepareOutput();  // not the wired USB host: that starts with the first play
  Player::get().snapshot(np_);
  busy_ = Busy::Check;
  busyShown_ = false;
  openOnPlayer_ = audio_apps::takeOpenOnPlayer("music");
  fromHome_ = false;
  full_ = true;
  // 7a-11: opened on the player (Home's carousel or now-playing bar, the sleep screen woken) with music or a station
  // loaded: the player is the first screen drawn. The card's listing ("Checking...": 0.5 to 1.7 s for 377 songs in
  // 7a-9, before the station even showed) waits until the app's own lists are shown (checkIfOwed()). The player needs
  // none of it: a station needs no library, and songs only its index, opened here as the listing would leave it
  // (Home's resume has opened it already; opening it again does nothing).
  if (openOnPlayer_ && (np_.source == audio::Source::Music || radioPlaying())) {
    if (np_.source == audio::Source::Music) MusicLibrary::get().open();
    openOnPlayer_ = false;
    busy_ = Busy::None;
    checkOwed_ = true;
    push(Level::NowPlaying, 0);
    fromHome_ = true;
  }
}

void MusicApp::checkIfOwed() {
  if (!checkOwed_ || cur().level == Level::NowPlaying) return;
  checkOwed_ = false;
  busy_ = Busy::Check;  // the usual "Checking" screen, then the listing (tick())
  busyShown_ = false;
}

void MusicApp::enterPlayerIfAsked() {
  if (!openOnPlayer_) return;
  openOnPlayer_ = false;
  if (blank() || (np_.source != audio::Source::Music && !radioPlaying())) return;
  push(Level::NowPlaying, 0);
  fromHome_ = true;
}

bool MusicApp::fullScreen() const { return wheel_; }

int MusicApp::restingKey() const { return wheel_ ? kNpWheel : kNpPlay; }

bool MusicApp::takeFullRefresh() {
  const bool r = full_;
  full_ = false;
  return r;
}

AppHints MusicApp::hints() const {
  AppHints h;
  h.back = tr(STR_BACK);
  h.confirm = tr(STR_OK_BUTTON);
  return h;
}

// --- Lists -------------------------------------------------------------------

int MusicApp::visibleRows() const {
  if (wheel_) return (kWheelTop - kListTop) / kRowWheel;
  return std::max(1, (d_.height() - kListTop - 2) / kRowFull);
}

const char* MusicApp::levelTitle() const {
  // One level down: the album, artist or playlist by name.
  static char named[96];
  MusicLibrary& lib = MusicLibrary::get();
  const Frame& f = cur();
  if (f.level == Level::AlbumSongs && lib.isOpen()) {
    audio::IndexAlbum al;
    if (lib.index().getAlbum(f.param, al) && al.name[0]) {
      snprintf(named, sizeof(named), "%s", al.name);
      return named;
    }
  } else if (f.level == Level::ArtistAlbums && lib.isOpen()) {
    audio::IndexArtist ar;
    if (lib.index().getArtist(f.param, ar) && ar.name[0]) {
      snprintf(named, sizeof(named), "%s", ar.name);
      return named;
    }
  } else if (f.level == Level::PlaylistSongs && static_cast<int>(f.param) < lib.playlistCount()) {
    snprintf(named, sizeof(named), "%s", lib.playlistName(static_cast<int>(f.param)).c_str());
    return named;
  }
  switch (cur().level) {
    case Level::Menu:
      return tr(STR_APP_MUSIC);
    case Level::Playlists:
    case Level::PlaylistSongs:
      return tr(STR_MUSIC_PLAYLISTS);
    case Level::Artists:
    case Level::ArtistAlbums:
      return tr(STR_MUSIC_ARTISTS);
    case Level::Albums:
    case Level::AlbumSongs:
      return tr(STR_MUSIC_ALBUMS);
    case Level::Songs:
      return tr(STR_MUSIC_SONGS);
    case Level::Settings:
      return tr(STR_SETTINGS_TITLE);
    case Level::NowPlaying:
      return tr(STR_MUSIC_NOW_PLAYING);
    case Level::Radio:
      return radio_.title();
  }
  return "";
}

void MusicApp::loadIds() {
  const Frame& f = cur();
  if (idsFor_ == f.level && idsParam_ == f.param) return;
  ids_.clear();
  idsFor_ = f.level;
  idsParam_ = f.param;
  MusicLibrary& lib = MusicLibrary::get();
  if (!lib.isOpen()) return;
  audio::IndexReader& idx = lib.index();
  switch (f.level) {
    case Level::Songs: {
      const uint32_t n = idx.trackCount();
      ids_.reserve(n);
      for (uint32_t i = 0; i < n; i++) ids_.push_back(idx.trackIdAt(i));
      break;
    }
    case Level::AlbumSongs: {
      audio::IndexAlbum album;
      if (!idx.getAlbum(f.param, album)) break;
      ids_.resize(album.trackCount);
      const int got = idx.albumTracks(f.param, ids_.data(), static_cast<int>(album.trackCount));
      ids_.resize(std::max(0, got));
      break;
    }
    case Level::PlaylistSongs:
      lib.playlistTracks(static_cast<int>(f.param), ids_);
      break;
    default:
      break;
  }
}

int MusicApp::rowCount() const {
  MusicLibrary& lib = MusicLibrary::get();
  switch (cur().level) {
    case Level::Menu:
      return radio::Service::available() ? kMenuCount : kMenuCount - 1;
    case Level::Radio:
      return 0;  // RadioPane's
    case Level::Playlists:
      return lib.playlistCount();
    case Level::Artists:
      return lib.isOpen() ? static_cast<int>(lib.index().artistCount()) : 0;
    case Level::ArtistAlbums: {
      audio::IndexArtist a;
      return lib.isOpen() && lib.index().getArtist(cur().param, a) ? static_cast<int>(a.albumCount) : 0;
    }
    case Level::Albums:
      return lib.isOpen() ? static_cast<int>(lib.index().albumCount()) : 0;
    case Level::Songs:
    case Level::AlbumSongs:
    case Level::PlaylistSongs:
      const_cast<MusicApp*>(this)->loadIds();
      return static_cast<int>(ids_.size());
    case Level::Settings:
      return kSettingCount;
    case Level::NowPlaying:
      return 0;
  }
  return 0;
}

void MusicApp::rowLabel(const int i, char* out, const size_t cap) {
  out[0] = '\0';
  MusicLibrary& lib = MusicLibrary::get();
  audio::IndexReader& idx = lib.index();
  switch (cur().level) {
    case Level::Menu:
      snprintf(out, cap, "%s", menuLabel(menuItem(i)));
      return;
    case Level::Radio:
      return;
    case Level::Playlists:
      snprintf(out, cap, "%s", lib.playlistName(i).c_str());
      return;
    case Level::Artists: {
      audio::IndexArtist a;
      if (idx.getArtist(static_cast<uint32_t>(i), a))
        snprintf(out, cap, "%s", a.name[0] ? a.name : tr(STR_MUSIC_UNKNOWN_ARTIST));
      return;
    }
    case Level::ArtistAlbums: {
      uint32_t albumIdx = 0;
      if (idx.artistAlbums(cur().param, &albumIdx, 1, static_cast<uint32_t>(i)) == 1) {
        audio::IndexAlbum al;
        if (idx.getAlbum(albumIdx, al)) snprintf(out, cap, "%s", al.name);
      }
      return;
    }
    case Level::Albums: {
      audio::IndexAlbum al;
      if (idx.getAlbum(static_cast<uint32_t>(i), al)) snprintf(out, cap, "%s", al.name);
      return;
    }
    case Level::Songs:
    case Level::AlbumSongs:
    case Level::PlaylistSongs: {
      loadIds();
      audio::IndexTrack t;
      if (i < static_cast<int>(ids_.size()) && lib.track(ids_[i], t)) {
        if (t.title[0]) {
          snprintf(out, cap, "%s", t.title);
        } else {
          stemOf(t.path, out, cap);
        }
      }
      return;
    }
    case Level::Settings: {
      const audio::AudioSettings& s = audio::settings();
      switch (i) {
        case kSetWheel:
          snprintf(out, cap, "%s: %s", tr(STR_MUSIC_WHEEL), s.wheel ? tr(STR_STATE_ON) : tr(STR_STATE_OFF));
          return;
        case kSetShuffle:
          snprintf(out, cap, "%s: %s", tr(STR_MUSIC_SHUFFLE), s.shuffle ? tr(STR_STATE_ON) : tr(STR_STATE_OFF));
          return;
        case kSetRepeat:
          snprintf(out, cap, "%s: %s", tr(STR_MUSIC_REPEAT), repeatLabel(static_cast<audio::Repeat>(s.repeat)));
          return;
        case kSetStartVolume:
          snprintf(out, cap, "%s: %d%%", tr(STR_MUSIC_START_VOLUME), s.musicStartVolume);
          return;
        case kSetRescan:
          snprintf(out, cap, "%s", tr(STR_MUSIC_RESCAN));
          return;
        default:
          return;
      }
    }
    case Level::NowPlaying:
      return;
  }
}

void MusicApp::push(const Level level, const uint32_t param) {
  if (depth_ + 1 >= static_cast<int>(sizeof(stack_) / sizeof(stack_[0]))) return;
  stack_[++depth_] = Frame{level, 0, 0, param};
  full_ = true;
  if (level == Level::NowPlaying) keys_.focusOn(restingKey());  // keys alone: the ring starts on its resting place
}

void MusicApp::back() {
  if (depth_ > 0) {
    depth_--;
    full_ = true;
  }
  checkIfOwed();  // out of a player opened first: the lists need the listing
}

void MusicApp::radioRoom() { radio_.setRoom(kListTop, wheel_ ? kWheelTop : d_.height() - 2); }

// What a press on the radio's lists asked of the app.
void MusicApp::radioAct(const RadioPane::Act act) {
  switch (act) {
    case RadioPane::Act::Leave:
      back();
      break;
    case RadioPane::Act::NowPlaying:
      Player::get().snapshot(np_);
      push(Level::NowPlaying, 0);
      break;
    case RadioPane::Act::Keyboard:
      if (!pendingScreen_) {
        pendingScreen_ = new (std::nothrow) KeyboardEntryActivity(renderer, mappedInputManager, "Search", "", 60, InputType::Text);
      }
      break;
    case RadioPane::Act::None:
      break;
  }
  full_ = true;
}

Activity* MusicApp::takeScreen() {
  Activity* s = pendingScreen_;
  pendingScreen_ = nullptr;
  return s;
}

void MusicApp::screenDone(const ActivityResult& result) {
  full_ = true;
  if (result.isCancelled) return;
  const auto* text = std::get_if<KeyboardResult>(&result.data);
  if (text && cur().level == Level::Radio) radio_.searchFor(text->text.c_str());
}

void MusicApp::moveCursor(const int delta) {
  Frame& f = cur();
  if (f.level == Level::NowPlaying) return;
  if (f.level == Level::Radio) {
    radioRoom();
    radio_.move(delta);
    return;
  }
  const int n = rowCount();
  if (n <= 0) return;
  f.cursor = std::max(0, std::min(n - 1, f.cursor + delta));
  const int rows = visibleRows();
  if (f.cursor < f.top) f.top = f.cursor;
  if (f.cursor >= f.top + rows) f.top = f.cursor - rows + 1;
}

void MusicApp::playFrom(const int index, const bool shuffle) {
  pendingQueue_ = index;
  pendingShuffle_ = shuffle;
  busy_ = Busy::Queue;
  busyShown_ = false;
}

void MusicApp::select() {
  Frame& f = cur();
  MusicLibrary& lib = MusicLibrary::get();
  switch (f.level) {
    case Level::Radio:
      radioRoom();
      radioAct(radio_.select());
      return;
    case Level::Menu:
      switch (menuItem(f.cursor)) {
        case kRadio:
          push(Level::Radio, 0);
          radioRoom();
          radio_.enter();
          return;
        case kPlaylists:
          push(Level::Playlists, 0);
          return;
        case kArtists:
          push(Level::Artists, 0);
          return;
        case kAlbums:
          push(Level::Albums, 0);
          return;
        case kSongs:
          push(Level::Songs, 0);
          return;
        case kShuffleSongs:
          if (!lib.isOpen() || lib.index().trackCount() == 0) return;
          push(Level::NowPlaying, 0);
          playFrom(-1, true);
          return;
        case kSettings:
          push(Level::Settings, 0);
          return;
        case kNowPlaying:
          if (np_.source == audio::Source::Music || radioPlaying()) push(Level::NowPlaying, 0);
          return;
        default:
          return;
      }
    case Level::Playlists:
      push(Level::PlaylistSongs, static_cast<uint32_t>(f.cursor));
      return;
    case Level::Artists:
      push(Level::ArtistAlbums, static_cast<uint32_t>(f.cursor));
      return;
    case Level::ArtistAlbums: {
      uint32_t albumIdx = 0;
      if (lib.index().artistAlbums(f.param, &albumIdx, 1, static_cast<uint32_t>(f.cursor)) == 1) {
        push(Level::AlbumSongs, albumIdx);
      }
      return;
    }
    case Level::Albums:
      push(Level::AlbumSongs, static_cast<uint32_t>(f.cursor));
      return;
    case Level::Songs:
    case Level::AlbumSongs:
    case Level::PlaylistSongs: {
      const int at = f.cursor;
      loadIds();
      if (ids_.empty()) return;
      audio::SongIds songs = ids_;
      push(Level::NowPlaying, 0);
      ids_ = std::move(songs);
      playFrom(at, audio::settings().shuffle != 0);
      return;
    }
    case Level::Settings: {
      audio::AudioSettings& s = audio::settings();
      switch (f.cursor) {
        case kSetWheel:
          s.wheel = s.wheel ? 0 : 1;
          wheel_ = s.wheel != 0;
          f.top = 0;
          full_ = true;
          break;
        case kSetShuffle:
          Player::get().setShuffle(s.shuffle == 0);
          break;
        case kSetRepeat:
          Player::get().setRepeat(static_cast<audio::Repeat>((s.repeat + 1) % 3));
          break;
        case kSetStartVolume: {
          int i = 0;
          for (int k = 0; k < 6; k++) {
            if (kStartVolumes[k] == s.musicStartVolume) i = k;
          }
          s.musicStartVolume = static_cast<uint8_t>(kStartVolumes[(i + 1) % 6]);
          break;
        }
        case kSetRescan:
          busy_ = Busy::Check;
          busyShown_ = false;
          Storage.remove("/music/.picco-index/signature.bin");
          break;
        default:
          break;
      }
      audio::saveSettings();
      return;
    }
    case Level::NowPlaying:
      Player::get().togglePause();
      return;
  }
}

// --- Drawing -----------------------------------------------------------------

void MusicApp::drawTitleBar(const char* title) {
  const bool ours = np_.source == audio::Source::Music || radioPlaying();
  const bool playing = ours && np_.state == PlayState::Playing;
  const bool paused = ours && np_.state == PlayState::Paused;
  if (playing) icon(d_, Icon::Play, 14, 12, 26);
  if (paused) icon(d_, Icon::Pause, 14, 12, 26);
  textCenter(d_, sansLarge(), width_ / 2, 10, title, 300);
  battery(d_, 420, 15, 44, 22, batteryPercent());
  d_.fillRect(0, kBarH, width_, 3, true);
}

void MusicApp::drawList() {
  const int n = rowCount();
  const int rows = visibleRows();
  const int rowH = wheel_ ? kRowWheel : kRowFull;
  Frame& f = cur();
  if (f.cursor >= n) f.cursor = std::max(0, n - 1);
  if (f.top > f.cursor) f.top = f.cursor;
  if (n == 0) {
    const char* empty = noMusic_ ? tr(STR_MUSIC_NO_MUSIC)
                                 : cur().level == Level::Playlists ? tr(STR_MUSIC_NO_PLAYLISTS) : tr(STR_MUSIC_EMPTY);
    const Face fc = sansBody();
    d_.setFace(fc.id, fc.style);
    auto lines = d_.wrapText(empty, width_ - 60, 6);
    int y = kListTop + 30;
    for (const auto& l : lines) {
      textCenter(d_, fc, width_ / 2, y, l.c_str());
      y += lineHeight(d_, fc);
    }
    return;
  }
  char label[160];
  for (int r = 0; r < rows; r++) {
    const int i = f.top + r;
    if (i >= n) break;
    const int y = kListTop + r * rowH;
    rowLabel(i, label, sizeof(label));
    drawListRow(d_, width_, y, rowH, label, i == f.cursor, true);
    if (!wheel_) d_.addTarget(0, y, width_, rowH, kRowTarget + r);
  }
}

// 7a, Now Playing for a station (design Radio-NowPlaying): its logo or the radio sign, its name, what it says is on,
// its genre and country; "Live" where a song has its bar and times; the volume as for a song.
void MusicApp::drawRadioPlaying() {
  char buf[200];
  if (np_.count > 0) {
    snprintf(buf, sizeof(buf), "Radio \xC2\xB7 %d of %d", np_.index + 1, np_.count);
  } else {
    snprintf(buf, sizeof(buf), "Radio");
  }
  textFrom(d_, sansBody(), 20, 56, buf);
  if (!cover(d_, np_.cover, 20, 96, kNpCover, false, audio::blankart::Kind::Radio)) covers_.want(np_.cover, kNpCover);
  const int columnW = width_ - 20 - 188;
  textOwn(d_, sansLarge(), 188, columnW, 100, np_.title, true, 276);
  // What the station says is on, "Artist - Title" as most stations write it (split at the first " - "; with none, all of
  // it is the title). The title takes up to two lines, wrapped at words and ended with "..." if still too long; then the
  // artist, then the genre and country, one line each. Each line sits straight under the one before: no blank gaps.
  const int lineW = std::min(276, columnW);
  char line1[200];
  char line2[200];
  line1[0] = line2[0] = '\0';
  snprintf(buf, sizeof(buf), "%s", np_.artist);
  const char* title = buf;
  const char* artist = "";
  char* dash = strstr(buf, " - ");
  if (dash) {
    *dash = '\0';
    title = dash + 3;
    artist = buf;
  }
  if (title[0]) {
    const Face fb = sansBody();
    d_.setFace(fb.id, fb.style);
    if (d_.getTextWidth(title) <= lineW) {
      snprintf(line1, sizeof(line1), "%s", title);
    } else {
      // The longest start that fits: ending at a space, or, for a first word wider than the line, at a letter.
      const size_t len = strlen(title);
      size_t cut = 0;
      size_t hard = 0;
      for (size_t i = 1; i <= len; i++) {
        if (i < len && (static_cast<uint8_t>(title[i]) & 0xC0) == 0x80) continue;  // inside a UTF-8 letter
        if (d_.getTextWidth(title, i) > lineW) break;
        hard = i;
        if (i == len || title[i] == ' ') cut = i;
      }
      if (cut == 0) cut = hard > 0 ? hard : std::min<size_t>(len, 1);
      snprintf(line1, sizeof(line1), "%.*s", static_cast<int>(cut), title);
      const char* rest = title + cut;
      while (*rest == ' ') rest++;
      snprintf(line2, sizeof(line2), "%s", rest);
    }
  }
  int y = 140;
  if (line1[0]) {
    textOwn(d_, sansBody(), 188, columnW, y, line1, true, lineW);
    y += 32;
  }
  if (line2[0]) {
    textOwn(d_, sansBody(), 188, columnW, y, line2, true, lineW);  // cut off with "..." if it is still too long
    y += 32;
  }
  if (artist[0]) {
    textOwn(d_, sansBody(), 188, columnW, y, artist, true, lineW);
    y += 32;
  }
  if (np_.album[0]) textOwn(d_, sansSmall(), 188, columnW, y + (y > 140 ? 6 : 0), np_.album, true, lineW);
  d_.fillRect(20, 270, 440, 3, true);
  const char* state = np_.failed                            ? "Not available"
                      : np_.state != PlayState::Playing     ? "Stopped"
                      : np_.radioLive                       ? "Live"
                      // The station answered and its sound is being collected (the start, or a refill).
                      : radio::Service::get().phase() == radio::Phase::Buffering ? "Buffering\xE2\x80\xA6"
                                                            : "Connecting\xE2\x80\xA6";
  int x = 20;
  if (np_.state == PlayState::Playing && np_.radioLive) {
    d_.fillCircle(27, 301, 7, true);
    x = 44;
  }
  text(d_, sansLarge(), x, 286, state);
  // The star: tapped, the station becomes a favourite or stops being one. Filled with the word when it is one.
  RadioPane::drawHeart(d_, kStarX, kStarY, kStarSize, true, !np_.radioFavourite);
  if (np_.radioFavourite) textRight(d_, sansBodyBold(), kStarX - 8, 288, "Favorite");
  d_.addTarget(kStarTapX, kStarTapY, width_ - kStarTapX, kStarTapH, kNpFavourite);
  // Keys alone: the star and its word as one stop.
  const int starX = kStarX - 8 - 100;
  keys_.add(starX, kStarY - 8, kStarX + kStarSize + 8 - starX, kStarSize + 16, kNpFavourite);
}

void MusicApp::drawNowPlaying() {
  if (radioPlaying()) {
    drawRadioPlaying();
  } else if (np_.source != audio::Source::Music) {
    textCenter(d_, sansBody(), width_ / 2, 150, tr(STR_MUSIC_NOTHING_PLAYING), width_ - 40);
    return;
  }
  char buf[96];
  int countW = 110;
  if (!radioPlaying()) {
    // "2 of 12": right to left at the right. The cover, the controls and the bars keep their places; the lines beside
    // the cover sit by their own direction (AudioUi.h textOwn).
    snprintf(buf, sizeof(buf), tr(STR_MUSIC_N_OF_M_FORMAT), np_.index + 1, np_.count);
    countW = textFrom(d_, sansBody(), 20, 56, buf);
    if (!cover(d_, np_.cover, 20, 96, kNpCover, false))
      covers_.want(np_.cover, kNpCover);  // made on a tick, then redrawn
    noteNoCover(d_, np_, kNpCover);
    const int columnW = width_ - 20 - 188;
    textOwn(d_, sansLarge(), 188, columnW, 100, np_.title, true, 276);
    textOwn(d_, sansBody(), 188, columnW, 140, np_.artist, true, 276);
    textOwn(d_, sansBody(), 188, columnW, 172, np_.album, true, 276);
    snprintf(buf, sizeof(buf), "%s %s \xC2\xB7 %s %s", tr(STR_MUSIC_SHUFFLE),
             np_.shuffle ? tr(STR_STATE_ON) : tr(STR_STATE_OFF), tr(STR_MUSIC_REPEAT), repeatLabel(np_.repeat));
    textOwn(d_, sansSmall(), 188, columnW, 210, buf, true, 276);
    // c.9.9: while the ring scrubs, the bar and times show where the seek will land (it runs when the ring rests).
    const uint32_t pos = scrubSteps_ != 0 && np_.durationMs > 0
                             ? audio::scrubTarget(np_.positionMs, scrubSteps_, np_.durationMs)
                             : np_.positionMs;
    const int permille = np_.durationMs ? static_cast<int>(static_cast<uint64_t>(pos) * 1000 / np_.durationMs) : 0;
    pill(d_, 20, 272, 440, 20, permille);
    clock(pos, buf, sizeof(buf));
    text(d_, sansLarge(), 20, 298, buf);
    remaining(np_.durationMs > pos ? np_.durationMs - pos : 0, buf, sizeof(buf));
    textRight(d_, sansLarge(), 460, 298, buf);
  }
  // Volume: speaker, one solid bar, the percentage.
  constexpr int kVolY = 366;  // the bar's centre line
  icon(d_, Icon::Speaker, 18, kVolY - 13, 26);
  snprintf(buf, sizeof(buf), "%d%%", np_.volume);
  const Face vf = sansBodyBold();
  const int vw = textWidth(d_, vf, "100%");
  textRight(d_, vf, 460, kVolY - lineStep(d_, vf) / 2 - 2, buf);
  volumeBar(d_, 54, kVolY - 7, 460 - vw - 12 - 54, 14, np_.volume);
  addVolumeRow(keys_, 480, kNpVolume);  // keys alone: the row on its 480 px design (its right end at 460)
  if (!np_.outputReady) {
    const bool earbuds = audio::Player::get().outputRoute() == audio::OutputRoute::LeAudio;
    // 6p: the earbuds' note names the device as Settings > Audio does (a pair, a single device, LE Audio).
    char leNote[96];
    const char* note =
        earbuds ? cf::settings::leNotConnectedNote(leNote, sizeof(leNote)) : tr(STR_AUDIO_NO_EARPHONES_SHORT);
#if CROSSFADE_AUDIO_LE
    // 4c: while the earbud link looks for them (a play asked for them, or they dropped off), the note says so.
    if (audio::LeLink* link = earbuds ? audio::defaultLeLink() : nullptr) {
      audio::LeLinkStatus st;
      link->status(st);
      const audio::LeLine line = audio::leStatusLine(st);
      if (line == audio::LeLine::Looking) note = tr(STR_AUDIO_LE_LOOKING);
      if (line == audio::LeLine::Connecting) note = tr(STR_AUDIO_LE_CONNECTING);
      if (line == audio::LeLine::Reconnecting) note = tr(STR_AUDIO_LE_RECONNECTING);
    }
#endif
    // Right to left at the left, across from "2 of 12"; a note too long for the room beside it goes on a second line.
    const Face nf = sansTiny();
    const int room = 460 - 20 - countW - 16;
    if (textWidth(d_, nf, note) <= room) {
      textTo(d_, nf, 460, 66, note);
    } else {
      d_.setFace(nf.id, nf.style);
      int ny = 66;
      for (const auto& l : d_.wrapText(note, room, 2)) {
        textTo(d_, nf, 460, ny, l.c_str());
        ny += lineStep(d_, nf);
      }
    }
  }
  if (!wheel_) {
    // Wheel off: big buttons below.
    const bool playing = np_.state == PlayState::Playing;
    circle(d_, 60, 420, 90, false);
    icon(d_, Icon::Prev, 60 + 25, 445, 40);
    circle(d_, 180, 405, 120, true);
    icon(d_, playing ? Icon::Pause : Icon::Play, 180 + 33, 438, 54, false);
    circle(d_, 330, 420, 90, false);
    icon(d_, Icon::Next, 330 + 25, 445, 40);
    d_.addTarget(60, 420, 90, 90, kNpPrev);
    d_.addTarget(180, 405, 120, 120, kNpPlay);
    d_.addTarget(330, 420, 90, 90, kNpNext);
    // Keys alone: the three as one line (their boxes as tall as play / pause's, so the walk goes along it), each
    // ringed round.
    keys_.add(60, 405, 90, 120, kNpPrev, 0, KeyPage::Ring::Round);
    keys_.add(180, 405, 120, 120, kNpPlay, 0, KeyPage::Ring::Round);
    keys_.add(330, 405, 90, 120, kNpNext, 0, KeyPage::Ring::Round);
    if (!radioPlaying()) {
      circle(d_, 160, 560, 64, np_.shuffle);
      icon(d_, Icon::Shuffle, 160 + 16, 576, 32, !np_.shuffle);
      circle(d_, 256, 560, 64, np_.repeat != audio::Repeat::Off);
      icon(d_, Icon::Repeat, 256 + 16, 576, 32, np_.repeat == audio::Repeat::Off);
      d_.addTarget(160, 560, 64, 64, kNpShuffle);
      d_.addTarget(256, 560, 64, 64, kNpRepeat);
      keys_.add(160, 560, 64, 64, kNpShuffle, 0, KeyPage::Ring::Round);
      keys_.add(256, 560, 64, 64, kNpRepeat, 0, KeyPage::Ring::Round);
    }
  }
}

void MusicApp::drawWheel() {
  d_.fillRect(0, kWheelTop, width_, 3, true);
  // Ring and centre.
  d_.fillCircle(wheelCx(), wheelCy(), wheelR(), false);
  ring(d_, wheelCx(), wheelCy(), wheelR(), 4);
  ring(d_, wheelCx(), wheelCy(), kWheelInner, 4);
  // MENU, previous, next, play/pause.
  drawMenuWord(d_);
  icon(d_, Icon::Prev, wheelCx() - wheelR() + 30, wheelCy() - 18, 36);
  icon(d_, Icon::Next, wheelCx() + wheelR() - 66, wheelCy() - 18, 36);
  icon(d_, Icon::PlayPause, wheelCx() - 18, wheelCy() + wheelR() - 62, 36);
}

void MusicApp::drawBusy() {
  drawTitleBar(tr(STR_APP_MUSIC));
  char buf[96];
  if (busy_ == Busy::Scan) {
    snprintf(buf, sizeof(buf), tr(STR_MUSIC_READING_FORMAT), MusicLibrary::get().scanDone(),
             MusicLibrary::get().scanTotal());
  } else if (busy_ == Busy::Queue) {
    snprintf(buf, sizeof(buf), "%s", tr(STR_AUDIO_OPENING));
  } else {
    snprintf(buf, sizeof(buf), "%s", tr(STR_MUSIC_CHECKING));
  }
  textCenter(d_, sansLarge(), width_ / 2, 170, buf, width_ - 40);
}

void MusicApp::drawNoMusic() {
  drawTitleBar(tr(STR_APP_MUSIC));
  const Face fc = sansBody();
  d_.setFace(fc.id, fc.style);
  auto lines = d_.wrapText(tr(STR_MUSIC_NO_MUSIC), width_ - 60, 10);
  int y = 90;
  for (const auto& l : lines) {
    textCenter(d_, fc, width_ / 2, y, l.c_str());
    y += lineHeight(d_, fc);
  }
}

void MusicApp::draw() {
  // Full-screen frames are drawn over the last one: start from white.
  width_ = d_.width();
  height_ = d_.height();  // the canvas size changes with the wheel setting
  // c.9.9: a frame this app asked for to show a wheel step or the times changes only the player screen above the
  // wheel. In an Update pass the framebuffer still holds the wheel the last full frame drew, so it is not drawn again
  // (the ring and its labels, on a core the earbuds' encoder keeps about 70 % busy). Other frames (after the light
  // panel, say) draw everything.
  const bool topOnly = topOnlyFrame_ && wheel_ && d_.pass() == AppPass::Update;
  topOnlyFrame_ = false;
  d_.fillRect(0, 0, width_, topOnly ? kWheelTop : height_, false);
  wheelFrames_.drawn(millis());
  drawnPosMs_ = np_.positionMs;
  covers_.clear();
  dirty_ = false;
  keys_.clear();
  if (busy_ != Busy::None) {
    busyShown_ = true;
    busyDrawn_ = millis();
    drawBusy();
  } else if (blank()) {
    drawNoMusic();
  } else if (cur().level == Level::NowPlaying) {
    drawTitleBar(tr(STR_MUSIC_NOW_PLAYING));
    drawNowPlaying();
    if (wheel_) addWheelKeys(keys_, d_, kNpMenu, kNpWheel);  // keys alone: MENU and the centre
  } else if (cur().level == Level::Radio) {
    drawTitleBar(radio_.title());
    radioRoom();
    radio_.draw(d_, width_, wheel_ ? -1 : kRowTarget);
  } else {
    drawTitleBar(levelTitle());
    drawList();
  }
  // Keys alone: a ring on MENU or the centre is in the wheel's part of the screen, which a frame that keeps the wheel
  // does not draw; such a frame draws the wheel again when the ring comes onto it or leaves it.
  const bool player = busy_ == Busy::None && !blank() && cur().level == Level::NowPlaying;
  const bool ringOnWheel = wheel_ && player && keys_.focusFrom(kWheelTop);
  if (wheel_ && (!topOnly || ringOnWheel != wheelRingShown_)) {
    if (topOnly) d_.fillRect(0, kWheelTop, width_, height_ - kWheelTop, false);
    drawWheel();
  }
  wheelRingShown_ = ringOnWheel;
  if (player) keys_.ring(d_);  // keys alone: the ring on the control the keys are on
  // The volume card, where the screen does not show the volume itself.
  if (cardShown_) {
    const int top = wheel_ ? (kWheelTop - kVolumeCardH) / 2 + 16 : (height_ - kVolumeCardH) / 2;
    volumeCard(d_, width_ / 2, top, np_.volume);
  }
}

// Main task, no render lock (see App::volumeKey): the earphones get the new
// volume now; tick() redraws when the screen is free.
void MusicApp::volumeKey(const int direction, const bool repeat) { volumeKeys_.key(direction, repeat); }

// Seeks to where the ring's steps since the last seek point.
void MusicApp::applyScrub() {
  if (scrubSteps_ == 0) return;
  Player::get().snapshot(np_);
  if (np_.source == audio::Source::Music && np_.durationMs > 0) {
    Player::get().seekInItem(audio::scrubTarget(np_.positionMs, scrubSteps_, np_.durationMs));
  }
  scrubSteps_ = 0;
  Player::get().snapshot(np_);
}

// c.9.9: called with the render lock held (tick(), handleTouch()), so the last frame and its refresh are done: one
// log line per frame that showed a wheel step, with the step-to-screen time.
void MusicApp::logWheelFrame() {
  uint32_t total = 0;
  uint32_t waited = 0;
  if (wheelFrames_.takeDone(millis(), total, waited)) {
    LOG_INF("MUSIC",
            "wheel step on screen: %lu ms from the step to the refresh done (%lu ms of it before the frame began)",
            static_cast<unsigned long>(total), static_cast<unsigned long>(waited));
  }
}

bool MusicApp::tick() {
  logWheelFrame();
  // Keys alone: Confirm is up on a pass after a station list came (tick() runs on a pass that took no key, so none was
  // let go in it).
  if (!confirmUpSeen_ && !mappedInputManager.isPressed(MappedInputManager::Button::Confirm)) confirmUpSeen_ = true;
  MusicLibrary& lib = MusicLibrary::get();
  if (busy_ == Busy::Check) {
    if (!busyShown_) return false;
    noMusic_ = !Storage.exists(audio::kMusicDir);
    if (noMusic_) {
      busy_ = Busy::None;
      full_ = true;
      return true;
    }
    if (lib.checkForChanges() && lib.beginScan()) {
      busy_ = Busy::Scan;
      busyShown_ = false;
      return true;
    }
    lib.open();
    busy_ = Busy::None;
    idsFor_ = Level::Menu;
    enterPlayerIfAsked();
    full_ = true;
    return true;
  }
  if (busy_ == Busy::Scan) {
    if (lib.scanStep()) {
      // Show progress every few seconds.
      return millis() - busyDrawn_ > 3000;
    }
    busy_ = Busy::None;
    idsFor_ = Level::Menu;
    enterPlayerIfAsked();
    full_ = true;
    return true;
  }
  if (busy_ == Busy::Queue) {
    if (!busyShown_) return false;
    busy_ = Busy::None;
    if (pendingQueue_ < 0) {
      // Shuffle Songs: every song, mixed.
      audio::SongIds all(lib.isOpen() ? lib.index().trackCount() : 0);
      for (size_t i = 0; i < all.size(); i++) all[i] = static_cast<uint32_t>(i);
      if (!all.empty()) {
        const int start = static_cast<int>(random(static_cast<long>(all.size())));
        Player::get().playSongs(all, start, true, true);
        Player::get().setShuffle(true);
      }
    } else {
      Player::get().playSongs(ids_, pendingQueue_, pendingShuffle_);
    }
    Player::get().snapshot(np_);
    full_ = true;
    return true;
  }
  // Volume keys since the last frame: one redraw with the latest value.
  if (volumeKeys_.takeRedraw()) {
    Player::get().snapshot(np_);
    // Now Playing shows the volume itself; elsewhere a card does.
    cardShown_ = !(busy_ == Busy::None && !blank() && cur().level == Level::NowPlaying &&
                   (np_.source == audio::Source::Music || radioPlaying()));
    return true;
  }
  if (cardShown_ && volumeKeys_.cardTimeUp()) {
    cardShown_ = false;
    return true;
  }
  // 7a-2: the finger has stayed where it came down: a long press, acted on while it is still down.
  if (busy_ == Busy::None && pressLive_ && !dragMoved_ && millis() - pressMs_ >= kHoldMs) {
    pressLive_ = false;
    if (radioHold(pressX_, pressY_)) {
      heldDone_ = true;
      return true;
    }
  }
  // 7a: the radio's lists (one that needs the network is fetched here, after the frame that says "Loading").
  if (busy_ == Busy::None && cur().level == Level::Radio) {
    radio::Service::get().browsing();
    if (radio_.tick()) {
      full_ = true;
      // Keys alone: the fetch held the main task, so a Confirm pressed meanwhile is only seen now (focusKey()).
      if (keysOnly()) confirmUpSeen_ = false;
      return true;
    }
  }
  // A missing cover: made once (one that cannot be made is not tried again, so no redraw loop).
  if (busy_ == Busy::None && covers_.tick()) return true;
  // A drag on the wheel: each step asked for its frame (handleTouch()). On Now Playing the seek runs once the ring
  // rests, then the frame with the new position; a step no frame has shown yet is drawn now.
  if (scrubSteps_ != 0 && !keyScrub_ && millis() - lastMove_ >= kPauseRedrawMs) {
    applyScrub();
    topOnlyFrame_ = true;
    return true;
  }
  if (dirty_ && millis() - lastMove_ >= kPauseRedrawMs) {
    topOnlyFrame_ = true;
    return true;
  }
  audio::NowPlaying now;
  Player::get().snapshot(now);
  const bool changed = now.version != np_.version || now.state != np_.state;
  np_ = now;
  if (changed) return true;
  // The song's times and bar: every 5 s while it plays (c.9.9; c.8.3 to c.9.8 only when the minute changed, so they
  // stood still between presses). A fast refresh changes only their pixels; the wheel is not drawn again.
  if (cur().level == Level::NowPlaying && np_.source == audio::Source::Music && np_.state == PlayState::Playing && scrubSteps_ == 0 &&
      audio::timesDue(drawnPosMs_, np_.positionMs, kTimesEveryMs)) {
    drawnPosMs_ = np_.positionMs;  // asked for: a tick before the frame starts does not ask again
    topOnlyFrame_ = true;
    return true;
  }
  return false;
}

// --- Input -------------------------------------------------------------------

bool MusicApp::handleInput(const AppButton button) {
  // The side buttons are volume keys on every screen: volumeKey().
  if (button == AppButton::Up || button == AppButton::Down) return true;
  if (busy_ != Busy::None) return button != AppButton::Back;
  switch (button) {
    case AppButton::Back:
      if (atRoot() || blank()) return false;
      if (cur().level == Level::Radio) {
        radioAct(radio_.back());
        return true;
      }
      if (fromHome_ && depth_ == 1 && cur().level == Level::NowPlaying) return false;  // back to Home
      back();
      return true;
    case AppButton::Up:
    case AppButton::Down:
      return true;  // handled above
    case AppButton::Left:
    case AppButton::Right: {
      // ◀ ▶ and sideways swipes: a page of the list, or the previous / next
      // song on Now Playing.
      const int dir = button == AppButton::Left ? -1 : 1;
      if (cur().level == Level::NowPlaying) {
        if (np_.source == audio::Source::Music || radioPlaying()) Player::get().skip(dir);
        Player::get().snapshot(np_);
      } else if (cur().level == Level::Radio) {
        radioRoom();
        radio_.page(dir);
      } else {
        const int rows = std::max(1, visibleRows());
        Frame& f = cur();
        const int n = rowCount();
        if (n > 0) {
          f.top = std::max(0, std::min(std::max(0, n - rows), f.top + dir * rows));
          f.cursor = std::max(f.top, std::min(f.top + rows - 1, std::min(n - 1, f.cursor + dir * rows)));
        }
      }
      return true;
    }
    case AppButton::Confirm:
      if (!blank()) select();
      return true;
  }
  return true;
}

// --- Keys alone (8a, apps/audioui/AudioKeys.h) -----------------------------------------------------------------

App::KeyResult MusicApp::focusKey(const cf::ui::FocusKey& key) {
  using Kind = cf::ui::FocusKey::Kind;
  if (key.kind == Kind::Back) {
    hold_.cancel();
    keyScrub_ = false;
    if (scrubSteps_ != 0) applyScrub();
    // The radio's "Loading…" before its fetch has begun: that list is not fetched, and Back goes back a level.
    if (busy_ == Busy::None && cur().level == Level::Radio && radio_.cancel()) {
      full_ = true;
      return KeyResult::Redraw;
    }
    return handleInput(AppButton::Back) ? KeyResult::Redraw : KeyResult::Close;
  }
  // A Confirm pressed while a station list was fetched (the main task held) and let go after it came: not a choice of
  // a row the list had not yet shown.
  if (key.kind == Kind::Confirm && !confirmUpSeen_) return KeyResult::None;
  if (busy_ != Busy::None || blank()) return KeyResult::None;  // Back (above) is the one key that works meanwhile
  if (cur().level == Level::NowPlaying) return playerKey(key);
  if (cur().level == Level::Radio) return radioKey(key);
  return listKey(key);
}

// The radio's lists (RadioPane): as the other lists (one row a press, Left/Right a page, Confirm chooses, Confirm held
// makes a station a favourite or no longer one). While a list is fetched ("Loading…") the keys do nothing but Back
// (focusKey()); a press that changes nothing draws nothing.
App::KeyResult MusicApp::radioKey(const cf::ui::FocusKey& key) {
  using Kind = cf::ui::FocusKey::Kind;
  radioRoom();
  if (radio_.busy()) return KeyResult::None;
  switch (key.kind) {
    case Kind::Up:
    case Kind::Down:
      return radio_.step(key.kind == Kind::Down ? 1 : -1, !key.repeat) ? KeyResult::Redraw : KeyResult::None;
    case Kind::Left:
    case Kind::Right: {
      if (key.release) return KeyResult::None;
      // A page (the older button firmware's Music: ◀ ▶ a page of the list); right to left Left is the next one.
      const int dir = cf::ui::sideStep(key.kind == Kind::Right, cf::rtl());
      if (!radio_.page(dir)) return KeyResult::None;
      return KeyResult::Redraw;
    }
    case Kind::Confirm: {
      if (key.repeat) {
        // Held on a station: a favourite, or no longer one (the long touch). Elsewhere nothing.
        if (!radio_.longPress()) return KeyResult::None;
        full_ = true;
        return KeyResult::Redraw;
      }
      const int depth = radio_.depth();
      const RadioPane::Act act = radio_.select();
      if (act == RadioPane::Act::None && !radio_.busy() && radio_.depth() == depth) return KeyResult::None;
      radioAct(act);
      return KeyResult::Redraw;
    }
    default:
      return KeyResult::None;
  }
}

// The lists (the menu, Playlists, Artists, Albums, Songs, Settings; the radio's are radioKey()'s): the solid row is
// the cursor.
App::KeyResult MusicApp::listKey(const cf::ui::FocusKey& key) {
  using Kind = cf::ui::FocusKey::Kind;
  switch (key.kind) {
    case Kind::Up:
    case Kind::Down: {
      const int delta = key.kind == Kind::Down ? 1 : -1;
      Frame& f = cur();
      const int n = rowCount();
      const int to = listStep(f.cursor, n, delta, key.repeat);
      if (to < 0 || to == f.cursor) return KeyResult::None;
      f.cursor = to;
      const int rows = std::max(1, visibleRows());
      if (f.cursor < f.top) f.top = f.cursor;
      if (f.cursor >= f.top + rows) f.top = f.cursor - rows + 1;
      return KeyResult::Redraw;
    }
    case Kind::Left:
    case Kind::Right: {
      if (key.release) return KeyResult::None;
      // A page (the older button firmware's Music: ◀ ▶ a page of the list); right to left Left is the next one.
      const int dir = cf::ui::sideStep(key.kind == Kind::Right, cf::rtl());
      Frame& f = cur();
      const int before = f.cursor;
      const int beforeTop = f.top;
      f.cursor = listPage(f.cursor, f.top, std::max(1, visibleRows()), rowCount(), dir);
      return f.cursor != before || f.top != beforeTop ? KeyResult::Redraw : KeyResult::None;
    }
    case Kind::Confirm:
      select();  // held: as a press
      return KeyResult::Redraw;
    default:
      return KeyResult::None;
  }
}

// Now Playing (AudioKeys.h): Up/Down walk the ring through the screen's stops top to bottom (the station's star, the
// volume row, MENU, the centre; with the wheel off the buttons), a press going round at the ends. Left/Right are the
// wheel's left and right wherever the ring is: let go at once the previous / next song or station, held a scrub
// through the song (one wheel step a repeat, the seek when let go) or for a station the station before or after,
// once a hold; on the volume row they change the volume instead. Confirm does what a tap on the ringed stop does (on
// the centre, its press: play / pause; held there on a station, the long touch: a favourite or no longer one).
App::KeyResult MusicApp::playerKey(const cf::ui::FocusKey& key) {
  using Kind = cf::ui::FocusKey::Kind;
  Player& p = Player::get();
  cf::ui::Hit at{};
  const bool on = keys_.current(at);
  const bool volume = on && at.id == kNpVolume;
  switch (key.kind) {
    case Kind::Up:
    case Kind::Down:
      return keys_.walk(key.kind == Kind::Down ? 1 : -1, !key.repeat) < 0 ? KeyResult::None : KeyResult::Redraw;
    case Kind::Left:
    case Kind::Right: {
      const bool right = key.kind == Kind::Right;
      if (volume && !hold_.holding()) {
        // A level: the press and its repeats step it (5 %), as the side keys do on a touch reader; nothing on the
        // release. The frame changes only the part above the wheel, as a volume key's does.
        if (key.release) return KeyResult::None;
        hold_.cancel();
        volumeKeys_.key(right ? 1 : -1, key.repeat);
        volumeKeys_.takeRedraw();  // drawn now: no second frame from tick()
        p.snapshot(np_);
        topOnlyFrame_ = true;
        return KeyResult::Redraw;
      }
      const cf::ui::SideHoldStep s = hold_.update(key);
      switch (s.kind) {
        case cf::ui::SideHoldStep::Kind::Tap:
          // The wheel's left or right (as drawn: the previous song at the left, right to left too).
          if (np_.source == audio::Source::Music || radioPlaying()) p.skip(s.right ? 1 : -1);
          p.snapshot(np_);
          return KeyResult::Redraw;
        case cf::ui::SideHoldStep::Kind::Hold:
          if (radioPlaying()) {
            if (s.steps != 1) return KeyResult::None;
            p.skip(s.right ? 1 : -1);  // a station: the next or the previous one, once a hold
            p.snapshot(np_);
            return KeyResult::Redraw;
          }
          if (np_.source != audio::Source::Music || np_.durationMs == 0) return KeyResult::None;
          if (scrubSteps_ == 0) p.snapshot(np_);
          scrubSteps_ += s.right ? 1 : -1;
          keyScrub_ = true;
          lastMove_ = millis();
          topOnlyFrame_ = true;  // as a wheel step's frame
          return KeyResult::Redraw;
        case cf::ui::SideHoldStep::Kind::End:
          if (!keyScrub_) return KeyResult::None;
          keyScrub_ = false;
          applyScrub();
          topOnlyFrame_ = true;
          return KeyResult::Redraw;
        case cf::ui::SideHoldStep::Kind::None:
          break;
      }
      return KeyResult::None;
    }
    case Kind::Confirm: {
      if (!on) return KeyResult::None;
      switch (at.id) {
        case kNpWheel:
          // The centre: held on a station, as the long touch there; else its press (select(): play / pause).
          if (key.repeat && radioPlaying()) {
            if (!RadioPane::toggleCurrentFavourite()) return KeyResult::None;
          } else {
            select();
          }
          break;
        case kNpMenu:
          menuTap();  // up a level (Now Playing is never the top one)
          return closeRequested_ ? KeyResult::Close : KeyResult::Redraw;
        case kNpVolume:
          return KeyResult::None;  // nothing to tap on the row
        default:
          // The star; with the wheel off the buttons: as a tap on them.
          if (tapTarget(at.id, at.x + at.w / 2, at.y + at.h / 2, false) == AppTap::None) return KeyResult::None;
          break;
      }
      p.snapshot(np_);
      return KeyResult::Redraw;
    }
    default:
      return KeyResult::None;
  }
}

// MENU: up a level, and out of the app from the top one (the wheel screen has no header or bar; until c.8.3 MENU did
// nothing there and the only ways out were edge swipes).
void MusicApp::menuTap() {
  if (atRoot() || blank()) {
    closeRequested_ = true;
  } else if (cur().level == Level::Radio) {
    radioAct(radio_.back());
  } else {
    back();
  }
}

void MusicApp::wheelTapAt(const int x, const int y) {
  const int dx = x - wheelCx();
  const int dy = y - wheelCy();
  const float dist = sqrtf(static_cast<float>(dx * dx + dy * dy));
  if (dist <= kWheelInner) {
    if (!blank()) select();
    return;
  }
  if (dist > wheelR()) return;
  const float a = atan2f(static_cast<float>(dy), static_cast<float>(dx));  // 0 = right, +pi/2 = down
  const float q = 3.14159265f / 4.0f;
  Player& p = Player::get();
  if (a > -3 * q && a < -q) {
    menuTap();
  } else if (a >= -q && a <= q) {
    p.skip(1);
  } else if (a > q && a < 3 * q) {
    p.togglePause();
  } else {
    p.skip(-1);
  }
  Player::get().snapshot(np_);
}

// A long press at (x, y): on a station's row, or on the centre with a station under the cursor or playing, the
// station becomes a favourite or stops being one. True: it did, and the screen is drawn again.
bool MusicApp::radioHold(const int x, const int y) {
  const int dx = x - wheelCx();
  const int dy = y - wheelCy();
  const bool centre = wheel_ && y >= kWheelTop && sqrtf(static_cast<float>(dx * dx + dy * dy)) <= kWheelInner;
  if (cur().level == Level::Radio) {
    radioRoom();
    if (!centre && !radio_.cursorTo(y)) return false;
    if (!radio_.longPress()) return false;
    full_ = true;
    return true;
  }
  if (cur().level == Level::NowPlaying && radioPlaying() && centre) {
    if (!RadioPane::toggleCurrentFavourite()) return false;
    Player::get().snapshot(np_);
    return true;
  }
  return false;
}

bool MusicApp::handleTouch(const AppTouch kind, const int x, const int y) {
  logWheelFrame();
  const int dx = x - wheelCx();
  const int dy = y - wheelCy();
  const float dist = sqrtf(static_cast<float>(dx * dx + dy * dy));
  if (busy_ != Busy::None) {
    // While the library is read only MENU works: it leaves the app.
    if (kind == AppTouch::Tap && dist > kWheelInner && dist <= wheelR() && dy < 0 && std::abs(dx) < -dy) {
      closeRequested_ = true;
    }
    return false;
  }
  switch (kind) {
    case AppTouch::Down:
      pressMs_ = millis();
      pressX_ = x;
      pressY_ = y;
      pressLive_ = true;
      heldDone_ = false;
      dragging_ = dist > kWheelInner && dist <= wheelR() + 30 && y > kWheelTop;
      dragMoved_ = false;
      angleAcc_ = 0.0f;
      turnDir_ = 0;
      lastAngle_ = atan2f(static_cast<float>(dy), static_cast<float>(dx));
      return false;
    case AppTouch::Move: {
      if (std::abs(x - pressX_) + std::abs(y - pressY_) > 18) pressLive_ = false;
      if (!dragging_) return false;
      const float a = atan2f(static_cast<float>(dy), static_cast<float>(dx));
      float delta = a - lastAngle_;
      if (delta > 3.14159265f) delta -= 6.2831853f;
      if (delta < -3.14159265f) delta += 6.2831853f;
      // c.9.9 review: while a frame is drawn (about 0.6 s) the finger is read only once it is done, so a fast turn can
      // pass half a circle between two reads, which the wrap above counts backwards. A jump of over 120 degrees
      // against the way the ring was turning is taken as the same way round.
      if (turnDir_ != 0 && std::fabs(delta) > 2.0943951f && (delta > 0.0f) != (turnDir_ > 0)) {
        delta += static_cast<float>(turnDir_) * 6.2831853f;
      }
      if (std::fabs(delta) > 0.05f) turnDir_ = delta > 0.0f ? 1 : -1;
      lastAngle_ = a;
      angleAcc_ += delta;
      const bool scrub = cur().level == Level::NowPlaying && np_.source == audio::Source::Music;
      int steps = 0;
      while (angleAcc_ >= kStepRadians) {
        angleAcc_ -= kStepRadians;
        steps++;
        if (scrub) scrubSteps_++;
        moveCursor(1);
        dragMoved_ = true;
        dirty_ = true;
        lastMove_ = millis();
      }
      while (angleAcc_ <= -kStepRadians) {
        angleAcc_ += kStepRadians;
        steps++;
        if (scrub) scrubSteps_--;
        moveCursor(-1);
        dragMoved_ = true;
        dirty_ = true;
        lastMove_ = millis();
      }
      if (std::fabs(angleAcc_) > 0.05f) dragMoved_ = true;
      // c.9.9: a step is drawn at once unless a frame is already asked for and not yet drawn (it shows the latest
      // cursor). Until c.9.9 the screen waited for the finger to rest 280 ms on a pass with no touch event, so a
      // turning wheel stood still on screen.
      if (steps > 0 && wheelFrames_.step(millis())) {
        topOnlyFrame_ = true;
        return true;
      }
      return false;
    }
    case AppTouch::Up:
      pressLive_ = false;
      dragging_ = false;
      if (scrubSteps_ != 0) {
        applyScrub();
        Player::get().snapshot(np_);
        topOnlyFrame_ = true;
        return true;
      }
      if (dirty_) {
        topOnlyFrame_ = true;
        return true;
      }
      return false;
    case AppTouch::Tap:
      if (dragMoved_ || heldDone_) return false;
      if (cur().level == Level::NowPlaying && radioPlaying() && x >= kStarTapX && y >= kStarTapY &&
          y < kStarTapY + kStarTapH) {
        if (!RadioPane::toggleCurrentFavourite()) return false;
        Player::get().snapshot(np_);
        return true;
      }
      if (y >= kWheelTop) {
        wheelTapAt(x, y);
        return true;
      }
      // A tap on a row selects it, as the centre would.
      if (cur().level == Level::Radio && y >= kListTop && y < kWheelTop) {
        radioRoom();
        if (!radio_.cursorTo(y)) return false;
        select();
        return true;
      }
      if (cur().level != Level::NowPlaying && !blank() && y >= kListTop && y < kWheelTop) {
        const int r = (y - kListTop) / kRowWheel;
        if (cur().top + r < rowCount()) {
          cur().cursor = cur().top + r;
          select();
          return true;
        }
      }
      return false;
    case AppTouch::LongPress:
      return false;
  }
  return false;
}

AppTap MusicApp::tapTarget(const int id, int, int, const bool held) {
  if (held || busy_ != Busy::None) return AppTap::None;
  Player& p = Player::get();
  if (cur().level == Level::Radio && id >= kRowTarget && id < kRowTarget + 30) {
    radioRoom();
    if (radio_.cursorTo(kListTop + (id - kRowTarget) * (radio_.rowHeightNow()) + 1)) select();
    return AppTap::Handled;
  }
  if (id >= kRowTarget && id < kRowTarget + 30) {
    const int i = cur().top + id - kRowTarget;
    if (i < rowCount()) {
      cur().cursor = i;
      select();
    }
    return AppTap::Handled;
  }
  switch (id) {
    case kNpPrev:
      p.skip(-1);
      break;
    case kNpPlay:
      p.togglePause();
      break;
    case kNpNext:
      p.skip(1);
      break;
    case kNpFavourite:
      RadioPane::toggleCurrentFavourite();
      break;
    case kNpShuffle:
      p.setShuffle(!np_.shuffle);
      break;
    case kNpRepeat:
      p.setRepeat(static_cast<audio::Repeat>((static_cast<int>(np_.repeat) + 1) % 3));
      break;
    default:
      return AppTap::None;
  }
  p.snapshot(np_);
  return AppTap::Handled;
}

}  // namespace apps::music

#endif  // CROSSFADE_AUDIO
