#include "crossfade/ui/CfDates.h"
#include "CfHoroscopeActivity.h"

#if CROSSFADE_AUDIO

#include <BidiUtils.h>
#include <BoardConfig.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <esp_heap_caps.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <new>

#include "CfWeatherParts.h"
#include "network/LeaveAfterUpdate.h"
#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "activities/ActivityResult.h"
#include "crossfade/cosmos/CosmosData.h"
#include "crossfade/cosmos/CosmosSettingsActivity.h"
#include "crossfade/cosmos/CosmosSnapshot.h"
#include "crossfade/ui/CfGfx.h"
#include "crossfade/ui/CfGlyphs.h"
#include "network/NetPlan.h"
#include "util/ButtonNavigator.h"

namespace cf::home {

namespace {

constexpr int kX = 32;
// The page width between the 32 px sides (416 on the Picco).
int pageW() { return ui::screenW() - 2 * kX; }
constexpr int kBackTop = 44;  // 30 px bar + 14
constexpr int kBackH = 24;
constexpr int kSign = 56;

// The day's name in the UI language (6d).
void weekdayOf(const uint32_t utc, const int32_t offset, char* out, const size_t cap) {
  const time_t t = static_cast<time_t>(static_cast<int64_t>(utc) + offset);
  struct tm tmv {};
  gmtime_r(&t, &tmv);
  snprintf(out, cap, "%s", cf::dates::dayFull(tmv.tm_wday));
}

std::string lower(const char* s) {
  std::string out = s ? s : "";
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
  }
  return out;
}

}  // namespace

void CfHoroscopeActivity::onEnter() {
  Activity::onEnter();
  openFree_ = static_cast<uint32_t>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
  openLargest_ = static_cast<uint32_t>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
  logBuilt_ = true;
  cosmos::load();
  cosmos::updateLocal();
  page_ = 0;
  pages_ = 1;
  cleanNext_ = true;
  updating_ = false;
  note_[0] = 0;
  // Which of the reading's conditions holds, for a report that it does not show.
  cosmos::logReading("on the Horoscope page");
  requestUpdate();
}

// Fetches now (the reading, and whatever else is due). Blocks until it is done or gives up; a fetch that used Wi-Fi
// ends with the device's planned restart (CosmosRestart.h), so this returns only when it did not fetch.
void CfHoroscopeActivity::update(const bool tapped) {
  if (tapped) haptic_feedback::touchAction();
  {
    RenderLock lock(*this);
    updating_ = true;
  }
  requestUpdateAndWait();
  // 7b2: the reading only (the page's own part); Back or Home while it runs ends it and leaves the page.
  const cosmos::RefreshResult result =
      cosmos::refresh(cosmos::kFetchReading, nullptr, static_cast<uint8_t>(net::Screen::Horoscope));
  LOG_INF("CFHORO", "Update: %s", cosmos::resultText(result));
  if (leaveAfterUpdate(*this)) return;
  cosmos::logReading("after Update");
  {
    RenderLock lock(*this);
    updating_ = false;
    snprintf(note_, sizeof(note_), "%s", cosmos::resultText(result));
    cleanNext_ = true;
  }
  requestUpdate();
}

// The set-up of the key and the birth details (Home widgets' Astrology screen); back here after.
void CfHoroscopeActivity::openSetUp() {
  haptic_feedback::touchAction();
  auto page = makeUniqueNoThrow<cosmos::CosmosSettingsActivity>(renderer, mappedInput, 1, tr(STR_CF_TILE_SIGN), true);
  if (!page) return;
  startActivityForResult(std::move(page), [this](const ActivityResult&) {
    {
      RenderLock lock(*this);
      page_ = 0;
      note_[0] = 0;
      cleanNext_ = true;
    }
    requestUpdate();
  });
}

void CfHoroscopeActivity::turn(const int delta) {
  {
    RenderLock lock(*this);
    const int next = page_ + delta;
    if (next < 0 || next >= pages_) return;
    page_ = next;
  }
  haptic_feedback::touchAction();
  requestUpdate();
}

