#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <Arduino.h>
#include <HalStorage.h>
#include <I18n.h>
#include <PsramAlloc.h>
#include <esp_heap_caps.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

#include "FindPane.h"
#include "apps/audioui/WheelUi.h"
#include "audio/AudioLog.h"
#include "audio/CoverArt.h"
#include "radio/RadioHandoff.h"
#include "audio/PodcastFeed.h"
#include "audio/PodcastLibrary.h"
#include "crossfade/ui/CfFonts.h"
#include "crossfade/ui/CfGeometry.h"
#include "crossfade/ui/CfGfx.h"
#include "MappedInputManager.h"

extern MappedInputManager mappedInputManager;

namespace apps::podcasts {

using namespace apps::audioui;
namespace dir = audio::podcast::dir;
using audio::podcast::Library;

namespace {

constexpr int kTop = kPageHeaderBottom + 16;  // where the rows (or the search field) start
constexpr int kFieldH = 52;                   // the search field (frame 3a)
constexpr int kFoot = 70;                     // under the rows: the page count, as the Podcasts lists
constexpr int kCover = 64;
constexpr int kShowCover = 120;
constexpr int kIcon = 26;
constexpr int kMark = 20;   // the boxed E of an explicit show
constexpr int kCheck = 24;  // the ✓ of a show in the user's shows
constexpr int kButtonH = 52;
constexpr int kTryAgainH = 44;
// The requests. Apple's answers: about 1.7 KB a show in a search, 0.5 KB in the top chart, 2.4 KB in a category's.
constexpr int kListLimit = 20;
constexpr size_t kListCap = 128 * 1024;
constexpr uint32_t kListMs = 15000;
constexpr size_t kLookupCap = 32 * 1024;
constexpr uint32_t kLookupMs = 10000;
// A show's description from its feed: the start of it only, up to the first episode.
constexpr size_t kDescribeCap = 32 * 1024;
constexpr uint32_t kDescribeMs = 5000;
constexpr uint32_t kCoverBackOffMs = 5000;
constexpr int kCoverFailsMax = 3;
constexpr const char* kDir = "/.crosspoint/podcast-find";
constexpr const char* kCountryFile = "/.crosspoint/podcast-find/country.txt";
constexpr int kCoverFilesMax = 300;  // pictures kept on the card before they are all let go

// The category names, in the directory's order (dir::category()).
constexpr StrId kCategoryNames[] = {
    StrId::STR_PODCAST_CAT_ARTS,      StrId::STR_PODCAST_CAT_BUSINESS,   StrId::STR_PODCAST_CAT_COMEDY,
    StrId::STR_PODCAST_CAT_EDUCATION, StrId::STR_PODCAST_CAT_FICTION,    StrId::STR_PODCAST_CAT_GOVERNMENT,
    StrId::STR_PODCAST_CAT_HEALTH,    StrId::STR_PODCAST_CAT_HISTORY,    StrId::STR_PODCAST_CAT_KIDS,
    StrId::STR_PODCAST_CAT_LEISURE,   StrId::STR_PODCAST_CAT_MUSIC,      StrId::STR_PODCAST_CAT_NEWS,
    StrId::STR_PODCAST_CAT_RELIGION,  StrId::STR_PODCAST_CAT_SCIENCE,    StrId::STR_PODCAST_CAT_SOCIETY,
    StrId::STR_PODCAST_CAT_SPORTS,    StrId::STR_PODCAST_CAT_TECHNOLOGY, StrId::STR_PODCAST_CAT_TRUE_CRIME,
    StrId::STR_PODCAST_CAT_TV_FILM,
};
static_assert(sizeof(kCategoryNames) / sizeof(kCategoryNames[0]) == 19, "one name per category");

const char* categoryName(const int i) {
  const int n = static_cast<int>(sizeof(kCategoryNames) / sizeof(kCategoryNames[0]));
  return i >= 0 && i < n && i < dir::categoryCount() ? I18N.get(kCategoryNames[i]) : dir::category(i).name;
}

// The faces follow the interface text size (CrossFade's); at Medium they are the Podcasts lists' sizes.
Face face(const cf::Face& f) { return Face{f.id, f.style}; }
Face titleFace() { return face(cf::face::rowLabel()); }
Face metaFace() { return face(cf::face::tiny()); }
Face bodyFace() { return face(cf::face::body()); }
Face strongFace() { return face(cf::face::bodyStrong()); }
Face markFace() { return face(cf::face::fixed(8, cf::face::Cut::Semi)); }

// --- Drawn signs, in a size x size box (2 px lines, as the interface's) -------------------------------------------

// The boxed E of an explicit show, its box's left edge at x (left to right; mirrored by the caller).
void explicitMark(AppCanvas& d, const int x, const int y) {
  thickRect(d, x, y, kMark, kMark, 2, true);
  const Face f = markFace();
  textCenter(d, f, x + kMark / 2, y + (kMark - lineHeight(d, f)) / 2, "E");
}

void chevron(AppCanvas& d, const int width, const int y, const int rowH) {
  icon(d, cf::rtl() ? Icon::ChevronLeft : Icon::ChevronRight, mirrorX(d, width - kPageMargin - 20, 20),
       y + rowH / 2 - 10, 20);
}

}  // namespace

// --- Making it --------------------------------------------------------------------------------------------------

FindPane* FindPane::make(CoverMaker& covers, KeyPage& keys) {
  void* mem = psram::alloc(sizeof(FindPane));
  if (!mem) return nullptr;
  return new (mem) FindPane(covers, keys);
}

void FindPane::destroy(FindPane* pane) {
  if (!pane) return;
  pane->~FindPane();
  free(pane);
}

void FindPane::drawFindRow(AppCanvas& d, const int width, const int y) {
  // In the Shows rows' title face beside it (AudioUi.h findRow(), shared with Audiobooks).
  findRow(d, width, y, kFindRowH, sansLarge(), tr(STR_PODCAST_FIND_PODCASTS));
}

void FindPane::open() {
  depth_ = 0;
  stack_[0] = Frame{Level::Menu, 0};
  job_ = Job::None;
  coversDirty_ = true;
  coverFailsInRow_ = 0;
  hooks_.ctx = this;
  hooks_.acts = &FindPane::actsHook;
  hooks_.turns = &FindPane::turnsHook;
  hooks_.keys = &FindPane::keysHook;
  keys_.focusOn(kKeyMenu, 0);  // keys alone: the menu opens with the ring on Search
  loadCountry();
  // The pictures fetched for Find are let go now and then, all at once (they are small, and fetched again when
  // wanted): once per start-up, when there are more than kCoverFilesMax.
  static bool trimmed = false;
  if (!trimmed) {
    trimmed = true;
    HalFile folder = Storage.open(kDir, O_RDONLY);
    int pictures = 0;
    if (folder && folder.isDirectory()) {
      char name[64];
      for (HalFile f = folder.openNextFile(); f; f = folder.openNextFile()) {
        f.getName(name, sizeof(name));
        f.close();
        if (name[0] == 'c' && strstr(name, ".jpg")) pictures++;
      }
      folder.close();
    }
    if (pictures > kCoverFilesMax) {
      HalFile again = Storage.open(kDir, O_RDONLY);
      char name[64];
      char path[96];
      if (again && again.isDirectory()) {
        for (HalFile f = again.openNextFile(); f; f = again.openNextFile()) {
          f.getName(name, sizeof(name));
          f.close();
          if (name[0] != 'c' || !strstr(name, ".jpg")) continue;
          snprintf(path, sizeof(path), "%s/%s", kDir, name);
          Storage.remove(path);
        }
        again.close();
      }
      audio::log::line("find: %d pictures on the card let go", pictures);
    }
  }
}

// --- Levels -----------------------------------------------------------------------------------------------------

void FindPane::push(const Level l) {
  if (depth_ + 1 >= kMaxDepth) return;
  stack_[++depth_] = Frame{l, 0};
  job_ = Job::None;
  coversDirty_ = true;
}

void FindPane::listKey(char* out, const size_t cap) const {
  switch (level()) {
    case Level::Results:
      snprintf(out, cap, "s %s %s", country_, query_);
      return;
    case Level::Top:
      snprintf(out, cap, "t %s", country_);
      return;
    case Level::Category:
      snprintf(out, cap, "c %s %d", country_, dir::category(category_).id);
      return;
    default:
      if (cap) out[0] = '\0';
  }
}

// The list the level shows: asked for (on a tick after "Loading…" is on the panel) unless it is the one held.
void FindPane::wantList() {
  char key[sizeof(listKey_)];
  listKey(key, sizeof(key));
  if (listState_ == ListState::Ready && strcmp(key, listKey_) == 0) return;
  list_.clear();
  listState_ = ListState::Empty;
  snprintf(listKey_, sizeof(listKey_), "%s", key);
  job_ = Job::List;
  jobShown_ = false;
  coversDirty_ = true;
}

const char* FindPane::title(const Level l) const {
  switch (l) {
    case Level::Menu:
      return tr(STR_PODCAST_FIND);
    case Level::Results:
      return tr(STR_SEARCH);
    case Level::Top:
      return tr(STR_PODCAST_TOP_SHOWS);
    case Level::Categories:
      return tr(STR_PODCAST_CATEGORIES);
    case Level::Category:
      return categoryName(category_);
    case Level::Countries:
      return tr(STR_PODCAST_COUNTRY);
    case Level::Show:
      return show_.name;
  }
  return "";
}

const char* FindPane::backWord() const {
  switch (level()) {
    case Level::Menu:
      return tr(STR_APP_PODCASTS);
    case Level::Category:
      return tr(STR_PODCAST_CATEGORIES);
    case Level::Show:
      return showFrom_;
    default:
      return tr(STR_PODCAST_FIND);
  }
}

// --- Layout -----------------------------------------------------------------------------------------------------

void FindPane::measure(AppCanvas& d) {
  width_ = d.width();
  height_ = d.height();
  // A show: its name on up to two lines and the line under it, 6 px clear above and below; at least the Podcasts
  // lists' 96 px (five a page at 480 x 800 at the Medium text size).
  rowH_ = std::max(96, 2 * lineStep(d, titleFace()) + 2 + lineHeight(d, metaFace()) + 12);
  menuH_ = std::max(72, lineHeight(d, titleFace()) + 40);
  lineH_ = std::max(56, lineHeight(d, titleFace()) + 24);
}

int FindPane::listTop(const Level l) const { return l == Level::Results ? kTop + kFieldH + 8 : kTop; }

int FindPane::rowHeight(const Level l) const {
  switch (l) {
    case Level::Menu:
      return menuH_;
    case Level::Categories:
    case Level::Countries:
      return lineH_;
    default:
      return rowH_;
  }
}

int FindPane::count(const Level l) const {
  switch (l) {
    case Level::Menu:
      return 4;
    case Level::Categories:
      return dir::categoryCount();
    case Level::Countries:
      return dir::countryCount();
    case Level::Results:
    case Level::Top:
    case Level::Category: {
      if (listState_ != ListState::Ready) return 0;
      char key[sizeof(listKey_)];
      listKey(key, sizeof(key));
      return strcmp(key, listKey_) == 0 ? list_.count() : 0;
    }
    case Level::Show:
      return 0;
  }
  return 0;
}

int FindPane::pageRows(const Level l) const {
  if (l == Level::Menu) return 4;
  return std::max(1, (height_ - kFoot - listTop(l)) / std::max(1, rowHeight(l)));
}

bool FindPane::hasRows(const Level l) const { return l != Level::Show && count(l) > 0; }

// --- Drawing ----------------------------------------------------------------------------------------------------

void FindPane::draw(AppCanvas& d) {
  // Wrapped lines and the like go to PSRAM: the internal RAM is the earbuds' and Wi-Fi's.
  psram::Scope psramFirst;
  measure(d);
  const Level l = level();
  if (l == Level::Show) {
    drawShow(d);
  } else {
    drawPageHeader(d, width_, title(l), backWord(), width_ - 2 * kPageMargin);
    if (l == Level::Results) drawSearchField(d);
    if (l == Level::Menu) {
      drawMenu(d);
    } else if (listLevel(l) && count(l) == 0) {
      drawState(d);
    } else {
      drawRows(d);
    }
  }
  if (job_ != Job::None) jobShown_ = true;
}

void FindPane::drawSearchField(AppCanvas& d) {
  const int w = width_ - 2 * kPageMargin;
  thickRect(d, kPageMargin, kTop, w, kFieldH, 2, true);
  magnifier(d, mirrorX(d, kPageMargin + 14, 22), kTop + (kFieldH - 22) / 2, 22);
  const Face f = bodyFace();
  textFrom(d, f, kPageMargin + 46, kTop + (kFieldH - lineHeight(d, f)) / 2, query_, w - 46 - 14);
  // Keys alone: its ring clear of its frame (not while the list comes: the ring comes with the rows).
  if (!listComing()) keys_.add(kPageMargin, kTop - cf::ui::kFocusOut, w, kFieldH + 2 * cf::ui::kFocusOut, kKeyField);
}

void FindPane::drawMenu(AppCanvas& d) {
  const Face f = titleFace();
  const char* labels[4] = {tr(STR_SEARCH), tr(STR_PODCAST_TOP_SHOWS), tr(STR_PODCAST_CATEGORIES),
                           tr(STR_PODCAST_COUNTRY)};
  for (int i = 0; i < 4; i++) {
    const int y = kTop + i * menuH_;
    const int ix = mirrorX(d, kPageMargin + (kCover - kIcon) / 2, kIcon);
    const int iy = y + (menuH_ - kIcon) / 2;
    if (i == 0) magnifier(d, ix, iy, kIcon);
    if (i == 1) findChart(d, ix, iy, kIcon);
    if (i == 2) findGrid(d, ix, iy, kIcon);
    if (i == 3) findGlobe(d, ix, iy, kIcon);
    const int tx = kPageMargin + kCover + 14;
    int labelW = width_ - kPageMargin - 30 - tx;
    if (i == 3) {
      // The country chosen, before the chevron.
      const int ci = dir::countryIndex(country_);
      const char* name = ci >= 0 ? dir::country(ci).name : "";
      const Face vf = bodyFace();
      char shown[80];
      fit(d, vf, name, (width_ - 2 * kPageMargin) / 2, shown, sizeof(shown));
      const int vw = textWidth(d, vf, shown);
      textTo(d, vf, width_ - kPageMargin - 36, y + (menuH_ - lineHeight(d, vf)) / 2, shown);
      labelW = std::max(40, labelW - vw - 12);
    }
    textFrom(d, f, tx, y + (menuH_ - lineHeight(d, f)) / 2, labels[i], labelW);
    chevron(d, width_, y, menuH_);
    if (i < 3) d.drawFastHLine(kPageMargin, y + menuH_ - 1, width_ - 2 * kPageMargin, true);
    keys_.add(kPageMargin, y, width_ - 2 * kPageMargin, menuH_, kKeyMenu, i);  // keys alone
  }
}

// Where the rows go when there are none: "Loading…", "Could not load" (its reason, Try again), "No shows found".
void FindPane::drawState(AppCanvas& d) {
  const int y = listTop(level()) + 24;
  const Face f = titleFace();
  const int w = width_ - 2 * kPageMargin;
  tryAgainY_ = -1;
  char key[sizeof(listKey_)];
  listKey(key, sizeof(key));
  if (job_ == Job::List || listState_ == ListState::Empty || strcmp(key, listKey_) != 0) {
    textFrom(d, f, kPageMargin, y, tr(STR_LOADING), w);
    return;
  }
  if (listState_ == ListState::Failed) {
    textFrom(d, f, kPageMargin, y, tr(STR_PODCAST_COULD_NOT_LOAD), w);
    int by = y + lineHeight(d, f) + 18;
    if (listStatus_ == findnet::Status::NoWifi) {
      const Face rf = bodyFace();
      textFrom(d, rf, kPageMargin, y + lineHeight(d, f) + 2, tr(STR_PODCAST_NO_WIFI_CONNECTION), w);
      by = y + lineHeight(d, f) + 2 + lineHeight(d, rf) + 16;
    }
    const Face bf = strongFace();
    tryAgainW_ = textWidth(d, bf, tr(STR_CF_RS_TRY_AGAIN)) + 32;
    tryAgainY_ = by;
    const int bx = mirrorX(d, kPageMargin, tryAgainW_);
    thickRect(d, bx, by, tryAgainW_, kTryAgainH, 2, true);
    textCenter(d, bf, bx + tryAgainW_ / 2, by + (kTryAgainH - lineHeight(d, bf)) / 2, tr(STR_CF_RS_TRY_AGAIN));
    keys_.add(bx, by, tryAgainW_, kTryAgainH, kKeyTry);  // keys alone
    return;
  }
  textFrom(d, f, kPageMargin, y, tr(STR_PODCAST_NO_SHOWS_FOUND), w);
}

void FindPane::drawCount(AppCanvas& d, const int y) {
  const Level l = level();
  const int n = count(l);
  const int rows = pageRows(l);
  if (n <= rows) return;
  char buf[32];
  snprintf(buf, sizeof(buf), "%d\xE2\x80\x93%d / %d", topNow() + 1, std::min(n, topNow() + rows), n);
  textTo(d, metaFace(), width_ - kPageMargin, y, buf);
}

void FindPane::drawRows(AppCanvas& d) {
  const Level l = level();
  const int n = count(l);
  const int rows = pageRows(l);
  const int h = rowHeight(l);
  const int y0 = listTop(l);
  int& t = top();
  if (t >= n) t = n > 0 ? (n - 1) / rows * rows : 0;
  for (int r = 0; r < rows && t + r < n; r++) {
    const int y = y0 + r * h;
    if (listLevel(l)) {
      drawShowRow(d, y, t + r);
    } else {
      drawLineRow(d, y, t + r);
    }
    if (r + 1 < rows && t + r + 1 < n) d.drawFastHLine(kPageMargin, y + h - 1, width_ - 2 * kPageMargin, true);
    keys_.add(kPageMargin, y, width_ - 2 * kPageMargin, h, kKeyRow, t + r);  // keys alone
  }
  drawCount(d, y0 + rows * h + 2);
}

// A show in a list (frames 3a, 4a, 4d): its cover, its name on up to two lines (the boxed E after it when explicit),
// "Author · Category" under it (the author alone in a category's list), the ✓ at the end when it is in the user's
// shows.
void FindPane::drawShowRow(AppCanvas& d, const int y, const int i) {
  const dir::Found& f = list_.at(i);
  drawCover(d, f, mirrorX(d, kPageMargin, kCover), y + (rowH_ - kCover) / 2, kCover);
  const bool mine = inShows(f);
  const int tx = kPageMargin + kCover + 14;
  const int tw = width_ - kPageMargin - (mine ? kCheck + 10 : 0) - tx;
  const Face tf = titleFace();
  const Face mf = metaFace();
  const int markW = f.explicitShow ? kMark + 8 : 0;
  const auto lines = wrapCut(d, tf, f.name, tw - markW, 2);
  const int step = lineStep(d, tf);
  const int metaH = lineHeight(d, mf);
  const int blockH = static_cast<int>(lines.size()) * step + 2 + metaH;
  int ty = y + (rowH_ - blockH) / 2;
  for (size_t k = 0; k < lines.size(); k++) {
    const int w = textFrom(d, tf, tx, ty, lines[k].c_str(), tw);
    if (k + 1 == lines.size() && f.explicitShow) {
      explicitMark(d, mirrorX(d, tx + w + 8, kMark), ty + (lineHeight(d, tf) - kMark) / 2);
    }
    ty += step;
  }
  char meta[140];
  if (level() == Level::Category || !f.genre[0] || !f.author[0]) {
    snprintf(meta, sizeof(meta), "%s", f.author[0] ? f.author : f.genre);
  } else {
    snprintf(meta, sizeof(meta), "%s \xC2\xB7 %s", f.author, f.genre);
  }
  textFrom(d, mf, tx, ty + 2, meta, tw);
  if (mine) findCheck(d, mirrorX(d, width_ - kPageMargin - kCheck, kCheck), y + (rowH_ - kCheck) / 2, kCheck);
}

// One line: a category (a chevron), or a country (the ✓ on the one chosen).
void FindPane::drawLineRow(AppCanvas& d, const int y, const int i) {
  const Face f = titleFace();
  const int ty = y + (lineH_ - lineHeight(d, f)) / 2;
  const int w = width_ - 2 * kPageMargin - 40;
  if (level() == Level::Categories) {
    textFrom(d, f, kPageMargin, ty, categoryName(i), w);
    chevron(d, width_, y, lineH_);
    return;
  }
  const dir::Country& c = dir::country(i);
  textFrom(d, f, kPageMargin, ty, c.name, w);
  if (strcmp(c.code, country_) == 0) {
    findCheck(d, mirrorX(d, width_ - kPageMargin - kCheck, kCheck), y + (lineH_ - kCheck) / 2, kCheck);
  }
}

// A show's page (frames 5a-5e): its name on as many lines as it takes (up to four), the cover with the author,
// "Category · N episodes" and Explicit beside it, one button, then the description to the foot of the screen.
void FindPane::drawShow(AppCanvas& d) {
  drawPageHeader(d, width_, "", backWord());
  const int w = width_ - 2 * kPageMargin;
  const Face hf = headlineFor(show_.name);
  const auto titleLines = wrapCut(d, hf, show_.name, w, 4);
  const int hh = lineHeight(d, hf);
  int y = kPageHeaderBottom - hh;
  for (size_t k = 0; k < titleLines.size(); k++) {
    textFrom(d, hf, kPageMargin, y, titleLines[k].c_str(), w);
    if (k + 1 < titleLines.size()) y += lineStep(d, hf) * 11 / 13 + 2;  // set closer than single lines are
  }
  const int coverY = y + hh + 16;
  drawCover(d, show_, mirrorX(d, kPageMargin, kShowCover), coverY, kShowCover);
  const int cx = kPageMargin + kShowCover + 16;
  const int cw = width_ - kPageMargin - cx;
  int ty = coverY + 2;
  const Face af = strongFace();
  for (const auto& l : wrapCut(d, af, show_.author, cw, 2)) {
    textFrom(d, af, cx, ty, l.c_str(), cw);
    ty += lineHeight(d, af);
  }
  const Face bf = bodyFace();
  char line[96];
  if (show_.episodes > 0) {
    char episodes[40];
    snprintf(episodes, sizeof(episodes), tr(STR_PODCAST_EPISODE_COUNT_FORMAT), static_cast<int>(show_.episodes));
    if (show_.genre[0]) {
      snprintf(line, sizeof(line), "%s \xC2\xB7 %s", show_.genre, episodes);
    } else {
      snprintf(line, sizeof(line), "%s", episodes);
    }
  } else {
    snprintf(line, sizeof(line), "%s", show_.genre);
  }
  for (const auto& l : wrapCut(d, bf, line, cw, 2)) {
    textFrom(d, bf, cx, ty, l.c_str(), cw);
    ty += lineHeight(d, bf);
  }
  if (show_.explicitShow) {
    ty += 4;
    explicitMark(d, mirrorX(d, cx, kMark), ty + (lineHeight(d, bf) - kMark) / 2);
    textFrom(d, bf, cx + kMark + 8, ty, tr(STR_PODCAST_EXPLICIT), cw - kMark - 8);
    ty += lineHeight(d, bf);
  }
  // The button: Subscribe (filled), Subscribed ✓ after it, In your shows ✓ for one there already (outlined).
  const int by = std::max(coverY + kShowCover, ty) + 20;
  showButtonY_ = by;
  const bool mine = subscribed_ || inShows(show_);
  const char* label = subscribed_ ? tr(STR_PODCAST_SUBSCRIBED)
                      : mine      ? tr(STR_PODCAST_IN_YOUR_SHOWS)
                                  : tr(STR_PODCAST_SUBSCRIBE);
  const Face lf = titleFace();
  const int lw = textWidth(d, lf, label);
  const int ly = by + (kButtonH - lineHeight(d, lf)) / 2;
  if (mine) {
    thickRect(d, kPageMargin, by, w, kButtonH, 2, true);
    const int gx = kPageMargin + (w - lw - kCheck - 10) / 2;  // the ✓, then the words (mirrored right to left)
    findCheck(d, mirrorX(d, gx, kCheck), by + (kButtonH - kCheck) / 2, kCheck);
    textFrom(d, lf, gx + kCheck + 10, ly, label, w - kCheck - 20);
  } else {
    d.fillRect(kPageMargin, by, w, kButtonH, true);
    textCenter(d, lf, width_ / 2, ly, label, w - 20, false);
  }
  // Keys alone: the ring on the page's one button whatever it says (clear of it), Confirm as a tap on it.
  keys_.add(kPageMargin, by - cf::ui::kFocusOut, w, kButtonH + 2 * cf::ui::kFocusOut, kKeyButton);
  int dy = by + kButtonH + 20;
  if (subscribeFailed_) {
    textFrom(d, strongFace(), kPageMargin, dy, tr(STR_PODCAST_NOT_SUBSCRIBED), w);
    dy += lineHeight(d, strongFace()) + 8;
  }
  // The description: cut with "…" only at the foot of the screen.
  const int step = lineHeight(d, bf);
  const int lines = std::max(0, (height_ - 16 - dy) / std::max(1, step));
  const bool rtlText = cf::rtlText(about_);
  for (const auto& l : wrapCut(d, bf, about_, w, lines)) {
    if (rtlText) {
      textRight(d, bf, kPageMargin + w, dy, l.c_str());
    } else {
      text(d, bf, kPageMargin, dy, l.c_str());
    }
    dy += step;
  }
}

// --- Covers -----------------------------------------------------------------------------------------------------

void FindPane::coverPath(const char* url, const int size, char* out, const size_t cap) const {
  snprintf(out, cap, "%s/c%08lx_%d.jpg", kDir, static_cast<unsigned long>(dir::hashText(url)), size);
}

bool FindPane::coverRef(const dir::Found& f, const int size, audio::CoverRef& out) const {
  out = audio::CoverRef{};
  char url[300];
  if (!dir::artworkAt(f.artwork, size, url, sizeof(url))) return false;
  coverPath(url, size, out.path, sizeof(out.path));
  if (!Storage.exists(out.path)) return false;
  out.type = audio::CoverType::Jpeg;
  return true;
}

// The show's picture when it is on the card (its thumbnail made on a later tick when it is not made yet), else the
// Podcasts lists' grey tile with a microphone.
void FindPane::drawCover(AppCanvas& d, const dir::Found& f, const int x, const int y, const int size) {
  audio::CoverRef ref;
  if (coverRef(f, size, ref)) {
    if (!cover(d, ref, x, y, size, false, audio::blankart::Kind::Podcast)) covers_.want(ref, size);
  } else {
    cover(d, audio::CoverRef{}, x, y, size, false, audio::blankart::Kind::Podcast);
  }
}

// The covers of the page shown that are not on the card: top to bottom, then the show's page's.
void FindPane::queueCovers() {
  coversDirty_ = false;
  coverCount_ = 0;
  const auto want = [this](const dir::Found& f, const int index, const int size) {
    if (coverCount_ >= kCoverQueue || !f.artwork[0]) return;
    char url[300];
    if (!dir::artworkAt(f.artwork, size, url, sizeof(url))) return;
    const uint32_t h = dir::hashText(url);
    for (int k = 0; k < failedCount_; k++) {
      if (failedCovers_[k] == h) return;
    }
    char path[96];
    coverPath(url, size, path, sizeof(path));
    if (Storage.exists(path)) return;
    coverQueue_[coverCount_++] = CoverWant{index, size};
  };
  const Level l = level();
  if (l == Level::Show) {
    want(show_, -1, kShowCover);
    return;
  }
  if (!listLevel(l)) return;
  const int n = count(l);
  const int rows = pageRows(l);
  for (int i = topNow(); i < n && i < topNow() + rows; i++) want(list_.at(i), i, kCover);
}

// --- The show's page ----------------------------------------------------------------------------------------------

// In the user's shows: its feed's address is saved (http or https, a "www." or a '/' aside), or, for a show from a
// chart (no address until it is looked up), a saved show or feed has its name.
bool FindPane::inShows(const dir::Found& f) const {
  const Library& lib = Library::get();
  for (int i = 0; i < lib.feedCount(); i++) {
    if (f.feedUrl[0] && dir::sameFeed(lib.feedUrl(i), f.feedUrl)) return true;
    if (dir::sameName(lib.feedName(i), f.name)) return true;
    const int s = lib.showForFeed(lib.feedUrl(i));
    if (s >= 0 && dir::sameName(lib.show(s).rec.title, f.name)) return true;
  }
  return false;
}

void FindPane::openShow(const int i) {
  if (i < 0 || i >= list_.count()) return;
  snprintf(showFrom_, sizeof(showFrom_), "%s", title(level()));
  show_ = list_.at(i);
  snprintf(about_, sizeof(about_), "%s", list_.about(i));
  subscribed_ = false;
  subscribeFailed_ = false;
  subscribeAfterLookup_ = false;
  lookupFailed_ = false;
  // A chart gives no feed address (nor the episodes, nor whether it is explicit): the show is looked up by its id.
  needLookup_ = !show_.feedUrl[0] && show_.id != 0;
  needDescribe_ = !about_[0];
  push(Level::Show);
  if (needLookup_) {
    job_ = Job::Lookup;
  } else if (describeNow()) {
    job_ = Job::Describe;
  }
  jobShown_ = false;
}

FindPane::Act FindPane::subscribe() {
  if (subscribed_ || inShows(show_)) return Act::None;
  subscribeFailed_ = false;
  if (!show_.feedUrl[0]) {
    // Not looked up yet (or that failed): it is, then the subscription follows.
    subscribeAfterLookup_ = true;
    lookupFailed_ = false;
    needLookup_ = true;
    job_ = Job::Lookup;
    jobShown_ = true;  // the page is on the panel
    return Act::None;
  }
  Library& lib = Library::get();
  if (lib.feedCount() >= audio::podcast::kMaxFeeds || !lib.addFeed(show_.feedUrl, show_.name)) {
    subscribeFailed_ = true;
    audio::log::line("find: not subscribed (%d feeds saved)", lib.feedCount());
    return Act::None;
  }
  subscribed_ = true;
  audio::log::line("find: subscribed (%d feeds saved)", lib.feedCount());
  return Act::Subscribed;
}

// --- Input --------------------------------------------------------------------------------------------------------

int FindPane::rowAt(const int y) const {
  const Level l = level();
  const int top0 = listTop(l);
  const int h = rowHeight(l);
  if (y < top0 || h <= 0) return -1;
  const int r = (y - top0) / h;
  if (r >= pageRows(l)) return -1;
  const int i = topNow() + r;
  return i < count(l) ? i : -1;
}

bool FindPane::tryAgainHit(const int x, const int y) const {
  return listState_ == ListState::Failed && job_ == Job::None && tryAgainY_ >= 0 && y >= tryAgainY_ - 6 &&
         y < tryAgainY_ + kTryAgainH + 6 && x >= kPageMargin - 6 && x < kPageMargin + tryAgainW_ + 6;
}

// What a tap would do (while a request waits: only such a tap ends it).
bool FindPane::acts(const int tapX, const int y) {
  if (homeLinkHit(tapX, y)) return true;
  const int x = cf::ui::mirrorTap(tapX, width_, cf::rtl());
  switch (level()) {
    case Level::Menu:
      return rowAt(y) >= 0;
    case Level::Results:
      if (y >= kTop && y < kTop + kFieldH) return true;
      [[fallthrough]];
    case Level::Top:
    case Level::Category:
      return tryAgainHit(x, y) || rowAt(y) >= 0;
    case Level::Categories:
    case Level::Countries:
      return rowAt(y) >= 0;
    case Level::Show:
      return y >= showButtonY_ && y < showButtonY_ + kButtonH && !subscribed_ && !inShows(show_);
  }
  return false;
}

bool FindPane::actsHook(void* self, const int x, const int y) { return static_cast<FindPane*>(self)->acts(x, y); }

bool FindPane::turnsHook(void* self, const int dir) {
  auto* p = static_cast<FindPane*>(self);
  const Level l = p->level();
  if (!p->hasRows(l) || l == Level::Menu) return false;
  const int rows = p->pageRows(l);
  return dir > 0 ? p->topNow() + rows < p->count(l) : p->topNow() > 0;
}

FindPane::Act FindPane::tap(const int tapX, const int y) {
  if (homeLinkHit(tapX, y)) return back();
  const int x = cf::ui::mirrorTap(tapX, width_, cf::rtl());
  const Level l = level();
  switch (l) {
    case Level::Menu: {
      const int r = rowAt(y);
      if (r == 0) return Act::Keyboard;
      if (r == 1) {
        push(Level::Top);
        wantList();
      } else if (r == 2) {
        push(Level::Categories);
      } else if (r == 3) {
        push(Level::Countries);
        // The page with the country chosen.
        const int ci = std::max(0, dir::countryIndex(country_));
        const int rows = pageRows(Level::Countries);
        top() = ci / rows * rows;
      }
      return Act::None;
    }
    case Level::Results:
      if (y >= kTop && y < kTop + kFieldH) return Act::Keyboard;
      [[fallthrough]];
    case Level::Top:
    case Level::Category: {
      if (tryAgainHit(x, y)) {
        listState_ = ListState::Empty;
        listKey_[0] = '\0';
        wantList();
        return Act::None;
      }
      openShow(rowAt(y));
      return Act::None;
    }
    case Level::Categories: {
      const int r = rowAt(y);
      if (r < 0) return Act::None;
      category_ = r;
      push(Level::Category);
      wantList();
      return Act::None;
    }
    case Level::Countries: {
      const int r = rowAt(y);
      if (r < 0) return Act::None;
      snprintf(country_, sizeof(country_), "%s", dir::country(r).code);
      saveCountry();
      return back();
    }
    case Level::Show:
      if (y >= showButtonY_ && y < showButtonY_ + kButtonH) return subscribe();
      return Act::None;
  }
  return Act::None;
}

FindPane::Act FindPane::back() {
  job_ = Job::None;  // what was to be asked for the level left is not
  if (depth_ == 0) return Act::Leave;
  depth_--;
  coversDirty_ = true;
  return Act::None;
}

bool FindPane::turn(const int dir) {
  if (!turnsHook(this, dir)) return false;
  const int rows = pageRows(level());
  top() = std::max(0, topNow() + (dir > 0 ? rows : -rows));
  coversDirty_ = true;
  coverFailsInRow_ = 0;  // 7a-19: a new page's covers are tried (the failed ones are not asked again)
  return true;
}

void FindPane::searchFor(const char* text) {
  while (text && *text == ' ') text++;
  if (!text || !*text) return;
  dir::cleanText(text, query_, sizeof(query_));
  if (level() != Level::Results) {
    while (depth_ > 0) back();
    push(Level::Results);
  }
  top() = 0;
  wantList();
  keys_.focusOn(kKeyRow, 0);  // keys alone: the ring comes with the first show found
}

// --- Requests (main task, on a tick) ------------------------------------------------------------------------------

void FindPane::afterRequest(Act& act) {
  const findnet::Input in = findnet::takeInput();
  switch (in.kind) {
    case findnet::InputKind::Back:
      act = back();
      break;
    case findnet::InputKind::Tap:
      act = tap(in.x, in.y);
      break;
    case findnet::InputKind::Turn:
      turn(in.dir);
      break;
    case findnet::InputKind::Key: {
      cf::ui::FocusKey k;
      k.kind = in.key;
      bool redraw = false;
      bool turned = false;
      act = key(k, redraw, turned);
      break;
    }
    case findnet::InputKind::None:
      break;
  }
}

void FindPane::runList() {
  const Level l = level();
  const dir::Source& src = dir::apple();
  char url[400];
  bool ok = false;
  dir::Answer answer = dir::Answer::Search;
  if (l == Level::Results) {
    ok = src.search(query_, country_, kListLimit, url, sizeof(url));
  } else if (l == Level::Top) {
    ok = src.top(country_, kListLimit, url, sizeof(url));
    answer = dir::Answer::Top;
  } else if (l == Level::Category) {
    ok = src.categoryTop(country_, dir::category(category_).id, kListLimit, url, sizeof(url));
    answer = dir::Answer::Category;
  }
  list_.clear();
  coversDirty_ = true;
  if (!ok || !list_.reserve()) {
    listState_ = ListState::Failed;
    listStatus_ = findnet::Status::Failed;
    return;
  }
  const char* body = nullptr;
  size_t length = 0;
  const uint32_t t0 = millis();
  const findnet::Status st = findnet::get(url, kListCap, kListMs, nullptr, nullptr, hooks_, body, length);
  if (st == findnet::Status::Cut || st == findnet::Status::Busy) {
    listState_ = ListState::Empty;  // asked again if the screen stays (7a-19: a moment later for a station's buffer)
    if (st == findnet::Status::Busy) retryAtMs_ = millis() + radio::handoff::kBorrowRetryMs;
    return;
  }
  if (st != findnet::Status::Ok) {
    listState_ = ListState::Failed;
    listStatus_ = st;
    return;
  }
  const int got = src.read(answer, body, length, list_);
  listState_ = got < 0 ? ListState::Failed : ListState::Ready;
  listStatus_ = got < 0 ? findnet::Status::Failed : findnet::Status::Ok;
  audio::log::line("find: %s list: %d shows from %u bytes in %lu ms", src.name, got, static_cast<unsigned>(length),
                   static_cast<unsigned long>(millis() - t0));
}

void FindPane::runLookup() {
  const dir::Source& src = dir::apple();
  char url[200];
  const char* body = nullptr;
  size_t length = 0;
  findnet::Status st = findnet::Status::Failed;
  if (src.lookup(show_.id, country_, url, sizeof(url))) {
    st = findnet::get(url, kLookupCap, kLookupMs, nullptr, nullptr, hooks_, body, length);
  }
  if (st == findnet::Status::Cut || st == findnet::Status::Busy) {
    // Asked again if the page stays (7a-19: a moment later for a station's buffer).
    if (st == findnet::Status::Busy) retryAtMs_ = millis() + radio::handoff::kBorrowRetryMs;
    return;
  }
  needLookup_ = false;
  one_.clear();
  if (st == findnet::Status::Ok && src.read(dir::Answer::Search, body, length, one_) > 0) {
    const dir::Found& got = one_.at(0);
    snprintf(show_.feedUrl, sizeof(show_.feedUrl), "%s", got.feedUrl);
    show_.episodes = got.episodes;
    show_.explicitShow = show_.explicitShow || got.explicitShow;
    if (!show_.genre[0]) snprintf(show_.genre, sizeof(show_.genre), "%s", got.genre);
    if (!show_.author[0]) snprintf(show_.author, sizeof(show_.author), "%s", got.author);
    if (!show_.artwork[0]) snprintf(show_.artwork, sizeof(show_.artwork), "%s", got.artwork);
  }
  lookupFailed_ = !show_.feedUrl[0];
  if (lookupFailed_) audio::log::line("find: the show was not found by its id");
  needDescribe_ = needDescribe_ && !about_[0] && show_.feedUrl[0];
}

// The show's description: the directory's answer has it for a search's rows (list_.about()); a chart's row has none,
// and it comes from the start of the show's feed. 7a-20: fetched under the borrow rules as covers are (a station that
// plays lends the network only while its sound in hand covers it, radio/RadioHandoff.h borrowPlan()). Until 7a-19 it
// was never fetched while a station was wanted, so a show subscribed from a chart over the radio had no description
// on its page, and nothing was asked for (7a-19 log at 182.6 s). tick() asks again each pass until it may.
bool FindPane::describeNow() const {
  return needDescribe_ && show_.feedUrl[0] && (!findnet::radioBusy() || findnet::mayBorrow());
}

bool FindPane::describeEnough(void* self, const char* body, const size_t n) {
  auto* p = static_cast<FindPane*>(self);
  if (!p->parser_) return true;
  if (n > p->parsed_) {
    p->parser_->feed(body + p->parsed_, n - p->parsed_);
    p->parsed_ = n;
  }
  // Everything a feed says of the show comes before its first episode.
  return p->parser_->episodesBegun();
}

void FindPane::runDescribe() {
  using audio::podcast::Episode;
  using audio::podcast::FeedParser;
  FeedParser::setAllocator(&psram::alloc, &psram::grow, &free);
  void* slot = psram::alloc(sizeof(Episode));
  void* mem = psram::alloc(sizeof(FeedParser));
  if (!slot || !mem) {
    free(slot);
    free(mem);
    needDescribe_ = false;
    return;
  }
  parser_ = new (mem) FeedParser(new (slot) Episode(), 1);
  parser_->keepShowDescription(about_);
  parsed_ = 0;
  const char* body = nullptr;
  size_t length = 0;
  const findnet::Status st =
      findnet::get(show_.feedUrl, kDescribeCap, kDescribeMs, &FindPane::describeEnough, this, hooks_, body, length);
  parser_->~FeedParser();
  free(mem);
  free(slot);
  parser_ = nullptr;
  // What came is kept (the parser wrote it as it read); a request cut short by a press is made again if the page stays.
  needDescribe_ = st == findnet::Status::Cut && !about_[0];
  if (st != findnet::Status::Ok && st != findnet::Status::Cut) audio::log::line("find: the feed's start was not read");
  if (st == findnet::Status::Ok) {
    audio::log::line("find: the show's description from its feed: %u characters", static_cast<unsigned>(strlen(about_)));
  }
}

bool FindPane::coverStep() {
  if (coversDirty_) queueCovers();
  if (coverCount_ == 0 || coverFailsInRow_ >= kCoverFailsMax) return false;
  if (static_cast<int32_t>(millis() - coverWaitUntilMs_) < 0) return false;
  // Never a join for a cover, never over a station's stream unless its sound in hand covers the borrow (7a-19), and
  // the card only when the audio allows it.
  // 7a-21: the show's own picture is never spaced (pacedNow(): the strain back-off holds for it too).
  const bool showOwn = coverQueue_[0].index < 0;
  if (!findnet::online() || !findnet::mayBorrow() || !audio::cover::cardWorkAllowed() ||
      !audio::cover::pacedNow(showOwn)) {
    return false;
  }
  const CoverWant w = coverQueue_[0];
  for (int k = 1; k < coverCount_; k++) coverQueue_[k - 1] = coverQueue_[k];
  coverCount_--;
  if (w.index >= list_.count()) return false;
  const dir::Found& f = w.index < 0 ? show_ : list_.at(w.index);
  char url[300];
  if (!dir::artworkAt(f.artwork, w.size, url, sizeof(url))) return false;
  audio::CoverRef ref;
  coverPath(url, w.size, ref.path, sizeof(ref.path));
  ref.type = audio::CoverType::Jpeg;
  Storage.mkdir(kDir);
  const uint32_t t0 = millis();
  const findnet::Status st = findnet::saveJpeg(url, ref.path, hooks_);
  audio::cover::stepDone("a show's picture fetched (see the download's lines for network and card)", millis() - t0);
  if (st == findnet::Status::Ok) {
    coverFailsInRow_ = 0;
    covers_.want(ref, w.size);  // its thumbnail, once the page's pictures are all here
  } else if (st == findnet::Status::Cut || st == findnet::Status::Busy) {
    coversDirty_ = true;
    if (st == findnet::Status::Busy) coverWaitUntilMs_ = millis() + radio::handoff::kBorrowRetryMs;
  } else {
    // 7a-19: a failure of the connection is asked again (kCoverRetries at most, after the back-off, and only once Wi-Fi
    // is up again); any other is not asked for again in this visit.
    const uint32_t h = dir::hashText(url);
    bool again = false;
    if (findnet::lastFailTransient()) {
      CoverRetry* r = nullptr;
      for (CoverRetry& c : coverRetries_) {
        if (c.hash == h && c.tries > 0) r = &c;
      }
      if (!r) {
        r = &coverRetries_[coverRetryNext_];
        coverRetryNext_ = (coverRetryNext_ + 1) % kCoverQueue;
        *r = CoverRetry{h, 0};
      }
      again = r->tries < kCoverRetries;
      if (again) r->tries++;
    }
    if (again) {
      coversDirty_ = true;
    } else if (failedCount_ < kFailedCovers) {
      failedCovers_[failedCount_++] = h;
    }
    coverFailsInRow_++;
    coverWaitUntilMs_ = millis() + kCoverBackOffMs * static_cast<uint32_t>(coverFailsInRow_);
    audio::log::line("find: a cover was not fetched (%d in a row)%s", coverFailsInRow_,
                     again ? ": asked again once the network is back" : "");
  }
  return true;
}

bool FindPane::busy() const {
  if (job_ != Job::None || coversDirty_) return true;
  return coverCount_ > 0 && coverFailsInRow_ < kCoverFailsMax &&
         static_cast<int32_t>(millis() - coverWaitUntilMs_) >= 0 && findnet::online() && findnet::mayBorrow() &&
         audio::cover::pacedNow(coverQueue_[0].index < 0);
}

bool FindPane::tick(Act& act) {
  act = Act::None;
  // Keys alone: Confirm is up on a pass after a request (tick() runs on a pass that took no key, so none was let go).
  if (!confirmUp_ && !mappedInputManager.isPressed(MappedInputManager::Button::Confirm)) confirmUp_ = true;
  if (keyMoved_) {
    keyMoved_ = false;  // the ring moved while the last request waited: drawn now, before the next one
    return true;
  }
  // A level whose list or page still wants something (a request cut short by a press that left it here).
  if (job_ == Job::None) {
    const Level l = level();
    if (listLevel(l)) {
      char key[sizeof(listKey_)];
      listKey(key, sizeof(key));
      if (listState_ == ListState::Empty || strcmp(key, listKey_) != 0) {
        wantList();
        return true;
      }
    } else if (l == Level::Show) {
      if (needLookup_ && !lookupFailed_) {
        job_ = Job::Lookup;
        jobShown_ = true;
      } else if (describeNow()) {
        job_ = Job::Describe;
        jobShown_ = true;
      }
    }
  }
  if (job_ != Job::None) {
    if (!jobShown_) return false;  // the frame that says so first
    if (static_cast<int32_t>(millis() - retryAtMs_) < 0) return false;  // 7a-19: a station's buffer put it off
    const Job job = job_;
    job_ = Job::None;
    switch (job) {
      case Job::List:
        runList();
        break;
      case Job::Lookup:
        runLookup();
        if (subscribeAfterLookup_ && !needLookup_) {
          subscribeAfterLookup_ = false;
          if (lookupFailed_) {
            subscribeFailed_ = true;
          } else {
            act = subscribe();
          }
        }
        if (!needLookup_ && describeNow()) {
          job_ = Job::Describe;
          jobShown_ = true;
        }
        break;
      case Job::Describe:
        runDescribe();
        break;
      case Job::None:
        break;
    }
    Act pressed = Act::None;
    requestDone();
    afterRequest(pressed);
    if (pressed != Act::None) act = pressed;
    return true;
  }
  if (coverStep()) {
    Act pressed = Act::None;
    requestDone();
    const findnet::Input in = findnet::takeInput();
    if (in.kind == findnet::InputKind::None) return false;  // a picture came: its thumbnail is made next
    switch (in.kind) {
      case findnet::InputKind::Back:
        pressed = back();
        break;
      case findnet::InputKind::Tap:
        pressed = tap(in.x, in.y);
        break;
      case findnet::InputKind::Turn:
        turn(in.dir);
        break;
      case findnet::InputKind::Key: {
        cf::ui::FocusKey k;
        k.kind = in.key;
        bool redraw = false;
        bool turned = false;
        pressed = key(k, redraw, turned);
        break;
      }
      case findnet::InputKind::None:
        break;
    }
    act = pressed;
    return true;
  }
  return false;
}

// --- Keys alone (8a) -------------------------------------------------------------------------------------------------

bool FindPane::listComing() const {
  if (!listLevel(level())) return false;
  char key[sizeof(listKey_)];
  listKey(key, sizeof(key));
  return job_ == Job::List || listState_ == ListState::Empty || strcmp(key, listKey_) != 0;
}

FindPane::Act FindPane::keyBack() {
  const Act act = back();
  if (act != Act::Leave) keys_.focusOn(stack_[depth_].keyId, stack_[depth_].keyValue);
  return act;  // Leave: the app puts the ring on its Find row
}

// The page that holds row `index`, the ring on it. True: another page.
bool FindPane::keyShowRow(const int index) {
  const int rows = pageRows(level());
  const int page = rows > 0 ? index / rows * rows : 0;
  keys_.focusOn(kKeyRow, index);
  if (page == topNow()) return false;
  top() = page;
  coversDirty_ = true;
  coverFailsInRow_ = 0;
  return true;
}

FindPane::Act FindPane::key(const cf::ui::FocusKey& key, bool& redraw, bool& turned) {
  using Kind = cf::ui::FocusKey::Kind;
  redraw = false;
  turned = false;
  if (key.release) return Act::None;
  cf::ui::Hit at{};
  const bool on = keys_.current(at);
  const Level l = level();
  const bool menu = l == Level::Menu;
  const bool listed = !menu && l != Level::Show;  // a level with rows in pages
  const int n = count(l);
  switch (key.kind) {
    case Kind::Back:
      redraw = true;
      turned = true;
      return keyBack();
    case Kind::Up:
    case Kind::Down: {
      const bool down = key.kind == Kind::Down;
      int from = -1;
      const PagedStep step = upDown(down, key.repeat, from);
      if (from < 0) {
        redraw = keys_.walk(1, false) >= 0;  // nothing ringed yet: the first target
        return Act::None;
      }
      switch (step) {
        case PagedStep::Walk:
          redraw = keys_.walk(down ? 1 : -1, false) >= 0;
          break;
        case PagedStep::Round:
          redraw = keys_.walk(down ? 1 : -1, true) >= 0;
          break;
        case PagedStep::Stay:
          break;
        case PagedStep::NextPage:
          if (turn(1)) {
            keys_.focusOn(kKeyRow, topNow());
            redraw = turned = true;
          }
          break;
        case PagedStep::PrevPage:
          if (turn(-1)) {
            keys_.focusOn(kKeyRow, std::min(n, topNow() + pageRows(l)) - 1);
            redraw = turned = true;
          }
          break;
        case PagedStep::First:
          if (menu) {
            keys_.focusOn(kKeyMenu, 0);
          } else {
            turned = keyShowRow(0);
          }
          redraw = true;
          break;
        case PagedStep::Last:
          if (menu) {
            keys_.focusOn(kKeyMenu, count(Level::Menu) - 1);
          } else {
            turned = keyShowRow(n - 1);
          }
          redraw = true;
          break;
      }
      return Act::None;
    }
    case Kind::Left:
    case Kind::Right:
      // A list: its page before or after (none past the ends); a row's ring to the new page's first row.
      if (!listed || !turn(cf::ui::sideStep(key.kind == Kind::Right, cf::rtl()))) return Act::None;
      if (on && at.id == kKeyRow) keys_.focusOn(kKeyRow, topNow());
      redraw = turned = true;
      return Act::None;
    case Kind::Confirm: {
      if (!confirmUp_) {
        confirmUp_ = true;  // pressed while a request waited, let go after it: not a choice
        return Act::None;
      }
      if (!on || key.repeat) return Act::None;
      stack_[depth_].keyId = at.id;  // where Back brings the ring to this level
      stack_[depth_].keyValue = at.value;
      const int depth = depth_;
      const Act act = tap(at.x + at.w / 2, at.y + at.h / 2);
      redraw = turned = true;  // as a tap: drawn whole
      if (depth_ > depth) {
        // A level opened: the ring on the show's button, the country chosen, or its first row (once drawn).
        if (level() == Level::Show) {
          keys_.focusOn(kKeyButton);
        } else if (level() == Level::Countries) {
          keys_.focusOn(kKeyRow, std::max(0, dir::countryIndex(country_)));
        } else {
          keys_.focusOn(kKeyRow, topNow());
        }
      } else if (depth_ < depth) {
        keys_.focusOn(stack_[depth_].keyId, stack_[depth_].keyValue);  // a country chosen: back on Country
      }
      return act;
    }
    default:
      return Act::None;
  }
}

PagedStep FindPane::upDown(const bool down, const bool repeat, int& from) const {
  cf::ui::Hit at{};
  keys_.current(at);
  const Level l = level();
  const bool menu = l == Level::Menu;
  const bool listed = !menu && l != Level::Show;
  from = keys_.find();
  const bool ahead = from >= 0 && cf::ui::walkStep(keys_.hits(), from, down ? 1 : -1, false, cf::rtl()) >= 0;
  const bool firstRowLater = listed && at.id == kKeyRow && at.value == topNow() && topNow() > 0;
  const bool rows = menu || (listed && count(l) > 0);
  return pagedStep(down, repeat, ahead, firstRowLater, listed && turnsHook(const_cast<FindPane*>(this), 1), rows);
}

bool FindPane::upDownTurns(const bool down) const {
  int from = -1;
  const PagedStep step = upDown(down, false, from);
  if (from < 0) return false;  // nothing ringed yet: the first target, on this page
  const Level l = level();
  const bool listed = l != Level::Menu && l != Level::Show;
  const int rows = pageRows(l);
  const auto pageOf = [rows](const int index) { return rows > 0 ? index / rows * rows : 0; };
  switch (step) {
    case PagedStep::NextPage:
    case PagedStep::PrevPage:
      return true;
    case PagedStep::First:
      return listed && pageOf(0) != topNow();
    case PagedStep::Last:
      return listed && pageOf(std::max(0, count(l) - 1)) != topNow();
    default:
      return false;
  }
}

// A Confirm still held as a request ends was pressed while it waited. Where the frame had nothing to choose (the list
// coming: "Loading…", no targets) its release would choose a row the page had not shown: it is none. Where the page
// was up (a cover coming in under the rows, a show's description) it is the choice of the ringed one, as it was.
void FindPane::requestDone() {
  if (cf::ui::focusShown() && keys_.hits().size() == 0 &&
      mappedInputManager.isPressed(MappedInputManager::Button::Confirm)) {
    confirmUp_ = false;
  }
}

// A key while a request waits (findnet). Only one that does what a tap does ends it (S2, as acts() for a tap): Confirm
// on a target, Left/Right turning a list's page, Up/Down past the page's end (another page). Up/Down on the page move
// the ring now and the request goes on (the ring is drawn once it is done). A Confirm pressed while an earlier request
// waited and let go in this one is no choice.
bool FindPane::keysHook(void* self, const cf::ui::FocusKey::Kind key) {
  using Kind = cf::ui::FocusKey::Kind;
  auto* p = static_cast<FindPane*>(self);
  if (p->keys_.hits().size() == 0) return false;
  cf::ui::Hit at{};
  const bool on = p->keys_.current(at);
  switch (key) {
    case Kind::Confirm:
      if (!p->confirmUp_) {
        p->confirmUp_ = true;
        return false;
      }
      return on;
    case Kind::Left:
    case Kind::Right: {
      const Level l = p->level();
      const bool listed = l != Level::Menu && l != Level::Show;
      return listed && turnsHook(p, cf::ui::sideStep(key == Kind::Right, cf::rtl()));
    }
    case Kind::Up:
    case Kind::Down: {
      if (p->upDownTurns(key == Kind::Down)) return true;
      cf::ui::FocusKey k;
      k.kind = key;
      bool redraw = false;
      bool turned = false;
      p->key(k, redraw, turned);
      if (redraw) p->keyMoved_ = true;
      return false;
    }
    default:
      return false;
  }
}

// --- The country --------------------------------------------------------------------------------------------------

// The one chosen last; at first the reader's language's (frame 4e).
void FindPane::loadCountry() {
  char code[3] = "";
  HalFile f = Storage.open(kCountryFile, O_RDONLY);
  if (f) {
    char buf[8] = {};
    const int n = f.read(buf, sizeof(buf) - 1);
    f.close();
    if (n >= 2) {
      code[0] = buf[0];
      code[1] = buf[1];
      code[2] = '\0';
    }
  }
  if (dir::countryIndex(code) < 0) {
    const int lang = static_cast<int>(I18N.getLanguage());
    snprintf(
        code, sizeof(code), "%s",
        dir::countryForLanguage(lang >= 0 && lang < static_cast<int>(Language::_COUNT) ? LANGUAGE_CODES[lang] : "EN"));
  }
  snprintf(country_, sizeof(country_), "%s", code);
}

void FindPane::saveCountry() {
  Storage.mkdir(kDir);
  HalFile f = Storage.open(kCountryFile, O_WRONLY | O_CREAT | O_TRUNC);
  if (!f) return;
  f.write(reinterpret_cast<const uint8_t*>(country_), strlen(country_));
  f.write(reinterpret_cast<const uint8_t*>("\n"), 1);
  f.close();
}

}  // namespace apps::podcasts

#endif  // CROSSFADE_AUDIO
