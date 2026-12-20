// Audiobooks' downloads (7a-17, mock-up "Audiobooks & Find" frames 2d, 5b-5f, 6a-6d): the Downloads page (the queue,
// each book's state and the X that cancels it, the group's one button, what the audiobooks take on the card), the
// list's count button and rows, the book page's status row, and the app's side of a session (BookDownloads.h):
// starting one, its paint and input, and what its end leaves.
//
// The rules are Podcasts' (DownloadQueue.h): nothing downloads while audio plays. A book is downloaded when nothing
// plays (Download on its page), or waits ("Waiting for audio to pause") and starts when the audio goes from playing
// to paused or stopped. Playing anything stops the download ("audio wins"): the rest waits for that audio, and goes on
// by itself when it pauses or stops. 7a-20: anything else that stops it (Pause downloads, no network, a restart,
// sleep) leaves it paused until Download now or its page's button.
// 7a-18: the books come in on the download task (BookDownloads.h): leaving the app does not pause them, the audio's
// pause starts what waited without opening any screen, and the pages here read how it stands on their ticks: a bar
// and its words every few seconds at most, with a fast refresh, and "About 20 min left" once the speed is known.

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <Arduino.h>
#include <HalStorage.h>
#include <I18n.h>
#include <PsramAlloc.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <new>
#include <variant>

#include "AudiobooksApp.h"
#include "BookDownloads.h"
#include "LibriVox.h"
#include "activities/ActivityResult.h"
#include "audio/AudioLog.h"
#include "audio/AudioPlayer.h"
#include "crossfade/library/LibraryPages.h"
#include "crossfade/ui/CfFonts.h"
#include "crossfade/ui/CfGeometry.h"
#include "radio/CardDownload.h"
#include "radio/DownloadRules.h"
#include "radio/FastDownload.h"

