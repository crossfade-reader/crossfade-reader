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
#include "apps/AudioApps.h"
#include "audio/AudioLog.h"
#include "audio/AudioSettings.h"
#include "audio/ListenRules.h"

namespace apps::audiobooks {

using namespace apps::audioui;
using audio::Player;
using audio::PlayState;

namespace {

// Library (design Audiobooks-Library).
constexpr int kCardCover = 96;
constexpr int kRowCover = 56;
constexpr int kRowH = 78;
constexpr int kCardH = kCardCover + 28;
constexpr unsigned long kRestMs = 280;    // the ring's steps become a seek once it rests this long
constexpr uint32_t kTimesEveryMs = 5000;  // the times move every 5 s while a book plays (Music c.9.9)
constexpr int kSwipe = 60;                // a vertical stroke this long turns the library's page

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

// A thin dotted rule (the mock-ups' #aaa line on a 1-bit screen).
void dottedRule(AppCanvas& d, const int x, const int y, const int w) {
  for (int i = 0; i < w; i += 2) d.drawPixel(x + i, y, true);
}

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
  // Opened on the player (Home's recent card, a Continue tap elsewhere): straight to it when a book is open.
  fromHome_ = false;
  if (audio_apps::takeOpenOnPlayer("audiobooks") && np_.source == audio::Source::Book) {
    screen_ = Screen::Player;
    fromHome_ = true;
  }
  full_ = true;
}

void AudiobooksApp::exit() { Player::get().saveNow(); }

bool AudiobooksApp::takeFullRefresh() {
  const bool r = full_;
  full_ = false;
  return r;
}

void AudiobooksApp::setScreen(const Screen s) {
  const bool wasWheel = screen_ != Screen::Library;
  screen_ = s;
  full_ = full_ || s == Screen::Library || !wasWheel;
  if (!full_) topOnly_ = true;  // between the wheel's screens only the part above the wheel changes
  covers_.clear();
}

void AudiobooksApp::volumeKey(const int direction, const bool repeat) { volumeKeys_.key(direction, repeat); }

// --- Library ---------------------------------------------------------------------

void AudiobooksApp::scan() {
  noBooks_ = !Storage.exists(audio::kBooksDir);
  books_.clear();
  if (!noBooks_) audio::scanBooks(books_);
  noBooks_ = books_.empty();
  refreshContinue();
}

// The Continue card: the book listened to last, unless it is finished.
void AudiobooksApp::refreshContinue() {
  continueIndex_ = -1;
  contChapterTitle_[0] = '\0';
  contChapter_ = 0;
  contLeftMs_ = 0;
  char last[256];
  if (audio::lastBook(last, sizeof(last))) {
    for (size_t i = 0; i < books_.size(); i++) {
      if (strcmp(books_[i].path, last) == 0 && !books_[i].finished) continueIndex_ = static_cast<int>(i);
    }
  }
  if (continueIndex_ < 0) {
    uint32_t newest = 0;
    for (size_t i = 0; i < books_.size(); i++) {
      if (books_[i].started && !books_[i].finished && books_[i].lastPlayed >= newest) {
        newest = books_[i].lastPlayed;
        continueIndex_ = static_cast<int>(i);
      }
    }
  }
  if (continueIndex_ < 0) return;
  const audio::BookEntry& b = books_[continueIndex_];
  const uint16_t speed = audio::rules::validSpeed(audio::speeds().bookX100);
  if (np_.source == audio::Source::Book && strcmp(np_.bookPath, b.path) == 0) {
    contChapter_ = np_.index;
    snprintf(contChapterTitle_, sizeof(contChapterTitle_), "%s", np_.chapter);
    contLeftMs_ = audio::rules::listeningLeftMs(np_.bookPositionMs, np_.bookDurationMs, speed);
    return;
  }
  // Not open in the player: its chapter from the book's cached description (read once per library visit).
  auto* meta = new (std::nothrow) audio::BookMeta();
  if (!meta) return;
  audio::BookState st;
  if (meta->load(b.path) && audio::loadBookState(b.path, st) && meta->chapterCount() > 0) {
    const int file = std::min<int>(st.file, meta->fileCount() - 1);
    contChapter_ = std::max(0, meta->chapterAt(file, st.positionMs));
    snprintf(contChapterTitle_, sizeof(contChapterTitle_), "%s", meta->chapter(contChapter_).title);
  }
  delete meta;
  contLeftMs_ = audio::rules::listeningLeftMs(b.positionMs, b.totalMs, speed);
}

int AudiobooksApp::libraryRowTop() const {
  // Below the header (and, on the first page, the Continue card): the "LIBRARY" label, then the rows.
  const int header = kPageHeaderBottom;
  if (libTop_ == 0 && continueIndex_ >= 0) return header + 20 + 21 + kCardH + 22 + 21;
  return header + 20 + 21;
}

int AudiobooksApp::libraryRows() const { return std::max(1, (height_ - libraryRowTop() - 8) / kRowH); }

void AudiobooksApp::drawBusy() {
  drawPageHeader(d_, width_, tr(STR_APP_AUDIOBOOKS));
  const char* msg = busy_ == Busy::Open ? tr(STR_AUDIO_OPENING) : tr(STR_AUDIO_READING_BOOKS);
  textCenter(d_, sansLarge(), width_ / 2, 260, msg, width_ - 40);
}

void AudiobooksApp::drawLibrary() {
  const int headerBottom = drawPageHeader(d_, width_, tr(STR_APP_AUDIOBOOKS));
  if (noBooks_) {
    const Face fc = sansBody();
    d_.setFace(fc.id, fc.style);
    auto lines = d_.wrapText(tr(STR_AUDIO_NO_BOOKS), width_ - 2 * kPageMargin, 12);
    int y = headerBottom + 30;
    for (const auto& l : lines) {
      textFrom(d_, fc, kPageMargin, y, l.c_str());
      y += lineHeight(d_, fc);
    }
    return;
  }
  // Right to left the library is mirrored (AudioUi.h): covers and text at the right, the play button and the badges
  // at the left.
  int y = headerBottom + 20;
  char buf[160];
  if (libTop_ == 0 && continueIndex_ >= 0) {
    const audio::BookEntry& b = books_[continueIndex_];
    sectionLabel(d_, width_, y, tr(STR_AUDIO_CONTINUE));
    y += 30;  // 5e: "Continue" sat on the card below it
    const int cx = kPageMargin;
    const int cw = width_ - 2 * kPageMargin;
    thickRect(d_, cx, y, cw, kCardH, 2, true);
    if (!cover(d_, b.cover, mirrorX(d_, cx + 14, kCardCover), y + 14, kCardCover, false,
               audio::blankart::Kind::Audiobook))
      covers_.want(b.cover, kCardCover);
    const int tx = cx + 14 + kCardCover + 14;
    const int tw = cw - (tx - cx) - 52 - 14 - 14;
    textFrom(d_, sansLarge(), tx, y + 16, b.title, tw);
    // 6p: "Ch." and the time left in the UI language.
    const int n = snprintf(buf, sizeof(buf), tr(STR_AUDIO_CHAPTER_SHORT_FORMAT), contChapter_ + 1);
    if (contChapterTitle_[0] && n > 0 && static_cast<size_t>(n) < sizeof(buf)) {
      snprintf(buf + n, sizeof(buf) - n, " \xC2\xB7 %s", contChapterTitle_);
    }
    textFrom(d_, sansSmall(), tx, y + 52, buf, tw);
    audio::rules::timeLeftLabel(contLeftMs_, buf, sizeof(buf), durationWords());
    textFrom(d_, sansSmall(), tx, y + 78, buf, tw);
    // The play button: solid square, a white play (pause while this book plays).
    const int bx = mirrorX(d_, cx + cw - 14 - 52, 52);
    const int by = y + (kCardH - 52) / 2;
    d_.fillRect(bx, by, 52, 52, true);
    const bool playingThis =
        np_.source == audio::Source::Book && np_.state == PlayState::Playing && strcmp(np_.bookPath, b.path) == 0;
    icon(d_, playingThis ? Icon::Pause : Icon::Play, bx + 12, by + 12, 28, false);
    y += kCardH + 22;
  }
  char count[24];
  snprintf(count, sizeof(count), tr(STR_AUDIO_BOOKS_COUNT_FORMAT), static_cast<int>(books_.size()));
  sectionLabel(d_, width_, y, tr(STR_AUDIO_LIBRARY), count);
  y += 21;
  const int rows = libraryRows();
  const int n = static_cast<int>(books_.size());
  for (int r = 0; r < rows && libTop_ + r < n; r++) {
    const audio::BookEntry& b = books_[libTop_ + r];
    const int ry = y + r * kRowH;
    if (!cover(d_, b.cover, mirrorX(d_, kPageMargin, kRowCover), ry + (kRowH - kRowCover) / 2, kRowCover, false,
               audio::blankart::Kind::Audiobook)) {
      covers_.want(b.cover, kRowCover);
    }
    const int tx = kPageMargin + kRowCover + 14;
    int pct = 0;
    // The book open in the player: its place now, not the one read when the library opened.
    const bool open = np_.source == audio::Source::Book && strcmp(np_.bookPath, b.path) == 0;
    const auto badge = audio::rules::bookBadge(b.started || open, b.finished && !open,
                                               open ? np_.bookPositionMs : b.positionMs, b.totalMs, pct);
    const Face bf = label();
    int badgeW = 0;
    if (badge == audio::rules::BookBadge::Percent) {
      snprintf(buf, sizeof(buf), "%d%%", pct);
      badgeW =
          textTo(d_, sansBodyBold(), width_ - kPageMargin, ry + (kRowH - lineHeight(d_, sansBodyBold())) / 2, buf);
    } else if (badge == audio::rules::BookBadge::New) {
      const char* t = tr(STR_AUDIO_NEW);
      const int w = textWidth(d_, bf, t) + 16;
      const int h = lineHeight(d_, bf) + 6;
      const int bx = mirrorX(d_, width_ - kPageMargin - w, w);
      const int by = ry + (kRowH - h) / 2;
      d_.fillRect(bx, by, w, h, true);
      text(d_, bf, bx + 8, by + 3, t, 0, false);
      badgeW = w;
    } else {
      badgeW = textTo(d_, sansSmall(), width_ - kPageMargin, ry + (kRowH - lineHeight(d_, sansSmall())) / 2,
                      tr(STR_AUDIO_FINISHED));
    }
    const int tw = width_ - kPageMargin - badgeW - 12 - tx;
    textFrom(d_, b.finished ? sansBody() : sansLarge(), tx, ry + 14, b.title, tw);
    textFrom(d_, sansSmall(), tx, ry + 46, b.author, tw);
    if (r + 1 < rows && libTop_ + r + 1 < n) dottedRule(d_, kPageMargin, ry + kRowH - 1, width_ - 2 * kPageMargin);
  }
  // Page dots: where this page is in the library.
  if (n > rows) {
    snprintf(buf, sizeof(buf), "%d\xE2\x80\x93%d / %d", libTop_ + 1, std::min(n, libTop_ + rows), n);
    textCenter(d_, sansTiny(), width_ / 2, height_ - 26, buf);
  }
}

void AudiobooksApp::openBook(const int index, const bool continueCard) {
  pendingOpen_ = index;
  pendingContinue_ = continueCard;
  busy_ = Busy::Open;
  busyShown_ = false;
  full_ = true;
}

void AudiobooksApp::libraryTap(const int tapX, const int y) {
  if (homeLinkHit(tapX, y)) {
    closeRequested_ = true;
    return;
  }
  // Drawn mirrored right to left: the tap is tested against the left-to-right boxes (the play button).
  const int x = cf::ui::mirrorTap(tapX, width_, cf::rtl());
  if (noBooks_) return;
  int top = kPageHeaderBottom + 20;
  if (libTop_ == 0 && continueIndex_ >= 0) {
    top += 21;
    if (y >= top && y < top + kCardH) {
      const audio::BookEntry& b = books_[continueIndex_];
      const int bx = width_ - kPageMargin - 14 - 52;
      if (x >= bx - 10 && np_.source == audio::Source::Book && strcmp(np_.bookPath, b.path) == 0) {
        Player::get().togglePause();  // the play button of the book already open: play / pause here
        Player::get().snapshot(np_);
        return;
      }
      openBook(continueIndex_, true);
      return;
    }
  }
  const int rowsTop = libraryRowTop();
  if (y < rowsTop) return;
  const int r = (y - rowsTop) / kRowH;
  if (r < libraryRows() && libTop_ + r < static_cast<int>(books_.size())) openBook(libTop_ + r, false);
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
        setScreen(Screen::Library);
        refreshContinue();
        return;
      }
      top_ = listTopFor(cursor_, 0, wheelListRows(), listCount());
      return;
    case Screen::Chapters:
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
}

