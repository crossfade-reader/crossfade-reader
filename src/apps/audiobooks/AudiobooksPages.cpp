// Audiobooks' own pages (7a redesign, mock-up "Audiobooks & Find"): the list (rows or covers, frames 1a, 1c, 1d),
// the empty page (1e), the book page (2a, 2b) and its delete question (2c). AudiobooksApp.h says what each shows;
// BookListModel.h holds the order, the row's words and the page arithmetic.
//
// Laid out left to right and mirrored right to left with the audio apps' helpers (AudioUi.h): covers and text at
// the right, a row's button or percentage at the left, "Home ›" at the top right. The faces are CrossFade's, so the
// text follows the interface text size; rows grow with it and fewer fit a page.

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <Arduino.h>
#include <HalStorage.h>
#include <I18n.h>
#include <PsramAlloc.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <string>

#include "AudiobooksApp.h"
#include "BookDownloads.h"
#include "activities/ActivityManager.h"
#include "apps/AppStorage.h"
#include "audio/AudioLog.h"
#include "audio/AudioSettings.h"
#include "audio/ListenRules.h"
#include "crossfade/library/LibraryPages.h"
#include "crossfade/ui/CfFonts.h"
#include "crossfade/ui/CfGeometry.h"
#include "crossfade/ui/CfGfx.h"
#include "radio/CardDownload.h"

namespace apps::audiobooks {

using namespace apps::audioui;
using audio::Player;
using audio::PlayState;

// The open book: its description (chapters, reader) and where its page is. In PSRAM (make()).
struct AudiobooksApp::BookPage {
  audio::BookMeta meta;
  int booksIndex = -1;
  char path[256] = {};
  audio::BookState state;
  bool hasState = false;
  int chapterTop = 0;  // the first chapter on the page
  // Page starts of the chapter list for the width and faces it was laid out for (rows grow with their titles).
  std::vector<uint16_t, psram::Allocator<uint16_t>> pageStarts;
  std::vector<uint16_t, psram::Allocator<uint16_t>> rowH;  // each chapter row's height
  int laidOutFor = -1;  // a key of the screen, text size, the list's top and the chapter in progress
  int lenW = 0;         // the length column: the widest length of the book's chapters
  int nowW = 0;         // the chapter in progress's column: its time left at the most
  int nowChapter = -1;  // the chapter in progress (-1: none)
  // Where the page put things (for taps), from the last draw.
  int buttonY = 0;
  int chaptersTop = 0;
  int chaptersBottom = 0;
  uint64_t bytes = 0;  // on the card (the delete question)
  bool bytesKnown = false;