namespace apps::audiobooks {

using namespace apps::audioui;
using audio::Player;
namespace lv = librivox;

namespace {

constexpr int kRowButton = 52;  // the X (Podcasts' kRowButton)
constexpr int kGroupH = 44;
constexpr int kStatusMinH = 56;
constexpr int kBarH = 6;
constexpr uint32_t kProgressEveryMs = 3000;  // a bar and its words move at most this often (each drives the panel)
constexpr uint32_t kListProgressEveryMs = 10000;  // the list's row of the book coming in

Face cfFace(const cf::Face& f) { return Face{f.id, f.style}; }
Face titleFace() { return cfFace(cf::face::rowLabel()); }
Face metaFace() { return cfFace(cf::face::tiny()); }
Face strongFace() { return cfFace(cf::face::bodyStrong()); }
Face labelFace() { return cfFace(cf::face::label()); }

// The thin bar (frames 2d, 5d, 6a, 6b): a 1 px outline, `permille` of it solid.
void bar(AppCanvas& d, const int x, const int y, const int w, const int permille) {
  d.drawRect(mirrorX(d, x, w), y, w, kBarH, true);
  const int fill = std::max(0, std::min(w, w * permille / 1000));
  if (fill > 0) d.fillRect(mirrorX(d, x, fill), y, fill, kBarH, true);
}

// The X (22 x 22, 2.4 px strokes).
void crossSign(AppCanvas& d, const int x, const int y) {
  thickLine(d, x + 5, y + 5, x + 17, y + 17, 2);
  thickLine(d, x + 17, y + 5, x + 5, y + 17, 2);
}

// The down arrow over a line (20 x 20), white on the dark count button.
void downSign(AppCanvas& d, const int x, const int y) {
  thickLine(d, x + 10, y + 2, x + 10, y + 13, 2, false);
  thickLine(d, x + 5, y + 9, x + 10, y + 14, 2, false);
  thickLine(d, x + 15, y + 9, x + 10, y + 14, 2, false);
  thickLine(d, x + 3, y + 18, x + 17, y + 18, 2, false);
}

void chevron(AppCanvas& d, const int width, const int y, const int rowH) {
  icon(d, cf::rtl() ? Icon::ChevronLeft : Icon::ChevronRight, mirrorX(d, width - kPageMargin - 20, 20),
       y + rowH / 2 - 10, 20);
}

const char* folderOf(const char* bookPath) {
  const size_t root = strlen(audio::kBooksDir);
  return strncmp(bookPath, audio::kBooksDir, root) == 0 && bookPath[root] == '/' ? bookPath + root + 1 : "";
}

}  // namespace

// --- The queue's words ----------------------------------------------------------------------------------------------

// The queue entry of a book in the list, -1 none.
int AudiobooksApp::queueIndexOf(const char* bookPath) const {
  if (!radio::card::available()) return -1;
  return downloads::queue().findFolder(folderOf(bookPath));
}

// "Downloading · 4 of 22" ("... chapters" on the book pages), "Queued · 0 of 12", "Paused · 4 of 22", "Waiting for
// audio to pause", "Not enough room on the card".
void AudiobooksApp::stateWords(const int qi, const bool chaptersWord, char* out, const size_t cap) const {
  const dlq::Queue& q = downloads::queue();
  const dlq::Entry& e = q.at(qi);
  switch (q.stateAt(qi)) {
    case dlq::State::Running:
      snprintf(out, cap,
               chaptersWord ? tr(STR_ABFIND_DOWNLOADING_CHAPTERS_FORMAT) : tr(STR_ABFIND_DOWNLOADING_OF_FORMAT), e.done,
               e.total);
      return;
    case dlq::State::Queued:
      snprintf(out, cap, chaptersWord ? tr(STR_ABFIND_QUEUED_CHAPTERS_FORMAT) : tr(STR_ABFIND_QUEUED_OF_FORMAT), e.done,
               e.total);
      return;
    case dlq::State::Waiting:
      snprintf(out, cap, "%s", tr(STR_PODCAST_WAITING_FOR_AUDIO));
      return;
    case dlq::State::Paused:
      if (q.whyAt(qi) == dlq::Why::NoRoom) {
        snprintf(out, cap, "%s", tr(STR_ABFIND_NO_ROOM));
      } else {
        snprintf(out, cap, chaptersWord ? tr(STR_ABFIND_PAUSED_CHAPTERS_FORMAT) : tr(STR_ABFIND_PAUSED_OF_FORMAT),
                 e.done, e.total);
      }
      return;
  }
  if (cap) out[0] = '\0';
}

// The book pages' status row (frames 2d, 5d, 5e): how the download stands over its bar, a chevron to Downloads; a
// rule above and below. 7a-18: under the bar of the book coming in, its time left once the speed is known. Returns
// its foot.
int AudiobooksApp::drawStatusRow(const int y, const int qi) {
  const dlq::Queue& q = downloads::queue();
  const Face f = strongFace();
  const int w = width_ - 2 * kPageMargin;
  const int tw = w - 34;
  char words[96];
  stateWords(qi, true, words, sizeof(words));
  const auto lines = wrapCut(d_, f, words, tw, 2);
  const bool running = q.stateAt(qi) == dlq::State::Running;
  char left[64] = "";
  if (running) leftWords(left, sizeof(left));
  const int leftH = left[0] ? 4 + lineHeight(d_, metaFace()) : 0;
  const int textH = std::max(1, static_cast<int>(lines.size())) * lineHeight(d_, f);
  const int h = std::max(kStatusMinH, textH + 7 + kBarH + leftH + 14);
  d_.drawFastHLine(kPageMargin, y, w, true);
  int ty = y + (h - textH - 7 - kBarH - leftH) / 2;
  for (const auto& l : lines) {
    textFrom(d_, f, kPageMargin, ty, l.c_str(), tw);
    ty += lineHeight(d_, f);
  }
  const int part = running ? downloads::chapterPermille() : 0;
  bar(d_, kPageMargin, ty + 7, tw, dlq::Queue::permille(q.at(qi), part));
  if (left[0]) textFrom(d_, metaFace(), kPageMargin, ty + 7 + kBarH + 4, left, tw);
  chevron(d_, width_, y, h);
  d_.drawFastHLine(kPageMargin, y + h - 1, w, true);
  statusRowY_ = y;
  statusRowH_ = h;
  if (find_ && screen_ == Screen::Find) noteFindStatusRow(y, h);
  return y + h;
}

// "About 20 min left" for the book coming in, at the speed measured over the last seconds (radio/DownloadRules.h);
// false and "" until 10 s of it has come.
bool AudiobooksApp::leftWords(char* out, const size_t cap) const {
  if (cap) out[0] = '\0';
  uint32_t seconds = 0;
  if (!downloads::running() || !downloads::timeLeft(seconds)) return false;
  radio::dl::leftText(radio::dl::leftOf(seconds), tr(STR_DL_LEFT_MIN_FORMAT), tr(STR_DL_LEFT_HOURS_FORMAT),
                      tr(STR_DL_LEFT_HOURS_MIN_FORMAT), out, cap);
  return out[0] != '\0';
}

// Download faster (radio/DownloadRules.h fasterRowShown()): Bluetooth on, nothing playing,
// the book coming in or queued (queueIndex -1: any book of the queue). Not again once tapped, until Bluetooth is off.
bool AudiobooksApp::fasterRowWanted(const int qi) const {
  if (!radio::card::available() || fasterAsked_) return false;
  const dlq::Queue& q = downloads::queue();
  bool active = false;
  for (int i = 0; i < q.count(); i++) {
    if (qi >= 0 && i != qi) continue;
    active = active || q.stateAt(i) == dlq::State::Running || q.stateAt(i) == dlq::State::Queued;
  }
  return radio::dl::fasterRowShown(radio::fast::bluetoothOn(), Player::get().playing(), active);
}

// 7a-20: an outlined button in Pause downloads' style (its 2 px frame, the label in bold, centred), the smaller
// "Disconnects Bluetooth" under the label inside it. Its height: the two lines and their margins, Pause downloads'
// height at least.
int AudiobooksApp::fasterRowH() {
  return std::max(kGroupH, lineHeight(d_, strongFace()) + 2 + lineHeight(d_, metaFace()) + 14);
}

int AudiobooksApp::drawFasterRow(const int y) {
  const Face f = strongFace();
  const Face n = metaFace();
  const int w = width_ - 2 * kPageMargin;
  const int h = fasterRowH();
  thickRect(d_, kPageMargin, y, w, h, 2, true);
  const int ty = y + (h - (lineHeight(d_, f) + 2 + lineHeight(d_, n))) / 2;
  textCenter(d_, f, width_ / 2, ty, tr(STR_DL_FASTER), w - 20);
  textCenter(d_, n, width_ / 2, ty + lineHeight(d_, f) + 2, tr(STR_DL_FASTER_NOTE), w - 20);
  fasterRowY_ = y;
  fasterRowH_ = h;
  // Keys alone: its ring clear of its frame.
  keys_.add(kPageMargin, y - cf::ui::kFocusOut, w, h + 2 * cf::ui::kFocusOut, kKeyFaster);
  return y + h;
}

// A tap on it: Bluetooth off the way Settings > Audio's Disconnect does it; the download goes on from where it is
// with the fast settings once Bluetooth is off (radio/CardDownload.h).
bool AudiobooksApp::fasterRowTap(const int y) {
  if (fasterRowY_ < 0 || y < fasterRowY_ || y >= fasterRowY_ + fasterRowH_) return false;
  audio::log::line("audiobook downloads: Download faster: Bluetooth goes off");
  radio::fast::bluetoothOff();
  fasterAsked_ = true;
  fasterRowY_ = -1;
  full_ = true;
  return true;
}

// --- The list's count button (frame 6a) --------------------------------------------------------------------------

int AudiobooksApp::downloadsButtonW() const {
  if (!radio::card::available() || downloads::queue().empty()) return 0;
  char n[8];
  snprintf(n, sizeof(n), "%d", downloads::queue().count());
  return 16 + 20 + 6 + textWidth(d_, strongFace(), n) + 16;
}

void AudiobooksApp::drawDownloadsButton(const int x, const int y, const int w) {
  const int h = 44;
  const int shownX = mirrorX(d_, x, w);
  d_.fillRect(shownX, y, w, h, true);
  char n[8];
  snprintf(n, sizeof(n), "%d", downloads::queue().count());
  const Face f = strongFace();
  const int nw = textWidth(d_, f, n);
  const int start = shownX + (w - 20 - 6 - nw) / 2;
  downSign(d_, cf::rtl() ? start + nw + 6 : start, y + (h - 20) / 2);
  text(d_, f, cf::rtl() ? start : start + 26, y + (h - lineHeight(d_, f)) / 2, n, 0, false);
}

// --- The Downloads page (frames 6b-6d) ---------------------------------------------------------------------------

void AudiobooksApp::openDownloads(const Screen from) {
  downloadsFrom_ = from;
  downloadsTop_ = 0;
  screen_ = Screen::Downloads;
  keys_.focusOn(kKeyDlRow, 0);  // keys alone: the ring on the first book (else the page's first target)
  figuresKnown_ = downloads::cardFigures(booksBytes_, freeBytes_);  // 7a-20: kept figures (counted off the main loop)
  covers_.clear();
  full_ = true;
}

namespace {

struct DownloadsLayout {
  int labelY;
  int rowsTop;
  int rowH;
  int rows;
  int footTop;
};

}  // namespace

static DownloadsLayout downloadsLayout(AppCanvas& d, const int height, const int rowH) {
  DownloadsLayout l{};
  l.labelY = kPageHeaderBottom + 18;
  l.rowsTop = l.labelY + lineHeight(d, labelFace()) + 4;
  l.rowH = rowH;
  const int footH = 12 + 2 * lineHeight(d, metaFace()) + 28;
  l.footTop = height - footH;
  l.rows = std::max(1, (l.footTop - 16 - kGroupH - 8 - l.rowsTop) / std::max(1, rowH));
  return l;
}

void AudiobooksApp::drawDownloads() {
  measure();
  const dlq::Queue& q = downloads::queue();
  const char* back = downloadsFrom_ == Screen::Find ? findTitle() : tr(STR_APP_AUDIOBOOKS);
  drawPageHeader(d_, width_, tr(STR_ABFIND_DOWNLOADS), back);
  const DownloadsLayout l = downloadsLayout(d_, height_, layout_.rowH);
  const int w = width_ - 2 * kPageMargin;
  const int n = q.count();
  downloadsTop_ = cf::library::clampPage(downloadsTop_, n, l.rows);
  char caps[64];
  cf::upper(tr(STR_PODCAST_SECTION_DOWNLOADING), caps, sizeof(caps));
  if (n > 0) textFrom(d_, labelFace(), kPageMargin, l.labelY, caps);  // 7a-20: it goes with the last row
  if (n > l.rows) {
    char count[32];
    cf::library::countLabel(count, sizeof(count), downloadsTop_, l.rows, n);
    textTo(d_, labelFace(), width_ - kPageMargin, l.labelY, count);
  }
  int y = l.rowsTop;
  const int shown = std::min(l.rows, n - downloadsTop_);
  for (int k = 0; k < shown; k++) {
    const int qi = downloadsTop_ + k;
    const dlq::Entry& e = q.at(qi);
    const int h = l.rowH;
    // Its cover: the book's when it is in the list, else the picture its folder has, else the tile.
    audio::CoverRef ref;
    char path[300];
    snprintf(path, sizeof(path), "%s/%s", audio::kBooksDir, e.folder);
    for (const audio::BookEntry& b : books_) {
      if (strcmp(b.path, path) == 0) ref = b.cover;
    }
    if (!ref.valid()) {
      snprintf(ref.path, sizeof(ref.path), "%s/cover.jpg", path);
      ref.type = Storage.exists(ref.path) ? audio::CoverType::Jpeg : audio::CoverType::None;
    }
    if (!cover(d_, ref, mirrorX(d_, kPageMargin, model::kCover), y + (h - model::kCover) / 2, model::kCover, false,
               audio::blankart::Kind::Audiobook) &&
        ref.valid()) {
      covers_.want(ref, model::kCover);
    }
    const int tx = kPageMargin + model::kCover + 14;
    const int tw = width_ - kPageMargin - kRowButton - 14 - tx;
    const Face tf = titleFace();
    char words[96];
    stateWords(qi, false, words, sizeof(words));
    const bool running = q.stateAt(qi) == dlq::State::Running;
    // 7a-18: the book coming in has its time left under the bar once known; its title keeps one line then if two
    // would not fit the row. 7a-19 (A5): so too before its time left is known: two lines, the words and the bar would
    // fill the row to its rule (the list's row grows instead; these rows page by a fixed height). 4 px stay above and
    // below, as under Podcasts' bars.
    char left[64] = "";
    if (running) leftWords(left, sizeof(left));
    const int step = layout_.titleStep;
    const int below = 2 + layout_.metaLine + (running ? 7 + kBarH : 0) + (left[0] ? 4 + layout_.metaLine : 0);
    const int titleLines = running && 2 * step + below > h - 2 * model::kComingInPad ? 1 : 2;
    const auto lines = wrapCut(d_, tf, e.title, tw, titleLines);
    const int blockH = static_cast<int>(lines.size()) * step + below;
    int ty = y + (h - blockH) / 2;
    for (const auto& line : lines) {
      textFrom(d_, tf, tx, ty, line.c_str(), tw);
      ty += step;
    }
    ty += 2;
    textFrom(d_, metaFace(), tx, ty, words, tw);
    if (running) bar(d_, tx, ty + layout_.metaLine + 7, tw, dlq::Queue::permille(e, downloads::chapterPermille()));
    if (left[0]) textFrom(d_, metaFace(), tx, ty + layout_.metaLine + 7 + kBarH + 4, left, tw);
    // The X: it leaves the queue (the chapters on the card stay with the book).
    const int bx = mirrorX(d_, width_ - kPageMargin - kRowButton, kRowButton);
    const int by = y + (h - kRowButton) / 2;
    thickRect(d_, bx, by, kRowButton, kRowButton, 2, true);
    crossSign(d_, bx + (kRowButton - 22) / 2, by + (kRowButton - 22) / 2);
    if (k + 1 < shown) d_.drawFastHLine(kPageMargin, y + h - 1, w, true);
    // Keys alone: the row (its book's page) and its X, two targets as Podcasts' rows and their buttons. The row's ring
    // just outside its band: the book coming in fills it to 4 px from its edges (its words, bar and time left).
    const int rowW = width_ - 2 * kPageMargin - kRowButton - 14;
    constexpr int kOut = cf::ui::kFocusLine + 1;
    keys_.add(mirrorX(d_, kPageMargin, rowW), y - kOut, rowW, h + 2 * kOut, kKeyDlRow, qi);
    keys_.add(bx, by, kRowButton, kRowButton, kKeyDlCancel, qi);
    y += h;
  }
  // The group's one button: Pause downloads while they come in; Download now when paused; with audio playing,
  // Download now · stops audio.
  downloadsButtonY_ = -1;
  fasterRowY_ = -1;
  const char* label = nullptr;
  if (downloads::running()) {
    label = tr(STR_ABFIND_PAUSE_DOWNLOADS);
  } else if (n > 0) {
    label = Player::get().playing() ? tr(STR_PODCAST_DOWNLOAD_NOW_STOPS_AUDIO) : tr(STR_PODCAST_DOWNLOAD_NOW);
  }
  if (label) {
    const int by = y + 8;
    downloadsButtonY_ = by;
    thickRect(d_, kPageMargin, by, w, kGroupH, 2, true);
    const Face bf = strongFace();
    textCenter(d_, bf, width_ / 2, by + (kGroupH - lineHeight(d_, bf)) / 2, label, w - 20);
    keys_.add(kPageMargin, by - cf::ui::kFocusOut, w, kGroupH + 2 * cf::ui::kFocusOut, kKeyDlGroup);  // keys alone
    y = by + kGroupH;
  }
  // 7a-18: Bluetooth on, nothing playing, a book coming in or queued: the row that turns Bluetooth off for speed, when
  // it fits above the foot.
  if (fasterRowWanted(-1) && y + 8 + fasterRowH() <= l.footTop) drawFasterRow(y + 8);
  // What the audiobooks take on the card and what is free on it (7a-20: as kept, chapters taken off as they come).
  figuresKnown_ = downloads::cardFigures(booksBytes_, freeBytes_);
  if (figuresKnown_) {
    char books[24];
    char free[24];
    lv::sizeText(booksBytes_, books, sizeof(books));
    lv::sizeText(freeBytes_, free, sizeof(free));
    char foot[96];
    snprintf(foot, sizeof(foot), tr(STR_ABFIND_CARD_FORMAT), books, free);
    d_.drawFastHLine(kPageMargin, l.footTop, w, true);
    int fy = l.footTop + 12;
    for (const auto& line : wrapCut(d_, metaFace(), foot, w, 2)) {
      textFrom(d_, metaFace(), kPageMargin, fy, line.c_str(), w);
      fy += lineHeight(d_, metaFace());
    }
  }
}

// Back (or its link): where Downloads was opened from.
void AudiobooksApp::downloadsBack() {
  screen_ = downloadsFrom_ == Screen::Book && page_   ? Screen::Book
            : downloadsFrom_ == Screen::Find && find_ ? Screen::Find
                                                      : Screen::Library;
  if (screen_ == Screen::Book) reloadBookPage(nullptr);
  covers_.clear();
  full_ = true;
}

void AudiobooksApp::downloadsTap(const int tapX, const int y) {
  full_ = true;
  if (homeLinkHit(tapX, y)) {
    downloadsBack();
    return;
  }
  const int x = cf::ui::mirrorTap(tapX, width_, cf::rtl());
  const DownloadsLayout l = downloadsLayout(d_, height_, layout_.rowH);
  if (downloadsButtonY_ >= 0 && y >= downloadsButtonY_ && y < downloadsButtonY_ + kGroupH) {
    groupButton();
    return;
  }
  if (fasterRowTap(y)) return;
  const dlq::Queue& q = downloads::queue();
  if (y < l.rowsTop) return;
  const int r = (y - l.rowsTop) / l.rowH;
  const int qi = downloadsTop_ + r;
  if (r >= l.rows || qi >= q.count()) return;
  if (x >= width_ - kPageMargin - kRowButton - 10) {
    cancelDownload(q.at(qi).id);
    return;
  }
  // The row: its book's page, once some of it is on the card.
  char path[300];
  snprintf(path, sizeof(path), "%s/%s", audio::kBooksDir, q.at(qi).folder);
  for (size_t i = 0; i < books_.size(); i++) {
    if (strcmp(books_[i].path, path) == 0) {
      openBookPage(static_cast<int>(i));
      return;
    }
  }
}

// Keys alone (8a, AudioKeys.h): a ring on the rows, their X, the group's button and Download faster. Up/Down one a
// press, the page following (ListKeys.h pagedStep()); Left/Right a page (a plain list); Confirm as a tap there; Back
// where Downloads was opened from, the ring on what opened it.
App::KeyResult AudiobooksApp::downloadsKey(const cf::ui::FocusKey& key) {
  if (key.release) return KeyResult::None;
  using Kind = cf::ui::FocusKey::Kind;
  cf::ui::Hit at{};
  const bool on = keys_.current(at);
  const DownloadsLayout l = downloadsLayout(d_, height_, layout_.rowH);
  const int n = downloads::queue().count();
  const auto showRow = [&](const int qi) {
    const int page = cf::library::pageStart(qi, l.rows);
    keys_.focusOn(kKeyDlRow, qi);
    if (page == downloadsTop_) return;  // on this page: the ring moves (a fast refresh)
    downloadsTop_ = page;
    covers_.clear();
    full_ = true;  // another page: as a page turn
  };
  switch (key.kind) {
    case Kind::Back: {
      const Screen from = downloadsFrom_;
      downloadsBack();
      keys_.focusOn(screen_ == Screen::Find      ? kKeyFindStatus
                    : from == Screen::Book && screen_ == Screen::Book ? kKeyStatus
                                                                       : kKeyDownloads);
      return KeyResult::Redraw;
    }
    case Kind::Up:
    case Kind::Down: {
      const bool down = key.kind == Kind::Down;
      const int from = keys_.find();
      if (from < 0) return keys_.walk(1, false) < 0 ? KeyResult::None : KeyResult::Redraw;
      const bool ahead = cf::ui::walkStep(keys_.hits(), from, down ? 1 : -1, false, cf::rtl()) >= 0;
      const bool firstRowLater = at.id == kKeyDlRow && at.value == downloadsTop_ && downloadsTop_ > 0;
      switch (pagedStep(down, key.repeat, ahead, firstRowLater, downloadsTop_ + l.rows < n, n > 0)) {
        case PagedStep::Walk:
          return keys_.walk(down ? 1 : -1, false) < 0 ? KeyResult::None : KeyResult::Redraw;
        case PagedStep::Round:
          return keys_.walk(down ? 1 : -1, true) < 0 ? KeyResult::None : KeyResult::Redraw;
        case PagedStep::Stay:
          return KeyResult::None;
        case PagedStep::NextPage:
          showRow(downloadsTop_ + l.rows);
          return KeyResult::Redraw;
        case PagedStep::PrevPage:
          showRow(downloadsTop_ - 1);
          return KeyResult::Redraw;
        case PagedStep::First:
          showRow(0);
          return KeyResult::Redraw;
        case PagedStep::Last:
          showRow(n - 1);
          return KeyResult::Redraw;
      }
      return KeyResult::None;
    }
    case Kind::Left:
    case Kind::Right:
      if (!downloadsTurn(cf::ui::sideStep(key.kind == Kind::Right, cf::rtl()))) return KeyResult::None;
      if (on && (at.id == kKeyDlRow || at.id == kKeyDlCancel)) keys_.focusOn(kKeyDlRow, downloadsTop_);
      return KeyResult::Redraw;
    case Kind::Confirm:
      if (!on || key.repeat) return KeyResult::None;
      downloadsTap(at.x + at.w / 2, at.y + at.h / 2);
      if (screen_ == Screen::Book) keys_.focusOn(kKeyResume);  // a book's page opens with the ring on its button
      return KeyResult::Redraw;
    default:
      return KeyResult::None;
  }
}

bool AudiobooksApp::downloadsTurn(const int dir) {
  const DownloadsLayout l = downloadsLayout(d_, height_, layout_.rowH);
  const int n = downloads::queue().count();
  const int before = downloadsTop_;
  downloadsTop_ =
      dir > 0 ? cf::library::nextPage(downloadsTop_, n, l.rows) : cf::library::previousPage(downloadsTop_, l.rows);
  if (downloadsTop_ == before) return false;
  covers_.clear();
  full_ = true;
  return true;
}

// The X: the book leaves the queue; the one coming in stops first (the session drops its part). A book with nothing on
// the card yet goes from the card too (its folder held only its chapter list and picture).
void AudiobooksApp::cancelDownload(const uint32_t id) {
  dlq::Queue& q = downloads::queue();
  const int at = q.find(id);
  if (at < 0) return;
  char folder[dlq::kFolderBytes];
  snprintf(folder, sizeof(folder), "%s", q.at(at).folder);
  const dlq::Queue::Cancel c = q.cancel(id);
  downloads::save();
  if (c == dlq::Queue::Cancel::StopRunning) {
    downloads::stopRunning();  // the download task stops at its next piece; its change then tidies the folder
  } else {
    refreshBook(folder);
  }
  full_ = true;
}

void AudiobooksApp::groupButton() {
  dlq::Queue& q = downloads::queue();
  if (downloads::running()) {
    downloads::pauseAll();
    return;
  }
  if (q.empty()) return;
  // Download now: what plays stops (its place is kept), then every book goes (7a-20: always, and logged).
  Player& p = Player::get();
  if (p.playing()) {
    p.pause();
    p.saveNow();
  }
  p.snapshot(np_);
  downloads::startAll("Download now");
  full_ = true;
}

// --- A book came in ---------------------------------------------------------------------------------------------

// A chapter of the book in /audiobooks/<folder> came (or the download ended): its row is read again (it joins the list
// with its first chapter), its page and the player's copy of it too; a folder left with nothing of the book in it
// (cancelled before its first chapter) goes.
void AudiobooksApp::refreshBook(const char* folder) {
  if (!folder || !folder[0]) return;
  char path[300];
  snprintf(path, sizeof(path), "%s/%s", audio::kBooksDir, folder);
  psram::Scope psramFirst;
  int at = -1;
  for (size_t i = 0; i < books_.size(); i++) {
    if (strcmp(books_[i].path, path) == 0) at = static_cast<int>(i);
  }
  // 7a-18: deleted while it came in: its files go once the download task lets go of it (BookDownloads.cpp); its row
  // is not made again meanwhile.
  if (downloads::deleting(path)) {
    if (at >= 0) books_.erase(books_.begin() + at);
    applyOrder();
    findBooksChanged();
    return;
  }
  audio::BookMeta meta;
  audio::BookEntry e;
  const uint32_t arrival = at >= 0 ? books_[at].arrival : 0;
  if (!audio::readBookEntry(path, arrival, meta, e)) {
    if (downloads::queue().findFolder(folder) < 0 && Storage.exists(path)) {
      audio::log::line("audiobook downloads: %s had none of its chapters: its folder goes", folder);
      audio::deleteBook(path);
    }
    if (at >= 0) books_.erase(books_.begin() + at);
  } else if (at >= 0) {
    books_[at] = e;
  } else {
    if (e.arrival == 0) e.arrival = 0xFFFFFFFFu;  // the newest on the card
    books_.push_back(e);
  }
  applyOrder();
  findBooksChanged();
  reloadBookPage(path);
  Player::get().refreshBook(path);
  Player::get().snapshot(np_);
}

// --- The queue in the background (7a-18) ----------------------------------------------------------------------------

// The books queued come in on the download task (BookDownloads.h); nothing opens over the app.
void AudiobooksApp::startDownloads() {
  if (!radio::card::available() || downloads::queue().next() < 0) return;
  downloads::start();
  full_ = true;
}

Activity* AudiobooksApp::takeScreen() {
  Activity* s = pendingScreen_;
  pendingScreen_ = nullptr;
  return s;
}

void AudiobooksApp::screenDone(const ActivityResult& result) {
  const Waiting was = waiting_;
  waiting_ = Waiting::None;
  full_ = true;
  if (was == Waiting::Keyboard && !result.isCancelled) {
    if (const auto* text = std::get_if<KeyboardResult>(&result.data)) findSearchFor(text->text.c_str());
  }
}

// From tick(): what the download task did (7a-20: opening the app starts nothing; the audio's pause is the download
// task's own rule, BookDownloads.cpp). A chapter that came: its book's row, page and the player's copy. A page that
// shows the book coming in: drawn again every few seconds.
bool AudiobooksApp::downloadsTick() {
  if (!radio::card::available()) return false;
  if (fasterAsked_ && !radio::fast::bluetoothOn()) fasterAsked_ = false;  // off now: the row may come again later
  // What the download task changed since the last look, a folder at a time.
  const uint32_t seq = downloads::changeSeq();
  if (changesSeen_ + 8 < seq) changesSeen_ = seq - 8;  // older ones are gone: the newest are enough
  bool changed = false;
  for (; changesSeen_ < seq; changesSeen_++) {
    char folder[dlq::kFolderBytes];
    if (!downloads::changeAt(changesSeen_, folder, sizeof(folder))) continue;
    refreshBook(folder);
    changed = true;
  }
  if (changed) return true;
  // 7a-20: the kept figures (counted on the download task, never here); a redraw once they are in.
  if (screen_ == Screen::Downloads && !figuresKnown_ && downloads::cardFigures(booksBytes_, freeBytes_, true)) return true;
  if (dlShown_ != downloads::version()) {
    dlShown_ = downloads::version();
    return listScreen();
  }
  // The pages with a download on them move on at a calm rate (a fast refresh: no flash); the list of books (its row
  // of the book coming in has a bar too) more calmly still.
  const bool onPage =
      screen_ == Screen::Downloads || (screen_ == Screen::Book && statusRowY_ >= 0) || findShowsQueuedBook();
  const uint32_t every = onPage ? kProgressEveryMs : screen_ == Screen::Library ? kListProgressEveryMs : 0;
  if (every && downloads::running() && millis() - progressMs_ >= every) {
    progressMs_ = millis();
    return true;
  }
  return false;
}

}  // namespace apps::audiobooks

#endif  // CROSSFADE_AUDIO
