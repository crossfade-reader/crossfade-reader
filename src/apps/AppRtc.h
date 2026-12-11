#pragma once

#include <cstdint>

// UTC time for apps, from the RTC the firmware already reads (no Wi-Fi or NTP here). An RTC that lost power
// restarts years in the past, so a year before kMinTrustedYear counts as "no time".
namespace apps::rtc {

constexpr int kMinTrustedYear = 2025;

// Current UTC time in seconds since 1970. False without a trusted RTC.
bool nowUtc(int64_t& seconds);

}  // namespace apps::rtc
