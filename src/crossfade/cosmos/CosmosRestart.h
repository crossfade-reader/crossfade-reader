#pragma once

// The last refresh's result, kept across the quiet restart that ends a Wi-Fi session (network/NetSession.h): once
// Wi-Fi has run, the Bluetooth LE Audio radio does not start again until the device restarts, so the session
// restarts and Home's tiles still say how the refresh went.

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <cstdint>

#include "CosmosData.h"

namespace cf::cosmos {

// The session, just before its restart: lastResult(), lastAttemptAt() and the stops that failed go into RTC memory.
void keepResultForRestart();

// At load(): the result kept before this start-up. True once.
bool takeResultKeptAcrossRestart(RefreshResult& result, int64_t& attemptAt, uint8_t& stopsFailed);

// A bit per stop the last refresh did not bring (CosmosStore.cpp).
uint8_t stopsFailed();

}  // namespace cf::cosmos

#endif  // CROSSFADE_AUDIO
