#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <Arduino.h>
#include <HalStorage.h>
#include <I18n.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

#include "AudiobooksApp.h"
#include "BookDownloads.h"
#include "network/NetSession.h"
#include "apps/AudioApps.h"
#include "audio/AudioLog.h"
#include "audio/AudioSettings.h"
#include "audio/ListenRules.h"
#include "crossfade/ui/CfGeometry.h"
#include "radio/CardDownload.h"

namespace apps::audiobooks {

using namespace apps::audioui;
using audio::Player;
using audio::PlayState;

namespace {

constexpr unsigned long kRestMs = 280;    // the ring's steps become a seek once it rests this long
constexpr uint32_t kTimesEveryMs = 5000;  // the times move every 5 s while a book plays (Music c.9.9)
constexpr int kSwipe = 60;                // a vertical stroke this long turns the list's or the chapters' page

constexpr audio::SleepTimer kSleeps[] = {audio::SleepTimer::Off,   audio::SleepTimer::Min15,
                                         audio::SleepTimer::Min30, audio::SleepTimer::Min45,
                                         audio::SleepTimer::Min60, audio::SleepTimer::EndOfChapter};
constexpr int kSleepCount = sizeof(kSleeps) / sizeof(kSleeps[0]);

enum MenuItem : int { kMenuChapters, kMenuSpeed, kMenuSleep, kMenuLibrary, kMenuCount };

const char* sleepName(const audio::SleepTimer t) {
  switch (t) {
    case audio::SleepTimer::Off:
      return tr(STR_STATE_OFF);
    case audio::SleepTimer::Min15:
      return tr(STR_AUDIO_SLEEP_15);
    case audio::SleepTimer::Min30:
      return tr(STR_AUDIO_SLEEP_30);
    case audio::SleepTimer::Min45:
      return tr(STR_AUDIO_SLEEP_45);
    case audio::SleepTimer::Min60:
      return tr(STR_AUDIO_SLEEP_60);
    case audio::SleepTimer::EndOfChapter:
      return tr(STR_AUDIO_SLEEP_END_OF_CHAPTER);
  }
  return "";
}

uint16_t speedX100(const audio::NowPlaying& np) { return static_cast<uint16_t>(np.speed * 100.0f + 0.5f); }

// The chapter a book position falls in (the player's open book).
int chapterForBookMs(const audio::BookMeta& book, const uint32_t ms) {
  int c = 0;
  for (int i = 0; i < book.chapterCount(); i++) {
    if (book.chapter(i).bookStartMs <= ms) c = i;
  }
  return c;
}

}  // namespace

void AudiobooksApp::init(const int width, const int height) {
  width_ = width;
  height_ = height;
  Player::get().prepareOutput();  // not the wired USB host: that starts with the first play
  Player::get().snapshot(np_);
  busy_ = Busy::Scan;
  busyShown_ = false;
  loadPrefs();
  // 7a-17: the download queue (read once per start-up); it goes on once the books are read (downloadsTick()).
  if (radio::card::available()) downloads::load();
  // Opened on the player (Home's recent card, a Continue tap elsewhere): straight to it when a book is open.
  fromHome_ = false;
  if (audio_apps::takeOpenOnPlayer("audiobooks") && np_.source == audio::Source::Book) {
    screen_ = Screen::Player;
    fromHome_ = true;
  }
  // Keys alone: the ring starts on the player's resting place (the wheel's centre), or on the list's first book.
  if (screen_ == Screen::Player) {
    keys_.focusOn(kKeyWheel);
  } else {
    keys_.focusOn(kKeyRow, 0);
  }
  full_ = true;
}

void* AudiobooksApp::operator new(const std::size_t bytes) {
  void* p = psram::alloc(bytes);
  if (!p) std::abort();  // what the toolchain's operator new does in this build (no exceptions)
  return p;
}
void* AudiobooksApp::operator new(const std::size_t bytes, const std::nothrow_t&) noexcept {
  return psram::alloc(bytes);
}
void AudiobooksApp::operator delete(void* p) noexcept { std::free(p); }
void AudiobooksApp::operator delete(void* p, const std::nothrow_t&) noexcept { std::free(p); }

AudiobooksApp::~AudiobooksApp() {
  closeBookPage();
  destroyFind();
}

void AudiobooksApp::exit() {
  closeBookPage();
  Player::get().saveNow();
}

bool AudiobooksApp::takeFullRefresh() {
  const bool r = full_;
  full_ = false;
  return r;
}

void AudiobooksApp::setScreen(const Screen s) {
  const bool wasWheel = !listScreen();
  screen_ = s;
  full_ = full_ || listScreen() || !wasWheel;
  if (!full_) topOnly_ = true;  // between the wheel's screens only the part above the wheel changes
  covers_.clear();
  if (s == Screen::Player && !wasWheel) keys_.focusOn(kKeyWheel);  // keys alone: the player opens on its resting place
}

void AudiobooksApp::volumeKey(const int direction, const bool repeat) { volumeKeys_.key(direction, repeat); }

// --- Busy: reading the books, opening one -------------------------------------------------------------------

void AudiobooksApp::drawBusy() {
  drawPageHeader(d_, width_, tr(STR_APP_AUDIOBOOKS));
  const char* msg = busy_ == Busy::Open ? tr(STR_AUDIO_OPENING) : tr(STR_AUDIO_READING_BOOKS);
  textCenter(d_, sansLarge(), width_ / 2, 260, msg, width_ - 40);
}

void AudiobooksApp::openBook(const int index) {
  pendingOpen_ = index;
  busy_ = Busy::Open;
  busyShown_ = false;
  full_ = true;
}

// --- The player and its lists ---------------------------------------------------------

int AudiobooksApp::listCount() const {
  switch (screen_) {
    case Screen::Menu:
      return kMenuCount;
    case Screen::Chapters:
      return np_.count;
    case Screen::Speeds:
      return audio::rules::kSpeedStepCount;
    case Screen::Sleeps:
      return kSleepCount;
    default:
      return 0;
  }
}

void AudiobooksApp::listLabel(const int i, char* out, const int cap) const {
  char v[24];
  switch (screen_) {
    case Screen::Menu:
      if (i == kMenuChapters) {
        snprintf(out, cap, "%s", tr(STR_AUDIO_CHAPTERS));
      } else if (i == kMenuSpeed) {
        audio::rules::speedLabel(speedX100(np_), v, sizeof(v));
        snprintf(out, cap, "%s: %s", tr(STR_AUDIO_SPEED), v);
      } else if (i == kMenuSleep) {
        snprintf(out, cap, "%s: %s", tr(STR_AUDIO_SLEEP_TIMER), sleepName(np_.sleep));
      } else {
        snprintf(out, cap, "%s", tr(STR_AUDIO_BACK_TO_LIBRARY));
      }
      return;
    case Screen::Chapters: {
      const audio::BookMeta* book = Player::get().book();
      const char* title = book && i < book->chapterCount() ? book->chapter(i).title : "";
      snprintf(out, cap, "%s%d. %s", i == np_.index ? "\xE2\x80\xA2 " : "", i + 1, title);
      return;
    }
    case Screen::Speeds:
      audio::rules::speedLabel(audio::rules::kSpeedSteps[i], v, sizeof(v));
      snprintf(out, cap, "%s%s", audio::rules::kSpeedSteps[i] == speedX100(np_) ? "\xE2\x80\xA2 " : "", v);
      return;
    case Screen::Sleeps:
      snprintf(out, cap, "%s%s", kSleeps[i] == np_.sleep ? "\xE2\x80\xA2 " : "", sleepName(kSleeps[i]));
      return;
    default:
      out[0] = '\0';
  }
}

void AudiobooksApp::listSelect() {
  Player& p = Player::get();
  switch (screen_) {
    case Screen::Menu:
      if (cursor_ == kMenuChapters) {
        setScreen(Screen::Chapters);
        cursor_ = std::max(0, np_.index);
      } else if (cursor_ == kMenuSpeed) {
        setScreen(Screen::Speeds);
        cursor_ = audio::rules::speedIndex(speedX100(np_));
      } else if (cursor_ == kMenuSleep) {
        openSleeps();
        return;
      } else {
        playerFrom_ = Screen::Library;  // MENU > Library: the list, wherever the player was opened from
        leavePlayer();
        return;
      }
      top_ = listTopFor(cursor_, 0, wheelListRows(), listCount());
      return;
    case Screen::Chapters:
      if (listRowGrey(cursor_)) return;  // not on the card yet
      p.playChapter(cursor_);
      if (np_.state == PlayState::Paused) p.resume();
      setScreen(Screen::Player);
      break;
    case Screen::Speeds:
      p.setSpeed(audio::rules::kSpeedSteps[cursor_] / 100.0f);
      setScreen(Screen::Player);
      break;
    case Screen::Sleeps:
      p.setSleepTimer(kSleeps[cursor_]);
      setScreen(Screen::Player);
      break;
    default:
      break;
  }
  p.snapshot(np_);
}

int AudiobooksApp::menuRowFor(const Screen list) {
  return list == Screen::Chapters ? kMenuChapters : list == Screen::Speeds ? kMenuSpeed : kMenuSleep;
}

// The sleep timer's list with its cursor on the timer set (MENU > Sleep timer, the player's moon button).
void AudiobooksApp::openSleeps() {
  setScreen(Screen::Sleeps);
  cursor_ = 0;
  for (int i = 0; i < kSleepCount; i++) {
    if (kSleeps[i] == np_.sleep) cursor_ = i;
  }
  top_ = listTopFor(cursor_, 0, wheelListRows(), listCount());
}

void AudiobooksApp::drawPlayer() {
  drawTitleBar(d_, width_, tr(STR_MUSIC_NOW_PLAYING),
               np_.source == audio::Source::Book ? np_.state : PlayState::Stopped);
  if (np_.source != audio::Source::Book) {
    textCenter(d_, sansBody(), width_ / 2, 150, tr(STR_AUDIO_NO_BOOK_OPEN), width_ - 40);
    return;
  }
  char buf[96];
  const uint16_t speed = speedX100(np_);
  // While the ring scrubs: where the seek will land (its chapter and the place in it).
  int chapter = np_.index;
  uint32_t inChapter = np_.positionMs;
  uint32_t chapterDur = np_.durationMs;
  uint32_t bookMs = np_.bookPositionMs;
  if (scrubNet_ != 0) {
    bookMs = audio::rules::scrubLanding(scrubFromMs_, scrubNet_, np_.bookDurationMs);
    if (const audio::BookMeta* book = Player::get().book()) {
      chapter = chapterForBookMs(*book, bookMs);
      const audio::BookChapter& ch = book->chapter(chapter);
      const auto prog = audio::rules::chapterProgress(bookMs, ch.bookStartMs, ch.durationMs);
      inChapter = prog.inChapterMs;
      chapterDur = ch.durationMs;
    }
  }
  // "Chapter 3 of 12" and the time left: right to left the chapter at the right. The cover, the controls and the
  // bars keep their places; the lines beside the cover sit by their own direction (AudioUi.h textOwn).
  snprintf(buf, sizeof(buf), tr(STR_AUDIO_CHAPTER_N_OF_M_FORMAT), chapter + 1, np_.count);
  textFrom(d_, sansBody(), 20, 58, buf, 230);
  if (scrubNet_ != 0) {
    clock(bookMs, buf, sizeof(buf));  // the place in the whole book it will land on
  } else {
    audio::rules::timeLeftLabel(audio::rules::listeningLeftMs(bookMs, np_.bookDurationMs, speed), buf, sizeof(buf),
                                durationWords());
  }
  textTo(d_, sansBody(), width_ - 20, 58, buf);
  if (!cover(d_, np_.cover, 20, 96, kPlayerCover, false, audio::blankart::Kind::Audiobook)) covers_.want(np_.cover, kPlayerCover);
  noteNoCover(d_, np_, kPlayerCover);
  const int columnW = width_ - 20 - 188;
  // 6p: under the output note when there is one; the author and the chapter only where they still fit above the
  // Speed button.
  const int noteTitleY = outputNoteTitleY(d_, width_, np_);
  const int dy = noteTitleY ? noteTitleY - 100 : 0;
  const auto shown = [&](const int y) { return noteTitleY == 0 || fitsColumn(y); };
  textOwn(d_, sansLarge(), 188, columnW, 100 + dy, np_.title, true, 276);
  if (shown(140 + dy)) textOwn(d_, sansBody(), 188, columnW, 140 + dy, np_.artist, true, 276);
  if (shown(172 + dy)) {
    if (scrubNet_ != 0 && chapter != np_.index) {
      if (const audio::BookMeta* book = Player::get().book())
        textOwn(d_, sansBody(), 188, columnW, 172 + dy, book->chapter(chapter).title, true, 276);
    } else {
      textOwn(d_, sansBody(), 188, columnW, 172 + dy, np_.chapter, true, 276);
    }
  }
  drawPlayerButtons(d_, width_, speed, np_);
  drawProgressAndVolume(d_, width_, inChapter, chapterDur, np_.volume);
  drawOutputNote(d_, width_, np_);
  addPlayerKeys();  // keys alone
}

// A chapter of the open book whose file is not on the card yet (a download under way, frame 7c): grey, not chosen.
bool AudiobooksApp::listRowGrey(const int i) const {
  if (screen_ != Screen::Chapters) return false;
  const audio::BookMeta* book = Player::get().book();
  return book && i >= 0 && i < book->chapterCount() && !book->onCard(i);
}

void AudiobooksApp::drawList() {
  const char* title = tr(STR_APP_AUDIOBOOKS);
  if (screen_ == Screen::Chapters) title = tr(STR_AUDIO_CHAPTERS);
  if (screen_ == Screen::Speeds) title = tr(STR_AUDIO_SPEED);
  if (screen_ == Screen::Sleeps) title = tr(STR_AUDIO_SLEEP_TIMER);
  drawTitleBar(d_, width_, title, np_.source == audio::Source::Book ? np_.state : PlayState::Stopped);
  top_ = listTopFor(cursor_, top_, wheelListRows(), listCount());
  drawWheelList(
      d_, width_, listCount(), cursor_, top_,
      [](void* ctx, const int i, char* out, const int cap) {
        static_cast<const AudiobooksApp*>(ctx)->listLabel(i, out, cap);
      },
      this, screen_ == Screen::Menu);
  // Grey: every other pixel of the row back to paper (on the cursor's solid row too).
  for (int r = 0; r < wheelListRows() && top_ + r < listCount(); r++) {
    if (!listRowGrey(top_ + r)) continue;
    const int y = kListTop + r * kListRowH;
    for (int yy = y; yy < y + kListRowH; yy++) {
      for (int xx = (yy & 1); xx < width_; xx += 2) d_.drawPixel(xx, yy, top_ + r == cursor_);
    }
  }
}

void AudiobooksApp::draw() {
  width_ = d_.width();
  height_ = d_.height();
  const bool wheel = !listScreen() && busy_ == Busy::None;
  const bool topOnly = topOnly_ && wheel && d_.pass() == AppPass::Update;
  topOnly_ = false;
  d_.fillRect(0, 0, width_, topOnly ? kWheelTop : height_, false);
  frames_.drawn(millis());
  drawnPosMs_ = np_.positionMs;
  covers_.clear();
  keys_.clear();
  psram::Scope psramFirst;  // wrapped lines and the like: the internal RAM is the earbuds' and Wi-Fi's
  if (busy_ != Busy::None) {
    busyShown_ = true;
    drawBusy();
  } else if (screen_ == Screen::Library) {
    drawLibrary();
  } else if (screen_ == Screen::Book && page_) {
    drawBookPage();
  } else if (screen_ == Screen::Find && find_) {
    drawFind();
  } else if (screen_ == Screen::Downloads) {
    drawDownloads();
  } else if (screen_ == Screen::Player) {
    drawPlayer();
    addWheelKeys(keys_, d_, kKeyMenu, kKeyWheel);  // keys alone: MENU and the centre
  } else {
    drawList();
  }
  // Keys alone: a ring on MENU or the centre is in the wheel's part of the screen, which a frame that keeps the wheel
  // does not draw; such a frame draws the wheel again when the ring comes onto it or leaves it.
  const bool ringOnWheel = wheel && screen_ == Screen::Player && keys_.focusFrom(kWheelTop);
  if (wheel && (!topOnly || ringOnWheel != wheelRingShown_)) {
    if (topOnly) d_.fillRect(0, kWheelTop, width_, height_ - kWheelTop, false);
    drawWheel(d_, width_, Icon::PrevChapter, Icon::NextChapter);
  }
  wheelRingShown_ = ringOnWheel;
  // Keys alone: the ring on the list's, the book page's, Find's, Downloads' or the player's target (the lists over
  // the wheel have their solid row).
  if (busy_ == Busy::None && (screen_ == Screen::Library || screen_ == Screen::Book || screen_ == Screen::Player ||
                              screen_ == Screen::Find || screen_ == Screen::Downloads)) {
    keys_.ring(d_);
  }
  if (cardShown_) {
    const int top = wheel ? (kWheelTop - kVolumeCardH) / 2 + 16 : (height_ - kVolumeCardH) / 2;
    volumeCard(d_, width_ / 2, top, np_.volume);
  }
}

void AudiobooksApp::applyScrub() {
  if (scrubNet_ == 0) return;
  Player::get().snapshot(np_);
  if (np_.source == audio::Source::Book && np_.bookDurationMs > 0) {
    const uint32_t target = audio::rules::scrubLanding(scrubFromMs_, scrubNet_, np_.bookDurationMs);
    const int64_t delta = static_cast<int64_t>(target) - static_cast<int64_t>(np_.bookPositionMs);
    Player::get().jump(static_cast<int>(delta / 1000));
    audio::log::line("audiobook scrub: %d steps, %+lld s", scrubNet_, static_cast<long long>(delta / 1000));
  }
  scrubNet_ = 0;
  Player::get().snapshot(np_);
}

void AudiobooksApp::markDirty(const bool topOnly) { topOnly_ = topOnly_ || topOnly; }

bool AudiobooksApp::tick() {
  // 7a-21: a quiet restart comes back to the app (its Downloads page when shown; its list otherwise). Not from Find: the
  // list or page being browsed would be lost; the restart waits until Find is left.
  if (screen_ != Screen::Find) {
    net::returnPoint(net::Screen::Audiobooks, screen_ == Screen::Downloads ? net::kAudiobooksArgDownloads : 0);
  }
  if (busy_ == Busy::Scan) {
    if (!busyShown_) return false;
    scan();
    busy_ = Busy::None;
    if (net::takeBootAudiobooksDownloads()) openDownloads(Screen::Library);
    full_ = true;
    return true;
  }
  if (busy_ == Busy::Open) {
    if (!busyShown_) return false;
    busy_ = Busy::None;
    if (pendingOpen_ >= 0 && pendingOpen_ < static_cast<int>(books_.size())) {
      const audio::BookEntry& b = books_[pendingOpen_];
      if (Player::get().playBook(b.path)) {
        Player::get().snapshot(np_);
        if (np_.state == PlayState::Paused) Player::get().resume();
      }
    }
    pendingOpen_ = -1;
    Player::get().snapshot(np_);
    screen_ = Screen::Player;
    keys_.focusOn(kKeyWheel);  // keys alone: the player opens with the ring on its resting place
    full_ = true;
    return true;
  }
  // 7a-17: the download queue's rules, and Find's request (each made on a tick after its frame is up).
  if (downloadsTick()) return true;
  if (findTick()) return true;
  const bool wheel = !listScreen();
  if (volumeKeys_.takeRedraw()) {
    Player::get().snapshot(np_);
    cardShown_ = screen_ != Screen::Player;
    markDirty(wheel);
    return true;
  }
  if (cardShown_ && volumeKeys_.cardTimeUp()) {
    cardShown_ = false;
    markDirty(wheel);
    return true;
  }
  // 7a-19: the thumbnails of Find's list wait until the page's pictures are all here (one redraw for the page).
  if (!findCoversPending(true) && covers_.tick()) return true;
  if (scrubNet_ != 0 && !keyScrub_ && !ring_.active() && millis() - lastStepMs_ >= kRestMs) {
    applyScrub();
    markDirty(true);
    return true;
  }
  if (scrubNet_ != 0 && ring_.active() && millis() - lastStepMs_ >= kRestMs) {
    applyScrub();  // the finger rests on the ring: seek now, the drag goes on from there
    markDirty(true);
    return true;
  }
  if (listMoved_ && millis() - lastStepMs_ >= kRestMs) {
    listMoved_ = false;
    markDirty(true);
    return true;
  }
  audio::NowPlaying now;
  Player::get().snapshot(now);
  const bool changed = now.version != np_.version || now.state != np_.state;
  np_ = now;
  if (changed) {
    markDirty(wheel);
    return true;
  }
  if (screen_ == Screen::Player && np_.state == PlayState::Playing && scrubNet_ == 0 &&
      audio::timesDue(drawnPosMs_, np_.positionMs, kTimesEveryMs)) {
    drawnPosMs_ = np_.positionMs;
    markDirty(true);
    return true;
  }
  return false;
}

bool AudiobooksApp::handleInput(const AppButton button) {
  if (button == AppButton::Up || button == AppButton::Down) return true;  // volume keys: volumeKey()
  if (busy_ != Busy::None) return button != AppButton::Back;
  switch (button) {
    case AppButton::Back:
      if (screen_ == Screen::Library) return false;
      if (screen_ == Screen::Find) {
        findBack();
        return true;
      }
      if (screen_ == Screen::Downloads) {
        downloadsBack();
        return true;
      }
      if (screen_ == Screen::Book) {
        if (sheet_) {
          sheet_ = false;  // the question goes, the page stays
        } else {
          closeBookPage();
          setScreen(Screen::Library);
        }
        full_ = true;
        return true;
      }
      if (screen_ == Screen::Player && fromHome_) return false;  // back to Home
      if (screen_ == Screen::Player) {
        leavePlayer();
      } else {
        setScreen(screen_ == Screen::Menu ? Screen::Player : Screen::Menu);
      }
      return true;
    case AppButton::Left:
    case AppButton::Right:
      if (screen_ == Screen::Find) {
        findTurn(button == AppButton::Right ? 1 : -1);
      } else if (screen_ == Screen::Downloads) {
        downloadsTurn(button == AppButton::Right ? 1 : -1);
      } else if (screen_ == Screen::Library) {
        turnLibraryPage(button == AppButton::Right ? 1 : -1);
      } else if (screen_ == Screen::Book) {
        if (!sheet_) turnChapterPage(button == AppButton::Right ? 1 : -1);
      } else {
        Player::get().skip(button == AppButton::Left ? -1 : 1);
        Player::get().snapshot(np_);
      }
      return true;
    case AppButton::Confirm:
      if (screen_ == Screen::Player) Player::get().togglePause();
      if (screen_ == Screen::Book && !sheet_) playFromPage(-1);  // the page's one button
      if (!listScreen() && screen_ != Screen::Player) listSelect();
      return true;
    default:
      return true;
  }
}

void AudiobooksApp::wheelTap(const int x, const int y) {
  Player& p = Player::get();
  switch (wheelZone(x, y)) {
    case WheelZone::Menu:
      if (screen_ == Screen::Player) {
        setScreen(Screen::Menu);
        cursor_ = 0;
        top_ = 0;
      } else if (screen_ == Screen::Menu) {
        setScreen(Screen::Player);
      } else {
        setScreen(Screen::Menu);
        cursor_ = screen_ == Screen::Chapters ? kMenuChapters : screen_ == Screen::Speeds ? kMenuSpeed : kMenuSleep;
      }
      break;
    case WheelZone::Left:
      p.skip(-1);
      break;
    case WheelZone::Right:
      p.skip(1);
      break;
    case WheelZone::Bottom:
      p.togglePause();
      break;
    case WheelZone::Centre:
      if (screen_ == Screen::Player) {
        p.togglePause();
      } else {
        listSelect();
      }
      break;
    case WheelZone::None:
      break;
  }
  p.snapshot(np_);
  markDirty(true);
}

bool AudiobooksApp::handleTouch(const AppTouch kind, const int x, const int y) {
  if (busy_ != Busy::None) {
    if (kind == AppTouch::Tap && homeLinkHit(x, y)) closeRequested_ = true;
    return false;
  }
  if (listScreen()) {
    switch (kind) {
      case AppTouch::Down:
        downX_ = x;
        downY_ = y;
        return false;
      case AppTouch::Up: {
        const int dy = y - downY_;
        if (std::abs(dy) < kSwipe || std::abs(dy) < std::abs(x - downX_)) return false;
        // A swipe up: the next page (of books, of the book's chapters, of Find's rows).
        if (screen_ == Screen::Library) return turnLibraryPage(dy < 0 ? 1 : -1);
        if (screen_ == Screen::Find) return findTurn(dy < 0 ? 1 : -1);
        if (screen_ == Screen::Downloads) return downloadsTurn(dy < 0 ? 1 : -1);
        return !sheet_ && turnChapterPage(dy < 0 ? 1 : -1);
      }
      case AppTouch::Tap:
        if (screen_ == Screen::Library) {
          libraryTap(x, y);
        } else if (screen_ == Screen::Find) {
          findTap(x, y);
        } else if (screen_ == Screen::Downloads) {
          downloadsTap(x, y);
        } else {
          bookTap(x, y);
        }
        return true;
      default:
        return false;
    }
  }
  // The wheel screens.
  switch (kind) {
    case AppTouch::Down:
      ring_.begin(x, y);
      return false;
    case AppTouch::Move: {
      const int steps = ring_.move(x, y);
      if (steps == 0) return false;
      lastStepMs_ = millis();
      if (screen_ == Screen::Player) {
        if (np_.source != audio::Source::Book) return false;
        if (scrubNet_ == 0) {
          Player::get().snapshot(np_);
          scrubFromMs_ = np_.bookPositionMs;
        }
        scrubNet_ += steps;
      } else {
        cursor_ = std::max(0, std::min(listCount() - 1, cursor_ + steps));
        listMoved_ = true;
      }
      if (frames_.step(millis())) {
        markDirty(true);
        return true;
      }
      return false;
    }
    case AppTouch::Up:
      ring_.end();
      if (scrubNet_ != 0) {
        applyScrub();
        markDirty(true);
        return true;
      }
      if (listMoved_) {
        listMoved_ = false;
        markDirty(true);
        return true;
      }
      return false;
    case AppTouch::Tap:
      if (ring_.moved()) return false;
      if (y >= kWheelTop) {
        wheelTap(x, y);
        return true;
      }
      if (screen_ == Screen::Player) {
        if (np_.source != audio::Source::Book) return false;
        // The Speed button steps the speed; the moon opens the sleep timer's list.
        const PlayerButton b = playerButtonAt(d_, width_, speedX100(np_), np_, x, y);
        if (b == PlayerButton::Speed) Player::get().setSpeed(audio::rules::nextSpeed(speedX100(np_)) / 100.0f);
        if (b == PlayerButton::Sleep) openSleeps();
        if (b == PlayerButton::None) return false;
        Player::get().snapshot(np_);
        markDirty(true);
        return true;
      }
      // A tap on a row selects it.
      if (y >= kListTop && y < kWheelTop) {
        const int r = (y - kListTop) / kListRowH;
        if (top_ + r < listCount()) {
          cursor_ = top_ + r;
          listSelect();
          markDirty(true);
          return true;
        }
      }
      return false;
    case AppTouch::LongPress:
      return false;
  }
  return false;
}

}  // namespace apps::audiobooks

#endif  // CROSSFADE_AUDIO
