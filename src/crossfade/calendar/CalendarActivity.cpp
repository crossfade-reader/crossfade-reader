#include "CalendarActivity.h"

#if CROSSFADE_AUDIO

#include <Arduino.h>
#include <CalTime.h>
#include <GfxRenderer.h>
#include <I18n.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <new>

#include "CalendarPages.h"
#include "CalendarStore.h"
#include "network/LeaveAfterUpdate.h"
#include "CalendarUi.h"
#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "crossfade/ui/CfDates.h"
#include "util/ButtonNavigator.h"

namespace cf::calendar {

namespace {

constexpr const char* kDot = " \xC2\xB7 ";
constexpr int kTimeColumn = 104;  // the time's column; titles start after it
constexpr int kTagGap = 10;
constexpr int kTagMax = 132;      // a calendar's name is cut here so the title keeps its room
constexpr int kRowPad = 9;
constexpr int kFooterPadBottom = 14;
constexpr int kFooterPadTop = 8;

const char* monthName(const int month) {
  static const StrId kIds[12] = {StrId::STR_CAL_MONTH_1,  StrId::STR_CAL_MONTH_2,  StrId::STR_CAL_MONTH_3,
                                 StrId::STR_CAL_MONTH_4,  StrId::STR_CAL_MONTH_5,  StrId::STR_CAL_MONTH_6,
                                 StrId::STR_CAL_MONTH_7,  StrId::STR_CAL_MONTH_8,  StrId::STR_CAL_MONTH_9,
                                 StrId::STR_CAL_MONTH_10, StrId::STR_CAL_MONTH_11, StrId::STR_CAL_MONTH_12};
  return month >= 1 && month <= 12 ? I18N.get(kIds[month - 1]) : "";
}

const char* dayName(const int weekday) {
  static const StrId kIds[7] = {StrId::STR_CAL_DAY_1, StrId::STR_CAL_DAY_2, StrId::STR_CAL_DAY_3, StrId::STR_CAL_DAY_4,
                                StrId::STR_CAL_DAY_5, StrId::STR_CAL_DAY_6, StrId::STR_CAL_DAY_7};
  return weekday >= 0 && weekday <= 6 ? I18N.get(kIds[weekday]) : "";
}

int32_t dayNumber(const DateTime& d) { return cal::daysFromCivil(d.year, d.month, d.day); }

}  // namespace

// --- Layout -----------------------------------------------------------------------------------------------------

int CalendarActivity::headingHeight() const { return 16 + lineBox(draw::smallCaps()) + 4 + 2; }

int CalendarActivity::eventHeight(const Event& event) const {
  int h = kRowPad + lineBox(face::bodyStrong()) + kRowPad + 1;
  if (event.location[0]) h += 1 + lineBox(face::tiny());
  return std::max(h, 44);
}

int CalendarActivity::agendaTop() const {
  // Under the title row (ends at 120): 12 px, then the strip: a 2 px frame around 6 + weekday + number + 6.
  return 120 + 12 + 2 + 6 + lineBox(draw::smallCaps()) + lineBox(face::rowLabel()) + 6 + 2;
}

int CalendarActivity::agendaBottom() const {
  return ui::screenH() - kFooterPadBottom - lineBox(face::tiny()) - kFooterPadTop;
}

void CalendarActivity::rebuild() {
  // Main task. The render task reads rows_ and pages_: swapped in under the render lock.
  std::vector<Row> rows;
  std::vector<uint16_t> pages;
  DateTime now;
  const bool haveToday = today(now);
  const int days = windowDays();
  if (haveToday) {
    rows.reserve(64);
    for (int day = 0; day <= days && rows.size() < 900; ++day) {
      const int n = eventsOn(day, dayEvents_, kDayMax);
      if (n == 0) continue;
      rows.push_back(Row{static_cast<int8_t>(day), -1, static_cast<uint8_t>(headingHeight())});
      for (int i = 0; i < n; ++i) {
        rows.push_back(
            Row{static_cast<int8_t>(day), static_cast<int8_t>(i), static_cast<uint8_t>(eventHeight(dayEvents_[i]))});
      }
    }
  }
  // Pages: a heading is never left alone at the foot of a page, a day that runs on gets its heading again, and the
  // day the strip was tapped on starts a page.
  const int room = agendaBottom() - agendaTop();
  int y = 0;
  for (size_t i = 0; i < rows.size(); ++i) {
    const Row& row = rows[i];
    if (row.index < 0) {
      const int need = row.height + (i + 1 < rows.size() ? rows[i + 1].height : 0);
      if (pages.empty() || y + need > room || row.day == anchorDay_) {
        pages.push_back(static_cast<uint16_t>(i));
        y = 0;
      }
      y += row.height;
    } else {
      if (y + row.height > room) {
        pages.push_back(static_cast<uint16_t>(i));
        y = headingHeight();
      }
      y += row.height;
    }
  }
  int page = 0;
  if (anchorDay_ >= 0) {
    for (size_t p = 0; p < pages.size(); ++p) {
      if (rows[pages[p]].day <= anchorDay_) page = static_cast<int>(p);
    }
  }
  {
    RenderLock lock(*this);
    rows_.swap(rows);
    pages_.swap(pages);
    if (anchorDay_ >= 0) {
      page_ = page;
    } else {
      page_ = std::max(0, std::min(page_, static_cast<int>(pages_.size()) - 1));
    }
    haveToday_ = haveToday;
    today_ = now;
    version_ = version();
    todayKey_ = haveToday ? dayNumber(now) : 0;
  }
}

void CalendarActivity::jumpTo(const int dayOffset) {
  if (dayOffset < 0) return;
  // The tapped day, or the next one that has events.
  int target = -1;
  for (const Row& row : rows_) {
    if (row.index < 0 && row.day >= dayOffset) {
      target = row.day;
      break;
    }
  }
  if (target < 0) return;
  anchorDay_ = target;
  rebuild();
  requestUpdate();
}

void CalendarActivity::update() {
  UpdateHandler handler = updateHandler();
#ifdef SIMULATOR
  // The simulator has no Wi-Fi owner to set a handler: fetchAll() reads its feeds from the card there
  // (CalendarFetch.cpp), so Update can be tried.
  if (!handler) handler = [] { fetchAll(); };
#endif
  if (!handler || updating_) return;
  {
    RenderLock lock(*this);
    updating_ = true;
  }
  requestUpdateAndWait();  // "Updating…" on the panel before the main task is held
  // 7b2: the calendars only (the handler asks for them alone); Back or Home while it runs ends it and leaves the page.
  handler();
  if (leaveAfterUpdate(*this)) return;
  {
    RenderLock lock(*this);
    updating_ = false;
  }
  rebuild();
  requestUpdate();
}

// --- Activity ---------------------------------------------------------------------------------------------------

void CalendarActivity::onEnter() {
  Activity::onEnter();
  load();
  reloadSubscriptions();
  page_ = 0;
  anchorDay_ = -1;
  rebuild();
  if (startDay_ > 0) jumpTo(startDay_);
  if (ui::focusShown()) {
    RenderLock lock(*this);
    focus_.focusOn(HitDay, keys::startDay(startDay_, today_.weekday));  // keys alone: the ring on today
  }
  requestUpdate();
}

void CalendarActivity::loop() {
  if (updateOnOpen_) {
    updateOnOpen_ = false;
    {
      RenderLock lock(*this);
      updating_ = false;  // update() sets it again (it does nothing while it is set)
    }
    update();
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    finish();
    return;
  }
  // New events, a setting changed, or midnight passed.
  DateTime now;
  const bool haveToday = today(now);
  if (version() != version_ || haveToday != haveToday_ || (haveToday && dayNumber(now) != todayKey_)) {
    if (haveToday && haveToday_ && dayNumber(now) != todayKey_) anchorDay_ = -1;
    rebuild();
    requestUpdate();
    return;
  }
  // 8a: a reader with keys alone works the page with them; the swipes, page buttons and taps below are the touch
  // readers'.
  if (ui::focusShown()) {
    keyPass();
    return;
  }

  int page = page_;
  const int last = std::max(0, static_cast<int>(pages_.size()) - 1);
  const auto swipe = mappedInput.wasSwipe();
  if (swipe == MappedInputManager::SwipeDir::Up) page = std::min(page + 1, last);
  if (swipe == MappedInputManager::SwipeDir::Down) page = std::max(page - 1, 0);
  ButtonNavigator::onNextPress([&] { page = std::min(page + 1, last); });
  ButtonNavigator::onPreviousPress([&] { page = std::max(page - 1, 0); });
  if (page != page_) {
    {
      RenderLock lock(*this);
      page_ = page;
    }
    requestUpdate();
    return;
  }

  int tx = 0;
  int ty = 0;
  if (!mappedInput.wasScreenTapped(tx, ty)) return;
  ui::Hit hit{};
  bool found = false;
  {
    RenderLock lock(*this);
    if (const ui::Hit* h = hits_.find(tx, ty)) {
      hit = *h;
      found = true;
    }
  }
  if (!found) return;
  haptic_feedback::touchAction();
  if (hit.id == HitUpdate) {
    update();
  } else if (hit.id == HitDay) {
    jumpTo(hit.value);
  }
}

// --- 8a: the keys (a reader without a touchscreen; CalendarKeys.h) ---------------------------------------------

void CalendarActivity::keyPass() {
  using Key = ui::FocusKey::Kind;
  const ui::FocusKey key = keyIn_.poll(mappedInput, millis());
  switch (key.kind) {
    case Key::Up:
    case Key::Down: {
      // The ring one stop on (a fast refresh, as every frame of this page).
      {
        RenderLock lock(*this);
        const int from = focus_.find(hits_, keys::skip);
        if (from < 0) {
          if (focus_.settle(hits_, keys::skip) < 0) return;  // nothing ringed yet: the first target is the move
        } else {
          const int to = keys::walk(hits_, from, key.kind == Key::Down, key.repeat, rtl());
          if (to < 0 || to == from) return;
          focus_.focusOn(hits_.at(to).id, hits_.at(to).value);
          focus_.settle(hits_, keys::skip);
        }
      }
      requestUpdate();
      return;
    }
    case Key::Left:
    case Key::Right: {
      // The agenda's page, as a swipe turns it; a press at the last goes round to the first, a held key stops there.
      {
        RenderLock lock(*this);
        const int next = ui::focusStep(page_, static_cast<int>(pages_.size()),
                                       ui::sideStep(key.kind == Key::Right, rtl()), !key.repeat);
        if (next < 0 || next == page_) return;
        page_ = next;
      }
      requestUpdate();
      return;
    }
    case Key::Confirm: {
      ui::Hit hit{};
      {
        RenderLock lock(*this);
        const int at = focus_.find(hits_, keys::skip);
        if (at < 0) return;
        hit = hits_.at(at);
      }
      if (hit.id == HitUpdate) {
        update();
      } else if (hit.id == HitDay) {
        jumpTo(hit.value);
      }
      return;
    }
    default:
      return;  // Back: loop()
  }
}

// The ring: Update's as a button's (CfFocus.h ringOn()). A day's: the strip's days touch and their names nearly fill
// them (Arabic), so its sides stand on the cell's edges, a px either side, in the gap between two names; its top and
// foot 1 px off the strip's frame, outside it. Today's black cell gets a line of paper 2 px inside it as well (a dark
// key's, CfFocus.h keyRing()).
void CalendarActivity::drawRing() {
  if (!ui::focusShown()) return;
  const int at = focus_.settle(hits_, keys::skip);
  if (at < 0) return;
  const ui::Hit& h = hits_.at(at);
  if (h.id != HitDay) {
    ui::ringOn(renderer, h);
    return;
  }
  ui::focusRing(renderer, h.x - 1, h.y - 1 - ui::kFocusLine, h.w + 3, h.h + 2 * (1 + ui::kFocusLine));
  if (h.value != 0) return;
  // Today's cell is black from 2 px under the strip's top to 2 px over its foot (drawStrip()).
  constexpr int kIn = 2;
  constexpr int kT = 2;
  const int x = h.x + kIn;
  const int y = h.y + 2 + kIn;
  const int w = h.w - 2 * kIn;
  const int hh = h.h - 4 - 2 * kIn;
  renderer.fillRect(x, y, w, kT, false);
  renderer.fillRect(x, y + hh - kT, w, kT, false);
  renderer.fillRect(x, y, kT, hh, false);
  renderer.fillRect(x + w - kT, y, kT, hh, false);
}

// --- Drawing ----------------------------------------------------------------------------------------------------

int CalendarActivity::drawStrip(const int y) {
  const GfxRenderer& r = renderer;
  const Face lf = draw::smallCaps();
  const Face nf = face::rowLabel();
  const int inner = 6 + lineBox(lf) + lineBox(nf) + 6;
  const int h = inner + 4;
  frame(r, draw::kLeft, y, draw::width(), h, 2);
  const int x0 = draw::kLeft + 2;
  const int w = draw::width() - 4;
  const int32_t todayDay = dayNumber(today_);
  const int32_t monday = todayDay - today_.weekday;
  for (int i = 0; i < 7; ++i) {
    const int sx = x0 + w * i / 7;
    const int ex = x0 + w * (i + 1) / 7;
    int year, month, dom;
    cal::civilFromDays(monday + i, year, month, dom);
    char label[96];
    upper(dayName(i), label, sizeof(label));
    char number[8];
    snprintf(number, sizeof(number), "%d", dom);
    const int labelBase = baseline(lf, y + 2 + 6);
    const int numberBase = baseline(nf, y + 2 + 6 + lineBox(lf));
    const int cx = (sx + ex) / 2;
    if (i == today_.weekday) {
      r.fillRect(sx, y + 2, ex - sx, inner, true);
      textWhite(r, lf, cx - textWidth(r, lf, label) / 2, labelBase, label);
      textWhite(r, nf, cx - textWidth(r, nf, number) / 2, numberBase, number);
    } else {
      textCenter(r, lf, cx, labelBase, label);
      textCenter(r, nf, cx, numberBase, number);
    }
    hits_.add(sx, y, ex - sx, h, HitDay, i - today_.weekday);
  }
  return y + h;
}

void CalendarActivity::drawHeading(const int y, const int dayOffset) {
  const GfxRenderer& r = renderer;
  const Face f = draw::smallCaps();
  int year, month, dom;
  const int32_t day = dayNumber(today_) + dayOffset;
  cal::civilFromDays(day, year, month, dom);
  char date[32];
  if (month != today_.month || year != today_.year) {
    char dm[24];
    cf::dates::dayMonth(dom, month - 1, dm, sizeof(dm), true);  // "2 Jan" ("2.1." and so on)
    snprintf(date, sizeof(date), "%s %s", dayName(cal::weekdayOf(day)), dm);
  } else {
    snprintf(date, sizeof(date), "%s %d", dayName(cal::weekdayOf(day)), dom);
  }
  char line[64];
  if (dayOffset == 0) {
    snprintf(line, sizeof(line), "%s%s%s", tr(STR_CAL_TODAY), kDot, date);
  } else if (dayOffset == 1) {
    snprintf(line, sizeof(line), "%s%s%s", tr(STR_CAL_TOMORROW), kDot, date);
  } else {
    snprintf(line, sizeof(line), "%s", date);
  }
  char caps[96];
  draw::caps(line, caps, sizeof(caps));
  ui::textFrom(r, f, draw::kLeft, baseline(f, y + 16), caps, kInk, draw::width());
  draw::rule(r, y + 16 + lineBox(f) + 4, 2);
}

void CalendarActivity::drawEvent(const int y, const int height, const Event& event) {
  const GfxRenderer& r = renderer;
  const Face timeFace = face::body();
  const Face titleFace = face::bodyStrong();
  const Face placeFace = face::tiny();
  const Face tagFace = draw::smallCaps();
  const int base = baseline(titleFace, y + kRowPad);

  char time[24];
  if (event.wholeDay) {
    snprintf(time, sizeof(time), "%s", tr(STR_CAL_ALL_DAY));
  } else if (event.part == Part::Last) {
    char end[16];
    store::formatTime(event.end.hour, event.end.minute, end, sizeof(end));
    snprintf(time, sizeof(time), tr(STR_CAL_UNTIL), end);
  } else {
    store::formatTime(event.start.hour, event.start.minute, time, sizeof(time));
  }
  // "to 10:30 am" is wider than the column at this size: one size down then.
  const bool narrow = textWidth(r, timeFace, time) > kTimeColumn - 6;
  ui::textFrom(r, narrow ? placeFace : timeFace, draw::kLeft, base, time, kInk, kTimeColumn - 4);

  char tag[56];
  draw::caps(event.calendar, tag, sizeof(tag));
  const int tagW = std::min(textWidth(r, tagFace, tag), kTagMax);
  ui::textTo(r, tagFace, draw::right(), base, tag, kInk, kTagMax);

  const int titleX = draw::kLeft + kTimeColumn;
  const int titleW = draw::right() - tagW - kTagGap - titleX;
  ui::textFrom(r, titleFace, titleX, base, event.title, kInk, titleW);
  if (event.location[0]) {
    ui::textFrom(r, placeFace, titleX, baseline(placeFace, y + kRowPad + lineBox(titleFace) + 1), event.location, kInk,
                 titleW);
  }
  draw::rule(r, y + height - 1);
}

void CalendarActivity::drawFooter() {
  const GfxRenderer& r = renderer;
  const Face f = face::tiny();
  const int base = baseline(f, ui::screenH() - kFooterPadBottom - lineBox(f));
  int rightW = 0;
  if (pages_.size() > 1) {
    char pages[16];
    snprintf(pages, sizeof(pages), tr(STR_CAL_PAGE_OF), page_ + 1, static_cast<int>(pages_.size()));
    rightW = ui::textTo(r, f, draw::right(), base, pages) + 16;
  }
  char line[160];
  if (updating_ || fetching()) {
    snprintf(line, sizeof(line), "%s", tr(STR_CAL_UPDATING));
  } else {
    const char* time = lastUpdateTimeText();
    if (!*time) {
      snprintf(line, sizeof(line), "%s", configured() ? tr(STR_CAL_NOT_UPDATED_YET) : "");
    } else {
      snprintf(line, sizeof(line), tr(STR_CAL_UPDATED), updatedToday() ? time : lastUpdateText());
    }
    const char* result = resultText();
    if (*result) {
      const size_t used = strlen(line);
      snprintf(line + used, sizeof(line) - used, "%s%s", used ? kDot : "", result);
    }
  }
  ui::textFrom(r, f, draw::kLeft, base, line, kInk, draw::width() - rightW);
}

void CalendarActivity::render(RenderLock&&) {
  const GfxRenderer& r = renderer;
  renderer.clearScreen();
  hits_.clear();
  ui::statusBar(renderer);
  const bool isSetUp = configured();
  const char* title = haveToday_ ? monthName(today_.month) : tr(STR_CAL_CALENDARS);
  int y = draw::header(r, backLabel_.c_str(), title, isSetUp ? tr(STR_CAL_UPDATE) : nullptr, updating_, &hits_, HitUpdate);
  if (haveToday_) y = drawStrip(y + 12);

  const Face messageFace = face::body();
  const int messageTop = y + 24;
  if (!isSetUp) {
    paragraph(r, messageFace, draw::kLeft, baseline(messageFace, messageTop), draw::width(), lineBox(messageFace) + 4,
              tr(STR_CAL_NO_FILE), 8);
  } else if (!haveToday_) {
    ui::textFrom(r, messageFace, draw::kLeft, baseline(messageFace, messageTop), tr(STR_CAL_NO_CLOCK), kInk,
                 draw::width());
  } else if (rows_.empty()) {
    char line[64];
    snprintf(line, sizeof(line), tr(STR_CAL_NO_EVENTS), windowDays());
    ui::textFrom(r, messageFace, draw::kLeft, baseline(messageFace, messageTop), line, kInk, draw::width());
  } else if (page_ < static_cast<int>(pages_.size())) {
    const size_t first = pages_[page_];
    const size_t end = page_ + 1 < static_cast<int>(pages_.size()) ? pages_[page_ + 1] : rows_.size();
    const int bottom = agendaBottom();
    int loadedDay = -1;
    int loaded = 0;
    for (size_t i = first; i < end; ++i) {
      const Row& row = rows_[i];
      if (row.index < 0 || i == first) {
        // A day's heading; also at the top of a page that starts inside a day.
        const int hh = headingHeight();
        if (y + hh > bottom) break;
        drawHeading(y, row.day);
        y += hh;
        if (row.index < 0) continue;
      }
      if (row.day != loadedDay) {
        loaded = eventsOn(row.day, dayEvents_, kDayMax);
        loadedDay = row.day;
      }
      if (row.index >= loaded) continue;  // the events changed since the layout: the next loop lays out again
      const int h = eventHeight(dayEvents_[row.index]);
      if (y + h > bottom) break;
      drawEvent(y, h, dayEvents_[row.index]);
      y += h;
    }
  }
  drawFooter();
  drawRing();  // keys alone (none on a touch reader)
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

// --- CalendarPages.h --------------------------------------------------------------------------------------------

namespace {
UpdateHandler g_updateHandler = nullptr;
}

void setUpdateHandler(const UpdateHandler handler) { g_updateHandler = handler; }
UpdateHandler updateHandler() { return g_updateHandler; }

std::unique_ptr<Activity> makeCalendarPage(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                           const char* backLabel, const int startDay, const bool updateOnOpen) {
  return std::unique_ptr<Activity>(new (std::nothrow) CalendarActivity(
      renderer, mappedInput, backLabel ? backLabel : tr(STR_CF_HOME), startDay, updateOnOpen));
}

}  // namespace cf::calendar

#endif  // CROSSFADE_AUDIO