void AudiobooksApp::draw() {
  width_ = d_.width();
  height_ = d_.height();
  const bool wheel = screen_ != Screen::Library && busy_ == Busy::None;
  const bool topOnly = topOnly_ && wheel && d_.pass() == AppPass::Update;
  topOnly_ = false;
  d_.fillRect(0, 0, width_, topOnly ? kWheelTop : height_, false);
  frames_.drawn(millis());
  drawnPosMs_ = np_.positionMs;
  covers_.clear();
  if (busy_ != Busy::None) {
    busyShown_ = true;
    drawBusy();
  } else if (screen_ == Screen::Library) {
    drawLibrary();
  } else if (screen_ == Screen::Player) {
    drawPlayer();
  } else {
    drawList();
  }
  if (wheel && !topOnly) drawWheel(d_, width_, Icon::PrevChapter, Icon::NextChapter);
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
  if (busy_ == Busy::Scan) {
    if (!busyShown_) return false;
    scan();
    busy_ = Busy::None;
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
    full_ = true;
    return true;
  }
  if (volumeKeys_.takeRedraw()) {
    Player::get().snapshot(np_);
    cardShown_ = screen_ != Screen::Player;
    markDirty(screen_ != Screen::Library);
    return true;
  }
  if (cardShown_ && volumeKeys_.cardTimeUp()) {
    cardShown_ = false;
    markDirty(screen_ != Screen::Library);
    return true;
  }
  if (covers_.tick()) return true;
  if (scrubNet_ != 0 && !ring_.active() && millis() - lastStepMs_ >= kRestMs) {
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
    markDirty(screen_ != Screen::Library);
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
      if (screen_ == Screen::Player && fromHome_) return false;  // back to Home
      if (screen_ == Screen::Player) {
        setScreen(Screen::Library);
        refreshContinue();
      } else {
        setScreen(screen_ == Screen::Menu ? Screen::Player : Screen::Menu);
      }
      return true;
    case AppButton::Left:
    case AppButton::Right:
      if (screen_ == Screen::Library) {
        const int rows = libraryRows();
        const int n = static_cast<int>(books_.size());
        libTop_ = button == AppButton::Right ? (libTop_ + rows < n ? libTop_ + rows : libTop_)
                                             : std::max(0, libTop_ - libraryRows());
        full_ = true;
      } else {
        Player::get().skip(button == AppButton::Left ? -1 : 1);
        Player::get().snapshot(np_);
      }
      return true;
    case AppButton::Confirm:
      if (screen_ == Screen::Player) Player::get().togglePause();
      if (screen_ != Screen::Player && screen_ != Screen::Library) listSelect();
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
  if (screen_ == Screen::Library) {
    switch (kind) {
      case AppTouch::Down:
        downX_ = x;
        downY_ = y;
        return false;
      case AppTouch::Up: {
        const int dy = y - downY_;
        if (std::abs(dy) < kSwipe || std::abs(dy) < std::abs(x - downX_)) return false;
        const int rows = libraryRows();
        const int n = static_cast<int>(books_.size());
        const int before = libTop_;
        if (dy < 0 && libTop_ + rows < n) libTop_ += rows;  // swipe up: the next page
        if (dy > 0) libTop_ = std::max(0, libTop_ - rows);
        if (libTop_ != before) full_ = true;
        return libTop_ != before;
      }
      case AppTouch::Tap:
        libraryTap(x, y);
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
