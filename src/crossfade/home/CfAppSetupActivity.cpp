#include "CfAppSetupActivity.h"

#if CROSSFADE_AUDIO

#include <GfxRenderer.h>
#include <I18n.h>
#include <Memory.h>

#include <algorithm>
#include <cstdio>

#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "activities/ActivityResult.h"
#include "crossfade/calendar/CalendarData.h"
#include "crossfade/calendar/CalendarPages.h"
#include "crossfade/cosmos/CosmosData.h"
#include "crossfade/cosmos/CosmosSettingsActivity.h"
#include "crossfade/cosmos/TransitPages.h"
#include "crossfade/cosmos/CosmosStore.h"

namespace cf::home {

void CfAppSetupActivity::read() {
  const cosmos::Settings s = cosmos::store::settings();
  char place[32];
  cosmos::store::placeNameFor(s.location, place, sizeof(place));
  const char* city = place[0] ? place : s.location;
  snprintf(value_[City], sizeof(value_[City]), "%s", city[0] ? city : tr(STR_COSMOS_NOT_SET));

  if (calendar::configured()) {
    snprintf(value_[Calendars], sizeof(value_[Calendars]), tr(STR_CF_APP_SETUP_ON_FORMAT),
             calendar::enabledCalendars(nullptr, 0));
  } else {
    snprintf(value_[Calendars], sizeof(value_[Calendars]), "%s", tr(STR_COSMOS_NOT_SET));
  }

  // The horoscope (the personal reading): set up with a key and the birth date and city.
  snprintf(value_[Horoscope], sizeof(value_[Horoscope]), "%s",
           cosmos::configured(cosmos::Kind::Reading) ? tr(STR_CF_SET_UP) : tr(STR_COSMOS_NOT_SET));

  const int stops = (cosmos::stopConfigured(0) ? 1 : 0) + (cosmos::stopConfigured(1) ? 1 : 0);
  if (stops > 0) {
    snprintf(value_[Stops], sizeof(value_[Stops]), tr(STR_CF_APP_SETUP_SET_FORMAT), stops);
  } else {
    snprintf(value_[Stops], sizeof(value_[Stops]), "%s", tr(STR_COSMOS_NOT_SET));
  }
}

void CfAppSetupActivity::onEnter() {
  Activity::onEnter();
  cosmos::load();
  calendar::load();
  calendar::reloadSubscriptions();
  {
    RenderLock lock(*this);
    read();
  }
  requestUpdate();
}

void CfAppSetupActivity::open(const Row row) {
  std::unique_ptr<Activity> page;
  const char* back = tr(STR_CF_APP_SETUP);
  switch (row) {
    case City:
      page = makeUniqueNoThrow<cosmos::CosmosSettingsActivity>(renderer, mappedInput, 0, back, true);
      break;
    case Calendars:
      page = calendar::makeSettingsPage(renderer, mappedInput, back);
      break;
    case Horoscope:
      page = makeUniqueNoThrow<cosmos::CosmosSettingsActivity>(renderer, mappedInput, 1, back, true);
      break;
    case Stops:
      page = cosmos::makeTransitSetupPage(renderer, mappedInput, back);
      break;
    case RowCount:
      break;
  }
  if (!page) return;
  startActivityForResult(std::move(page), [this](const ActivityResult&) {
    {
      RenderLock lock(*this);
      read();
    }
    requestUpdate();
  });
}

void CfAppSetupActivity::loop() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    finish();
    return;
  }
  ui::Hit hit{};
  const ui::FocusPass key = focus_.pass(mappedInput, hits_);
  if (key.kind == ui::FocusPass::Kind::Moved) {
    requestUpdate();
    return;
  }
  if (key.kind == ui::FocusPass::Kind::Tap) {
    hit = key.hit;
  } else {
    int tx = 0;
    int ty = 0;
    if (!mappedInput.wasScreenTapped(tx, ty)) return;
    {
      RenderLock lock(*this);
      const ui::Hit* h = hits_.find(tx, ty);
      if (!h) return;
      hit = *h;
    }
    haptic_feedback::touchAction();
  }
  if (hit.id == HitRow && hit.value >= 0 && hit.value < RowCount) open(static_cast<Row>(hit.value));
}

void CfAppSetupActivity::render(RenderLock&&) {
  renderer.clearScreen();
  hits_.clear();
  ui::statusBar(renderer);
  int y = ui::pageHeader(renderer, ui::kBackTop, tr(STR_CAT_DISPLAY), tr(STR_CF_APP_SETUP)) + 12;
  // 6p: the first row opens the Weather app's set-up page, so it has the app's name (as that page's title).
  const char* labels[RowCount] = {tr(STR_CF_TILE_WEATHER), tr(STR_CAL_CALENDARS), tr(STR_CF_TILE_SIGN),
                                  tr(STR_CF_APP_SETUP_STOPS)};
  const Face lf = face::rowLabel();
  const Face vf = face::rowValue();
  const int left = ui::kSide;
  const int right = renderer.getScreenWidth() - ui::kSide;
  constexpr int kChevron = 10;
  constexpr int kGap = 12;
  hairline(renderer, left, y, right - left);
  for (int i = 0; i < RowCount; ++i) {
    // The value keeps to half the row; the label has the rest, on a second line where it needs one (6p: a longer
    // language's "Transit stops").
    const int valueRight = right - kChevron - kGap;
    const int valueW = std::min(textWidth(renderer, vf, value_[i]), (right - left) / 2);
    const int labelW = valueRight - valueW - kGap - left;
    const int lines = std::max(1, wrapLines(renderer, lf, labels[i], labelW, 2));
    // Tall enough for the row's text at the chosen size, and 20 px of air (as the Settings pages).
    const int h = std::max(54, lines * lineBox(lf) + 20);
    if (lines == 1) {
      ui::textFrom(renderer, lf, left, baseline(lf, y + (h - lineBox(lf)) / 2), labels[i], kInk, labelW);
    } else {
      wrapText(renderer, lf, ui::mx(left, labelW), baseline(lf, y + (h - lines * lineBox(lf)) / 2), labelW, lineBox(lf),
               labels[i], 2, kInk, /*startEdge=*/true);
    }
    ui::textTo(renderer, vf, valueRight, baseline(vf, y + (h - lineBox(vf)) / 2), value_[i], kGrey, (right - left) / 2);
    ui::chevronNext(renderer, right - kChevron, y + (h - 16) / 2);
    hairline(renderer, left, y + h - 1, right - left);
    hits_.add(left, y, right - left, h, HitRow, i);
    y += h;
  }
  focus_.ring(renderer, hits_);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

}  // namespace cf::home

#endif  // CROSSFADE_AUDIO
