#include "CosmosRestart.h"

#if CROSSFADE_AUDIO

#include <Arduino.h>
#include <Logging.h>


namespace cf::cosmos {

namespace {

// RTC memory: kept across ESP.restart(), lost with the power. The mark says the two values are ours.
constexpr uint32_t kKeptMark = 0xC05A0518u;
RTC_NOINIT_ATTR uint32_t g_keptMark;
RTC_NOINIT_ATTR uint32_t g_keptResult;
RTC_NOINIT_ATTR uint32_t g_keptAt;
RTC_NOINIT_ATTR uint32_t g_keptStops;

}  // namespace

void keepResultForRestart() {
  g_keptResult = static_cast<uint32_t>(lastResult());
  g_keptAt = lastAttemptAt();
  g_keptStops = stopsFailed();
  g_keptMark = kKeptMark;
}

bool takeResultKeptAcrossRestart(RefreshResult& result, int64_t& attemptAt, uint8_t& stopsFailed) {
  if (g_keptMark != kKeptMark) return false;
  g_keptMark = 0;
  if (g_keptResult > static_cast<uint32_t>(RefreshResult::Busy)) return false;
  result = static_cast<RefreshResult>(g_keptResult);
  attemptAt = g_keptAt;
  stopsFailed = static_cast<uint8_t>(g_keptStops & 3);
  return true;
}

}  // namespace cf::cosmos

#endif  // CROSSFADE_AUDIO
