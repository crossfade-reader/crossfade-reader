#include "CfHomeIndexActivity.h"

#if CROSSFADE_AUDIO

#include <GfxRenderer.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>

#include <cstdio>
#include <cstring>
#include <string>

#include "CfIndexShortcuts.h"
#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "activities/ActivityResult.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "crossfade/calendar/CalendarPages.h"
#include "crossfade/cosmos/CosmosData.h"
#include "crossfade/cosmos/CosmosSettingsActivity.h"
#include "crossfade/cosmos/CosmosStore.h"
#include "crossfade/ui/CfGfx.h"
#include "crossfade/ui/CfGlyphs.h"

namespace cf::home {

namespace {

constexpr int kRowH = 48;
constexpr int kBoxW = 44;
constexpr int kBoxH = 40;
constexpr int kBoxGap = 8;
constexpr int kAddH = 46;
constexpr int kX = ui::kSide;
int pageW() { return ui::contentW(); }

void rowRule(const GfxRenderer& r, const int y) { r.fillRect(kX, y + kRowH - 1, pageW(), 1, true); }

}  // namespace

void CfHomeIndexActivity::readCity() {
  const cosmos::Settings s = cosmos::store::settings();
  char place[32];
  cosmos::store::placeNameFor(s.location, place, sizeof(place));
  snprintf(city_, sizeof(city_), "%s", place[0] ? place : s.location);
}

void CfHomeIndexActivity::onEnter() {
  Activity::onEnter();
  cosmos::load();
  index::shortcuts();
  {
    RenderLock lock(*this);
    choosing_ = false;
    readCity();
  }
  requestUpdate();
}

// The same keyboard and the same setting as Home widgets > City or ZIP.
void CfHomeIndexActivity::typeCity() {
  const cosmos::Settings now = cosmos::store::settings();
  auto keyboard = makeUniqueNoThrow<KeyboardEntryActivity>(renderer, mappedInput, tr(STR_COSMOS_CITY_PROMPT),
                                                           now.location, sizeof(now.location) - 1, InputType::Text);
  if (!keyboard) {
    LOG_ERR("CFINDEX", "Cannot open the keyboard");
    return;
  }
  startActivityForResult(std::move(keyboard), [this](const ActivityResult& result) {
    const auto* typed = std::get_if<KeyboardResult>(&result.data);
    if (!result.isCancelled && typed) {
      std::string value = typed->text;
      while (!value.empty() && value.front() == ' ') value.erase(value.begin());
      while (!value.empty() && value.back() == ' ') value.pop_back();
      cosmos::Settings s = cosmos::store::settings();
      snprintf(s.location, sizeof(s.location), "%s", value.c_str());
      if (!cosmos::store::saveSettings(s)) LOG_ERR("CFINDEX", "Could not save the city");
      RenderLock lock(*this);
      readCity();
    }
    requestUpdate();
  });
}

void CfHomeIndexActivity::loop() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    if (choosing_) {
      {
        RenderLock lock(*this);
        choosing_ = false;
        focus_.focus().focusOn(HitAdd, 0);
      }
      requestUpdate();
      return;
    }
    finish();
    return;
  }
  // A tap on a target, or Confirm on the keys' ring (8a).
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
  if (hit.id == HitCity) {
    typeCity();
    return;
  }
  if (hit.id == HitWidgets) {
    // The star sign, the reading's key and the stops: the same page the Tiles theme reaches as Home widgets.
    if (auto page = makeUniqueNoThrow<cosmos::CosmosSettingsActivity>(renderer, mappedInput)) {
      startActivityForResult(std::move(page), [this](const ActivityResult&) {
        readCity();
        requestUpdate();
      });
    }
    return;
  }
  if (hit.id == HitCalendars) {
    if (auto page = calendar::makeSettingsPage(renderer, mappedInput, tr(STR_CF_HOME_INDEX_PAGE))) {
      startActivityForResult(std::move(page), [this](const ActivityResult&) { requestUpdate(); });
    } else {
      LOG_ERR("CFINDEX", "Cannot open the calendar settings");
    }
    return;
  }
  {
    RenderLock lock(*this);
    index::Shortcuts& s = index::shortcuts();
    bool changed = false;
    const int i = hit.value;
    switch (hit.id) {
      case HitUp:
        changed = index::move(s, i, -1);
        // The keys' ring goes with the shortcut (onto its other arrow at the top).
        if (changed) focus_.focus().focusOn(i - 1 > 0 ? HitUp : HitDown, i - 1);
        break;
      case HitDown:
        changed = index::move(s, i, 1);
        if (changed) focus_.focus().focusOn(i + 2 < s.count ? HitDown : HitUp, i + 1);
        break;
      case HitRemove:
        changed = index::remove(s, i);
        break;
      case HitAdd:
        choosing_ = true;
        focus_.focus().reset();
        break;
      case HitPick: {
        const char* ids[16];
        const int n = index::targets(ids, 16);
        if (i >= 0 && i < n) changed = index::add(s, ids[i]);
        choosing_ = false;
        focus_.focus().focusOn(HitAdd, 0);
        break;
      }
      default:
        break;
    }
    if (changed) index::save();
  }
  requestUpdate();
}

