#include "CfWeatherActivity.h"

#if CROSSFADE_AUDIO

#include <GfxRenderer.h>
#include <I18n.h>
#include <Logging.h>
#include <esp_heap_caps.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <new>

#include "CfTiles.h"
#include "CfWeatherPages.h"
#include "network/LeaveAfterUpdate.h"
#include "CfWeatherParts.h"
#include "CrossPointSettings.h"
#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "crossfade/cosmos/CosmosData.h"
#include "crossfade/ui/CfGfx.h"
#include "crossfade/ui/CfGlyphs.h"
#include "network/NetPlan.h"
#include "util/ButtonNavigator.h"

namespace cf::home {

namespace {
constexpr int kX = 32;
// The page width between the 32 px sides (416 on the Picco).
int pageW() { return ui::screenW() - 2 * kX; }
// Where a page's rows end: 12 px above the foot ("Updated …" and the page dots).
int rowsBottom() { return ui::screenH() - 14 - lineBox(face::tiny()) - 12; }
constexpr int kBackTop = 36;
constexpr int kBackH = 40;
constexpr int kTitleH = 44;
}  // namespace

void CfWeatherActivity::onEnter() {
  Activity::onEnter();
  cosmos::load();
  cosmos::updateLocal();
  updating_ = false;
  cleanNext_ = true;
  note_[0] = 0;
  page_ = 0;
  pages_ = 1;
  // A swipe to the right turns back a page, so only the narrow strip at the left edge is Back here (as in the
  // audio apps).
  mappedInput.setNarrowBackEdge(true);
  requestUpdate();
}

void CfWeatherActivity::onExit() {
  mappedInput.setNarrowBackEdge(false);
  Activity::onExit();
}

void CfWeatherActivity::turn(const int to) {
  {
    RenderLock lock(*this);
    if (to == page_ || to < 0 || to >= pages_) return;
    page_ = to;
    cleanNext_ = true;  // a whole new page: one clean refresh
  }
  haptic_feedback::touchAction();
  requestUpdate();
}

void CfWeatherActivity::loop() {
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
  // Pages: a sideways swipe or the side buttons.
  const auto swipe = mappedInput.wasSwipe();
  if (swipe == MappedInputManager::SwipeDir::Left) {
    turn(wxpages::turn(page_, pages_, 1));
    return;
  }
  if (swipe == MappedInputManager::SwipeDir::Right) {
    turn(wxpages::turn(page_, pages_, -1));
    return;
  }
  ButtonNavigator::onNextPress([this] { turn(wxpages::turn(page_, pages_, 1)); });
  ButtonNavigator::onPreviousPress([this] { turn(wxpages::turn(page_, pages_, -1)); });
  int tx = 0;
  int ty = 0;
  if (!mappedInput.wasScreenTapped(tx, ty)) return;
  int id = 0;
  {
    RenderLock lock(*this);
    const ui::Hit* h = hits_.find(tx, ty);
    id = h ? h->id : 0;
  }
  if (id == HitDots) turn(wxpages::next(page_, pages_));
  if (id == HitUpdate) update();
}

// --- 8a: the keys (a reader without a touchscreen) -----------------------------------------------------------------

// The page dots: the keys turn the pages themselves.
bool CfWeatherActivity::skipTarget(const ui::Hit& hit, const void*) { return hit.id == HitDots; }

// The older button firmware's weather page: ◀ ▶ its pages, Open its Refresh, Back home. Here Left/Right (and Up/Down,
// past Update, the one target) turn the pages: a press at the last goes round to the first, a held key stops there
// (CfFocus.h PageFocus); another page is drawn as a swipe's. Confirm on Update fetches as a tap does.
void CfWeatherActivity::keys() {
  int before = 0;
  {
    RenderLock lock(*this);
    before = page_;
  }
  const ui::FocusPass p = focus_.pass(mappedInput, hits_, true, &page_, &pages_);
  if (p.kind == ui::FocusPass::Kind::Moved) {
    {
      RenderLock lock(*this);
      if (page_ != before) cleanNext_ = true;  // a whole new page: one clean refresh
    }
    requestUpdate();
  } else if (p.kind == ui::FocusPass::Kind::Tap && p.hit.id == HitUpdate) {
    update();
  }
}

void CfWeatherActivity::update(const bool tapped) {
  if (tapped) haptic_feedback::touchAction();
  // Blocks until the fetch is done or gives up; the button says "Updating" meanwhile.
  {
    RenderLock lock(*this);
    updating_ = true;
  }
  requestUpdateAndWait();
  // 7b2: the weather and air only (the page's own part); Back or Home while it runs ends it and leaves the page.
  const cosmos::RefreshResult result =
      cosmos::refresh(cosmos::kFetchWeather, nullptr, static_cast<uint8_t>(net::Screen::Weather));
  LOG_INF("CFWX", "Update: %s", cosmos::resultText(result));
  if (leaveAfterUpdate(*this)) return;
  {
    RenderLock lock(*this);
    updating_ = false;
    snprintf(note_, sizeof(note_), "%s", cosmos::resultText(result));
    cleanNext_ = true;
  }
  requestUpdate();
}

// --- The pages -----------------------------------------------------------------------------------------------------

namespace {

// A small upper-case label over the page's own part ("NEXT HOURS"). Returns the y under it.
int pageLabel(const GfxRenderer& r, const int y, const char* label) {
  const Face lf = face::smallLabel();
  char up[96];
  upper(label, up, sizeof(up));
  ui::textFrom(r, lf, kX, baseline(lf, y), up, kInk, pageW());
  return y + lineBox(lf) + 6;
}

// A part's heading on the Air and Sun page ("Air quality"): semibold, in its own case, so that it stands apart
// from the small upper-case labels of the facts under it. Returns the y under it.
int partHeading(const GfxRenderer& r, const int y, const char* label) {
  const Face hf = face::bodyStrong();
  ui::textFrom(r, hf, kX, baseline(hf, y), label, kInk, pageW());
  return y + lineBox(hf) + 2;
}

struct Fact {
  const char* label;
  char value[32];
};

// Facts three to a row: a small label over a strong value. Returns the y under the last row.
int factRows(const GfxRenderer& r, const int y, const Fact* facts, const int n) {
  if (n <= 0) return y;
  const Face lf = face::smallLabel();
  const Face vf = face::rowLabel();
  const int cellW = pageW() / 3;
  const int cellH = 8 + lineBox(lf) + 2 + lineBox(vf) + 8;
  for (int i = 0; i < n; ++i) {
    const int cx = kX + (i % 3) * cellW;
    const int cy = y + (i / 3) * cellH + 8;
    char up[96];
    upper(facts[i].label, up, sizeof(up));
    ui::textFrom(r, lf, cx, baseline(lf, cy), up, kInk, cellW - 6);
    ui::textFrom(r, vf, cx, baseline(vf, cy + lineBox(lf) + 2), facts[i].value, kInk, cellW - 6);
  }
  return y + ((n + 2) / 3) * cellH;
}

// Whole days from `now` to `then`, by the calendar (UTC days).
int daysUntil(const uint32_t now, const uint32_t then) {
  return then > now ? static_cast<int>(then / 86400 - now / 86400) : 0;
}

}  // namespace

// R2-Weather-Page: now, the next hours, the five days, the facts.
void CfWeatherActivity::drawNow(int y, const cosmos::Weather& w) {
  cosmos::Sun sun;
  cosmos::sun(sun);
  cosmos::Air air;
  const bool haveAir = cosmos::air(air);
  const Face body = face::body();
  const Face strong = face::bodyStrong();
  // Now: the symbol, "77° Cloudy", and the day's high, low and feels-like.
  constexpr int kNow = 64;
  glyph::weather(renderer, w.condition, wx::nightThen(w, sun), ui::mx(kX, kNow), y, kNow);
  char now[64];
  snprintf(now, sizeof(now), "%d\xC2\xB0 %s", w.temperature, w.words);
  const int tx = kX + kNow + 14;
  const int tw = pageW() - kNow - 14;
  // 38 px, or the page title's 33 px where a long condition would not fit.
  Face nf = face::menuWord();
  if (textWidth(renderer, nf, now) > tw) nf = face::pageTitle();
  ui::textFrom(renderer, nf, tx, y + (nf.cssPx * 87) / 100, now, kInk, tw);
  char line[96];
  snprintf(line, sizeof(line), tr(STR_CF_WX_HEAD_FORMAT), w.high, w.low, w.feelsLike);
  // A size down when it does not fit whole (Large text: "feels like 4…" in 6c's first simulator run).
  Face hf = body;
  for (int step = 1; step <= 2 && textWidth(renderer, hf, line) > tw; ++step) hf = face::smaller(body, step);
  ui::textFrom(renderer, hf, tx, baseline(hf, y + 38 + 4), line, kInk, tw);
  y += std::max(kNow, 38 + 4 + lineBox(body)) + 14;

  // The next hours between two rules.
  renderer.fillRect(kX, y, pageW(), 2, true);
  y += 2;
  if (w.nextCount) {
    y += 10;
    y += wx::hours(renderer, kX, y, pageW(), w, sun);
    y += 10;
    renderer.fillRect(kX, y, pageW(), 2, true);
    y += 2;
  }

  // The five days (7b3: the forecast holds nine; the 10-day page shows them all).
  constexpr int kRowH = 42;
  constexpr int kNowDays = 5;
  for (int i = 0; i < std::min<int>(w.dayCount, kNowDays); ++i) {
    const cosmos::Weather::Day& d = w.days[i];
    const int base = baseline(body, y + (kRowH - lineBox(body)) / 2);
    ui::textFrom(renderer, strong, kX, base, wx::weekdayShort(d.weekday));
    glyph::weather(renderer, d.condition, false, ui::mx(kX + 64, 26), y + (kRowH - 26) / 2, 26);
    char hi[12];
    char lo[12];
    snprintf(hi, sizeof(hi), "%d\xC2\xB0", d.high);
    snprintf(lo, sizeof(lo), "%d\xC2\xB0", d.low);
    const int low = ui::textTo(renderer, body, kX + pageW(), base, lo);
    const int gap = 2 * textWidth(renderer, body, " ") + 2;
    const int high = ui::textTo(renderer, strong, kX + pageW() - low - gap, base, hi);
    ui::textFrom(renderer, body, kX + 64 + 26 + 10, base, cosmos::conditionWords(d.condition), kInk,
                 pageW() - 64 - 26 - 10 - low - gap - high - 10);
    renderer.fillRect(kX, y + kRowH - 1, pageW(), 1, true);
    y += kRowH;
  }
  y += 6;

  // The facts the data has, three to a row: a small label over a strong value.
  struct Fact {
    const char* label;
    char value[24];
  };
  Fact facts[6];
  int n = 0;
  if (sun.sunrise >= 0) {
    facts[n].label = tr(STR_CF_WX_SUNRISE);
    wx::clockText(sun.sunrise, false, facts[n].value, sizeof(facts[n].value));
    n++;
  }
  if (sun.sunset >= 0) {
    facts[n].label = tr(STR_CF_WX_SUNSET);
    wx::clockText(sun.sunset, false, facts[n].value, sizeof(facts[n].value));
    n++;
  }
  if (w.windSpeed >= 0) {
    facts[n].label = tr(STR_CF_WX_WIND);
    snprintf(facts[n].value, sizeof(facts[n].value), w.units == 'C' ? tr(STR_CF_WX_KMH_FORMAT) : tr(STR_CF_WX_MPH_FORMAT),
             static_cast<int>(w.windSpeed));
    n++;
  }
  if (haveAir && air.uvPeakTenths >= 0) {
    facts[n].label = tr(STR_CF_WX_UV);
    snprintf(facts[n].value, sizeof(facts[n].value), "%d", (air.uvPeakTenths + 5) / 10);
    n++;
  }
  if (w.humidity >= 0) {
    facts[n].label = tr(STR_CF_WX_HUMIDITY);
    snprintf(facts[n].value, sizeof(facts[n].value), "%d%%", static_cast<int>(w.humidity));
    n++;
  }
  if (haveAir && air.aqi >= 0) {
    facts[n].label = tr(STR_CF_WX_AIR);
    if (strlen(air.bandWords) <= 10) {
      snprintf(facts[n].value, sizeof(facts[n].value), "%s", air.bandWords);
    } else {
      snprintf(facts[n].value, sizeof(facts[n].value), tr(STR_CF_WX_AQI_FORMAT), static_cast<int>(air.aqi));
    }
    n++;
  }
  const Face lf = face::smallLabel();
  const Face vf = face::rowLabel();
  const int cellW = pageW() / 3;
  const int cellH = 8 + lineBox(lf) + 2 + lineBox(vf) + 8;
  for (int i = 0; i < n; ++i) {
    const int cx = kX + (i % 3) * cellW;
    const int cy = y + (i / 3) * cellH + 8;
    char up[96];
    upper(facts[i].label, up, sizeof(up));
    ui::textFrom(renderer, lf, cx, baseline(lf, cy), up, kInk, cellW - 6);
    ui::textFrom(renderer, vf, cx, baseline(vf, cy + lineBox(lf) + 2), facts[i].value, kInk, cellW - 6);
  }
}

// The day in one sentence, then the hours ahead, one a row.
void CfWeatherActivity::drawHourly(int y, const cosmos::Weather& w) {
  cosmos::Sun sun;
  cosmos::sun(sun);
  const Face body = face::body();
  const Face strong = face::bodyStrong();
  y = pageLabel(renderer, y, tr(STR_CF_WX_NEXT_HOURS));
  if (w.summary[0]) {
    const int step = lineBox(body) + 2;
    y += paragraph(renderer, body, kX, baseline(body, y), pageW(), step, w.summary, 2) * step + 8;
  }
  wxpages::HourRow rows[wxpages::kHourRows];
  const int n = wxpages::hourRows(w, rows, wxpages::kHourRows);
  renderer.fillRect(kX, y, pageW(), 2, true);
  y += 2;
  // The rows share what is left above the foot, 40 to 48 px each.
  const int bottom = rowsBottom();
  const int rowH = n > 0 ? std::max(40, std::min(48, (bottom - y) / n)) : 48;
  constexpr int kSymbol = 26;
  const int hourW = textWidth(renderer, strong, SETTINGS.clockFormat == 1 ? "12 pm" : "22:00") + 14;
  const int tempW = textWidth(renderer, strong, "-88\xC2\xB0");
  const int rainW = textWidth(renderer, body, "100%") + 16;
  for (int i = 0; i < n && y + rowH <= bottom + 2; ++i) {
    const wxpages::HourRow& h = rows[i];
    const int base = baseline(body, y + (rowH - lineBox(body)) / 2);
    char t[24];
    wx::hourText(h.hour, t, sizeof(t));
    ui::textFrom(renderer, strong, kX, base, t);
    glyph::weather(renderer, h.condition, wx::night(h.hour * 60, sun), ui::mx(kX + hourW, kSymbol),
                   y + (rowH - kSymbol) / 2, kSymbol);
    snprintf(t, sizeof(t), "%d\xC2\xB0", h.temperature);
    ui::textTo(renderer, strong, kX + pageW(), base, t);
    // 7b3: the words run up to what this row really has at its right (its own rain figure, or none).
    int wordsEnd = kX + pageW() - tempW - 16;
    if (h.rainChance >= 0) {
      snprintf(t, sizeof(t), "%d%%", h.rainChance);
      wordsEnd -= ui::textTo(renderer, body, kX + pageW() - tempW - 16, base, t) + 10;
    }
    (void)rainW;
    // The words; the first hour after midnight names its day before them ("Thu · Cloudy"). Where that does not fit,
    // the day alone (the symbol shows the condition).
    char words[64];
    const bool firstOfDay = h.nextDay && (i == 0 || !rows[i - 1].nextDay);
    const char* day = firstOfDay && w.dayCount > 0 ? wx::weekdayShort(w.days[0].weekday) : nullptr;
    if (day) {
      snprintf(words, sizeof(words), "%s \xC2\xB7 %s", day, cosmos::conditionWords(h.condition));
    } else {
      snprintf(words, sizeof(words), "%s", cosmos::conditionWords(h.condition));
    }
    const int wordsX = kX + hourW + kSymbol + 10;
    const int room = wordsEnd - wordsX;
    if (wxpages::wordsChoice(textWidth(renderer, body, words), day ? textWidth(renderer, body, day) : 0, room) == 1) {
      snprintf(words, sizeof(words), "%s", day);
    }
    ui::textFrom(renderer, body, wordsX, base, words, kInk, room);
    renderer.fillRect(kX, y + rowH - 1, pageW(), 1, true);
    y += rowH;
  }
}

// 7b3 (owner): Today and the nine days after, the 10-day forecast, with rows as tall as the space shared between them
// allows (64 px at most, the five-day page's). Each row's words on one line, or two where they need them: never cut
// where there is room. Where ten such rows do not fit (the text size, the panel), seven, and the title says so.
void CfWeatherActivity::drawWeek(int y, const cosmos::Weather& w) {
  cosmos::Sun sun;
  cosmos::sun(sun);
  const Face body = face::body();
  const Face dayFace = face::rowLabel();
  const Face hiFace = face::rowLabel();
  const Face loFace = face::rowValue();
  constexpr int kRows = 1 + cosmos::Weather::kDays;
  constexpr int kSymbol = 30;
  constexpr int kMaxRow = 64;
  const int available = 1 + w.dayCount;
  const int dayW = textWidth(renderer, dayFace, tr(STR_CAL_TODAY)) + 16;
  const int loW = textWidth(renderer, loFace, "-88\xC2\xB0");
  const int oneLine = std::max({40, lineBox(dayFace) + 12, lineBox(hiFace) + 12, lineBox(body) + 12});
  // Each row's words, the room they really have (up to its own high), and how they go there: on one line, or two
  // between words, at the body size, or up to three sizes down where a word alone is wider than the room (it is never
  // split between letters while a smaller size holds it).
  struct Row {
    char words[64];
    char hi[16];
    char lo[16];
    int hiW;
    int room;
    int lines;
    int step;  // face::smaller(body, step)
  };
  const auto widestWord = [this](const Face& f, const char* s) {
    char word[64];
    int widest = 0;
    while (*s) {
      while (*s == ' ') ++s;
      size_t n = 0;
      while (s[n] && s[n] != ' ' && n + 1 < sizeof(word)) {
        word[n] = s[n];
        ++n;
      }
      word[n] = '\0';
      s += n;
      while (*s && *s != ' ') ++s;  // a word longer than the buffer: the rest of it skipped
      if (n) widest = std::max(widest, textWidth(renderer, f, word));
    }
    return widest;
  };
  auto* rows = static_cast<Row*>(heap_caps_malloc(sizeof(Row) * kRows, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!rows) rows = static_cast<Row*>(malloc(sizeof(Row) * kRows));
  if (!rows) return;
  int minH[kRows];
  const int wordsX = kX + dayW + kSymbol + 12;
  for (int r = 0; r < available && r < kRows; ++r) {
    const int i = r - 1;
    const bool today = i < 0;
    Row& row = rows[r];
    const cosmos::Condition condition = today ? w.condition : w.days[i].condition;
    snprintf(row.hi, sizeof(row.hi), "%d\xC2\xB0", today ? w.high : w.days[i].high);
    snprintf(row.lo, sizeof(row.lo), "%d\xC2\xB0", today ? w.low : w.days[i].low);
    row.hiW = textWidth(renderer, hiFace, row.hi);
    // Today's words carry the day's chance of rain, the only day the forecast keeps one for.
    if (today && w.rainChance >= 0) {
      snprintf(row.words, sizeof(row.words), tr(STR_CF_WX_RAIN_FORMAT), cosmos::conditionWords(condition),
               static_cast<int>(w.rainChance));
    } else {
      snprintf(row.words, sizeof(row.words), "%s", cosmos::conditionWords(condition));
    }
    row.room = kX + pageW() - loW - 10 - row.hiW - 12 - wordsX;
    row.lines = 2;  // the last resort: two lines at the body size, cut where they must be
    row.step = 0;
    for (int step = 0; step <= 3; ++step) {
      const Face f = step ? face::smaller(body, step) : body;
      if (step && f.id == (step == 1 ? body.id : face::smaller(body, step - 1).id)) break;  // no smaller size
      if (textWidth(renderer, f, row.words) <= row.room) {
        row.lines = 1;
        row.step = step;
        break;
      }
      if (widestWord(f, row.words) <= row.room && wrapLines(renderer, f, row.words, row.room, 3) <= 2) {
        row.lines = 2;
        row.step = step;
        break;
      }
    }
    const Face wf = row.step ? face::smaller(body, row.step) : body;
    minH[r] = row.lines == 1 ? oneLine : std::max(oneLine, 2 * (lineBox(wf) + 2) + 12);
  }
  // The space under the title (pageLabel(): its line and 6 px) and its 2 px rule.
  const int space = rowsBottom() - (y + lineBox(face::smallLabel()) + 6 + 2);
  const int count = wxpages::dayRowsShown(minH, std::min(available, kRows), space);
  char title[48];
  snprintf(title, sizeof(title), tr(STR_CF_WX_DAYS_FORMAT), count);
  y = pageLabel(renderer, y, title);
  renderer.fillRect(kX, y, pageW(), 2, true);
  y += 2;
  // What is left shared between the rows, each up to kMaxRow.
  int used = 0;
  for (int r = 0; r < count; ++r) used += minH[r];
  const int extra = count > 0 ? std::max(0, std::min(kMaxRow - oneLine, (rowsBottom() - y - used) / count)) : 0;
  for (int r = 0; r < count; ++r) {
    const int i = r - 1;
    const bool today = i < 0;
    const Row& row = rows[r];
    const int rowH = minH[r] + extra;
    const cosmos::Condition condition = today ? w.condition : w.days[i].condition;
    const int base = baseline(dayFace, y + (rowH - lineBox(dayFace)) / 2);
    ui::textFrom(renderer, dayFace, kX, base, today ? tr(STR_CAL_TODAY) : wx::weekdayShort(w.days[i].weekday));
    glyph::weather(renderer, condition, today && wx::nightThen(w, sun), ui::mx(kX + dayW, kSymbol),
                   y + (rowH - kSymbol) / 2, kSymbol);
    ui::textTo(renderer, loFace, kX + pageW(), base, row.lo);
    ui::textTo(renderer, hiFace, kX + pageW() - loW - 10, base, row.hi);
    const Face wf = row.step ? face::smaller(body, row.step) : body;
    const int step = lineBox(wf) + 2;
    const int wordsH = row.lines * step - 2;
    wrapText(renderer, wf, wordsX, baseline(wf, y + (rowH - wordsH) / 2), row.room, step, row.words, row.lines, kInk,
             true);
    if (r + 1 < count) renderer.fillRect(kX, y + rowH - 1, pageW(), 1, true);
    y += rowH;
  }
  free(rows);
}

// The air, the UV index, the Sun and the Moon: each part only when the data has it.
void CfWeatherActivity::drawAirSun(int y, const cosmos::Weather& w) {
  cosmos::Sun sun;
  const bool haveSun = cosmos::sun(sun);
  cosmos::Air air;
  const bool haveAir = cosmos::air(air);
  cosmos::Moon moon;
  const bool haveMoon = cosmos::moon(moon);
  const Face body = face::body();
  Fact facts[3];
  int n = 0;
  constexpr int kSectionGap = 14;

  // Air quality: the US AQI and its two usual drivers, then the band in words.
  if (haveAir && air.aqi >= 0) {
    y = partHeading(renderer, y, tr(STR_CF_WX_AIR_QUALITY));
    facts[n].label = tr(STR_CF_WX_AQI);
    snprintf(facts[n].value, sizeof(facts[n].value), "%d", static_cast<int>(air.aqi));
    n++;
    if (air.pm25Tenths >= 0) {
      facts[n].label = tr(STR_CF_WX_PM25);
      char number[16];
      snprintf(number, sizeof(number), "%d.%d", air.pm25Tenths / 10, air.pm25Tenths % 10);
      snprintf(facts[n].value, sizeof(facts[n].value), tr(STR_CF_WX_UGM3_FORMAT), number);
      n++;
    }
    if (air.ozone >= 0) {
      facts[n].label = tr(STR_CF_WX_OZONE);
      char number[16];
      snprintf(number, sizeof(number), "%d", static_cast<int>(air.ozone));
      snprintf(facts[n].value, sizeof(facts[n].value), tr(STR_CF_WX_UGM3_FORMAT), number);
      n++;
    }
    y = factRows(renderer, y - 6, facts, n);
    if (air.bandWords[0]) {
      ui::textFrom(renderer, body, kX, baseline(body, y), air.bandWords, kInk, pageW());
      y += lineBox(body);
    }
    y += kSectionGap;
    renderer.fillRect(kX, y, pageW(), 1, true);
    y += 1 + kSectionGap;
  }

  // UV: today's peak, its band and its hour.
  if (haveAir && air.uvPeakTenths >= 0) {
    static const StrId kBands[5] = {StrId::STR_CF_WX_UV_LOW, StrId::STR_CF_WX_UV_MODERATE, StrId::STR_CF_WX_UV_HIGH,
                                    StrId::STR_CF_WX_UV_VERY_HIGH, StrId::STR_CF_WX_UV_EXTREME};
    y = partHeading(renderer, y, tr(STR_CF_WX_UV_INDEX));
    n = 0;
    facts[n].label = tr(STR_CF_WX_UV_PEAK);
    snprintf(facts[n].value, sizeof(facts[n].value), "%d", (air.uvPeakTenths + 5) / 10);
    n++;
    facts[n].label = tr(STR_CF_WX_UV_LEVEL);
    snprintf(facts[n].value, sizeof(facts[n].value), "%s", I18N.get(kBands[wxpages::uvBand(air.uvPeakTenths)]));
    n++;
    // The hour of a peak of nothing (a winter night's forecast) says nothing.
    if (air.uvPeakHour >= 0 && air.uvPeakTenths >= 5) {
      facts[n].label = tr(STR_CF_WX_UV_AT);
      wx::hourText(air.uvPeakHour, facts[n].value, sizeof(facts[n].value));
      n++;
    }
    y = factRows(renderer, y - 6, facts, n) + kSectionGap;
    renderer.fillRect(kX, y, pageW(), 1, true);
    y += 1 + kSectionGap;
  }

  // The Sun: rise, set, the length of the day.
  if (haveSun) {
    n = 0;
    if (sun.sunrise >= 0) {
      facts[n].label = tr(STR_CF_WX_SUNRISE);
      wx::clockText(sun.sunrise, true, facts[n].value, sizeof(facts[n].value));
      n++;
    }
    if (sun.sunset >= 0) {
      facts[n].label = tr(STR_CF_WX_SUNSET);
      wx::clockText(sun.sunset, true, facts[n].value, sizeof(facts[n].value));
      n++;
    }
    if (sun.dayLength >= 0) {
      facts[n].label = tr(STR_CF_WX_DAYLIGHT);
      tiles::durationText(static_cast<uint32_t>(sun.dayLength) * 60, tr(STR_CF_TILE_MIN_FORMAT),
                          tr(STR_CF_TILE_HOURS_FORMAT), facts[n].value, sizeof(facts[n].value));
      n++;
    }
    if (n > 0) {
      y = partHeading(renderer, y, tr(STR_CF_TILE_SUN));
      y = factRows(renderer, y - 6, facts, n) + kSectionGap;
      renderer.fillRect(kX, y, pageW(), 1, true);
      y += 1 + kSectionGap;
    }
  }

  // The Moon: its disc, the phase, how much is lit and the days to the next full or new moon, then both dates.
  if (haveMoon) {
    y = partHeading(renderer, y, tr(STR_CF_WX_MOON)) + 8;
    constexpr int kDisc = 64;
    const bool waxing = moon.phase == cosmos::MoonPhase::New || moon.phase == cosmos::MoonPhase::WaxingCrescent ||
                        moon.phase == cosmos::MoonPhase::FirstQuarter || moon.phase == cosmos::MoonPhase::WaxingGibbous;
    glyph::moonDisc(renderer, ui::mx(kX, kDisc), y, kDisc, moon.illumination, waxing);
    const Face nf = face::rowLabel();
    char line[96];
    snprintf(line, sizeof(line), tr(STR_CF_TILE_MOON_LIT_FORMAT), static_cast<int>(moon.illumination));
    const bool fullNext = moon.nextFull && (!moon.nextNew || moon.nextFull < moon.nextNew);
    const uint32_t nextAt = fullNext ? moon.nextFull : moon.nextNew;
    if (nextAt && moon.at) {
      const int days = daysUntil(moon.at, nextAt);
      char in[40];
      if (days <= 0) {
        snprintf(in, sizeof(in), "%s", fullNext ? tr(STR_CF_MOON_FULL_TODAY) : tr(STR_CF_MOON_NEW_TODAY));
      } else if (days == 1) {
        snprintf(in, sizeof(in), "%s", fullNext ? tr(STR_CF_MOON_FULL_TOMORROW) : tr(STR_CF_MOON_NEW_TOMORROW));
      } else {
        snprintf(in, sizeof(in), fullNext ? tr(STR_CF_MOON_FULL_IN_FORMAT) : tr(STR_CF_MOON_NEW_IN_FORMAT), days);
      }
      const size_t at = strlen(line);
      snprintf(line + at, sizeof(line) - at, " \xC2\xB7 %s", in);
    }
    const int tx = kX + kDisc + 16;
    const int tw = pageW() - kDisc - 16;
    const int block = lineBox(nf) + 2 * (lineBox(body) + 1);
    int ty = y + (kDisc - block) / 2;
    ui::textFrom(renderer, nf, tx, baseline(nf, ty), moon.name, kInk, tw);
    ty += lineBox(nf) + 1;
    ui::textFrom(renderer, body, tx, baseline(body, ty), line, kInk, tw);
    ty += lineBox(body) + 1;
    if (moon.nextFull && moon.nextNew) {
      char full[16];
      char dark[16];
      wx::dayMonth(moon.nextFull, full, sizeof(full));
      wx::dayMonth(moon.nextNew, dark, sizeof(dark));
      snprintf(line, sizeof(line), tr(STR_CF_TILE_MOON_NEXT_FORMAT), full, dark);
      ui::textFrom(renderer, body, tx, baseline(body, ty), line, kInk, tw);
    }
  }
  (void)w;
}

void CfWeatherActivity::render(RenderLock&&) {
  renderer.clearScreen();
  hits_.clear();
  ui::statusBar(renderer);
  ui::backLink(renderer, kX, kBackTop, kBackH, backLabel_ ? backLabel_ : tr(STR_CF_HOME));

  auto* w = static_cast<cosmos::Weather*>(heap_caps_malloc(sizeof(cosmos::Weather), MALLOC_CAP_SPIRAM));
  if (!w) return;
  new (w) cosmos::Weather();
  const bool have = cosmos::weather(*w);
  pages_ = wxpages::pageCount(have);
  if (page_ >= pages_) page_ = pages_ - 1;

  // The title and the Update button.
  const Face tf = face::pageTitle();
  const Face bf = face::caption();
  const char* updateLabel = updating_ ? tr(STR_CF_TILE_UPDATING) : tr(STR_CF_UPDATE);
  const int bw = textWidth(renderer, bf, updateLabel) + 32;
  int y = kBackTop + kBackH;
  const int bx = ui::mx(kX + pageW() - bw, bw);
  if (updating_) {
    renderer.fillRect(bx, y, bw, kTitleH, true);
    textWhite(renderer, bf, bx + 16, baseline(bf, y + (kTitleH - lineBox(bf)) / 2), updateLabel);
  } else {
    frame(renderer, bx, y, bw, kTitleH, 2);
    text(renderer, bf, bx + 16, baseline(bf, y + (kTitleH - lineBox(bf)) / 2), updateLabel);
    hits_.add(bx, y, bw, kTitleH, HitUpdate);
  }
  ui::textFrom(renderer, tf, kX, baseline(tf, y + (kTitleH - lineBox(tf)) / 2),
               have && w->place[0] ? w->place : tr(STR_CF_TILE_WEATHER), kInk, pageW() - bw - 12);
  y += kTitleH + 12;

  const Face sf = face::tiny();
  const Face body = face::body();
  char updated[96] = {};
  if (!have) {
    // Nothing to show: say whether a city is missing or only the data.
    const Face cf = face::cardTitle();
    const bool configured = cosmos::configured(cosmos::Kind::Weather);
    ui::textFrom(renderer, cf, kX, baseline(cf, y), configured ? tr(STR_CF_TILE_NO_DATA) : tr(STR_CF_TILE_NOT_YET),
                 kInk, pageW());
    y += lineBox(cf) + 4;
    if (!configured) paragraph(renderer, body, kX, baseline(body, y), pageW(), lineBox(body) + 2, tr(STR_CF_WX_NO_CITY), 3);
  } else {
    switch (static_cast<wxpages::Page>(page_)) {
      case wxpages::Page::Hourly:
        drawHourly(y, *w);
        break;
      case wxpages::Page::Week:
        drawWeek(y, *w);
        break;
      case wxpages::Page::AirSun:
        drawAirSun(y, *w);
        break;
      case wxpages::Page::Now:
      case wxpages::Page::Count:
        drawNow(y, *w);
        break;
    }
    char t[16];
    wx::timeOfDay(w->asOf, w->utcOffset, t, sizeof(t));
    if (t[0]) snprintf(updated, sizeof(updated), tr(STR_CF_UPDATED_FORMAT), t);
  }
  // The foot: when it was fetched, and why the last Update did not bring everything; at the right a dot a page.
  const int footTop = ui::screenH() - 14 - lineBox(sf);
  int dotsW = 0;
  if (pages_ > 1) {
    constexpr int kDot = 4;   // radius
    constexpr int kStep = 16;
    dotsW = (pages_ - 1) * kStep + 2 * kDot;
    const int cy = footTop + lineBox(sf) / 2;
    // Right to left the dots move to the left end; their order stays, as the page swipes do.
    const int dotsX = ui::mx(kX + pageW() - dotsW, dotsW);
    for (int i = 0; i < pages_; ++i) {
      const int cx = dotsX + kDot + i * kStep;
      disc(renderer, cx, cy, kDot, true);
      if (i != page_) disc(renderer, cx, cy, kDot - 2, false);
    }
    hits_.add(dotsX - 12, footTop - 14, dotsW + 24, lineBox(sf) + 28, HitDots);
    dotsW += 16;
  }
  if (note_[0]) {
    const size_t at = strlen(updated);
    snprintf(updated + at, sizeof(updated) - at, at ? " \xC2\xB7 %s" : "%s", note_);
  }
  if (updated[0]) ui::textFrom(renderer, sf, kX, baseline(sf, footTop), updated, kInk, pageW() - dotsW);
  w->~Weather();
  free(w);
  focus_.ring(renderer, hits_);  // keys alone: the ring on Update (none on a touch reader)
  renderer.displayBuffer(cleanNext_ ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
  cleanNext_ = false;
}

}  // namespace cf::home

#endif  // CROSSFADE_AUDIO
