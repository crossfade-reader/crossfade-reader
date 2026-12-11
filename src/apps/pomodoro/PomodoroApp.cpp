#include "PomodoroApp.h"

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <GfxRenderer.h>

#include <algorithm>
#include <cstdio>

#include "PomodoroModel.h"
#include "apps/AppSegments.h"
#include "crossfade/ui/CfUi.h"

namespace apps::pomodoro {

namespace {

int right() { return cf::ui::contentRight(); }

uint32_t minutesLeft(const uint32_t ms) { return (ms + 59999) / 60000; }

const char* phaseName(const Phase p) {
  switch (p) {
    case Phase::Focus:
      return tr(STR_PAPP_POMO_FOCUS);
    case Phase::ShortBreak:
      return tr(STR_PAPP_POMO_SHORT_BREAK);
    case Phase::LongBreak:
      return tr(STR_PAPP_POMO_LONG_BREAK);
  }
  return "";
}

}  // namespace

void PomodoroApp::init(const int, const int) { drawnKey_ = shownKey(); }

void PomodoroApp::exit() { Model::get().persist(); }

bool PomodoroApp::keepAwake() const { return Model::get().state() == RunState::Running; }

uint32_t PomodoroApp::shownKey() {
  Model& m = Model::get();
  const RunState state = m.state();
  const uint32_t ms = m.remainingMs();
  const uint32_t shown = state == RunState::Running ? minutesLeft(ms) : ms / 1000;
  return (shown << 8) | (static_cast<uint32_t>(m.completed()) << 5) | (static_cast<uint32_t>(state) << 3) |
         static_cast<uint32_t>(m.phase());
}

// Once a minute while running, on a phase change, and nothing else.
bool PomodoroApp::tick() {
  if (Model::get().state() != RunState::Running) return false;
  const uint32_t key = shownKey();
  if (key == drawnKey_) return false;
  drawnKey_ = key;
  return true;
}

bool PomodoroApp::handleInput(const AppButton button) {
  switch (button) {
    case AppButton::Back:
      return false;  // exit() saves; the timer goes on.
    case AppButton::Confirm:
      return true;
    default:
      return true;
  }
}

bool PomodoroApp::onHit(const int id, int) {
  Model& m = Model::get();
  switch (id) {
    case HitMain:
      m.toggle();
      return true;
    case HitReset:
      m.reset();
      return true;
    case HitSkip:
      m.skip();
      requestFull();
      return true;
  }
  return false;
}

void PomodoroApp::draw() {
  Model& m = Model::get();
  beginPage();
  const int top = pageHeader(tr(STR_PAPP_APPS), tr(STR_PAPP_POMODORO));
  const GfxRenderer& g = r();
  const int cx = cf::ui::screenW() / 2;
  const RunState state = m.state();
  const Phase phase = m.phase();
  const uint32_t remaining = m.remainingMs();
  drawnKey_ = shownKey();

  // Phase and what to do.
  const cf::Face tf = cf::face::cardTitle();
  const cf::Face lf = cf::face::rowLabel();
  const cf::Face nf = cf::face::note();
  cf::textCenter(g, tf, cx, cf::baseline(tf, top + 6), phaseName(phase));
  const char* status = state == RunState::Ready    ? tr(STR_PAPP_POMO_READY)
                       : state == RunState::Paused ? tr(STR_PAPP_POMO_PAUSED)
                       : phase == Phase::Focus     ? tr(STR_PAPP_POMO_STAY_FOCUSED)
                                                   : tr(STR_PAPP_POMO_TAKE_BREAK);
  cf::textCenter(g, nf, cx, cf::baseline(nf, top + 6 + cf::lineBox(tf) + 2), status);

  // The time: whole minutes while it runs (the page is not redrawn every second), minutes and seconds otherwise.
  char time[12];
  if (state == RunState::Running) {
    snprintf(time, sizeof(time), "%u", static_cast<unsigned>(minutesLeft(remaining)));
  } else {
    const uint32_t sec = (remaining + 999) / 1000;
    snprintf(time, sizeof(time), "%02u:%02u", static_cast<unsigned>(sec / 60), static_cast<unsigned>(sec % 60));
  }
  const int digitTop = top + 6 + cf::lineBox(tf) + 2 + cf::lineBox(nf) + 22;
  const int digitH = segments::fitHeight(time, right() - cf::ui::kSide, 170);
  segments::drawCentered(d_, time, digitTop, digitH);
  int y = digitTop + digitH + 14;
  if (state == RunState::Running) {
    cf::textCenter(g, lf, cx, cf::baseline(lf, y), tr(STR_PAPP_POMO_MINUTES_LEFT));
  }
  y += cf::lineBox(lf) + 18;

  // One dot per pomodoro in the cycle, filled when done.
  const int dotR = 11;
  const int gap = 26;
  int x = cx - (kPomodorosPerCycle * 2 * dotR + (kPomodorosPerCycle - 1) * gap) / 2 + dotR;
  for (uint8_t i = 0; i < kPomodorosPerCycle; ++i) {
    if (i < m.completed()) {
      cf::disc(g, x, y + dotR, dotR, true);
    } else {
      cf::disc(g, x, y + dotR, dotR, true);
      cf::disc(g, x, y + dotR, dotR - 2, false);
    }
    x += 2 * dotR + gap;
  }
  y += 2 * dotR + 12;
  char count[40];
  snprintf(count, sizeof(count), tr(STR_PAPP_POMO_COUNT_FORMAT), std::min<int>(m.completed() + 1, kPomodorosPerCycle),
           kPomodorosPerCycle);
  cf::textCenter(g, lf, cx, cf::baseline(lf, y), count);

  // Buttons: Start / Pause, then Reset and Skip.
  const int bigH = 72;
  const int smallH = 60;
  const int smallY = cf::ui::screenH() - 28 - smallH;
  const int bigY = smallY - 14 - bigH;
  const char* mainLabel = state == RunState::Running  ? tr(STR_PAPP_POMO_PAUSE)
                          : state == RunState::Paused ? tr(STR_PAPP_POMO_RESUME)
                                                      : tr(STR_PAPP_POMO_START);
  g.fillRect(cf::ui::kSide, bigY, right() - cf::ui::kSide, bigH, true);
  const cf::Face bf = cf::face::rowTitle();
  cf::textWhite(g, bf, cx - cf::textWidth(g, bf, mainLabel) / 2, cf::baseline(bf, bigY + (bigH - cf::lineBox(bf)) / 2),
                mainLabel);
  hits_.add(cf::ui::kSide, bigY, right() - cf::ui::kSide, bigH, HitMain);
  // The time itself is a big target too.
  hits_.add(cf::ui::kSide, digitTop, right() - cf::ui::kSide, digitH, HitMain);

  // Reset first, then Skip: right to left Reset at the right (the date editor's Cancel and Save do the same).
  const int halfW = (right() - cf::ui::kSide - 14) / 2;
  const int resetX = cf::ui::mx(cf::ui::kSide, halfW);
  const int skipX = cf::ui::mx(right() - halfW, halfW);
  cf::ui::button(g, resetX, smallY, halfW, smallH, tr(STR_PAPP_POMO_RESET));
  hits_.add(resetX, smallY, halfW, smallH, HitReset);
  cf::ui::button(g, skipX, smallY, halfW, smallH, tr(STR_PAPP_POMO_SKIP));
  hits_.add(skipX, smallY, halfW, smallH, HitSkip);
  if (state == RunState::Running) {
    cf::textCenter(g, nf, cx, cf::baseline(nf, bigY - 14 - cf::lineBox(nf)), tr(STR_PAPP_POMO_MINUTE_NOTE));
  }
}

}  // namespace apps::pomodoro

#endif  // CROSSFADE_AUDIO