void CfHoroscopeActivity::loop() {
  if (updateOnOpen_) {
    updateOnOpen_ = false;
    update(false);
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    finish();
    return;
  }
  // 8a: a reader with keys alone works the page with them; the swipes, page buttons and taps below are the touch
  // readers'.
  if (ui::focusShown()) {
    keys();
    return;
  }
  const auto swipe = mappedInput.wasSwipe();
  if (swipe == MappedInputManager::SwipeDir::Up) {
    turn(1);
    return;
  }
  if (swipe == MappedInputManager::SwipeDir::Down) {
    turn(-1);
    return;
  }
  ButtonNavigator::onNextPress([this] { turn(1); });
  ButtonNavigator::onPreviousPress([this] { turn(-1); });
  int tx = 0;
  int ty = 0;
  if (!mappedInput.wasScreenTapped(tx, ty)) return;
  int id = 0;
  {
    RenderLock lock(*this);
    if (const ui::Hit* h = hits_.find(tx, ty)) id = h->id;
  }
  if (id == HitUpdate) update();
  if (id == HitSetUp) openSetUp();
}

// 8a, the keys (a reader without a touchscreen): the older button firmware's reading pages, where every turn button
// turned them. Left/Right turn the pages; Up/Down move the ring where the page has a target (Update on the first page
// while today's reading is missing, "Set up ›" when the page is not set up) and turn the pages past it. A press at the
// last page goes round to the first, a held key stops there (CfFocus.h PageFocus). Confirm acts as a tap there.
void CfHoroscopeActivity::keys() {
  const ui::FocusPass p = focus_.pass(mappedInput, hits_, true, &page_, &pages_);
  if (p.kind == ui::FocusPass::Kind::Moved) {
    requestUpdate();
  } else if (p.kind == ui::FocusPass::Kind::Tap) {
    if (p.hit.id == HitUpdate) update();
    if (p.hit.id == HitSetUp) openSetUp();
  }
}

