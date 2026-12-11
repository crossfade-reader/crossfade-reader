#pragma once

// The Cosmos settings file and small text helpers, without the SD card (host-tested in test/cosmos).
//
// settings.txt is key=value lines, one per setting, with WriteInk's key names so a WriteInk card's file reads here
// too (its other keys, such as quoteEvery or deck, are skipped, and so is sign=, the star sign that WriteInk and
// CrossFade before 6c kept for the built-in sign line):
//   location=10036  units=F
//   stop.sys=nyc-subway  stop.id=127  stop.name=Times Sq-42 St  stop.line=N  stop.direction=N
//   stop.towards=Astoria-Ditmars Blvd  stop.lineName=Broadway Local  stop.mark=N  stop.feed=-nqrw  stop.match=R16N
//   stop.ends=  stop.other=S  stop.otherTowards=Coney Island-Stillwell Av  stop.otherMatch=R16S  stop.otherEnds=
//   second.sys= ... (the same keys)
// stop.sys names the system by its key in lib/Cosmos/TransitSystems.h (5m). A file from before 5m has
// stop.system=1 (NYC subway) or 3 (London) and only id, name, line, direction and towards: such a stop is made
// whole on reading (CosmosStations.h's upgrade()), and the file is written in the new form the next time it is
// saved. stop.system is still written for New York and the Underground, so an older build reads those stops too.
//   birth.year=1985  birth.month=3  birth.day=14  birth.hour=12 (-1 unknown)  birth.minute=0  birth.city=New York

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO || defined(CF_HOST_TEST)

#include <cstddef>
#include <cstdint>

#include "CosmosModel.h"

namespace cf::cosmos::text {

// Reads settings.txt's text into out (fields it does not name keep their defaults). Unknown keys and malformed
// lines are skipped. Returns how many keys were read.
int parseSettings(const char* text, size_t length, Settings& out);
// Writes the settings as settings.txt's text; returns its length (0 when it does not fit cap, which 2 KB always is).
size_t formatSettings(const Settings& settings, char* out, size_t cap);

// The key file's first line without surrounding spaces, tabs or a final CR (a missing final newline is fine). False
// when it is empty or longer than cap - 1.
bool keyFromFile(const char* text, size_t length, char* out, size_t cap);
// A typed key, cleaned as keyFromFile (spaces anywhere are dropped: a key has none).
bool cleanKey(const char* typed, char* out, size_t cap);

// "1985-03-14 12:00 New York" (time "--:--" when unknown): the reading is fetched again when it changes.
void birthKey(const ::cosmos::horoscope::Birth& birth, char* out, size_t cap);
// "1|127|N|N" (the system's number, the id, the line and the direction; a hash of them when that is longer than
// the cache's field): the arrivals are fetched again when the stop changes.
void stopKey(const Stop& stop, char* out, size_t cap);

// Days since 1970-01-01 for a local epoch (UTC seconds plus the zone's offset), and the civil date of one.
int32_t dayNumber(int64_t localSeconds);
void civilFromDays(int32_t days, int& year, int& month, int& day);
// "2026-12-02" for a day number.
void isoDate(int32_t days, char* out, size_t cap);
// 0 Sunday ... 6 Saturday.
int weekday(int32_t days);

}  // namespace cf::cosmos::text

#endif  // CROSSFADE_AUDIO || CF_HOST_TEST
