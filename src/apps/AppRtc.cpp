#include "AppRtc.h"

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <HalClock.h>

#include <ctime>

namespace apps::rtc {

bool nowUtc(int64_t& seconds) {
  if (!halClock.isAvailable()) return false;
  // HalClock gives the local time under the display time zone; mktime() undoes it with the same zone.
  struct tm local {};
  if (!halClock.localTime(local) || local.tm_year + 1900 < kMinTrustedYear) return false;
  const time_t utc = mktime(&local);
  if (utc == static_cast<time_t>(-1)) return false;
  seconds = static_cast<int64_t>(utc);
  return true;
}

}  // namespace apps::rtc

#endif  // CROSSFADE_AUDIO