namespace {

// The score card: Overall across the card, then Love, Career, Money and Health two to a row; each a name, a thin
// meter and the number. 6p: a cell's meter is left out when it would be shorter than kMinMeter (the name and the
// number keep at least kNameGap between them; German "Gesundheit" ran into its number), and where the longest name
// and a number do not fit a cell even so, all five are one to a row, the layout first tried (the simulator's
// CF_PREVIEW_SCORES=rows still draws it whatever the language).
constexpr int kCardPad = 14;
constexpr int kScoreRow = 30;
constexpr int kCardOver = 4;   // space over the card
constexpr int kCardUnder = 2;  // and under it (the label after brings its own)
constexpr int kBetween = 32;   // between the two cells of a row
constexpr int kMinMeter = 20;  // the shortest meter a cell draws
constexpr int kNameGap = 12;   // the least room between a name and its number

const StrId kScoreNames[5] = {StrId::STR_CF_SCORE_OVERALL, StrId::STR_CF_SCORE_LOVE, StrId::STR_CF_SCORE_CAREER,
                              StrId::STR_CF_SCORE_MONEY, StrId::STR_CF_SCORE_HEALTH};

Face scoreName() { return face::bodyMedium(); }
Face scoreNumber() { return face::bodyStrong(); }

// The widest of the names from `first` on, in the cells' face.
int scoreNameWidth(const GfxRenderer& r, const int first) {
  int w = 0;
  for (int i = first; i < 5; ++i) w = std::max(w, textWidth(r, scoreName(), I18N.get(kScoreNames[i])));
  return w;
}

bool scoreRows(const GfxRenderer& r, const int w) {
#ifdef SIMULATOR
  static const bool preview = getenv("CF_PREVIEW_SCORES") && strcmp(getenv("CF_PREVIEW_SCORES"), "rows") == 0;
  if (preview) return true;
#endif
  const int cw = (w - 2 * (kCardPad + 2) - kBetween) / 2;
  return scoreNameWidth(r, 1) + kNameGap + textWidth(r, scoreNumber(), "100%") > cw;
}

int scoreCardHeight(const GfxRenderer& r, const int w) {
  return kCardOver + 2 * kCardPad + (scoreRows(r, w) ? 5 : 3) * kScoreRow + kCardUnder;
}

void drawScoreCard(const GfxRenderer& r, const int x, int y, const int w, const int8_t scores[5]) {
  const bool rows = scoreRows(r, w);
  y += kCardOver;
  const int h = 2 * kCardPad + (rows ? 5 : 3) * kScoreRow;
  frame(r, x, y, w, h, 2);
  const Face nf = scoreName();         // a name
  const Face vf = scoreNumber();       // a number
  const Face of = face::cardTitle();   // the overall number
  // One to a row the overall score is a name like the others, so it counts among them.
  const int nameW = scoreNameWidth(r, rows ? 0 : 1);
  const int numberW = textWidth(r, vf, "100%");
  // One score in a cell: the name at the left, the number at the right, the meter between.
  const auto cell = [&](const int i, const int cx, const int cy, const int cw, const bool strong) {
    const Face lf = strong ? face::rowTitle() : nf;
    const Face f = strong ? of : vf;
    const int mid = cy + kScoreRow / 2;
    const int lw = strong ? textWidth(r, lf, I18N.get(kScoreNames[i])) : nameW;
    // 6d, right to left: the name at the right, the number at the left; the meter still fills from its left end.
    const bool flip = rtl();
    const int lb = baseline(lf, mid - lineBox(lf) / 2);
    const int fb = baseline(f, mid - lineBox(f) / 2);
    if (flip)
      textRight(r, lf, cx + cw, lb, I18N.get(kScoreNames[i]));
    else
      text(r, lf, cx, lb, I18N.get(kScoreNames[i]));
    const int nw = strong ? textWidth(r, f, "100%") : numberW;
    char number[8] = "\xE2\x80\x93";
    if (scores[i] >= 0) snprintf(number, sizeof(number), "%d%%", static_cast<int>(scores[i]));
    if (flip) text(r, f, cx, fb, number);
    else textRight(r, f, cx + cw, fb, number);
    const int meterW = cw - lw - 12 - nw - 10;
    if (scores[i] < 0 || meterW < kMinMeter) return;
    meter(r, flip ? cx + nw + 10 : cx + lw + 12, mid - 2, meterW, scores[i]);
  };
  const int ix = x + kCardPad + 2;
  const int iw = w - 2 * (kCardPad + 2);
  int cy = y + kCardPad;
  if (rows) {
    for (int i = 0; i < 5; ++i) cell(i, ix, cy + i * kScoreRow, iw, false);
    return;
  }
  cell(0, ix, cy, iw, true);
  cy += kScoreRow;
  const int cw = (iw - kBetween) / 2;
  for (int i = 1; i < 5; ++i) cell(i, ix + ((i - 1) % 2) * (cw + kBetween), cy + ((i - 1) / 2) * kScoreRow, cw, false);
}

}  // namespace