  static BookPage* make() {
    void* mem = psram::alloc(sizeof(BookPage));
    return mem ? new (mem) BookPage() : nullptr;
  }
  static void destroy(BookPage* p) {
    if (!p) return;
    p->~BookPage();
    free(p);
  }
};

namespace {

constexpr const char* kPrefsFile = "list.bin";
constexpr int kButton = 44;     // the header's square button (the Library's)
constexpr int kRowButton = 52;  // a row's play button (Podcasts' kRowButton)
constexpr int kBookCover = 120;
constexpr int kBigButtonH = 52;
constexpr int kChapterNumW = 30;
constexpr int kSheetButtonH = 52;
constexpr int kEmptyIcon = 64;
constexpr int kSwipe = 60;

Face cfFace(const cf::Face& f) { return Face{f.id, f.style}; }
// The faces follow the interface text size; at Medium they are the Podcasts lists' and Find's sizes.
Face titleFace() { return cfFace(cf::face::rowLabel()); }
Face lightTitleFace() { return cfFace(cf::face::rowValue()); }  // a finished book's title: the same size, lighter
Face metaFace() { return cfFace(cf::face::tiny()); }
Face strongFace() { return cfFace(cf::face::bodyStrong()); }
Face bodyFace() { return cfFace(cf::face::body()); }
Face labelFace() { return cfFace(cf::face::label()); }
Face emptyFace() { return cfFace(cf::face::homeTitle()); }
Face sheetTitleFace() { return cfFace(cf::face::cardTitle()); }

// The grey of what cannot be used now (a chapter not on the card): every other pixel back to paper.
void veil(AppCanvas& d, const int x, const int y, const int w, const int h) {
  for (int yy = y; yy < y + h; yy++) {
    for (int xx = x + ((yy + x) & 1); xx < x + w; xx += 2) d.drawPixel(xx, yy, false);
  }
}

int measureMeta(void* ctx, const char* s) { return textWidth(*static_cast<AppCanvas*>(ctx), metaFace(), s); }

model::Words rowWords() {
  const audio::rules::DurationWords dw = durationWords();
  model::Words w;
  w.minutes = dw.minutes;
  w.hoursMinutes = dw.hoursMinutes;
  w.left = dw.left;
  w.finished = tr(STR_AUDIO_FINISHED);
  return w;
}

// No bolder cut at the row title's size: the chapter in progress is drawn twice, a pixel apart.
int boldFrom(AppCanvas& d, const Face f, const int x, const int y, const char* s, const int maxW) {
  textFrom(d, f, x + 1, y, s, maxW - 1);
  return textFrom(d, f, x, y, s, maxW - 1);
}

uint16_t bookSpeed() { return audio::rules::validSpeed(audio::speeds().bookX100); }

// --- Drawn signs (2 px strokes, in a size x size box) ---------------------------------------------------------------

void chevron(AppCanvas& d, const int width, const int y, const int rowH) {
  icon(d, cf::rtl() ? Icon::ChevronLeft : Icon::ChevronRight, mirrorX(d, width - kPageMargin - 20, 20),
       y + rowH / 2 - 10, 20);
}

// The view button's signs (the Library's): four squares for the covers, rows with small covers for the list.
void gridSign(AppCanvas& d, const int x, const int y) {
  for (int i = 0; i < 4; ++i) d.fillRect(x + 2 + (i % 2) * 11, y + 2 + (i / 2) * 11, 9, 9, true);
}
void listSign(AppCanvas& d, const int x, const int y) {
  const int coverX = cf::rtl() ? x + 17 : x + 1;
  const int lineX = cf::rtl() ? x + 1 : x + 10;
  for (int i = 0; i < 3; ++i) {
    d.fillRect(coverX, y + 3 + i * 7, 6, 5, true);
    d.fillRect(lineX, y + 4 + i * 7, 13, 3, true);
  }
}

// The bin (24 x 24): a lid with its handle, a body narrowing down, two lines in it.
void binSign(AppCanvas& d, const int x, const int y) {
  thickLine(d, x + 4, y + 7, x + 20, y + 7, 2);
  thickLine(d, x + 9, y + 7, x + 9, y + 4, 2);
  thickLine(d, x + 9, y + 4, x + 15, y + 4, 2);
  thickLine(d, x + 15, y + 4, x + 15, y + 7, 2);
  thickLine(d, x + 6, y + 7, x + 7, y + 20, 2);
  thickLine(d, x + 18, y + 7, x + 17, y + 20, 2);
  thickLine(d, x + 7, y + 20, x + 17, y + 20, 2);
  thickLine(d, x + 10, y + 11, x + 10, y + 17, 2);
  thickLine(d, x + 14, y + 11, x + 14, y + 17, 2);
}

// The played tick (a size x size box).
void tickSign(AppCanvas& d, const int x, const int y, const int size) {
  thickLine(d, x + size * 4 / 22, y + size * 11 / 22, x + size * 9 / 22, y + size * 16 / 22, 2);
  thickLine(d, x + size * 9 / 22, y + size * 16 / 22, x + size * 18 / 22, y + size * 6 / 22, 2);
}

// A solid play triangle pointing the reading way (right to left: to the left).
void playSign(AppCanvas& d, const int x, const int y, const int size, const bool black = true) {
  if (cf::rtl()) {
    d.fillTriangle(x + size * 16 / 22, y + size * 3 / 22, x + size * 3 / 22, y + size * 11 / 22, x + size * 16 / 22,
                   y + size * 19 / 22, black);
  } else {
    d.fillTriangle(x + size * 6 / 22, y + size * 3 / 22, x + size * 19 / 22, y + size * 11 / 22, x + size * 6 / 22,
                   y + size * 19 / 22, black);
  }
}

// The empty page's mark (64 x 64): an open book under headphones (mock-up 1e).
void bookPhonesSign(AppCanvas& d, const int x, const int y) {
  const int s = kEmptyIcon;
  const auto px = [&](const int u) { return x + u * s / 48; };
  const auto py = [&](const int v) { return y + v * s / 48; };
  // The band: the upper half of a circle.
  const int cx = px(24);
  const int cy = py(30);
  const int r = 16 * s / 48;
  for (int a = 0; a <= 180; a += 3) {
    const float t0 = static_cast<float>(a) * 3.14159f / 180.0f;
    const float t1 = static_cast<float>(std::min(180, a + 3)) * 3.14159f / 180.0f;
    thickLine(d, cx - static_cast<int>(r * cosf(t0)), cy - static_cast<int>(r * sinf(t0)),
              cx - static_cast<int>(r * cosf(t1)), cy - static_cast<int>(r * sinf(t1)), 2);
  }
  thickRect(d, px(5), py(28), 7 * s / 48, 12 * s / 48, 2, true);
  thickRect(d, px(36), py(28), 7 * s / 48, 12 * s / 48, 2, true);
  // The open book under it.
  thickLine(d, px(24), py(43), px(14), py(39), 2);
  thickLine(d, px(14), py(39), px(10), py(39), 2);
  thickLine(d, px(24), py(43), px(34), py(39), 2);
  thickLine(d, px(34), py(39), px(38), py(39), 2);
  thickLine(d, px(24), py(43), px(24), py(33), 2);
}

// File Transfer's mark (a screen with an arrow up into it).
void transferSign(AppCanvas& d, const int x, const int y, const int size) {
  const auto px = [&](const int u) { return x + u * size / 24; };
  const auto py = [&](const int v) { return y + v * size / 24; };
  thickRect(d, px(3), py(4), 18 * size / 24, 12 * size / 24, 2, true);
  thickLine(d, px(8), py(20), px(16), py(20), 2);
  thickLine(d, px(12), py(16), px(12), py(20), 2);
  thickLine(d, px(9), py(9), px(12), py(6), 2);
  thickLine(d, px(12), py(6), px(15), py(9), 2);
  thickLine(d, px(12), py(6), px(12), py(13), 2);
}

int chapterTitleX() { return kPageMargin + kChapterNumW + 12; }

// "378 MB", "1.2 GB".
void sizeLabel(const uint64_t bytes, char* out, const size_t cap) {
  const uint64_t mb = (bytes + 512 * 1024) / (1024 * 1024);
  if (mb >= 1024) {
    const unsigned tenths = static_cast<unsigned>((bytes * 10 + (512ull << 20)) / (1024ull << 20) / 1024);
    snprintf(out, cap, "%u.%u GB", tenths / 10, tenths % 10);
  } else {
    snprintf(out, cap, "%u MB", static_cast<unsigned>(mb ? mb : 1));
  }
}

}  // namespace

// --- The list -----------------------------------------------------------------------------------------------------

void AudiobooksApp::scan() {
  psram::Scope psramFirst;  // the scan's strings and lists
  books_.clear();
  if (Storage.exists(audio::kBooksDir)) {
    const unsigned long t0 = millis();
    audio::scanBooks(books_);
    audio::log::line("audiobooks: %u books read in %lu ms", static_cast<unsigned>(books_.size()), millis() - t0);
  }
  applyOrder();
}

// The order shown, from the books and the segment chosen (books partly on the card too: a download's, 7a-17).
void AudiobooksApp::applyOrder() {
  psram::Scope psramFirst;
  const int n = static_cast<int>(books_.size());
  std::vector<model::Facts, psram::Allocator<model::Facts>> facts;
  std::vector<uint16_t, psram::Allocator<uint16_t>> sorted(static_cast<size_t>(n));
  facts.reserve(static_cast<size_t>(n));
  for (const audio::BookEntry& b : books_) {
    model::Facts f;
    f.path = b.path;
    f.title = b.title;
    f.author = b.author;
    f.lastPlayed = b.lastPlayed;
    f.arrival = b.arrival;
    facts.push_back(f);
  }
  model::sortBooks(facts.data(), n, prefs_.sort, prefs_.isReversed(prefs_.sort), sorted.data());
  order_.assign(sorted.begin(), sorted.end());
  libTop_ = cf::library::clampPage(libTop_, entryCount(), perPage());
}

void AudiobooksApp::loadPrefs() {
  model::PrefsBlob blob{};
  prefs_ = storage::load("audiobooks", kPrefsFile, &blob, sizeof(blob)) ? model::unpackPrefs(blob) : model::Prefs{};
}

void AudiobooksApp::savePrefs() const {
  const model::PrefsBlob blob = model::packPrefs(prefs_);
  storage::save("audiobooks", kPrefsFile, &blob, sizeof(blob));
}

// Find (LibriVox) where the radio's network code is (the builds with CF_DEV_TOOLS).
bool AudiobooksApp::findRowShown() const { return CROSSFADE_AUDIOBOOKS_FIND && radio::card::available(); }

// The list's measures for the text size and the screen (rows grow with the text; fewer fit a page).
void AudiobooksApp::measure() {
  Layout& l = layout_;
  l.titleStep = lineStep(d_, titleFace());
  l.titleLine = lineHeight(d_, titleFace());
  l.metaLine = lineHeight(d_, metaFace());
  l.rowH = model::rowHeight(l.titleStep, l.metaLine);
  l.findH = model::findRowHeight(l.titleLine);
  l.rowsTop = model::rowsTop(findRowShown(), l.findH);
  l.rows = model::pageRows(height_, l.rowsTop, l.rowH);
  l.gridTop = l.rowsTop + 12;
  const int gridTitle = lineHeight(d_, strongFace());
  l.grid = model::gridLayout(width_, height_, l.gridTop, 8 + 2 * gridTitle + 6 + 6);
  l.chapterRowH = std::max(56, l.titleLine + 24);
  static int logged = -1;
  const int key = width_ * 7 + height_ * 3 + l.titleLine;
  if (logged != key) {
    logged = key;
    audio::log::line("audiobooks layout %dx%d: title step %d line %d, meta %d, row %d, find %d, %d rows, grid %d x %d",
                     width_, height_, l.titleStep, l.titleLine, l.metaLine, l.rowH, l.findH, l.rows, l.grid.cell,
                     l.grid.rows);
  }
}

int AudiobooksApp::perPage() const { return prefs_.grid ? layout_.grid.cols * layout_.grid.rows : layout_.rows; }

bool AudiobooksApp::openInPlayer(const audio::BookEntry& b) const {
  return np_.source == audio::Source::Book && strcmp(np_.bookPath, b.path) == 0;
}

// The book with the play button: the one listened to last, unless it is finished (today's Continue card's book).
int AudiobooksApp::resumeBook() const {
  char last[256];
  int found = -1;
  if (np_.source == audio::Source::Book && np_.bookPath[0]) {
    for (size_t i = 0; i < books_.size(); i++) {
      if (strcmp(books_[i].path, np_.bookPath) == 0) return books_[i].finished ? -1 : static_cast<int>(i);
    }
  }
  if (audio::lastBook(last, sizeof(last))) {
    for (size_t i = 0; i < books_.size(); i++) {
      if (strcmp(books_[i].path, last) == 0 && !books_[i].finished) found = static_cast<int>(i);
    }
  }
  if (found >= 0) return found;
  uint32_t newest = 0;
  for (size_t i = 0; i < books_.size(); i++) {
    if (books_[i].started && !books_[i].finished && books_[i].lastPlayed >= newest) {
      newest = books_[i].lastPlayed;
      found = static_cast<int>(i);
    }
  }
  return found;
}

// After the player: the book played has a new place and is the one listened to last.
void AudiobooksApp::refreshPlayed() {
  for (audio::BookEntry& b : books_) {
    if (!openInPlayer(b)) continue;
    audio::BookState st;
    if (audio::loadBookState(b.path, st)) {
      b.lastPlayed = st.lastPlayed;
      b.finished = st.finished != 0;
    }
    b.positionMs = np_.bookPositionMs;
    b.started = b.started || np_.bookPositionMs > 0 || b.finished;
  }
  applyOrder();
}

void AudiobooksApp::drawListHeader() {
  const int bx = width_ - kPageMargin - kButton;
  const int by = kPageHeaderBottom - kButton;
  // While books download, the dark button with their count beside the view button (frame 6a): Downloads.
  const int dw = downloadsButtonW();
  drawPageHeader(d_, width_, tr(STR_APP_AUDIOBOOKS), nullptr,
                 width_ - 2 * kPageMargin - kButton - 12 - (dw ? dw + 10 : 0));
  if (dw) drawDownloadsButton(bx - 10 - dw, by, dw);
  const int shownX = mirrorX(d_, bx, kButton);
  thickRect(d_, shownX, by, kButton, kButton, 2, true);
  // Keys alone (AudiobooksKeys.cpp): the two buttons are targets of the ring.
  if (dw) keys_.add(mirrorX(d_, bx - 10 - dw, dw), by, dw, kButton, kKeyDownloads);
  keys_.add(shownX, by, kButton, kButton, kKeyView);
  const int ix = shownX + (kButton - 24) / 2;
  const int iy = by + (kButton - 24) / 2;
  if (prefs_.grid) {
    listSign(d_, ix, iy);
  } else {
    gridSign(d_, ix, iy);
  }
}

// Recent | Title | Author: the chosen one solid, its direction mark after its label (the Library's).
void AudiobooksApp::drawSegments() {
  const int sy = model::segTop();
  const int sw = width_ - 2 * kPageMargin;
  const Face f = strongFace();
  const char* labels[model::kSortCount] = {tr(STR_LIBRARY_TAB_RECENT), tr(STR_LIBRARY_TAB_TITLE),
                                           tr(STR_LIBRARY_TAB_AUTHOR)};
  thickRect(d_, kPageMargin, sy, sw, model::kSegH, 2, true);
  // Keys alone: the bar is one target (Left/Right choose a segment, Confirm turns the chosen one round); its ring
  // stands clear of the bar's frame.
  keys_.add(kPageMargin, sy - cf::ui::kFocusOut, sw, model::kSegH + 2 * cf::ui::kFocusOut, kKeySegments);
  const int sel = static_cast<int>(prefs_.sort);
  for (int i = 0; i < model::kSortCount; i++) {
    const int cx = kPageMargin + sw * i / model::kSortCount;
    const int cw = sw * (i + 1) / model::kSortCount - sw * i / model::kSortCount;
    const int shownCx = mirrorX(d_, cx, cw);
    const bool on = i == sel;
    if (i > 0 && !on && sel != i - 1) d_.drawFastVLine(mirrorX(d_, cx, 1), sy, model::kSegH, true);
    const int ty = sy + (model::kSegH - lineHeight(d_, f)) / 2;
    if (!on) {
      textCenter(d_, f, shownCx + cw / 2, ty, labels[i], cw - 8);
      continue;
    }
    d_.fillRect(shownCx, sy, cw, model::kSegH, true);
    constexpr int kMarkW = 9;
    constexpr int kMarkGap = 6;
    const int lw = textWidth(d_, f, labels[i]);
    if (lw + kMarkGap + kMarkW > cw - 12) {
      textCenter(d_, f, shownCx + cw / 2, ty, labels[i], cw - 8, false);
      continue;
    }
    const int start = shownCx + (cw - lw - kMarkGap - kMarkW) / 2;
    const int labelX = cf::rtl() ? start + kMarkW + kMarkGap : start;
    const int markX = cf::rtl() ? start : start + lw + kMarkGap;
    text(d_, f, labelX, ty, labels[i], 0, false);
    const bool down = model::markPointsDown(prefs_.sort, prefs_.isReversed(prefs_.sort));
    const int my = sy + model::kSegH / 2 - 3;
    for (int k = 0; k < 5; ++k) d_.fillRect(markX + k, my + (down ? k : 4 - k), kMarkW - 2 * k, 1, false);
  }
}

// The Find row (Podcasts' "Find podcasts", AudioUi.h findRow()): a magnifier, "Find audiobooks", a chevron, a 2 px
// rule under it; in the rows' title face, so it grows with the text.
void AudiobooksApp::drawFindRow(const int y) {
  findRow(d_, width_, y, layout_.findH, titleFace(), tr(STR_AUDIO_FIND_AUDIOBOOKS));
  keys_.add(kPageMargin, y, width_ - 2 * kPageMargin, layout_.findH, kKeyFind);
}

// A row's play button: outlined with a black triangle; while this book plays, solid with white bars.
void AudiobooksApp::drawRowButton(const int x, const int y, const bool playing) {
  d_.fillRect(x, y, kRowButton, kRowButton, playing);
  thickRect(d_, x, y, kRowButton, kRowButton, 2, true);
  const int ox = x + (kRowButton - 22) / 2;
  const int oy = y + (kRowButton - 22) / 2;
  if (playing) {
    d_.fillRect(ox + 5, oy + 4, 4, 14, false);
    d_.fillRect(ox + 13, oy + 4, 4, 14, false);
  } else {
    playSign(d_, ox, oy, 22);
  }
}

// A book: the cover, the title on up to two lines, the line under it; the percentage, or the play button for the
// book listened to last, at the end. 7a-19 (A5): the book coming in has a bar under its line; when its title takes two
// lines the row grows to hold them, the line and the bar with the room Podcasts' rows leave under theirs
// (model::comingInRowHeight()). Returns the row's height; draw false: measured only.
int AudiobooksApp::drawRow(const int y, const int booksIndex, const bool rule, const bool draw) {
  const audio::BookEntry& b = books_[booksIndex];
  // The book open in the player: its place now, not the one read when the list opened.
  const bool open = openInPlayer(b);
  const uint32_t pos = open ? np_.bookPositionMs : b.positionMs;
  const uint32_t total = open && np_.bookDurationMs ? np_.bookDurationMs : b.totalMs;
  const model::State st = model::stateOf(b.started || (open && pos > 0), b.finished && !open);
  const bool button = booksIndex == resume_;
  const int pct = button ? -1 : model::percentShown(st, pos, total);
  char buf[200];
  const int right = width_ - kPageMargin;
  int endW = 0;
  if (button) {
    endW = kRowButton + 14;
  } else if (pct >= 0) {
    snprintf(buf, sizeof(buf), "%d%%", pct);
    endW = std::max(textWidth(d_, strongFace(), "99%"), textWidth(d_, strongFace(), buf)) + 14;
  }
  const int tx = kPageMargin + model::kCover + 14;
  const int tw = right - endW - tx;
  const Face tf = st == model::State::Finished ? lightTitleFace() : titleFace();
  const auto lines = wrapCut(d_, tf, b.title, tw, 2);
  const int titleLines = std::max(1, static_cast<int>(lines.size()));
  // A book coming in (frame 6a): how its download stands instead ("Downloading · 4 of 22"), over a thin bar.
  const int qi = queueIndexOf(b.path);
  const bool running = qi >= 0 && downloads::queue().stateAt(qi) == dlq::State::Running;
  char detail[96];
  model::MetaLines meta;
  if (qi >= 0) {
    stateWords(qi, false, meta.first, sizeof(meta.first));
  } else {
    model::detail(st, pos, total, bookSpeed(), rowWords(), detail, sizeof(detail));
    model::metaLines(b.author, detail, titleLines, tw, &measureMeta, &d_, meta);
  }
  const int step = layout_.titleStep;
  const int blockH = running ? model::comingInBlock(step, titleLines, meta.lines(), layout_.metaLine)
                             : titleLines * step + 2 + meta.lines() * layout_.metaLine;
  const int h = running ? model::comingInRowHeight(layout_.rowH, step, titleLines, meta.lines(), layout_.metaLine)
                        : layout_.rowH;
  if (!draw) return h;
  if (!cover(d_, b.cover, mirrorX(d_, kPageMargin, model::kCover), y + (h - model::kCover) / 2, model::kCover, false,
             audio::blankart::Kind::Audiobook)) {
    covers_.want(b.cover, model::kCover);
  }
  if (button) {
    const bool playing = open && np_.state == PlayState::Playing;
    drawRowButton(mirrorX(d_, right - kRowButton, kRowButton), y + (h - kRowButton) / 2, playing);
  } else if (pct >= 0) {
    textTo(d_, strongFace(), right, y + (h - lineHeight(d_, strongFace())) / 2, buf);
  }
  int ty = y + (h - blockH) / 2;
  for (const auto& l : lines) {
    textFrom(d_, tf, tx, ty, l.c_str(), tw);
    ty += step;
  }
  if (lines.empty()) ty += step;
  ty += 2;
  textFrom(d_, metaFace(), tx, ty, meta.first, tw);
  if (meta.second[0]) textFrom(d_, metaFace(), tx, ty + layout_.metaLine, meta.second, tw);
  if (running) {
    const int barY = ty + layout_.metaLine + 7;
    const int permille = dlq::Queue::permille(downloads::queue().at(qi), downloads::chapterPermille());
    d_.drawRect(mirrorX(d_, tx, tw), barY, tw, 6, true);
    const int fill = tw * permille / 1000;
    if (fill > 0) d_.fillRect(mirrorX(d_, tx, fill), barY, fill, 6, true);
  }
  if (rule) d_.drawFastHLine(kPageMargin, y + h - 1, width_ - 2 * kPageMargin, true);
  return h;
}

int AudiobooksApp::rowHeightOf(const int booksIndex) { return drawRow(0, booksIndex, false, false); }

// The covers three across: the title on two lines under each, a meter for a book in progress, "Finished".
void AudiobooksApp::drawGrid() {
  const model::Grid& g = layout_.grid;
  const Face f = strongFace();
  const int lh = lineHeight(d_, f);
  const int n = entryCount();
  const int per = perPage();
  for (int k = 0; k < per && libTop_ + k < n; k++) {
    const int booksIndex = order_[libTop_ + k];
    const audio::BookEntry& b = books_[booksIndex];
    const int x = kPageMargin + (k % g.cols) * (g.cell + g.gap);
    const int y = layout_.gridTop + (k / g.cols) * g.pitch;
    const int cellX = mirrorX(d_, x, g.cell);
    if (!cover(d_, b.cover, cellX, y, g.cell, false, audio::blankart::Kind::Audiobook)) covers_.want(b.cover, g.cell);
    keys_.add(cellX, y, g.cell, g.cell, kKeyCell, k);  // keys alone: the cover
    const auto lines = wrapCut(d_, f, b.title, g.cell, 2);
    int ty = y + g.cell + 8;
    for (const auto& l : lines) {
      textFrom(d_, f, x, ty, l.c_str(), g.cell);
      ty += lh;
    }
    const bool open = openInPlayer(b);
    const uint32_t pos = open ? np_.bookPositionMs : b.positionMs;
    const uint32_t total = open && np_.bookDurationMs ? np_.bookDurationMs : b.totalMs;
    const model::State st = model::stateOf(b.started || (open && pos > 0), b.finished && !open);
    const int meterY = y + g.cell + 8 + 2 * lh + 6;
    if (st == model::State::InProgress) {
      const int pct = std::max(0, model::percentShown(st, pos, total));
      d_.drawRect(cellX, meterY, g.cell, 6, true);
      d_.fillRect(cellX, meterY, std::max(2, g.cell * pct / 100), 6, true);
    } else if (st == model::State::Finished) {
      textFrom(d_, metaFace(), x, meterY - 4, tr(STR_AUDIO_FINISHED), g.cell);
    }
  }
}

// No books yet (frame 1e): the mark, "No audiobooks yet", a rule, and the File Transfer row.
void AudiobooksApp::drawEmpty() {
  int y = layout_.rowsTop + 48;
  bookPhonesSign(d_, mirrorX(d_, kPageMargin, kEmptyIcon), y);
  y += kEmptyIcon + 22;
  const Face ef = emptyFace();
  for (const auto& l : wrapCut(d_, ef, tr(STR_AUDIO_NO_BOOKS_YET), width_ - 2 * kPageMargin, 3)) {
    textFrom(d_, ef, kPageMargin, y, l.c_str());
    y += lineHeight(d_, ef);
  }
  y += 16;
  d_.drawFastHLine(kPageMargin, y, width_ - 2 * kPageMargin, true);
  y += 4;
  // File Transfer: its mark in the cover's column, the name and how, a chevron.
  const Face tf = titleFace();
  const Face mf = metaFace();
  const int tx = kPageMargin + model::kCover + 14;
  const int tw = width_ - kPageMargin - 30 - tx;
  const auto note = wrapCut(d_, mf, tr(STR_CF_FILE_TRANSFER_NOTE), tw, 2);
  const int blockH = layout_.titleLine + 2 + static_cast<int>(note.size()) * layout_.metaLine;
  const int h = std::max(78, blockH + 24);
  transferSign(d_, mirrorX(d_, kPageMargin + (model::kCover - 28) / 2, 28), y + (h - 28) / 2, 28);
  keys_.add(kPageMargin, y, width_ - 2 * kPageMargin, h, kKeyTransfer);  // keys alone
  int ty = y + (h - blockH) / 2;
  textFrom(d_, tf, tx, ty, tr(STR_FILE_TRANSFER), tw);
  ty += layout_.titleLine + 2;
  for (const auto& l : note) {
    textFrom(d_, mf, tx, ty, l.c_str(), tw);
    ty += layout_.metaLine;
  }
  chevron(d_, width_, y, h);
}

// "1–5 / 23" at the right under the last row (Podcasts' count), when there is more than one page.
void AudiobooksApp::drawPageCount(const int y, const int first, const int shown, const int count) {
  if (count <= shown) return;
  char buf[32];
  cf::library::countLabel(buf, sizeof(buf), first, shown, count);
  textTo(d_, metaFace(), width_ - kPageMargin, y, buf);
}

void AudiobooksApp::drawLibrary() {
  measure();
  resume_ = resumeBook();
  drawListHeader();
  drawSegments();
  if (findRowShown()) drawFindRow(layout_.rowsTop - layout_.findH);
  const int n = entryCount();
  if (n == 0) {
    drawEmpty();
    return;
  }
  libTop_ = cf::library::clampPage(libTop_, n, perPage());
  if (prefs_.grid) {
    drawGrid();
    // The count where the list has it (under the last row's place).
    const model::Grid& g = layout_.grid;
    drawPageCount(std::max(layout_.rowsTop + layout_.rows * layout_.rowH + 2, layout_.gridTop + g.rows * g.pitch),
                  libTop_, perPage(), n);
    return;
  }
  const int rows = layout_.rows;
  int y = layout_.rowsTop;
  for (int k = 0; k < rows && libTop_ + k < n; k++) {
    const bool rule = k + 1 < rows && libTop_ + k + 1 < n;
    const int h = drawRow(y, order_[libTop_ + k], rule);
    // Keys alone: the row, and the play button at its end as a target of its own.
    const int rowW = width_ - 2 * kPageMargin;
    if (order_[libTop_ + k] == resume_) {
      const int textW = rowW - kRowButton - 8 - cf::ui::kFocusRowOut;  // its ring ends 8 px short of the button
      keys_.add(mirrorX(d_, kPageMargin, textW), y, textW, h, kKeyRow, k);
      keys_.add(mirrorX(d_, width_ - kPageMargin - kRowButton, kRowButton), y + (h - kRowButton) / 2, kRowButton,
                kRowButton, kKeyRowPlay, k);
    } else {
      keys_.add(kPageMargin, y, rowW, h, kKeyRow, k);
    }
    y += h;
  }
  // Under the last row's place. 7a-19 (A5): a page with the book coming in on it has that row taller by a few px
  // (model::comingInExtra(), 8 to 9 px at the text sizes): the rows keep their count, and the count sits lower by as
  // much, in the foot kept under the rows (model::kFoot).
  drawPageCount(std::max(y, layout_.rowsTop + rows * layout_.rowH) + 2, libTop_, rows, n);
}

bool AudiobooksApp::turnLibraryPage(const int direction) {
  const int before = libTop_;
  libTop_ = direction > 0 ? cf::library::nextPage(libTop_, entryCount(), perPage())
                          : cf::library::previousPage(libTop_, perPage());
  if (libTop_ == before) return false;
  covers_.clear();
  full_ = true;
  return true;
}

void AudiobooksApp::libraryTap(const int tapX, const int y) {
  if (homeLinkHit(tapX, y)) {
    closeRequested_ = true;
    return;
  }
  // Drawn mirrored right to left: the tap is tested against the left-to-right boxes.
  const int x = cf::ui::mirrorTap(tapX, width_, cf::rtl());
  // The view button, and before it the downloads' count button.
  const int bx = width_ - kPageMargin - kButton;
  const int dw = downloadsButtonW();
  if (dw && y >= kPageHeaderBottom - kButton - 6 && y < kPageHeaderBottom + 6 && x >= bx - 10 - dw - 6 && x < bx - 5) {
    openDownloads(Screen::Library);
    return;
  }
  if (y >= kPageHeaderBottom - kButton - 6 && y < kPageHeaderBottom + 6 && x >= bx - 6) {
    const int firstShown = libTop_;
    prefs_.grid = !prefs_.grid;
    savePrefs();
    libTop_ = cf::library::pageStart(firstShown, perPage());
    covers_.clear();
    full_ = true;
    return;
  }
  // The segments: another one is chosen; the chosen one again turns its order round.
  const int sy = model::segTop();
  if (y >= sy && y < sy + model::kSegH && x >= kPageMargin && x < width_ - kPageMargin) {
    const int i = std::min(model::kSortCount - 1, (x - kPageMargin) * model::kSortCount / (width_ - 2 * kPageMargin));
    const auto s = static_cast<model::Sort>(i);
    if (s == prefs_.sort) {
      prefs_.flip(s);
    } else {
      prefs_.sort = s;
    }
    savePrefs();
    libTop_ = 0;
    applyOrder();
    covers_.clear();
    full_ = true;
    return;
  }
  if (findRowShown() && y >= layout_.rowsTop - layout_.findH && y < layout_.rowsTop) {
    openFind();
    return;
  }
  const int n = entryCount();
  if (n == 0) {
    // File Transfer (frame 1e): the row under the rule.
    if (y >= layout_.rowsTop + 48 + kEmptyIcon && y < height_ - model::kFoot) {
      // As the Library's empty page: File Transfer replaces the app once this pass is over (leaving it goes Home).
      activityManager.goToFileTransfer();
    }
    return;
  }
  if (prefs_.grid) {
    const model::Grid& g = layout_.grid;
    if (y < layout_.gridTop || x < kPageMargin) return;
    const int col = (x - kPageMargin) / (g.cell + g.gap);
    const int row = (y - layout_.gridTop) / g.pitch;
    if (col >= g.cols || row >= g.rows || (x - kPageMargin) % (g.cell + g.gap) > g.cell) return;
    const int k = libTop_ + row * g.cols + col;
    if (k < n) openBookPage(order_[k]);
    return;
  }
  if (y < layout_.rowsTop) return;
  // 7a-19: the rows as drawn (the book coming in may be taller).
  int r = -1;
  for (int k = 0, ry = layout_.rowsTop; k < layout_.rows && libTop_ + k < n; k++) {
    const int h = rowHeightOf(order_[libTop_ + k]);
    if (y >= ry && y < ry + h) r = k;
    ry += h;
  }
  if (r < 0) return;
  const int booksIndex = order_[libTop_ + r];
  if (booksIndex == resume_ && x >= width_ - kPageMargin - kRowButton - 10) {
    // The play button: play / pause the book already open; else open it and play.
    const audio::BookEntry& b = books_[booksIndex];
    if (openInPlayer(b) && np_.state != PlayState::Stopped) {
      Player::get().togglePause();
      Player::get().snapshot(np_);
      full_ = true;
      return;
    }
    playerFrom_ = Screen::Library;
    openBook(booksIndex);
    return;
  }
  openBookPage(booksIndex);
}

// --- The book page --------------------------------------------------------------------------------------------------

bool AudiobooksApp::openBookPage(const int booksIndex) {
  if (booksIndex < 0 || booksIndex >= static_cast<int>(books_.size())) return false;
  if (!page_) page_ = BookPage::make();
  if (!page_) {
    audio::log::line("audiobooks: no memory for the book page");
    return false;
  }
  const unsigned long t0 = millis();
  BookPage& p = *page_;
  p.booksIndex = booksIndex;
  snprintf(p.path, sizeof(p.path), "%s", books_[booksIndex].path);
  if (!p.meta.load(p.path)) {
    audio::log::line("audiobooks: book will not open: %s", p.path);
    return false;
  }
  p.meta.learnNarrator();  // a cache from before 7a: the first file's tags say who reads it
  p.hasState = audio::loadBookState(p.path, p.state);
  p.laidOutFor = -1;
  p.pageStarts.clear();
  p.chapterTop = -1;  // the page with the current chapter, once laid out
  p.bytesKnown = false;
  sheet_ = false;
  screen_ = Screen::Book;
  covers_.clear();
  full_ = true;
  audio::log::line("audiobooks: book page in %lu ms (%d chapters)", millis() - t0, p.meta.chapterCount());
  return true;
}

// 7a-17: a chapter of the open book came (or path is another book's, or none is open: nothing): its description is
// read again, the chapter page kept; laid out again for it.
void AudiobooksApp::reloadBookPage(const char* path) {
  if (!page_ || (path && strcmp(page_->path, path) != 0)) return;
  if (path) page_->meta.load(page_->path);
  page_->laidOutFor = -1;
  page_->bytesKnown = false;
}

int AudiobooksApp::pageBook() const { return page_ ? page_->booksIndex : -1; }
int AudiobooksApp::pageChapterTop() const { return page_ ? page_->chapterTop : 0; }

void AudiobooksApp::closeBookPage() {
  BookPage::destroy(page_);
  page_ = nullptr;
  sheet_ = false;
}

// Where the listener is in the open book: from the player while it has the book, else from the saved place.
void AudiobooksApp::bookStateNow(int& chapter, uint32_t& bookMs, bool& started, bool& finished) const {
  const BookPage& p = *page_;
  chapter = 0;
  bookMs = 0;
  started = false;
  finished = false;
  if (np_.source == audio::Source::Book && strcmp(np_.bookPath, p.path) == 0) {
    chapter = std::max(0, np_.index);
    bookMs = np_.bookPositionMs;
    started = true;
    return;
  }
  if (!p.hasState || p.meta.fileCount() <= 0) return;
  const int file = std::min<int>(p.state.file, p.meta.fileCount() - 1);
  bookMs = p.meta.bookPosition(file, p.state.positionMs);
  finished = p.state.finished != 0;
  started = bookMs > 0 || finished;
  chapter = std::max(0, p.meta.chapterAt(file, p.state.positionMs));
}

void AudiobooksApp::drawBookPage() {
  BookPage& p = *page_;
  const audio::BookMeta& m = p.meta;
  measure();
  drawPageHeader(d_, width_, "", tr(STR_APP_AUDIOBOOKS));
  // The bin, on the back link's row at the right.
  const int binX = mirrorX(d_, width_ - kPageMargin - kButton, kButton);
  thickRect(d_, binX, 36, kButton, kButton, 2, true);
  binSign(d_, binX + (kButton - 24) / 2, 36 + (kButton - 24) / 2);
  if (!sheet_) keys_.add(binX, 36, kButton, kButton, kKeyBin);  // keys alone
  // The title, on as many lines as it takes (up to four), set closer than single lines are.
  const int w = width_ - 2 * kPageMargin;
  const Face hf = headlineFor(m.title());
  const auto titleLines = wrapCut(d_, hf, m.title(), w, 4);
  const int hh = lineHeight(d_, hf);
  int y = kPageHeaderBottom - hh;
  for (size_t k = 0; k < titleLines.size(); k++) {
    textFrom(d_, hf, kPageMargin, y, titleLines[k].c_str(), w);
    y += k + 1 < titleLines.size() ? lineStep(d_, hf) * 11 / 13 + 2 : hh;
  }
  // The cover and beside it: author, reader, chapters and length, where the listener is.
  const int coverY = y + 18;
  if (!cover(d_, m.cover(), mirrorX(d_, kPageMargin, kBookCover), coverY, kBookCover, false,
             audio::blankart::Kind::Audiobook)) {
    covers_.want(m.cover(), kBookCover);
  }
  int chapter = 0;
  uint32_t bookMs = 0;
  bool started = false;
  bool finished = false;
  bookStateNow(chapter, bookMs, started, finished);
  const int mx = kPageMargin + kBookCover + 16;
  const int mw = width_ - kPageMargin - mx;
  const Face bf = bodyFace();
  const int bl = lineHeight(d_, bf);
  int my = coverY + 2;
  const auto line = [&](const Face f, const char* s) {
    for (const auto& l : wrapCut(d_, f, s, mw, 2)) {
      textFrom(d_, f, mx, my, l.c_str(), mw);
      my += bl;
    }
  };
  // Two facts on one line ("37 chapters · 13 h 7 min") when they fit, else one under the other: a length is never
  // split across lines.
  const auto pair = [&](const char* a, const char* b) {
    char both[200];
    snprintf(both, sizeof(both), "%s \xC2\xB7 %s", a, b);
    if (!b[0] || textWidth(d_, bf, both) <= mw) {
      line(bf, b[0] ? both : a);
    } else {
      line(bf, a);
      line(bf, b);
    }
  };
  char buf[160];
  char len[48];
  if (m.author()[0]) line(strongFace(), m.author());
  if (m.narrator()[0]) {
    snprintf(buf, sizeof(buf), tr(STR_AUDIO_READ_BY_FORMAT), m.narrator());
    line(bf, buf);
  }
  audio::rules::lengthLabel(m.totalMs() / 1000, len, sizeof(len), durationWords());
  if (m.chapterCount() == 1) {
    snprintf(buf, sizeof(buf), "%s", tr(STR_AUDIO_ONE_CHAPTER));
  } else {
    snprintf(buf, sizeof(buf), tr(STR_AUDIO_CHAPTER_COUNT_FORMAT), m.chapterCount());
  }
  pair(buf, len);
  const model::State st = model::stateOf(started, finished);
  if (st == model::State::InProgress) {
    char left[64];
    audio::rules::timeLeftLabel(audio::rules::listeningLeftMs(bookMs, m.totalMs(), bookSpeed()), left, sizeof(left),
                                durationWords());
    snprintf(buf, sizeof(buf), "%d%%", model::percentShown(st, bookMs, m.totalMs()));
    if (left[0]) {
      pair(left, buf);
    } else {
      line(bf, buf);
    }
  } else {
    line(bf, st == model::State::Finished ? tr(STR_AUDIO_FINISHED) : tr(STR_AUDIO_NOT_STARTED));
  }
  // One button: Resume · Chapter 9, or Play.
  const int by = std::max(coverY + kBookCover, my) + 20;
  p.buttonY = by;
  d_.fillRect(kPageMargin, by, w, kBigButtonH, true);
  if (st == model::State::InProgress) {
    snprintf(buf, sizeof(buf), tr(STR_AUDIO_RESUME_CHAPTER_FORMAT), chapter + 1);
  } else {
    snprintf(buf, sizeof(buf), "%s", tr(STR_AUDIO_PLAY));
  }
  const Face btf = titleFace();
  textCenter(d_, btf, width_ / 2, by + (kBigButtonH - lineHeight(d_, btf)) / 2, buf, w - 24, false);
  // Keys alone: the solid button's ring stands clear of it.
  if (!sheet_) keys_.add(kPageMargin, by - cf::ui::kFocusOut, w, kBigButtonH + 2 * cf::ui::kFocusOut, kKeyResume);
  // A book coming in (frame 2d): how its download stands; a tap opens Downloads.
  statusRowY_ = -1;
  const int qi = queueIndexOf(p.path);
  int chaptersTop = by + kBigButtonH + 18;
  if (qi >= 0) {
    chaptersTop = drawStatusRow(by + kBigButtonH + 12, qi) + 18;
    if (!sheet_) keys_.add(kPageMargin, statusRowY_, w, statusRowH_, kKeyStatus);  // keys alone
  }
  drawChapters(chaptersTop);
  if (sheet_) drawSheet();
}

// "CHAPTERS 8–14 / 37", then the chapters of the page: ✓ played, ▶ the one in progress (bold, with the time left in
// it), the others numbered; the title on up to two lines; the length at the end. A chapter not on the card is grey.
void AudiobooksApp::drawChapters(const int top) {
  BookPage& p = *page_;
  const audio::BookMeta& m = p.meta;
  const int n = m.chapterCount();
  const Face lf = labelFace();
  const Face tf = titleFace();
  const Face mf = metaFace();
  const int step = lineStep(d_, tf);
  const int x0 = chapterTitleX();
  int chapter = 0;
  uint32_t bookMs = 0;
  bool started = false;
  bool finished = false;
  bookStateNow(chapter, bookMs, started, finished);
  const int listTop = top + lineHeight(d_, lf) + 4;
  const int bottom = height_ - 20;
  const uint16_t speed = bookSpeed();
  const int nowChapter = started && !finished ? chapter : -1;
  // The title's width in row i: between the number and the length column (the chapter in progress's own, for its
  // time left in the bolder face).
  const auto titleW = [&](const int i) {
    return width_ - kPageMargin - (i == p.nowChapter ? std::max(p.lenW, p.nowW) : p.lenW) - x0;
  };
  // Page starts: rows grow with their titles, so the pages are laid out once for the screen, the text size and the
  // chapter in progress.
  const int key = width_ * 131 + height_ * 7 + step * 3 + listTop + nowChapter * 7919;
  if (p.laidOutFor != key) {
    psram::Scope psramFirst;
    char len[48];
    p.lenW = 0;
    for (int i = 0; i < n; i++) {
      audio::rules::lengthLabel(m.chapter(i).durationMs / 1000, len, sizeof(len), durationWords());
      p.lenW = std::max(p.lenW, textWidth(d_, mf, len));
    }
    p.lenW += 12;
    p.nowChapter = nowChapter;
    p.nowW = 0;
    if (nowChapter >= 0 && nowChapter < n) {
      audio::rules::timeLeftLabel(audio::rules::listeningLeftMs(0, m.chapter(nowChapter).durationMs, speed), len,
                                  sizeof(len), durationWords());
      p.nowW = textWidth(d_, strongFace(), len) + 12;
    }
    p.pageStarts.clear();
    p.pageStarts.push_back(0);
    p.rowH.assign(static_cast<size_t>(n), 0);
    int y = listTop;
    for (int i = 0; i < n; i++) {
      const int lines = std::max<int>(1, wrapCut(d_, tf, m.chapter(i).title, titleW(i), 2).size());
      const int h = std::max(layout_.chapterRowH, lines * step + 14);
      p.rowH[i] = static_cast<uint16_t>(h);
      if (y + h > bottom && y > listTop) {
        p.pageStarts.push_back(static_cast<uint16_t>(i));
        y = listTop;
      }
      y += h;
    }
    p.laidOutFor = key;
    if (p.chapterTop < 0) {
      // Opened at the page that holds the chapter in progress.
      p.chapterTop = 0;
      for (const uint16_t s : p.pageStarts) {
        if (s <= chapter) p.chapterTop = s;
      }
    } else {
      int keep = 0;
      for (const uint16_t s : p.pageStarts) {
        if (s <= p.chapterTop) keep = s;
      }
      p.chapterTop = keep;
    }
  }
  int last = n;
  for (const uint16_t s : p.pageStarts) {
    if (s > p.chapterTop) {
      last = s;
      break;
    }
  }
  // The label and the count.
  char caps[64];
  cf::upper(tr(STR_AUDIO_CHAPTERS), caps, sizeof(caps));
  textFrom(d_, lf, kPageMargin, top, caps);
  char count[32];
  if (n > last - p.chapterTop) {
    cf::library::countLabel(count, sizeof(count), p.chapterTop, last - p.chapterTop, n);
    textTo(d_, lf, width_ - kPageMargin, top, count);
  }
  p.chaptersTop = listTop;
  int y = listTop;
  char len[48];
  char num[12];
  for (int i = p.chapterTop; i < last; i++) {
    const audio::BookChapter& c = m.chapter(i);
    const bool now = started && !finished && i == chapter;
    const bool played = started && (finished || i < chapter);
    const bool grey = !m.onCard(i);
    const int tw = titleW(i);
    const auto lines = wrapCut(d_, tf, c.title, tw, 2);
    const int h = p.rowH[i];
    const int numX = mirrorX(d_, kPageMargin, kChapterNumW);
    if (played) {
      tickSign(d_, numX, y + (h - 20) / 2, 20);
    } else if (now) {
      playSign(d_, numX, y + (h - 18) / 2, 18);
    } else {
      snprintf(num, sizeof(num), "%d", i + 1);
      textFrom(d_, strongFace(), kPageMargin, y + (h - lineHeight(d_, strongFace())) / 2, num, kChapterNumW);
    }
    int ty = y + (h - std::max<int>(1, lines.size()) * step) / 2;
    for (const auto& l : lines) {
      if (now) {
        boldFrom(d_, tf, x0, ty, l.c_str(), tw);
      } else {
        textFrom(d_, tf, x0, ty, l.c_str(), tw);
      }
      ty += step;
    }
    if (now) {
      const uint32_t into = bookMs > c.bookStartMs ? bookMs - c.bookStartMs : 0;
      const uint32_t leftMs = audio::rules::listeningLeftMs(into, c.durationMs, speed);
      audio::rules::timeLeftLabel(leftMs, len, sizeof(len), durationWords());
    } else {
      audio::rules::lengthLabel(c.durationMs / 1000, len, sizeof(len), durationWords());
    }
    textTo(d_, now ? strongFace() : mf, width_ - kPageMargin, y + (h - lineHeight(d_, mf)) / 2, len);
    if (grey) veil(d_, kPageMargin, y, width_ - 2 * kPageMargin, h - 1);
    // Keys alone: a chapter on the card is a target (a grey one cannot be chosen).
    if (!grey && !sheet_) keys_.add(kPageMargin, y, width_ - 2 * kPageMargin, h, kKeyChapter, i);
    if (i + 1 < last) d_.drawFastHLine(kPageMargin, y + h - 1, width_ - 2 * kPageMargin, true);
    y += h;
  }
  p.chaptersBottom = y;
}

bool AudiobooksApp::turnChapterPage(const int direction) {
  if (!page_ || page_->pageStarts.empty()) return false;
  BookPage& p = *page_;
  int at = 0;
  for (size_t k = 0; k < p.pageStarts.size(); k++) {
    if (p.pageStarts[k] <= p.chapterTop) at = static_cast<int>(k);
  }
  const int to = at + (direction > 0 ? 1 : -1);
  if (to < 0 || to >= static_cast<int>(p.pageStarts.size())) return false;
  p.chapterTop = p.pageStarts[to];
  full_ = true;
  return true;
}

// The delete question at the foot (frame 2c): "Delete <title>?", what it takes on the card, Cancel | Delete.
int AudiobooksApp::sheetTop() const {
  const Face tf = sheetTitleFace();
  char q[160];
  snprintf(q, sizeof(q), tr(STR_AUDIO_DELETE_BOOK_FORMAT), page_->meta.title());
  const int lines = std::max<int>(1, wrapCut(d_, tf, q, width_ - 2 * kPageMargin, 3).size());
  const int h = 24 + lines * lineHeight(d_, tf) + 6 + lineHeight(d_, bodyFace()) + 22 + kSheetButtonH + 28;
  return height_ - h;
}

void AudiobooksApp::drawSheet() {
  BookPage& p = *page_;
  if (!p.bytesKnown) {
    p.bytes = p.meta.bytesOnCard();
    p.bytesKnown = true;
  }
  const int top = sheetTop();
  d_.fillRect(0, top, width_, height_ - top, false);
  d_.fillRect(0, top, width_, 2, true);
  const Face tf = sheetTitleFace();
  const int w = width_ - 2 * kPageMargin;
  char buf[200];
  snprintf(buf, sizeof(buf), tr(STR_AUDIO_DELETE_BOOK_FORMAT), p.meta.title());
  int y = top + 24;
  for (const auto& l : wrapCut(d_, tf, buf, w, 3)) {
    textFrom(d_, tf, kPageMargin, y, l.c_str(), w);
    y += lineHeight(d_, tf);
  }
  y += 6;
  char size[24];
  sizeLabel(p.bytes, size, sizeof(size));
  snprintf(buf, sizeof(buf), tr(STR_AUDIO_ON_CARD_FORMAT), size);
  textFrom(d_, bodyFace(), kPageMargin, y, buf, w);
  // Cancel | Delete: the action filled (right to left: Cancel at the right).
  const int by = height_ - 28 - kSheetButtonH;
  const int bw = (w - 12) / 2;
  const Face bf = titleFace();
  const int cancelX = mirrorX(d_, kPageMargin, bw);
  const int deleteX = mirrorX(d_, kPageMargin + bw + 12, bw);
  thickRect(d_, cancelX, by, bw, kSheetButtonH, 2, true);
  // Keys alone: the question's two buttons are the targets while it is up.
  keys_.add(cancelX, by, bw, kSheetButtonH, kKeyCancel);
  keys_.add(deleteX, by, bw, kSheetButtonH, kKeyDelete);
  textCenter(d_, bf, cancelX + bw / 2, by + (kSheetButtonH - lineHeight(d_, bf)) / 2, tr(STR_CANCEL), bw - 12);
  d_.fillRect(deleteX, by, bw, kSheetButtonH, true);
  textCenter(d_, bf, deleteX + bw / 2, by + (kSheetButtonH - lineHeight(d_, bf)) / 2, tr(STR_DELETE), bw - 12, false);
}

void AudiobooksApp::bookTap(const int tapX, const int y) {
  if (!page_) return;
  BookPage& p = *page_;
  const int x = cf::ui::mirrorTap(tapX, width_, cf::rtl());
  if (sheet_) {
    const int by = height_ - 28 - kSheetButtonH;
    const int w = width_ - 2 * kPageMargin;
    const int bw = (w - 12) / 2;
    if (y >= by - 6 && y < by + kSheetButtonH + 6 && x >= kPageMargin + bw + 6 && x < width_ - kPageMargin + 6) {
      deleteOpenBook();
      return;
    }
    // Cancel, or anywhere else: the question goes.
    sheet_ = false;
    full_ = true;
    return;
  }
  if (homeLinkHit(tapX, y)) {  // "‹ Audiobooks"
    closeBookPage();
    screen_ = Screen::Library;
    covers_.clear();
    full_ = true;
    return;
  }
  if (y >= 30 && y < 36 + kButton + 6 && x >= width_ - kPageMargin - kButton - 8) {
    sheet_ = true;
    full_ = true;
    return;
  }
  if (y >= p.buttonY && y < p.buttonY + kBigButtonH) {
    playFromPage(-1);
    return;
  }
  if (statusRowY_ >= 0 && y >= statusRowY_ && y < statusRowY_ + statusRowH_) {
    openDownloads(Screen::Book);
    return;
  }
  if (y < p.chaptersTop || y >= p.chaptersBottom) return;
  // Which chapter row: the rows of the page laid out again (as drawn).
  const audio::BookMeta& m = p.meta;
  int last = m.chapterCount();
  for (const uint16_t s : p.pageStarts) {
    if (s > p.chapterTop) {
      last = s;
      break;
    }
  }
  int ry = p.chaptersTop;
  for (int i = p.chapterTop; i < last && i < static_cast<int>(p.rowH.size()); i++) {
    const int h = p.rowH[i];  // as drawn
    if (y < ry + h) {
      if (m.onCard(i)) playFromPage(i);
      return;
    }
    ry += h;
  }
}

// Back from the player (or MENU > Library): to the book page it was opened from, else the list, with the book's new
// place.
void AudiobooksApp::leavePlayer() {
  Player::get().snapshot(np_);
  refreshPlayed();
  if (playerFrom_ == Screen::Book && page_) {
    page_->hasState = audio::loadBookState(page_->path, page_->state);
    page_->chapterTop = -1;  // the page with the chapter now in progress
    page_->laidOutFor = -1;
    setScreen(Screen::Book);
  } else if (playerFrom_ == Screen::Find && find_) {
    setScreen(Screen::Find);  // Listen on a LibriVox page: back to it
  } else {
    closeBookPage();
    setScreen(Screen::Library);
  }
}

// Resume (chapter -1) or a chapter from its start: the book opens in the player there, and the player shows.
void AudiobooksApp::playFromPage(const int chapter) {
  if (!page_) return;
  Player& pl = Player::get();
  const bool same = np_.source == audio::Source::Book && strcmp(np_.bookPath, page_->path) == 0;
  if (chapter < 0) {
    playerFrom_ = Screen::Book;
    openBook(page_->booksIndex);
    return;
  }
  if (!same) {
    if (!pl.playBook(page_->path, /*startPaused=*/true)) return;
  }
  pl.playChapter(chapter);
  pl.snapshot(np_);
  if (np_.state == PlayState::Paused) pl.resume();
  pl.snapshot(np_);
  playerFrom_ = Screen::Book;
  setScreen(Screen::Player);
  full_ = true;
}

// Delete: the player lets go of the book first when it has it; then its files and saved place go, and the list
// shows without it.
void AudiobooksApp::deleteOpenBook() {
  if (!page_) return;
  char path[256];
  snprintf(path, sizeof(path), "%s", page_->path);
  if (np_.source == audio::Source::Book && strcmp(np_.bookPath, path) == 0) {
    Player::get().stop();
    Player::get().snapshot(np_);
  }
  closeBookPage();
  // A book still in the download queue leaves it; the one coming in now is deleted once the download task has let go
  // of it (7a-18: BookDownloads.cpp, on the main task's next passes, whether this app is open or not).
  bool later = false;
  if (radio::card::available()) {
    const char* folder =
        strncmp(path, audio::kBooksDir, strlen(audio::kBooksDir)) == 0 ? path + strlen(audio::kBooksDir) + 1 : "";
    const dlq::Queue::Cancel c = downloads::queue().cancelFolder(folder);
    if (c != dlq::Queue::Cancel::None) downloads::save();
    if (c == dlq::Queue::Cancel::StopRunning && downloads::running()) {
      downloads::deleteWhenLetGo(path);
      downloads::stopRunning();
      later = true;
    }
  }
  const bool gone = later || audio::deleteBook(path);
  if (gone && !later && radio::card::available()) downloads::figuresChanged();  // 7a-20: counted again when next asked
  if (gone) {
    for (size_t i = 0; i < books_.size(); i++) {
      if (strcmp(books_[i].path, path) == 0) {
        books_.erase(books_.begin() + static_cast<long>(i));
        break;
      }
    }
  }
  applyOrder();
  screen_ = Screen::Library;
  covers_.clear();
  full_ = true;
}

}  // namespace apps::audiobooks

#endif  // CROSSFADE_AUDIO
