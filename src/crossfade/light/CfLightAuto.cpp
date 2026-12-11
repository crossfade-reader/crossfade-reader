#include "CfLightAuto.h"

#if CROSSFADE_AUDIO

#include <Arduino.h>
#include <HalClock.h>
#include <HalFrontlight.h>
#include <Logging.h>

#include <ctime>

#include "CfLightSchedule.h"
#include "CrossPointSettings.h"
#include "crossfade/cosmos/CosmosData.h"

namespace cf::light {

namespace {

constexpr unsigned long kLookMs = 2000;          // was it changed by hand?
constexpr unsigned long kApplyMs = 3 * 60000UL;  // the level for the time, again

Follower g_follower;
bool g_wasOn = false;     // the switch, as last seen
bool g_fresh = true;      // the next look is a start or a wake
bool g_asleep = false;    // the screen sleep holds the light off
bool g_noClockSaid = false;
unsigned long g_lookAt = 0;
unsigned long g_applyAt = 0;

Live liveNow() {
  Live l;
  l.level.brightness = Frontlight.brightness();
  l.level.warmth = Frontlight.hasColorTemperature() ? Frontlight.warmth() : 0;
  l.on = Frontlight.isOn();
  return l;
}

// The local minute (minutes since 1970 at the place the Sun's times are for) and those times. With sunrise and
// sunset from the weather place the minute is the place's own; without them it is the device's clock and the fixed
// hours. False without a clock.
bool clockNow(int64_t& localMinute, int& sunrise, int& sunset) {
  sunrise = -1;
  sunset = -1;
  const time_t utc = time(nullptr);
  cosmos::Sun sun;
  if (utc > 1700000000 && cosmos::sun(sun) && sun.sunrise >= 0 && sun.sunset >= 0) {
    sunrise = sun.sunrise;
    sunset = sun.sunset;
    localMinute = (static_cast<int64_t>(utc) + sun.utcOffset) / 60;
    return true;
  }
  struct tm local {};
  if (!halClock.isAvailable() || !halClock.localTime(local) || local.tm_year + 1900 < 2025) return false;
  // Minutes since 1970 on the device's clock: only the minute of the day and that it runs on matter.
  const int64_t days = utc > 0 ? static_cast<int64_t>(utc) / 86400 : 0;
  int64_t minute = days * 1440 + local.tm_hour * 60 + local.tm_min;
  // The UTC day and the local day differ near midnight: put the local minute within half a day of UTC's.
  const int64_t utcMinute = static_cast<int64_t>(utc) / 60;
  while (minute - utcMinute > 14 * 60) minute -= 1440;
  while (utcMinute - minute > 12 * 60) minute += 1440;
  localMinute = minute;
  return true;
}

void apply(const Step& s) {
  // Brightness before the light is switched on, warmth after: warmth written to a dark light is an off write
  // (HalFrontlight::begin()).
  Frontlight.setBrightness(s.level.brightness);
  // On, whatever the slide switch's position: as with the panel's Light button, the last one used wins, and the
  // switch still turns it off when it is moved (main.cpp applies its position only when it changes, and at
  // start-up before the first pass comes here).
  if (s.turnOn && !Frontlight.isOn()) {
    Frontlight.setOn(true);
    SETTINGS.frontlightOn = 1;
  }
  if (Frontlight.hasColorTemperature()) Frontlight.setWarmth(s.level.warmth);
  // The saved levels follow in memory (the sliders and the next start read them); the card is not written for it.
  SETTINGS.frontlightBrightness = s.level.brightness;
  if (Frontlight.hasColorTemperature()) SETTINGS.frontlightWarmth = s.level.warmth;
}

}  // namespace

void tick() {
  const bool on = SETTINGS.frontlightSchedule != 0 && Frontlight.present();
  if (!on) {
    g_wasOn = false;
    return;
  }
  if (g_asleep) return;
  const unsigned long now = millis();
  if (!g_wasOn) {
    // Switched on (or the first pass after a start): apply now.
    g_wasOn = true;
    g_fresh = true;
    // The Sun's times come with the weather: read the cache now if Home has not yet.
    cosmos::load();
  }
  if (!g_fresh && now - g_lookAt < kLookMs) return;
  g_lookAt = now;
  int64_t localMinute = 0;
  int sunrise = -1;
  int sunset = -1;
  if (!clockNow(localMinute, sunrise, sunset)) {
    if (!g_noClockSaid) LOG_INF("LIGHT", "Schedule: no clock, the light stays as set");
    g_noClockSaid = true;
    return;
  }
  g_noClockSaid = false;
  const bool fresh = g_fresh;
  const bool wasHolding = g_follower.holding;
  const Live live = liveNow();
  Step s = step(g_follower, live, localMinute, sunrise, sunset, fresh);
  g_fresh = false;
  if (g_follower.holding && !wasHolding) {
    LOG_INF("LIGHT", "Schedule: changed by hand (%u%% warm=%u%% %s), kept for %d min", live.level.brightness,
            live.level.warmth, live.on ? "on" : "off", static_cast<int>(g_follower.holdUntil - localMinute));
  }
  // Between boundaries the level is set again only every few minutes (a ramp moves a step at a time).
  if (s.apply && !s.turnOn && now - g_applyAt < kApplyMs) s.apply = false;
  if (!s.apply) return;
  g_applyAt = now;
  apply(s);
  applied(g_follower, liveNow());
  LOG_INF("LIGHT", "Schedule: %u%% warm=%u%% at %02d:%02d (sun %s)%s", s.level.brightness, s.level.warmth,
          static_cast<int>(((localMinute % 1440) + 1440) % 1440 / 60), static_cast<int>(((localMinute % 1440) + 1440) % 60),
          sunrise >= 0 ? "from the weather place" : "07:00 / 19:00",
          fresh ? ", start" : wasHolding ? ", hold over" : "");
}

void screenSleeping() { g_asleep = true; }

void screenWoke() {
  g_asleep = false;
  g_fresh = true;
}

}  // namespace cf::light

#endif  // CROSSFADE_AUDIO