// The page's text, section by section.
void CfHoroscopeActivity::build(psram::Vector<Line>& out, uint8_t& sign) const {
  char buf[256];
  auto* r = static_cast<cosmos::Reading*>(heap_caps_malloc(sizeof(cosmos::Reading), MALLOC_CAP_SPIRAM));
  if (r) new (r) cosmos::Reading();
  const bool haveReading = r && cosmos::reading(*r);
  sign = haveReading ? r->sign : cosmos::Reading::kNoSign;

  // With today's reading: its scores and its text come first.
  if (haveReading) {
    bool any = false;
    Line card{Line::Scores, psram::String()};
    for (int i = 0; i < 5; ++i) {
      card.n[i] = r->scores[i];
      any = any || r->scores[i] >= 0;
    }
    if (any) out.push_back(card);
    out.push_back({Line::Label, tr(STR_CF_HORO_READING)});
    cosmos::snapshot::ReadingText parts;
    cosmos::snapshot::readingText(*r, tr(STR_CF_HORO_TIP_FORMAT), parts);
    for (int i = 0; i < parts.count; ++i) out.push_back({Line::Text, parts.parts[i]});
  }

  // The sky: the Moon's sign and phase, the Sun's sign, then what turns within a week and what is retrograde.
  cosmos::Sky sky;
  cosmos::Moon moon;
  int32_t offset = 0;
  wx::deviceOffset(offset);
  if (cosmos::sky(sky)) {
    std::string text;
    if (cosmos::moon(moon)) {
      snprintf(buf, sizeof(buf), tr(STR_CF_SKY_MOON_FORMAT), cosmos::signName(sky.moonSign), lower(moon.name).c_str());
      text += buf;
    }
    snprintf(buf, sizeof(buf), tr(STR_CF_SKY_SUN_FORMAT), cosmos::signName(sky.sunSign));
    if (!text.empty()) text += ' ';
    text += buf;
    uint8_t turning = 0;  // planets named by a station line
    for (int i = 0; i < sky.stationCount; ++i) {
      const cosmos::Sky::Station& st = sky.stations[i];
      if (st.at < sky.at || st.at - sky.at > 7 * 86400u) continue;
      char day[48];
      weekdayOf(st.at, offset, day, sizeof(day));
      snprintf(buf, sizeof(buf), st.retrograde ? tr(STR_CF_SKY_TURNS_RETRO_FORMAT) : tr(STR_CF_SKY_TURNS_DIRECT_FORMAT),
               cosmos::planetName(st.planet), day);
      text += ' ';
      text += buf;
      turning |= static_cast<uint8_t>(1u << st.planet);
    }
    // The planets retrograde now, in one sentence: "Saturn, Uranus and Neptune are retrograde."
    const char* names[8];
    int n = 0;
    for (int planet = 0; planet < 8; ++planet) {
      if (((sky.retrograde >> planet) & 1) && !((turning >> planet) & 1)) names[n++] = cosmos::planetName(planet);
    }
    if (n > 0) {
      std::string list;
      for (int i = 0; i < n; ++i) {
        if (i > 0) list += i + 1 == n ? std::string(" ") + tr(STR_CF_LIST_AND) + " " : std::string(", ");
        list += names[i];
      }
      snprintf(buf, sizeof(buf), n == 1 ? tr(STR_CF_SKY_IS_RETRO_FORMAT) : tr(STR_CF_SKY_ARE_RETRO_FORMAT), list.c_str());
      text += ' ';
      text += buf;
    }
    out.push_back({Line::Label, tr(STR_CF_HORO_SKY)});
    out.push_back({Line::Text, psram::String(text.c_str(), text.size())});
  }

  if (haveReading) {
    // The day's transits, strongest as the API orders them: the name and strength, when it is exact, why it is
    // part of the day (the API's explanation) and its tips.
    if (r->transitCount > 0) out.push_back({Line::Label, tr(STR_CF_HORO_TRANSITS)});
    for (int i = 0; i < r->transitCount; ++i) {
      const cosmos::Reading::Transit& t = r->transits[i];
      char title[80];
      cosmos::transitName(t, title, sizeof(title));
      out.push_back({Line::Transit, title});
      Line when_{Line::When, psram::String()};
      if (t.exactAt) {
        char day[48];
        char clock[16];
        {  // the short name ("Sun"), whole in every script
          const time_t et = static_cast<time_t>(static_cast<int64_t>(t.exactAt) + offset);
          struct tm etm {};
          gmtime_r(&et, &etm);
          snprintf(day, sizeof(day), "%s", cf::dates::dayShort(etm.tm_wday));
        }
        wx::timeOfDay(t.exactAt, offset, clock, sizeof(clock));
        char when[80];
        snprintf(when, sizeof(when), "%s %s", day, clock);
        snprintf(buf, sizeof(buf), tr(STR_CF_HORO_EXACT_FORMAT), when);
        when_ = Line{Line::When, buf};
      } else {
        when_ = Line{Line::When, tr(STR_CF_HORO_ALL_DAY)};
      }
      when_.value = t.score;
      out.push_back(when_);
      if (t.main[0]) {
        out.push_back({Line::Text, t.main});
      } else if (t.why[0]) {
        out.push_back({Line::Text, t.why});
      }
      for (const auto& tip : t.support) {
        if (tip[0]) out.push_back({Line::Tip, tip});
      }
    }
  } else {
    // No reading for today: say so, last (5i).
    out.push_back({Line::Label, tr(STR_CF_HORO_READING)});
    out.push_back({Line::Text, tr(STR_CF_HORO_READING_NOT_YET)});
  }
  free(r);
}

