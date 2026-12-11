#pragma once

// The Cosmos data's one State and its files (src/crossfade/cosmos), for the other files of this folder: the fetcher
// (CosmosFetch.cpp) and the settings page. Everything here is main-task only unless noted; the public getters are in
// CosmosData.h.

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <cstddef>
#include <cstdint>

#include "CosmosModel.h"

namespace cf::cosmos::store {

// UTC now from the trusted clock (RTC or a sync), or 0.
int64_t nowUtc();
// Today's local day number (the device's time zone; the weather place's offset without an RTC); 0 without a clock.
int32_t localDay(int64_t nowUtc);

// Copies of the state, taken under the lock.
Settings settings();
void forFetch(Settings& settings, Cache& cache, ReadingCache& reading, bool& haveKey);

// Saves the settings file and makes them current (version() moves). False when the file could not be written (the
// new settings still apply until the next start).
bool saveSettings(const Settings& settings);

// The FreeAstroAPI key: /cosmos/freeastro-key.txt, first line. Never logged.
bool loadKey(char* out, size_t cap);
// Writes a typed key (spaces dropped); false when it is empty or the file could not be written.
bool saveKey(const char* typed);
bool removeKey();
// The key's last four characters for the settings page ("" when none).
void keyTail(char* out, size_t cap);
bool haveKey();

// The looked-up place name when the cache's place is for `location` ("" otherwise).
void placeNameFor(const char* location, char* out, size_t cap);

// Where the weather place is (the last place the location resolved to); false when none has. For "near".
bool placePosition(float& latitude, float& longitude);

// The weather place's time zone: its IANA name from the forecast ("America/New_York"; "" when no forecast has
// given one) and its UTC offset in seconds at the last forecast. False when there is no place with a forecast.
// The name is kept in its own small file (zone.txt), so it is known from the start.
bool placeZone(char* name, size_t cap, int32_t& offsetAtFetch);
void setPlaceZone(const char* name);

// A refresh is running (for refreshing(); set by the fetcher).
void setRefreshing(bool on);
// Saves the attempt time before fetching, so a crash or hang still counts as an attempt.
void noteAttempt(int64_t nowUtc);
// What a refresh brought: the cache replaces the current one; reading (with its summary) only when given. Saves the
// files and moves version(). result is kept for lastResult().
void commit(const Cache& cache, const ReadingCache* reading, const ::cosmos::summary::Summary* summary);
// The reading's try count changed without a new reading (kept so the 3-a-day limit holds across restarts).
void commitReadingTries(const ReadingCache& reading);
void setLastResult(uint8_t result, int64_t at);
// Which stops the last refresh did not bring (cosmos::stopFailed()): of the stops in `tried` (a bit each), those in
// `failed`. failConfiguredStops(): every stop set up (the session never got on the network).
void setStopsFailed(uint8_t tried, uint8_t failed);
void failConfiguredStops();

}  // namespace cf::cosmos::store

#endif  // CROSSFADE_AUDIO
