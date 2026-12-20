#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <Arduino.h>
#include <HalStorage.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "FindNet.h"
#include "MappedInputManager.h"
#include "audio/AudioLog.h"
#include "audio/AudioPlayer.h"
#include "radio/RadioTypes.h"

#if CF_RADIO
#include <WiFi.h>

#include "radio/RadioDevice.h"
#endif

#ifdef SIMULATOR
// The main loop is held while a request waits: the simulator's input script and its window are kept going from here,
// so a script can take a shot of "Loading…" and press Back during a request.
#include <HalDisplay.h>
#include <HalGPIO.h>
#include <SimShot.h>
extern HalDisplay display;
#endif

extern MappedInputManager mappedInputManager;

namespace apps::podcasts::findnet {

namespace {

constexpr size_t kPictureMax = 150 * 1024;  // the audio apps' image limit
constexpr uint32_t kPictureMs = 8000;

const InputHooks* g_hooks = nullptr;
Input g_input;
bool g_transient = false;  // 7a-19: the last request's failure was the connection's

#if CF_RADIO || CF_RADIO_SIM
constexpr uint32_t kPumpEveryMs = 25;  // the touch panel is read at most this often while a request waits
constexpr int kSwipe = 60;             // as the Podcasts lists' page turn
uint32_t g_pumpMs = 0;
bool g_down = false;
int g_downX = 0;
int g_downY = 0;
int g_lastX = 0;
int g_lastY = 0;

// Between the steps of a request (the radio's network code asks, and the simulator's stand-in): the input of the
// moment, as AppActivity would take it. Words back end the request.
const char* pump() {
  if (g_input.kind != InputKind::None) return "cut";
  const uint32_t now = millis();
  if (now - g_pumpMs < kPumpEveryMs) return nullptr;
  g_pumpMs = now;
#ifdef SIMULATOR
  display.presentIfNeeded();
  SimShot::tick();
  gpio.beginFrame();
#endif
  MappedInputManager& in = mappedInputManager;
  in.update(true);
  using B = MappedInputManager::Button;
  const InputHooks* h = g_hooks;
  // 8a: a reader with keys alone (no touchscreen) works the screen with all of them: the side buttons are its Up and
  // Down, not the volume.
  const bool keysAlone = cf::ui::focusShown();
  if (!keysAlone) {
    // The side buttons are the volume everywhere: a step each, at once (the screen shows the volume afterwards).
    if (in.wasPressed(B::Up)) audio::Player::get().volumeStep(5);
    if (in.wasPressed(B::Down)) audio::Player::get().volumeStep(-5);
  }
  // On the release, as AppActivity: a press taken here would leave its release to the screen as a stray Back.
  if (in.wasReleased(B::Back) || in.wasHomeGesture()) {
    g_input = Input{InputKind::Back};
    return "cut";
  }
  if (keysAlone && h && h->keys) {
    // The keys as the screen takes them (FocusKeys: the four on the press, Confirm on the release): one the screen
    // takes now ends the request and is handed over; any other is let go (the request goes on).
    using K = cf::ui::FocusKey::Kind;
    K k = K::None;
    if (in.wasPressed(B::Up)) {
      k = K::Up;
    } else if (in.wasPressed(B::Down)) {
      k = K::Down;
    } else if (in.wasPressed(B::Left)) {
      k = K::Left;
    } else if (in.wasPressed(B::Right)) {
      k = K::Right;
    } else if (in.wasReleased(B::Confirm)) {
      k = K::Confirm;
    }
    if (k != K::None && h->keys(h->ctx, k)) {
      g_input = Input{InputKind::Key};
      g_input.key = k;
      return "cut";
    }
    return nullptr;
  }
  if (in.wasPressed(B::Left) || in.wasPressed(B::Right)) {
    const int dir = in.wasPressed(B::Left) ? -1 : 1;
    if (h && h->turns && h->turns(h->ctx, dir)) {
      g_input = Input{InputKind::Turn, 0, 0, dir};
      return "cut";
    }
  }
  int x = 0;
  int y = 0;
  if (in.wasScreenTouchPressed(x, y)) {
    g_down = true;
    g_downX = g_lastX = x;
    g_downY = g_lastY = y;
  }
  if (g_down && in.isScreenTouchHeld(x, y)) {
    g_lastX = x;
    g_lastY = y;
  }
  if (g_down && in.wasScreenTapped(x, y)) {
    g_down = false;
    if (h && h->acts && h->acts(h->ctx, x, y)) {
      g_input = Input{InputKind::Tap, x, y, 0};
      return "cut";
    }
  }
  if (g_down && in.wasScreenTouchReleased()) {
    g_down = false;
    const int dy = g_lastY - g_downY;
    const int dx = g_lastX - g_downX;
    if (std::abs(dy) >= kSwipe && std::abs(dy) >= std::abs(dx)) {
      const int dir = dy < 0 ? 1 : -1;
      if (h && h->turns && h->turns(h->ctx, dir)) {
        g_input = Input{InputKind::Turn, 0, 0, dir};
        return "cut";
      }
    }
  }
  return nullptr;
}
#endif

void begin(const InputHooks& hooks) {
  g_hooks = &hooks;
  g_input = Input{};
#if CF_RADIO || CF_RADIO_SIM
  g_pumpMs = 0;
  g_down = false;
#endif
}

#ifdef SIMULATOR

// The simulator's stand-in: answers from files on its card. /sim-find/index.txt has a line a request:
// "<part of the address>\t<file in /sim-find>[\t<ms the answer takes>]"; the first line whose part is in the
// address answers. No index: no network.
constexpr const char* kSimIndex = "/sim-find/index.txt";
char* g_simBody = nullptr;

Status simGet(const char* url, size_t cap, const char*& body, size_t& length) {
  body = "";
  length = 0;
  HalFile index = Storage.open(kSimIndex, O_RDONLY);
  if (!index) return Status::NoWifi;
  char file[96] = "";
  uint32_t waitMs = 0;
  char line[400];
  size_t n = 0;
  char c;
  bool more = true;
  while (more && !file[0]) {
    more = index.read(&c, 1) == 1;
    if (more && c != '\n') {
      if (n + 1 < sizeof(line)) line[n++] = c;
      continue;
    }
    line[n] = '\0';
    n = 0;
    char* tab = strchr(line, '\t');
    if (!tab || line[0] == '#') continue;
    *tab = '\0';
    char* name = tab + 1;
    char* tab2 = strchr(name, '\t');
    if (tab2) {
      *tab2 = '\0';
      waitMs = static_cast<uint32_t>(atoi(tab2 + 1));
    }
    if (line[0] && strstr(url, line)) {
      snprintf(file, sizeof(file), "/sim-find/%s", name);
    } else {
      waitMs = 0;
    }
  }
  index.close();
  // As long as the device's answer would take, with the input read meanwhile.
  const uint32_t t0 = millis();
  while (millis() - t0 < waitMs) {
    if (pump()) return Status::Cut;
    delay(5);
  }
  if (!file[0]) {
    audio::log::line("find: the simulator has no answer for %.80s", url);
    return Status::Failed;
  }
  HalFile f = Storage.open(file, O_RDONLY);
  if (!f) return Status::Failed;
  if (!g_simBody) g_simBody = static_cast<char*>(malloc(192 * 1024 + 1));
  if (!g_simBody) return Status::Failed;
  const size_t want = cap < 192 * 1024 ? cap : 192 * 1024;
  const int got = f.read(g_simBody, want);
  f.close();
  const size_t have = got > 0 ? static_cast<size_t>(got) : 0;
  g_simBody[have] = '\0';
  body = g_simBody;
  length = have;
  return have > 0 ? Status::Ok : Status::Failed;
}

#endif

}  // namespace

bool available() { return CF_RADIO || CF_RADIO_SIM; }

bool online() {
#if CF_RADIO
  return WiFi.status() == WL_CONNECTED;
#else
  return CF_RADIO_SIM;
#endif
}

bool radioBusy() {
#if CF_RADIO
  return radio::device::holdsWifi();
#else
  return false;
#endif
}

bool mayBorrow() {
#if CF_RADIO
  return radio::device::borrowOk();
#else
  return true;
#endif
}

void shown() {
#if CF_RADIO
  radio::device::findShown();
#endif
}

bool lastFailTransient() { return g_transient; }

Status get(const char* url, const size_t cap, const uint32_t limitMs, bool (*enough)(void*, const char*, size_t),
           void* ctx, const InputHooks& hooks, const char*& body, size_t& length) {
  begin(hooks);
  body = "";
  length = 0;
  g_transient = false;
  Status status = Status::Failed;
#if CF_RADIO
  char error[64] = "";
  if (radio::device::fetchUrl(url, cap, limitMs, &pump, enough, ctx, body, length, error, sizeof(error))) {
    status = Status::Ok;
  } else if (g_input.kind != InputKind::None || strcmp(error, "cut") == 0) {
    status = Status::Cut;
  } else if (strcmp(error, "the station's buffer is low") == 0) {
    status = Status::Busy;
  } else {
    status = strcmp(error, "No Wi-Fi") == 0 ? Status::NoWifi : Status::Failed;
    // 7a-19: the connection's failure (RadioDevice.cpp Http's words), not the answer's.
    g_transient = strncmp(error, "no answer", 9) == 0 || strncmp(error, "out of time", 11) == 0 ||
                  strcmp(error, "the network is busy") == 0 || strcmp(error, "internal RAM short") == 0;
    audio::log::line("find: request failed: %s", error);
  }
#elif defined(SIMULATOR) && CF_RADIO_SIM
  (void)limitMs;
  status = simGet(url, cap, body, length);
  if (status == Status::Ok && enough) enough(ctx, body, length);
#else
  (void)url;
  (void)cap;
  (void)limitMs;
  (void)enough;
  (void)ctx;
  status = Status::NoWifi;
#endif
  g_hooks = nullptr;
  if (status == Status::Cut && g_input.kind == InputKind::None) status = Status::Failed;
  return status;
}

Status saveJpeg(const char* url, const char* path, const InputHooks& hooks) {
  const char* body = nullptr;
  size_t length = 0;
  const Status s = get(url, kPictureMax + 1, kPictureMs, nullptr, nullptr, hooks, body, length);
  if (s != Status::Ok) return s;
  // A JPEG, whole (Apple's picture server is asked for one; anything else is not kept).
  const auto* b = reinterpret_cast<const uint8_t*>(body);
  if (length < 4 || length > kPictureMax || b[0] != 0xFF || b[1] != 0xD8) return Status::Failed;
  char tmp[160];
  snprintf(tmp, sizeof(tmp), "%s.tmp", path);
  {
    HalFile f = Storage.open(tmp, O_WRONLY | O_CREAT | O_TRUNC);
    if (!f) return Status::Failed;
    const bool ok = f.write(b, length) == length;
    f.close();
    if (!ok) {
      Storage.remove(tmp);
      return Status::Failed;
    }
  }
  if (Storage.exists(path)) Storage.remove(path);
  return Storage.rename(tmp, path) ? Status::Ok : Status::Failed;
}

Input takeInput() {
  const Input in = g_input;
  g_input = Input{};
  return in;
}

void watch(const InputHooks& hooks) { begin(hooks); }

bool ended() {
#if CF_RADIO || CF_RADIO_SIM
  return pump() != nullptr;
#else
  return false;
#endif
}

void unwatch() { g_hooks = nullptr; }

}  // namespace apps::podcasts::findnet

#endif  // CROSSFADE_AUDIO