// Not set up: as the Transit page that is not set up, the way to the set-up and nothing else.
void CfHoroscopeActivity::renderNotSetUp() {
  const GfxRenderer& r = renderer;
  const int y = ui::pageHeader(r, ui::kBackTop, backLabel_ ? backLabel_ : tr(STR_CF_HOME), tr(STR_CF_TILE_SIGN));
  const Face nf = face::cardTitle();
  const Face sf = face::rowTitle();
  ui::textFrom(r, nf, ui::kSide, baseline(nf, y + 26), tr(STR_CF_TILE_NOT_YET));
  const int sy = y + 26 + lineBox(nf) + 14;
  ui::textFrom(r, sf, ui::kSide, baseline(sf, sy), tr(STR_CF_TILE_SET_UP));
  hits_.add(ui::kSide, sy - 10, ui::contentW(), lineBox(sf) + 20, HitSetUp);
  pages_ = 1;
  page_ = 0;
  focus_.ring(renderer, hits_);  // keys alone: the ring on "Set up ›" (none on a touch reader)
  renderer.displayBuffer(cleanNext_ ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
  cleanNext_ = false;
}

void CfHoroscopeActivity::render(RenderLock&&) {
  renderer.clearScreen();
  hits_.clear();
  ringBoxes_.clear();
  ui::statusBar(renderer);
  if (!cosmos::configured(cosmos::Kind::Reading)) {
    renderNotSetUp();
    return;
  }
  ui::backLink(renderer, kX, kBackTop, kBackH, backLabel_ ? backLabel_ : tr(STR_CF_HOME));

  const Face lf = face::smallLabel();
  const Face tf = face::rowValue();
  const Face sf = face::tiny();
  const Face hf = face::rowTitle();    // a transit's name
  const Face pf = face::note();        // a tip
  const int step = (tf.cssPx * 14 + 5) / 10;  // line-height 1.4
  const int tipStep = (pf.cssPx * 14 + 5) / 10;
  constexpr int kTipIndent = 16;
  // The foot: a rule, then one 17 px line with 10 px over it and 16 under: when the reading was fetched, and the way
  // on when there is more. 6p: when the two do not fit on one line side by side ("Aktualisiert" was cut short), two
  // lines: the way on, and the time under it.
  const uint32_t at = cosmos::fetchedAt(cosmos::Kind::Reading);
  int32_t offset = 0;
  char updated[120] = {};
  if (at && wx::deviceOffset(offset)) {
    char t[16];
    wx::timeOfDay(at, offset, t, sizeof(t));
    snprintf(updated, sizeof(updated), tr(STR_CF_UPDATED_FORMAT), t);
  }
  // Why the last Update here did not fetch, after the time.
  if (note_[0]) {
    const size_t n = strlen(updated);
    snprintf(updated + n, sizeof(updated) - n, n ? " \xC2\xB7 %s" : "%s", note_);
  }
  const Face mf = face::caption();
  // The way on: a swipe on a touch reader, the keys' Down (or Right) without a touchscreen (8a).
  const char* more = BoardConfig::hasTouch() ? tr(STR_CF_SWIPE_MORE) : tr(STR_CF_SWIPE_MORE_KEYS);
  const bool footTight = updated[0] && textWidth(renderer, sf, updated) + 12 + textWidth(renderer, mf, more) > pageW();
  const int footStep = lineBox(sf) + 2;
  const auto footTopFor = [&](const int footLines) {
    return ui::screenH() - 16 - lineBox(sf) - (footLines - 1) * footStep;
  };

  // Everything as drawable rows: a label (with the space over and under it), one line of a paragraph, the score
  // card, a transit's head or its small line, one line of a tip.
  struct Row {
    Line::Kind kind;
    bool gap;    // a paragraph's or tip's first line: set off a little from what is over it
    bool first;  // a tip's first line (it carries the bullet)
    psram::String text;  // 7a-26: the page's text and its lines from PSRAM (7a-25: they took the internal heap to 848)
    uint8_t value;
    const int8_t* n;
    // 6d: a line of a paragraph that reads left to right on a right-to-left screen (the service's English text):
    // it keeps its left edge and its own order, like the paragraph it came from.
    bool ltr = false;
  };
  constexpr int kParagraphGap = 6;
  constexpr int kTransitOver = 20;
  psram::Vector<Line> lines;
  uint8_t sign = cosmos::Reading::kNoSign;
  build(lines, sign);
  psram::Vector<Row> rows;
  for (const Line& l : lines) {
    if (l.kind == Line::Text || l.kind == Line::Tip) {
      const bool tip = l.kind == Line::Tip;
      bool first = true;
      const Face& f = tip ? pf : tf;
      const bool ltr = rtl() && !BidiUtils::containsRtl(l.text.c_str());
      for (auto& wrapped : renderer.wrappedText(f.id, l.text.c_str(), tip ? pageW() - kTipIndent : pageW(), 200, f.style)) {
        const bool gap = first && !rows.empty() && (tip || rows.back().kind == Line::Text || rows.back().kind == Line::Tip);
        rows.push_back({l.kind, gap, first, psram::String(wrapped.c_str(), wrapped.size()), 0, nullptr, ltr});
        first = false;
      }
      continue;
    }
    if (l.kind == Line::Transit) {
      // A transit's name too long for one line wraps (up to three); its first line carries the space over it.
      bool first = true;
      for (auto& wrapped : renderer.wrappedText(hf.id, l.text.c_str(), pageW(), 3, hf.style)) {
        rows.push_back({l.kind, false, first, psram::String(wrapped.c_str(), wrapped.size()), l.value, l.n});
        first = false;
      }
      continue;
    }
    rows.push_back({l.kind, false, false, l.text, l.value, l.n});
  }
  // 7a-26: the internal heap with the page's text and lines laid out (all of it held now), against when it opened.
  if (logBuilt_) {
    logBuilt_ = false;
    LOG_INF("CFHORO", "Page built: internal RAM free %u when it opened, %u with its layout (%u lines), largest %u, %u",
            static_cast<unsigned>(openFree_), static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
            static_cast<unsigned>(rows.size()), static_cast<unsigned>(openLargest_),
            static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
  }
  const int labelH = 22 + lineBox(lf) + 6;
  const int whenH = lineBox(face::bodyStrong()) + 10;
  const auto rowH = [&](const Row& r) {
    switch (r.kind) {
      case Line::Label:
        return labelH;
      case Line::Scores:
        return scoreCardHeight(renderer, pageW());
      case Line::Transit:
        return (r.first ? kTransitOver : 0) + lineBox(hf);
      case Line::When:
        return whenH;
      case Line::Tip:
        return tipStep + (r.gap ? kParagraphGap : 0);
      case Line::Text:
        break;
    }
    return step + (r.gap ? kParagraphGap : 0);
  };

  // The first page begins under the sign's head; the others under the back link.
  const int headTop = kBackTop + kBackH + 18;
  const int firstTop = headTop + kSign + 10;
  const int nextTop = kBackTop + kBackH + 18;
  psram::Vector<int> starts;  // the first row of each page
  const auto paginate = [&](const int bottom) {
    starts.assign(1, 0);
    int y = firstTop;
    for (size_t i = 0; i < rows.size(); ++i) {
      int need = rowH(rows[i]);
      // A label stays with the row under it (and a transit's head with it); a transit's head with its small line
      // and two lines of its text.
      // A transit's name on more than one line keeps all of them.
      const auto nameLines = [&](size_t at) {
        size_t n = 0;
        while (at + n < rows.size() && rows[at + n].kind == Line::Transit && (n == 0 || !rows[at + n].first)) ++n;
        return n;
      };
      size_t keep = rows[i].kind == Line::Label ? 1 : rows[i].kind == Line::Transit ? nameLines(i) + 2 : 0;
      if (rows[i].kind == Line::Label && i + 1 < rows.size() && rows[i + 1].kind == Line::Transit) {
        keep = nameLines(i + 1) + 3;
      }
      // A tip's lines stay together.
      if (rows[i].kind == Line::Tip && rows[i].first) {
        while (i + keep + 1 < rows.size() && rows[i + keep + 1].kind == Line::Tip && !rows[i + keep + 1].first) ++keep;
      }
      for (size_t k = 1; k <= keep && i + k < rows.size(); ++k) need += rowH(rows[i + k]);
      if (y + need > bottom && static_cast<int>(i) > starts.back()) {
        starts.push_back(static_cast<int>(i));
        y = nextTop;
      }
      y += rowH(rows[i]);
    }
  };
  // The foot takes a second line only when there is more to swipe to and the two do not fit side by side.
  int footLines = 1;
  paginate(footTopFor(1) - 10 - 1 - 8);
  if (footTight && starts.size() > 1) {
    footLines = 2;
    paginate(footTopFor(2) - 10 - 1 - 8);
  }
  const int footTop = footTopFor(footLines);
  const int ruleY = footTop - 10 - 1;
  pages_ = static_cast<int>(starts.size());
  if (page_ >= pages_) page_ = pages_ - 1;

  int y = nextTop;
  if (page_ == 0) {
    // The symbol, the sign's name and the date. The sign is the one today's reading names (none before it is here).
    const bool haveSign = sign <= 11;
    const Face nf = face::pageTitle();
    const Face df = face::body();
    int tx = kX;
    if (haveSign) {
      glyph::zodiac(renderer, sign, ui::mx(kX, kSign), headTop, kSign);
      tx += kSign + 16;
    }
    char date[96] = {};
    struct tm now {};
    if (halClock.isAvailable() && halClock.localTime(now)) {
      char dayMonth[64];
      cf::dates::dayMonth(now.tm_mday, now.tm_mon, dayMonth, sizeof(dayMonth));
      snprintf(date, sizeof(date), "%s %s", cf::dates::dayFull(now.tm_wday), dayMonth);
      for (char* q = date; *q; ++q) {
        if (q[0] == ' ' && q[1] == ' ') memmove(q, q + 1, strlen(q));
      }
    }
    // The Update button at the right of the head, as the weather page's: only while today's reading is not here.
    int right = kX + pageW();
    if (cosmos::readingState() != cosmos::ReadingState::Shown) {
      const Face bf = face::caption();
      const char* label = updating_ ? tr(STR_CF_TILE_UPDATING) : tr(STR_CF_UPDATE);
      constexpr int kBtnH = 44;
      const int bw = textWidth(renderer, bf, label) + 32;
      const int by = headTop + (kSign - kBtnH) / 2;
      const int bx = ui::mx(right - bw, bw);
      if (updating_) {
        renderer.fillRect(bx, by, bw, kBtnH, true);
        textWhite(renderer, bf, bx + 16, baseline(bf, by + (kBtnH - lineBox(bf)) / 2), label);
      } else {
        frame(renderer, bx, by, bw, kBtnH, 2);
        text(renderer, bf, bx + 16, baseline(bf, by + (kBtnH - lineBox(bf)) / 2), label);
        hits_.add(bx, by - 6, bw, kBtnH + 12, HitUpdate);
        // Keys alone: the ring kFocusOut px round the button (its tap target is taller than it).
        ringBoxes_.add(bx - ui::kFocusOut, by - ui::kFocusOut, bw + 2 * ui::kFocusOut, kBtnH + 2 * ui::kFocusOut,
                       HitUpdate);
      }
      right -= bw + 12;
    }
    const int block = lineBox(nf) + (date[0] ? 2 + lineBox(df) : 0);
    const int top = headTop + (kSign - block) / 2;
    ui::textFrom(renderer, nf, tx, baseline(nf, top), haveSign ? cosmos::signName(sign) : tr(STR_CF_TILE_SIGN), kInk,
                 right - tx);
    if (date[0]) ui::textFrom(renderer, df, tx, baseline(df, top + lineBox(nf) + 2), date, kInk, right - tx);
    y = firstTop;
  }
  const int from = starts[page_];
  const int to = page_ + 1 < pages_ ? starts[page_ + 1] : static_cast<int>(rows.size());
  for (int i = from; i < to; ++i) {
    const Row& row = rows[i];
    const bool top = i == from;  // a page's first row needs no space over it
    switch (row.kind) {
      case Line::Label: {
        char up[96];
        upper(row.text.c_str(), up, sizeof(up));
        const int over = top ? (page_ > 0 ? 6 : 10) : 22;
        ui::textFrom(renderer, lf, kX, baseline(lf, y + over), up, kInk, pageW());
        y += over + lineBox(lf) + 6;
        break;
      }
      case Line::Scores:
        if (row.n) drawScoreCard(renderer, kX, y, pageW(), row.n);
        y += scoreCardHeight(renderer, pageW());
        break;
      case Line::Transit: {
        const int over = !row.first ? 0 : top || rows[i - 1].kind == Line::Label ? 4 : kTransitOver;
        ui::textFrom(renderer, hf, kX, baseline(hf, y + over), row.text.c_str(), kInk, pageW());
        y += over + lineBox(hf);
        break;
      }
      case Line::When: {
        // When it is exact, and at the right the transit's strength: a short meter and the number.
        const Face vf = face::bodyStrong();
        char number[8];
        snprintf(number, sizeof(number), "%d%%", static_cast<int>(row.value));
        const int rowTop = y + 2;
        const int nw = textWidth(renderer, vf, "100%");
        ui::textTo(renderer, vf, kX + pageW(), baseline(vf, rowTop), number);
        constexpr int kMeter = 96;
        const int meterX = kX + pageW() - nw - 10 - kMeter;
        // Right to left the meter moves with the number to the left; it still fills from its left end.
        meter(renderer, ui::mx(meterX, kMeter), rowTop + lineBox(vf) / 2 - 2, kMeter, row.value);
        ui::textFrom(renderer, sf, kX, baseline(sf, rowTop + (lineBox(vf) - lineBox(sf)) / 2), row.text.c_str(), kInk,
                     meterX - 14 - kX);
        y += whenH;
        break;
      }
      case Line::Tip:
        if (row.gap && !top) y += kParagraphGap;
        if (row.ltr) {
          if (row.first) fill(renderer, kX + 3, y + tipStep / 2 - 2, 4, 4, kInk);
          text(renderer, pf, kX + kTipIndent, baseline(pf, y + (tipStep - lineBox(pf)) / 2), row.text.c_str());
        } else {
          if (row.first) fill(renderer, ui::mx(kX + 3, 4), y + tipStep / 2 - 2, 4, 4, kInk);
          ui::textFrom(renderer, pf, kX + kTipIndent, baseline(pf, y + (tipStep - lineBox(pf)) / 2), row.text.c_str());
        }
        y += tipStep;
        break;
      case Line::Text:
        if (row.gap && !top) y += kParagraphGap;
        if (row.ltr) text(renderer, tf, kX, baseline(tf, y + (step - lineBox(tf)) / 2), row.text.c_str());
        else ui::textFrom(renderer, tf, kX, baseline(tf, y + (step - lineBox(tf)) / 2), row.text.c_str());
        y += step;
        break;
    }
  }

  // The foot; on two lines the time stays on the last (where it is on the last page too) and the way on is over it.
  renderer.fillRect(kX, ruleY, pageW(), 1, true);
  int moreW = 0;
  if (page_ + 1 < pages_) {
    moreW = ui::textTo(renderer, mf, kX + pageW(), baseline(sf, footTop), more) + 12;
  }
  if (updated[0]) {
    ui::textFrom(renderer, sf, kX, baseline(sf, footTop + (footLines - 1) * footStep), updated, kInk,
                 footLines == 2 ? pageW() : pageW() - moreW);
  }
  focus_.ring(renderer, hits_, &ringBoxes_);  // keys alone (none on a touch reader)
  renderer.displayBuffer(cleanNext_ ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
  cleanNext_ = false;
}

}  // namespace cf::home

#endif  // CROSSFADE_AUDIO