void CfHomeIndexActivity::drawList() {
  int y = ui::pageHeader(renderer, ui::kBackTop, tr(STR_CAT_DISPLAY), tr(STR_CF_HOME_INDEX_PAGE)) + 6;
  const Face lf = face::rowLabel();   // 21 px 600
  const Face vf = face::body();       // 19 px
  // City: the value and a chevron at the right.
  {
    const char* value = city_[0] ? city_ : tr(STR_COSMOS_NOT_SET);
    ui::chevronNext(renderer, kX + pageW() - 10, y + (kRowH - 16) / 2);
    const int vw = ui::textTo(renderer, vf, kX + pageW() - 16, baseline(vf, y + (kRowH - lineBox(vf)) / 2), value, kInk,
                              pageW() / 2);
    ui::textFrom(renderer, lf, kX, baseline(lf, y + (kRowH - lineBox(lf)) / 2), tr(STR_CF_INDEX_CITY), kInk,
                 pageW() - vw - 30);
    rowRule(renderer, y);
    hits_.add(kX, y, pageW(), kRowH, HitCity);
    y += kRowH;
  }
  // Horoscope: the star sign and the reading's key live on the Home widgets page.
  {
    ui::chevronNext(renderer, kX + pageW() - 10, y + (kRowH - 16) / 2);
    ui::textFrom(renderer, lf, kX, baseline(lf, y + (kRowH - lineBox(lf)) / 2), tr(STR_CF_TILE_SIGN), kInk,
                 pageW() - 30);
    rowRule(renderer, y);
    hits_.add(kX, y, pageW(), kRowH, HitWidgets);
    y += kRowH;
  }
  // Calendars: the calendar settings (which calendars show, how many days).
  {
    ui::chevronNext(renderer, kX + pageW() - 10, y + (kRowH - 16) / 2);
    ui::textFrom(renderer, lf, kX, baseline(lf, y + (kRowH - lineBox(lf)) / 2), tr(STR_CAL_CALENDARS), kInk,
                 pageW() - 30);
    rowRule(renderer, y);
    hits_.add(kX, y, pageW(), kRowH, HitCalendars);
    y += kRowH;
  }
  // SHORTCUTS: a name, then up, down and remove.
  {
    const Face sl = face::smallLabel();
    char up[96];
    upper(tr(STR_CF_INDEX_SHORTCUTS), up, sizeof(up));
    y += 14;
    ui::textFrom(renderer, sl, kX, baseline(sl, y), up);
    y += lineBox(sl);
  }
  const index::Shortcuts& s = index::shortcuts();
  const int boxesW = 3 * kBoxW + 2 * kBoxGap;
  for (int i = 0; i < s.count; ++i) {
    ui::textFrom(renderer, lf, kX, baseline(lf, y + (kRowH - lineBox(lf)) / 2), index::targetName(s.id[i]), kInk,
                 pageW() - boxesW - 10);
    const int by = y + (kRowH - kBoxH) / 2;
    int bx = kX + pageW() - boxesW;
    // Up and down are drawn on every row, as the mock-up; at an end the arrow does nothing. Right to left the boxes
    // are at the left end, up the nearest the name.
    // The keys' rings: round each box, half the gap out.
    constexpr int kOut = kBoxGap / 2;
    int mbx = ui::mx(bx, kBoxW);
    frame(renderer, mbx, by, kBoxW, kBoxH, 2);
    glyph::arrowUp(renderer, mbx + kBoxW / 2, by + kBoxH / 2);
    if (i > 0) hits_.add(ui::mx(bx - kBoxGap / 2, kBoxW + kBoxGap), y, kBoxW + kBoxGap, kRowH, HitUp, i);
    ringBoxes_.add(mbx - kOut, by - kOut, kBoxW + 2 * kOut, kBoxH + 2 * kOut, HitUp, i);
    bx += kBoxW + kBoxGap;
    mbx = ui::mx(bx, kBoxW);
    frame(renderer, mbx, by, kBoxW, kBoxH, 2);
    glyph::arrowDown(renderer, mbx + kBoxW / 2, by + kBoxH / 2);
    if (i + 1 < s.count) hits_.add(ui::mx(bx - kBoxGap / 2, kBoxW + kBoxGap), y, kBoxW + kBoxGap, kRowH, HitDown, i);
    ringBoxes_.add(mbx - kOut, by - kOut, kBoxW + 2 * kOut, kBoxH + 2 * kOut, HitDown, i);
    bx += kBoxW + kBoxGap;
    mbx = ui::mx(bx, kBoxW);
    frame(renderer, mbx, by, kBoxW, kBoxH, 2);
    glyph::cross(renderer, mbx + kBoxW / 2, by + kBoxH / 2);
    hits_.add(ui::mx(bx - kBoxGap / 2, kBoxW + kBoxGap / 2), y, kBoxW + kBoxGap / 2, kRowH, HitRemove, i);
    ringBoxes_.add(mbx - kOut, by - kOut, kBoxW + 2 * kOut, kBoxH + 2 * kOut, HitRemove, i);
    rowRule(renderer, y);
    y += kRowH;
  }
  // "Add a shortcut" while there is room and something left to add.
  const char* ids[16];
  const int n = index::targets(ids, 16);
  int left = 0;
  for (int i = 0; i < n; ++i) left += index::has(s, ids[i]) ? 0 : 1;
  if (s.count < index::kMaxShortcuts && left > 0) {
    y += 12;
    const Face bf = face::bodyStrong();
    frame(renderer, kX, y, pageW(), kAddH, 2);
    textCenter(renderer, bf, kX + pageW() / 2, baseline(bf, y + (kAddH - lineBox(bf)) / 2), tr(STR_CF_INDEX_ADD));
    hits_.add(kX, y, pageW(), kAddH, HitAdd);
    ringBoxes_.add(kX - ui::kFocusOut, y - ui::kFocusOut, pageW() + 2 * ui::kFocusOut, kAddH + 2 * ui::kFocusOut,
                   HitAdd);
  }
}

void CfHomeIndexActivity::drawChooser() {
  int y = ui::pageHeader(renderer, ui::kBackTop, tr(STR_CF_HOME_INDEX_PAGE), tr(STR_CF_INDEX_CHOOSE)) + 6;
  const Face lf = face::rowLabel();
  const index::Shortcuts& s = index::shortcuts();
  const char* ids[16];
  const int n = index::targets(ids, 16);
  for (int i = 0; i < n && y + kRowH <= ui::screenH(); ++i) {
    if (index::has(s, ids[i])) continue;
    ui::textFrom(renderer, lf, kX, baseline(lf, y + (kRowH - lineBox(lf)) / 2), index::targetName(ids[i]), kInk,
                 pageW());
    rowRule(renderer, y);
    hits_.add(kX, y, pageW(), kRowH, HitPick, i);
    y += kRowH;
  }
}

void CfHomeIndexActivity::render(RenderLock&&) {
  renderer.clearScreen();
  hits_.clear();
  ringBoxes_.clear();
  ui::statusBar(renderer);
  if (choosing_) {
    drawChooser();
  } else {
    drawList();
  }
  focus_.ring(renderer, hits_, &ringBoxes_);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

}  // namespace cf::home

#endif  // CROSSFADE_AUDIO
