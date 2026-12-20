#include "SimShot.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "HalDisplay.h"
#include "HalGPIO.h"

extern HalDisplay display;

// Temporary (calendar branch): src/crossfade/calendar/CalendarSim.cpp. The calendar's pages have no way in from
// Home or Settings yet.
namespace cf::calendar {
bool simOpen(const char* page);
}
// src/crossfade/sleephub/SleepHubSim.cpp: the tiles sleep screen with made-up content ("sleephub <words>").
namespace crossfade::sleephub {
bool simShow(const char* words);
}
// src/activities/util/KeyboardEntryActivity.cpp: the keyboard's press feedback ("kbd <stock|one|area>").
bool simKeyboardFeedback(const char* mode);
// src/crossfade/ui/CfFocusSim.cpp: "open language" / "open text-settings" / "open library".
bool simOpenScreen(const char* page);

namespace {
struct Cmd {
  std::string op;
  std::vector<std::string> args;
  int line = 0;
};

std::vector<Cmd> script;
size_t idx = 0;
bool active = false;
unsigned long nextAt = 0;  // earliest millis() at which the next step may run

// Multi-step commands (swipe / long press) keep a small state machine.
enum class Phase { None, Hold, KeyHold, Move, Release, Settle };
int heldButton = 0;
Phase phase = Phase::None;
int sx = 0, sy = 0, ex = 0, ey = 0, steps = 0, step = 0;
unsigned long stepMs = 0, holdMs = 0;
unsigned long lastFrame = 0, lastFrameChange = 0, settleMs = 500, settleDeadline = 0;
std::string pendingShot;

void fail(const Cmd& c, const char* why) {
  fprintf(stderr, "[SIMSHOT] line %d: %s %s\n", c.line, c.op.c_str(), why);
  display.requestQuit();
  active = false;
}

int num(const Cmd& c, size_t i, int dflt = 0) { return i < c.args.size() ? atoi(c.args[i].c_str()) : dflt; }

int buttonByName(const std::string& n) {
  static const char* names[] = {"back", "confirm", "left", "right", "up", "down", "power"};
  for (int i = 0; i < 7; i++) if (n == names[i]) return i;
  return -1;
}

void beginSettle(unsigned long ms) {
  settleMs = ms;
  lastFrame = display.frameCount();
  lastFrameChange = millis();
  settleDeadline = millis() + 15000;  // never wait forever for a static screen to repaint
  phase = Phase::Settle;
}
}  // namespace

