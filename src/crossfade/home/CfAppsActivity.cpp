#include "CfAppsActivity.h"

#if CROSSFADE_AUDIO

#include <GfxRenderer.h>

#include "network/NetSession.h"
#include <HalClock.h>
#include <I18n.h>
#include <Memory.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>

#include "CfHoroscopeActivity.h"
#include "CfTilePlans.h"
#include "CfTiles.h"
#include "CfWeatherActivity.h"
#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "activities/ActivityResult.h"
#include "apps/AppRegistry.h"
#include "apps/AppWidgets.h"
#include "apps/AudioApps.h"
#include "crossfade/calendar/CalendarData.h"
#include "crossfade/calendar/CalendarPages.h"
#include "crossfade/calendar/CalendarStore.h"
#include "crossfade/cosmos/CosmosData.h"
#include "crossfade/cosmos/CosmosSettingsActivity.h"
#include "crossfade/cosmos/TransitPages.h"

namespace cf::home {

namespace {

constexpr int kValueGap = 12;

template <typename T>
T* psram() {
  auto* p = static_cast<T*>(heap_caps_malloc(sizeof(T), MALLOC_CAP_SPIRAM));
  if (p) new (p) T();
  return p;
}

}  // namespace

void CfAppsActivity::build() {
  count_ = 0;
  for (int p = 0; p < PageCount; ++p) {
    Item& item = items_[count_++];
    item = Item{};
    item.page = static_cast<Page>(p);
  }
  // The registry's apps, then its games.
  for (const bool games : {false, true}) {
    for (size_t i = 0; i < apps::appCount() && count_ < kMaxItems; ++i) {
      const apps::AppEntry& entry = apps::appEntries()[i];
      if (apps::isAudioApp(entry) || apps::isGame(entry) != games) continue;
      Item& item = items_[count_++];
      item = Item{};
      item.app = &entry;
      item.game = games;
    }
  }
}

// What each row has to say now, from what is saved on the device (nothing is fetched here).
void CfAppsActivity::readValues() {
  for (int i = 0; i < count_; ++i) {
    Item& item = items_[i];
    item.value[0] = '\0';
    item.tail[0] = '\0';
    if (item.app) {
      const auto* entry = static_cast<const apps::AppEntry*>(item.app);
      if (strcmp(entry->id, "todo") == 0) {
        const int open = apps::widgets::todoOpenCount();
        if (open > 0) snprintf(item.value, sizeof(item.value), tr(STR_CF_APPS_TODO_LEFT_FORMAT), open);
      }
      continue;
    }
    switch (item.page) {
      case Weather:
        if (auto* w = psram<cosmos::Weather>()) {
          if (cosmos::weather(*w)) snprintf(item.value, sizeof(item.value), "%d\xC2\xB0 %s", w->temperature, w->words);
          free(w);
        }
        break;
      case Calendar:
        if (auto* ev = psram<calendar::Event>()) {
          calendar::DateTime today;
          if (calendar::next(*ev) && calendar::today(today)) {
            snprintf(item.value, sizeof(item.value), "%s", ev->title);
            // Today's: its time. A later day's: the day.
            const bool sameDay = ev->start.day == today.day && ev->start.month == today.month;
            if (!sameDay) {
              static const StrId kDays[7] = {StrId::STR_CAL_DAY_1, StrId::STR_CAL_DAY_2, StrId::STR_CAL_DAY_3,
                                             StrId::STR_CAL_DAY_4, StrId::STR_CAL_DAY_5, StrId::STR_CAL_DAY_6,
                                             StrId::STR_CAL_DAY_7};
              snprintf(item.tail, sizeof(item.tail), "%s", I18N.get(kDays[ev->start.weekday % 7]));
            } else if (!ev->allDay) {
              calendar::store::formatTime(ev->start.hour, ev->start.minute, item.tail, sizeof(item.tail));
            }
          }
          free(ev);
        }
        break;
      case Horoscope:
        // The sign today's reading names (nothing when it is not set up or not fetched).
        if (auto* rd = psram<cosmos::Reading>()) {
          if (cosmos::configured(cosmos::Kind::Reading) && cosmos::reading(*rd) && rd->sign <= 11) {
            snprintf(item.value, sizeof(item.value), "%s", cosmos::signName(rd->sign));
          }
          free(rd);
        }
        break;
      case Transit:
        // The first stop's next arrival, as its Small tile says it: "A · 8 min".
        if (auto* a = psram<cosmos::Arrivals>()) {
          if (cosmos::stopConfigured(0) && cosmos::stop(0, *a) && a->fetched) {
            const uint32_t now = halClock.isAvailable() ? static_cast<uint32_t>(time(nullptr)) : a->serverTime;
            tiles::Upcoming up;
            tiles::upcoming(a->times, a->count, now, 1, up);
            if (up.state == tiles::ArrivalState::Live) {
              char line[16];
              tiles::lineName(a->line, a->routes[up.index[0]], line, sizeof(line));
              char next[24];
              if (up.minutes[0] <= 0) {
                snprintf(next, sizeof(next), "%s", tr(STR_CF_TILE_NOW));
              } else {
                snprintf(next, sizeof(next), tr(STR_CF_TILE_MIN_FORMAT), static_cast<int>(up.minutes[0]));
              }
              tiles::joinParts(line, next, "", item.value, sizeof(item.value));
            }
          }
          free(a);
        }
        break;
      case PageCount:
        break;
    }
  }
}

int CfAppsActivity::rowHeight() const {
  // Tall enough for the row's text at the chosen size, and 20 px of air (as the Settings pages).
  return std::max(48, lineBox(face::rowLabel()) + 20);
}

int CfAppsActivity::labelHeight() const { return 18 + lineBox(face::label()) + 2; }

int CfAppsActivity::screens(const int top, int* first) const {
  const int h = rowHeight();
  // One screen where everything fits down to the screen's edge; else every screen ends over the footer.
  int need = count_ * h;
  for (int i = 0; i < count_; ++i) {
    if (items_[i].game && (i == 0 || !items_[i - 1].game)) need += labelHeight();
  }
  first[0] = 0;
  if (top + need <= renderer.getScreenHeight() - 8) return 1;
  const int bottom = ui::footerTop() - 4;
  int n = 1;
  int y = top;
  for (int i = 0; i < count_; ++i) {
    const bool startsGames = items_[i].game && (i == 0 || !items_[i - 1].game);
    int rowNeed = h + (startsGames ? labelHeight() : 0);
    if (y + rowNeed > bottom && first[n - 1] != i && n < kMaxScreens) {
      // A screen that carries on with the games says so again.
      first[n++] = i;
      y = top;
      rowNeed = h + (items_[i].game ? labelHeight() : 0);
    }
    y += rowNeed;
  }
  return n;
}

void CfAppsActivity::onEnter() {
  Activity::onEnter();
  cosmos::load();
  cosmos::updateLocal();
  calendar::load();
  {
    RenderLock lock(*this);
    build();
    readValues();
  }
  requestUpdate();
}

void CfAppsActivity::open(const int index) {
  if (index < 0 || index >= count_) return;
  const Item& item = items_[index];
  if (item.app) {
    apps::audio_apps::openOver(*this, static_cast<const apps::AppEntry*>(item.app)->id);
    return;
  }
  openPage(item.page, false);
}

// update: the page runs its Update by itself as it opens (a Wi-Fi session's jobs, after its restart).
void CfAppsActivity::openPage(const Page which, const bool update) {
  std::unique_ptr<Activity> page;
  const char* back = tr(STR_CF_APPS);
  // A session started on the page comes back through this list (network/NetSession.h).
  net::pageFromApps(true);
  switch (which) {
    case Weather:
      if (auto weather = makeUniqueNoThrow<CfWeatherActivity>(renderer, mappedInput, back)) {
        if (update) weather->updateOnOpen();
        page = std::move(weather);
      }
      break;
    case Calendar:
      page = calendar::makeCalendarPage(renderer, mappedInput, back, 0, update);
      break;
    case Horoscope:
      if (auto horoscope = makeUniqueNoThrow<CfHoroscopeActivity>(renderer, mappedInput, back)) {
        if (update) horoscope->updateOnOpen();
        page = std::move(horoscope);
      }
      break;
    case Transit:
      page = cosmos::makeTransitPage(renderer, mappedInput, back, update);
      break;
    case PageCount:
      break;
  }
  if (!page) return;
  startActivityForResult(std::move(page), [this](const ActivityResult&) {
    // An Update there may have brought new data.
    {
      RenderLock lock(*this);
      readValues();
    }
    requestUpdate();
  });
}

void CfAppsActivity::loop() {
  if (const uint8_t boot = bootPage_.exchange(0)) {
    switch (static_cast<net::Screen>(boot)) {
      case net::Screen::Weather:
        openPage(Weather, bootUpdate_);
        break;
      case net::Screen::Calendar:
        openPage(Calendar, bootUpdate_);
        break;
      case net::Screen::Horoscope:
        openPage(Horoscope, bootUpdate_);
        break;
      case net::Screen::Transit:
        openPage(Transit, bootUpdate_);
        break;
      default:
        requestUpdate();
        break;
    }
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    finish();
    return;
  }
  // The keys (8a): a row at a time, the screens turned at their ends; Confirm opens the ringed row.
  const ui::FocusPass key = focus_.pass(mappedInput, hits_, true, &screen_, &screenCount_);
  if (key.kind == ui::FocusPass::Kind::Moved) {
    requestUpdate();
    return;
  }
  if (key.kind == ui::FocusPass::Kind::Tap) {
    if (key.hit.id == HitRow) open(key.hit.value);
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
  if (hit.id == HitNext) {
    {
      RenderLock lock(*this);
      screen_ = hit.value;
    }
    requestUpdate();
  } else if (hit.id == HitRow) {
    open(hit.value);
  }
}

void CfAppsActivity::render(RenderLock&&) {
  if (bootPage_.load()) return;  // its page comes first: the panel keeps what it shows
  renderer.clearScreen();
  hits_.clear();
  ui::statusBar(renderer);
  const int top = ui::pageHeader(renderer, ui::kBackTop, tr(STR_CF_MORE), tr(STR_CF_APPS)) + 10;
  int first[kMaxScreens];
  const int n = screens(top, first);
  if (screen_ >= n) screen_ = 0;
  screenCount_ = n;
  const int end = screen_ + 1 < n ? first[screen_ + 1] : count_;
  const int h = rowHeight();
  const int left = ui::kSide;
  const int right = renderer.getScreenWidth() - ui::kSide;
  const Face lf = face::rowLabel();
  const Face vf = face::rowValue();
  int y = top;
  for (int i = first[screen_]; i < end; ++i) {
    const Item& item = items_[i];
    if (item.game && (i == first[screen_] || !items_[i - 1].game)) y = ui::sectionLabel(renderer, y, 18, 2, tr(STR_CF_APPS_GAMES_LABEL));
    const char* name = "";
    if (item.app) {
      name = I18N.get(static_cast<const apps::AppEntry*>(item.app)->name);
    } else {
      static const StrId kNames[PageCount] = {StrId::STR_CF_TILE_WEATHER, StrId::STR_CF_CALENDAR, StrId::STR_CF_TILE_SIGN,
                                              StrId::STR_CF_TILE_STOP1};
      name = I18N.get(kNames[item.page]);
    }
    const int nameW =
        ui::textFrom(renderer, lf, left, baseline(lf, y + (h - lineBox(lf)) / 2), name, kInk, (right - left) * 2 / 3);
    // The value at the right, in what the name leaves: its tail whole, the rest cut where it must be.
    const int room = right - left - nameW - kValueGap;
    const int base = baseline(vf, y + (h - lineBox(vf)) / 2);
    int tailW = 0;
    if (item.tail[0] && textWidth(renderer, vf, item.tail) < room) {
      tailW = ui::textTo(renderer, vf, right, base, item.tail, kGrey) + textWidth(renderer, vf, " ");
    }
    if (item.value[0] && room - tailW > 0)
      ui::textTo(renderer, vf, right - tailW, base, item.value, kGrey, room - tailW);
    // The last row of a group has no rule under it.
    const bool lastOfGroup = i + 1 == end || items_[i + 1].game != item.game;
    if (!lastOfGroup) hairline(renderer, left, y + h - 1, right - left);
    hits_.add(left, y, right - left, h, HitRow, i);
    y += h;
  }
  if (n > 1) {
    const int next = (screen_ + 1) % n;
    ui::pageFooter(renderer, screen_, n, next ? tr(STR_PAPP_NEXT_PAGE) : tr(STR_PAPP_FIRST_PAGE));
    hits_.add(0, ui::footerTop(), renderer.getScreenWidth(), 52, HitNext, next);
  }
  focus_.ring(renderer, hits_);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

}  // namespace cf::home

#endif  // CROSSFADE_AUDIO
