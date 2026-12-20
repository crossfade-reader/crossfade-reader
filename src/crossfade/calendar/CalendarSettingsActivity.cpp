#include "CalendarSettingsActivity.h"

#if CROSSFADE_AUDIO

#include <GfxRenderer.h>
#include <I18n.h>

#include <algorithm>
#include <cstdio>
#include <new>

#include "CalendarPages.h"
#include "CalendarUi.h"
#include "network/LeaveAfterUpdate.h"
#include "HapticFeedback.h"
#include "MappedInputManager.h"

namespace cf::calendar {

int CalendarSettingsActivity::rowHeight() const {
  // 54 px at the mock-up's size; taller when the text size setting is Large.
  return std::max(54, lineBox(face::rowLabel()) + 20);
}

void CalendarSettingsActivity::onEnter() {
  Activity::onEnter();
  load();
  reloadSubscriptions();
  version_ = version();
  requestUpdate();
}

void CalendarSettingsActivity::update() {
  UpdateHandler handler = updateHandler();
#ifdef SIMULATOR
  // As the calendar page: in the simulator fetchAll() reads its feeds from the card.
  if (!handler) handler = [] { fetchAll(); };
#endif
  if (!handler || updating_) return;
  {
    RenderLock lock(*this);
    updating_ = true;
  }
  requestUpdateAndWait();
  handler();
  if (leaveAfterUpdate(*this)) return;
  {
    RenderLock lock(*this);
    updating_ = false;
  }
  requestUpdate();
}

void CalendarSettingsActivity::loop() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    finish();
    return;
  }
  if (version() != version_) {
    version_ = version();
    requestUpdate();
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
  }
  switch (hit.id) {
    case HitCalendar: {
      char name[24];
      bool enabled = false;
      if (calendarInfo(hit.value, name, sizeof(name), enabled)) setCalendarEnabled(hit.value, !enabled);
      break;
    }
    case HitShow: {
      static const int kSteps[4] = {7, 14, 30, 60};
      const int now = windowDays();
      int next = kSteps[0];
      for (int i = 0; i < 4; ++i) {
        if (kSteps[i] == now) next = kSteps[(i + 1) % 4];
      }
      setWindowDays(next);
      break;
    }
    case HitUpdate:
      update();
      return;
    default:
      return;
  }
  requestUpdate();
}

void CalendarSettingsActivity::render(RenderLock&&) {
  const GfxRenderer& r = renderer;
  renderer.clearScreen();
  hits_.clear();
  ringBoxes_.clear();
  ui::statusBar(renderer);
  int y = draw::header(r, backLabel_.c_str(), tr(STR_CAL_CALENDARS), nullptr, false, nullptr, 0) + 10;

  const int h = rowHeight();
  const Face labelFace = face::rowLabel();
  const Face valueFace = face::body();
  const auto valueRow = [&](const char* label, const char* value) {
    const int valueW = textWidth(r, valueFace, value);
    ui::textFrom(r, labelFace, draw::kLeft, draw::centred(labelFace, y, h), label, kInk, draw::width() - valueW - 12);
    ui::textTo(r, valueFace, draw::right(), draw::centred(valueFace, y, h), value, kInk, draw::width() - 80);
    draw::rule(r, y + h - 1);
  };

  const int count = calendarCount();
  for (int i = 0; i < count; ++i) {
    char name[24];
    bool enabled = false;
    if (!calendarInfo(i, name, sizeof(name), enabled)) break;
    // How it came out of the last update, before its switch: "12 events", "Could not fetch", "Not a calendar".
    char state[40];
    calendarStatusText(i, state, sizeof(state));
    const int stateW =
        ui::textTo(r, valueFace, draw::right() - 44 - 14, draw::centred(valueFace, y, h), state, kInk, 170);
    ui::textFrom(r, labelFace, draw::kLeft, draw::centred(labelFace, y, h), name, kInk,
                 draw::width() - 44 - 14 - stateW - 12);
    ui::switchBox(r, ui::mx(draw::right() - 44, 44), y + (h - 24) / 2, enabled);
    draw::rule(r, y + h - 1);
    hits_.add(draw::kLeft, y, draw::width(), h, HitCalendar, i);
    y += h;
  }
  char value[48];
  snprintf(value, sizeof(value), tr(STR_CAL_NEXT_DAYS), windowDays());
  valueRow(tr(STR_CAL_SHOW), value);
  hits_.add(draw::kLeft, y, draw::width(), h, HitShow);
  y += h;
  valueRow(tr(STR_CAL_LAST_UPDATE), lastUpdateText());
  y += h;

  y += 16;
  const bool busy = updating_ || fetching();
  ui::button(r, draw::kLeft, y, draw::width(), 48, busy ? tr(STR_CAL_UPDATING) : tr(STR_CAL_UPDATE_NOW), busy);
  if (count > 0) {
    hits_.add(draw::kLeft, y, draw::width(), 48, HitUpdate);
    ringBoxes_.add(draw::kLeft - ui::kFocusOut, y - ui::kFocusOut, draw::width() + 2 * ui::kFocusOut,
                   48 + 2 * ui::kFocusOut, HitUpdate);
  }
  y += 48;

  // The last update's outcome, when it was not a clean one, then where the addresses come from.
  const Face noteFace = face::tiny();
  const int step = (noteFace.cssPx * 7 + 2) / 5;  // line-height 1.4
  y += 16;
  // What is wrong with the file, when something is: one plain line.
  const char* file = fileStatusText();
  if (*file) {
    const Face fileFace = face::bodyStrong();
    y += lineBox(fileFace) * paragraph(r, fileFace, draw::kLeft, baseline(fileFace, y), draw::width(), lineBox(fileFace), file, 2) + 8;
  }
  char line[96];
  const char* result = resultText();
  if (!*result && unknownZoneTimes() > 0) {
    snprintf(line, sizeof(line), tr(STR_CAL_UNKNOWN_ZONES), static_cast<int>(unknownZoneTimes()));
    result = line;
  }
  if (*result && !busy) {
    y += step * paragraph(r, noteFace, draw::kLeft, baseline(noteFace, y), draw::width(), step, result, 2) + 8;
  }
  paragraph(r, noteFace, draw::kLeft, baseline(noteFace, y), draw::width(), step, tr(STR_CAL_NOTE), 6);
  focus_.ring(renderer, hits_, &ringBoxes_);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

std::unique_ptr<Activity> makeSettingsPage(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                           const char* backLabel) {
  return std::unique_ptr<Activity>(
      new (std::nothrow) CalendarSettingsActivity(renderer, mappedInput, backLabel ? backLabel : tr(STR_CAT_DISPLAY)));
}

}  // namespace cf::calendar

#endif  // CROSSFADE_AUDIO