namespace SimShot {
bool headless() {
  const char* h = getenv("SIM_HEADLESS");
  return h && *h && strcmp(h, "0") != 0;
}

void init() {
  const char* path = getenv("SIM_SCRIPT");
  if (!path || !*path) return;
  std::ifstream in(path);
  if (!in) {
    fprintf(stderr, "[SIMSHOT] cannot read script %s\n", path);
    display.requestQuit();
    return;
  }
  std::string line;
  int n = 0;
  while (std::getline(in, line)) {
    n++;
    const size_t hash = line.find('#');
    if (hash != std::string::npos) line.erase(hash);
    std::istringstream ss(line);
    Cmd c;
    c.line = n;
    if (!(ss >> c.op)) continue;
    std::string a;
    while (ss >> a) c.args.push_back(a);
    script.push_back(c);
  }
  active = true;
  nextAt = millis() + 3500;  // let the boot flow reach its first screen (the boot screen stays up for 2 s)
  fprintf(stderr, "[SIMSHOT] running %zu commands from %s\n", script.size(), path);
}

void tick() {
  if (!active) return;
  const unsigned long now = millis();

  switch (phase) {
    case Phase::Settle:
      if (display.frameCount() != lastFrame) {
        lastFrame = display.frameCount();
        lastFrameChange = now;
      }
      if (now - lastFrameChange >= settleMs || now >= settleDeadline) {
        phase = Phase::None;
        if (!pendingShot.empty()) {
          if (display.savePng(pendingShot.c_str())) fprintf(stderr, "[SIMSHOT] saved %s\n", pendingShot.c_str());
          else fprintf(stderr, "[SIMSHOT] FAILED to save %s\n", pendingShot.c_str());
          pendingShot.clear();
        }
      }
      return;
    case Phase::Hold:  // finger is down; wait out the hold, then lift
      if (now >= nextAt) { gpio.simTouchUp(); phase = Phase::Release; nextAt = now + 60; }
      return;
    case Phase::KeyHold:
      if (now >= nextAt) { gpio.simButton(static_cast<uint8_t>(heldButton), false); phase = Phase::Release; nextAt = now + 60; }
      return;
    case Phase::Move:
      if (now < nextAt) return;
      step++;
      gpio.simTouchMove(sx + (ex - sx) * step / steps, sy + (ey - sy) * step / steps);
      nextAt = now + stepMs;
      if (step >= steps) { phase = Phase::Hold; nextAt = now + 40; }
      return;
    case Phase::Release:
      if (now >= nextAt) beginSettle(500);
      return;
    default: break;
  }

  if (now < nextAt) return;
  if (idx >= script.size()) {
    display.requestQuit();
    active = false;
    return;
  }
  const Cmd& c = script[idx++];
  if (c.op == "wait") {
    nextAt = now + num(c, 0, 100);
  } else if (c.op == "settle") {
    beginSettle(num(c, 0, 500));
  } else if (c.op == "tap") {
    if (c.args.size() < 2) return fail(c, "needs x y");
    gpio.simTouchDown(num(c, 0), num(c, 1));
    sx = num(c, 0); sy = num(c, 1);
    phase = Phase::Hold;
    nextAt = now + 90;
  } else if (c.op == "down") {
    // The finger stays down until "up": a shot in between shows what the screen does under a held finger.
    if (c.args.size() < 2) return fail(c, "needs x y");
    gpio.simTouchDown(num(c, 0), num(c, 1));
    nextAt = now + 20;
  } else if (c.op == "up") {
    // No settle after it either: down / wait / up / wait type as fast as the script says (a shot settles).
    gpio.simTouchUp();
    nextAt = now + 20;
  } else if (c.op == "long") {
    if (c.args.size() < 2) return fail(c, "needs x y [ms]");
    gpio.simTouchDown(num(c, 0), num(c, 1));
    phase = Phase::Hold;
    nextAt = now + num(c, 2, 700);
  } else if (c.op == "swipe") {
    if (c.args.size() < 4) return fail(c, "needs x1 y1 x2 y2 [ms]");
    sx = num(c, 0); sy = num(c, 1); ex = num(c, 2); ey = num(c, 3);
    const int total = num(c, 4, 240);
    steps = 8; step = 0; stepMs = total / steps;
    gpio.simTouchDown(sx, sy);
    phase = Phase::Move;
    nextAt = now + 60;
  } else if (c.op == "key") {
    // "key down 1500" holds the key 1.5 s (a held key repeats); a plain press is 90 ms.
    const int b = c.args.empty() ? -1 : buttonByName(c.args[0]);
    if (b < 0) return fail(c, "needs back|confirm|left|right|up|down|power [ms]");
    gpio.simButton(static_cast<uint8_t>(b), true);
    heldButton = b;
    phase = Phase::KeyHold;
    nextAt = now + num(c, 1, 90);
  } else if (c.op == "shot") {
    if (c.args.empty()) return fail(c, "needs a file");
    pendingShot = c.args[0];
    beginSettle(num(c, 1, 500));
  } else if (c.op == "open") {
    if (c.args.empty() || !(cf::calendar::simOpen(c.args[0].c_str()) || simOpenScreen(c.args[0].c_str()))) {
      return fail(c, "needs calendar|calendar-settings|boot|sleep|language|text-settings|library");
    }
    beginSettle(500);
  } else if (c.op == "sleephub") {
    std::string words;
    for (const std::string& a : c.args) words += (words.empty() ? "" : " ") + a;
    if (!crossfade::sleephub::simShow(words.c_str())) return fail(c, "needs tiles|wide [playing] [noclock] ...");
    beginSettle(500);
  } else if (c.op == "kbd") {
    // As the device's CMD:KBD MODE: the on-screen keyboard's press feedback from its next full frame.
    if (c.args.empty() || !simKeyboardFeedback(c.args[0].c_str())) return fail(c, "needs stock|one|area");
  } else if (c.op == "quit") {
    display.requestQuit();
    active = false;
  } else {
    fail(c, "unknown command");
  }
}
}  // namespace SimShot
