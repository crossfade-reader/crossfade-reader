#pragma once

// The Cosmos data for CrossFade's Home tiles: weather, the Sun, air and UV, the Moon, the sky today, next arrivals
// at up to two stops, and the personal astrology reading (the only horoscope since 6c: the built-in star-sign line
// is gone). Ported from WriteInk's Cosmos Home
// theme (lib/Cosmos, src/cosmos there); this side has no drawing. The settings page that edits what it needs is
// CosmosSettingsActivity (Settings > Display > Home widgets).
//
// Reading: every get function below copies plain data out under a lock and does no I/O, so it is cheap and safe
// from the render task. Each returns false when there is nothing to show (nothing set up, never fetched, no clock);
// configured() tells "set it up in Settings" from "not fetched yet". version() changes whenever anything a get
// function returns may have changed: keep the last value and repaint when it differs.
//
// Fetching happens only when asked: refresh() (main task, never the render task) runs a Wi-Fi session
// (network/NetSession.h): the earbud link is handed over if it is up (what plays is paused and its place kept), a
// saved Wi-Fi network is joined, everything that waits is fetched and stored on the SD card, and the device restarts
// quietly back to the screen it came from, where what was playing goes on. Nothing runs on a timer. What needs no
// network (Moon, sky) is computed by updateLocal().
//
// Times: UTC epoch seconds (0 = unknown). "Local" times of day are minutes after midnight in the weather place's own
// time zone (the forecast's), which Weather::utcOffset gives.
//
// Files on the SD card (all under /.crosspoint/cosmos/ unless noted):
//   settings.txt   key=value, written by the settings page (WriteInk's key names; its other keys are ignored)
//   cache.bin      the last place, weather, air and arrivals with their fetch times
//   reading.bin    the day's personal reading
//   sky.bin        the sky search cache (stations), so each search runs once
//   /cosmos/freeastro-key.txt   the FreeAstroAPI key, first line (as in WriteInk; the settings page writes it too).
//                               Never logged.

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO || defined(CF_HOST_TEST)

#include <cstddef>
#include <cstdint>

namespace cf::cosmos {

// --- What there is ----------------------------------------------------------------------------------------------

enum class Kind : uint8_t { Weather, Sun, Air, Moon, Sky, Arrivals, Reading, Count };

// refresh() asks for these (OR them). Sun and UV come with the weather; Moon and Sky need no network. The same bits as
// network/NetPlan.h's kPart* (7b2): a page's Update asks for its own part only, Home for all.
enum : uint8_t {
  kFetchWeather = 1 << 0,    // place (when the location changed), forecast (Weather, Sun, UV), air quality (Air)
  kFetchArrivals = 1 << 1,   // both stops
  kFetchReading = 1 << 2,    // the personal reading, at most once a local day (and 3 tries)
  kFetchCalendars = 1 << 3,  // 7b2: the calendars (crossfade/calendar, on the same session)
  kFetchAll = kFetchWeather | kFetchArrivals | kFetchReading | kFetchCalendars,
};

// --- Weather (Open-Meteo, no key) ---------------------------------------------------------------------------

// WMO weather codes as the tiles group them.
enum class Condition : uint8_t {
  Unknown,
  Clear,
  MostlyClear,
  PartlyCloudy,
  Cloudy,
  Fog,
  Drizzle,
  Rain,
  HeavyRain,
  FreezingRain,
  Snow,
  Showers,
  SnowShowers,
  Thunder,
};

struct Weather {
  static constexpr int kHours = 6;  // 3, 6, ... 18 hours after the fetch's hour
  static constexpr int kDays = 9;   // tomorrow and the eight days after (7b3: the 10-day page)
  static constexpr int kNext = 6;   // the next six hours, one by one

  struct Hour {
    int8_t hour = -1;  // local hour of day 0-23; -1 when absent
    int16_t temperature = 0;
    Condition condition = Condition::Unknown;
    int8_t rainChance = -1;  // percent; -1 when absent
  };
  struct Day {
    int8_t weekday = -1;  // 0 Sunday ... 6 Saturday; -1 when absent
    int16_t high = 0;
    int16_t low = 0;
    Condition condition = Condition::Unknown;
  };

  char place[32] = {};  // the looked-up name: "New York"
  char units = 'F';     // 'F' (°F, mph) or 'C' (°C, km/h): the units the numbers are in
  int16_t temperature = 0;
  int16_t feelsLike = 0;
  int16_t high = 0;  // today
  int16_t low = 0;
  Condition condition = Condition::Unknown;
  uint8_t wmoCode = 0;
  char words[32] = {};     // the condition in words, translated ("Partly cloudy")
  int16_t windSpeed = -1;  // in units' speed; -1 when absent
  int16_t windFrom = -1;   // degrees the wind blows from; -1 when absent
  char windPoint[4] = {};  // "NW"; empty when absent
  int8_t humidity = -1;    // percent; -1 when absent
  int8_t rainChance = -1;  // today's highest chance of rain, percent; -1 when absent
  char summary[160] = {};  // the day in one English sentence ("Sunny and warm, breezy after 2 pm, clear tonight.");
                           // empty when today's hours are missing
  Hour hours[kHours];
  uint8_t hourCount = 0;  // hours[0 .. hourCount) are present
  Hour next[kNext];       // 1, 2, ... 6 hours after the fetch's hour
  uint8_t nextCount = 0;
  Day days[kDays];
  uint8_t dayCount = 0;
  int32_t utcOffset = 0;  // the place's UTC offset in seconds at the fetch (daylight saving included)
  uint32_t asOf = 0;      // UTC of the fetch; 0 when the device had no clock then
};

// Sunrise and sunset at the weather place, today (the fetch's day).
struct Sun {
  int16_t sunrise = -1;  // local minutes after midnight; -1 when absent (polar day or night)
  int16_t sunset = -1;
  int16_t dayLength = -1;  // minutes, from the place's latitude and the date; -1 when unknown
  int32_t utcOffset = 0;   // as Weather::utcOffset
  uint32_t asOf = 0;
};

// Air quality now (Open-Meteo air quality, no key) and today's UV peak (from the forecast).
struct Air {
  int16_t aqi = -1;  // US AQI 0-500; -1 when absent
  uint8_t band = 0;  // 0 Good, 1 Moderate, 2 Unhealthy for sensitive groups, 3 Unhealthy, 4 Very unhealthy,
                     // 5 Hazardous
  char bandWords[40] = {};   // the band in words, translated
  int16_t pm25Tenths = -1;   // PM2.5 in µg/m³ x10; -1 when absent
  int16_t ozone = -1;        // µg/m³; -1 when absent
  int16_t uvPeakTenths = -1;  // today's highest UV index x10; -1 when absent
  int8_t uvPeakHour = -1;     // its local hour
  uint32_t asOf = 0;          // UTC of the air-quality fetch (the UV comes with the weather's)
};

// --- The sky, computed on the device (no network) ---------------------------------------------------------------

enum class MoonPhase : uint8_t {
  New,
  WaxingCrescent,
  FirstQuarter,
  WaxingGibbous,
  Full,
  WaningGibbous,
  LastQuarter,
  WaningCrescent,
};

// Signs are 0 Aries ... 11 Pisces. Planets: 0 Mercury, 1 Venus, 2 Mars, 3 Jupiter, 4 Saturn, 5 Uranus, 6 Neptune,
// 7 Pluto.
struct Moon {
  MoonPhase phase = MoonPhase::New;
  char name[24] = {};          // the phase's name, translated ("Waxing gibbous")
  uint8_t illumination = 0;    // percent of the disc lit
  uint8_t sign = 0;            // the Moon's sign
  uint32_t nextNew = 0;        // UTC of the next new moon
  uint32_t nextFull = 0;       // UTC of the next full moon
  uint32_t nextFirstQuarter = 0;  // UTC of the next first quarter; 0 when unknown
  uint32_t nextLastQuarter = 0;   // UTC of the next last quarter; 0 when unknown
  uint32_t at = 0;             // UTC the positions are for (updateLocal())
};

struct Sky {
  static constexpr int kStations = 8;
  struct Station {
    uint8_t planet = 0;
    bool retrograde = false;  // true: turns retrograde; false: turns direct
    uint32_t at = 0;          // UTC, to about 15 minutes
  };
  uint8_t sunSign = 0;
  uint8_t moonSign = 0;
  uint8_t mercurySign = 0;
  uint8_t venusSign = 0;
  uint8_t retrograde = 0;  // bit (1 << planet) for each planet retrograde now
  Station stations[kStations];  // each planet's next station within 30 days, soonest first
  uint8_t stationCount = 0;
  bool nextLunarFull = false;  // the next new or full moon: which
  uint32_t nextLunarAt = 0;
  uint32_t at = 0;  // UTC the sky is for
};

// --- Arrivals (the 40 keyless systems of lib/Cosmos/TransitSystems.h) ---------------------------------------------

// The system's number in lib/Cosmos/TransitSystems.h's table (cosmos::transit::System); these three are named
// because code asks for them.
enum class TransitSystem : uint8_t { None = 0, NycSubway = 1, London = 3 };

struct Arrivals {
  static constexpr int kMax = 5;
  TransitSystem system = TransitSystem::None;
  char stopName[40] = {};   // "Times Sq-42 St"
  char line[40] = {};       // the line chosen, as its reader names it ("F", "victoria"); empty = every line
  char lineLabel[16] = {};  // the line as a tile writes it beside the direction ("A"); "" = none (the plain mark
                            // says it), or (London) the feed's own name for it
  char mark[5] = {};        // the line's short code for the plain mark ("BAB")
  uint8_t markStyle = 0;    // cf::glyph::lineMark's style: 1 a disc, 3 London's bar, 4 the plain bar
  char towards[28] = {};    // "Manhattan", "Northbound"; may be empty
  uint32_t times[kMax] = {};  // UTC of each arrival, soonest first
  char routes[kMax][12] = {};  // each arrival's line as the feed names it ("F", "Victoria")
  uint8_t count = 0;
  // The other direction, fetched in the same pass: the subway's other platform, or a London line's other bound
  // ("Southbound" for "Northbound"). hasOther is false when the stop has none (a London stop taking every
  // platform) or the saved answer is from before the other bound was kept.
  bool hasOther = false;
  char otherTowards[28] = {};
  uint32_t otherTimes[kMax] = {};
  char otherRoutes[kMax][12] = {};
  uint8_t otherCount = 0;
  uint32_t serverTime = 0;  // the feed's own clock when it answered (count minutes from it without a clock)
  uint32_t asOf = 0;        // UTC of the fetch
  bool fetched = false;     // an answer for this stop is saved (stop() fills the names without one)
};

// --- The personal reading (FreeAstroAPI, the user's own key) ------------------------------------------------------

struct Reading {
  static constexpr uint8_t kNoSign = 0xFF;  // the answer named no sign this build knows
  static constexpr int kBlurbs = 4;
  static constexpr int kKeywords = 4;
  static constexpr int kTransits = 5;
  enum Score : uint8_t { kOverall, kLove, kCareer, kMoney, kHealth, kScores };
  struct Transit {
    static constexpr int kSupport = 3;
    char label[64] = {};  // "Venus Trine Natal Moon"
    char planet[12] = {};  // "venus"
    char aspect[12] = {};  // "trine"
    char natal[12] = {};   // "moon"
    uint8_t score = 0;     // the API's strength 0-100
    uint32_t exactAt = 0;  // UTC the aspect is exact; 0 when the API gave none (it holds all day)
    char why[160] = {};    // why it is part of the day, in one sentence (the explanation's first, without its stock
                           // opener); may be empty
    char main[448] = {};   // the API's whole explanation (English, about 400 bytes); may be empty
    char support[kSupport][128] = {};  // its supporting tips; may be empty
  };
  char date[11] = {};  // the local day it is for, "2026-12-02"
  uint8_t sign = kNoSign;  // the Sun sign the reading names for the birth details (0 Aries ... 11 Pisces)
  char theme[96] = {};
  char keywords[kKeywords][24] = {};
  int8_t scores[kScores] = {-1, -1, -1, -1, -1};  // 0-100; -1 when absent
  // Summarized on the device (WriteInk's CosmosSummary) in the UI language where it has the phrases, else in
  // English: blurbs longest first, so a tile keeps the first that fits; a 3-5 sentence paragraph; one practical tip
  // (the service's, English; may be empty).
  char blurbs[kBlurbs][256] = {};
  uint8_t blurbCount = 0;
  char paragraph[1280] = {};
  char tip[160] = {};
  Transit transits[kTransits];
  uint8_t transitCount = 0;
  uint32_t asOf = 0;  // UTC of the fetch
};

// Whether reading() has today's reading, and if not, what is missing.
enum class ReadingState : uint8_t {
  Shown,       // today's reading is here
  NoKey,       // no FreeAstroAPI key saved
  NoBirth,     // the birth date or city is not set
  NotFetched,  // set up, but no reading is saved (never fetched, or the saved file is not this build's)
  OtherBirth,  // the saved reading is for other birth details
  OtherDay,    // the saved reading is for another day
};

// --- Refresh -----------------------------------------------------------------------------------------------------

enum class RefreshResult : uint8_t {
  Ok,              // everything asked for was fetched
  Partial,         // some of it was (the rest keeps its old data)
  Failed,          // connected, but nothing could be fetched
  NothingToFetch,  // nothing set up that needs the network (or the reading is already today's)
  EarbudsInUse,    // not returned any more (5i: the session hands the earbud link over); kept for the numbering
  NoSavedNetwork,  // no Wi-Fi network saved (Settings > Network)
  NoWifi,          // no saved network could be joined
  WifiBusy,        // Wi-Fi is a hotspot for another screen (file transfer): not touched
  LowMemory,       // not returned any more (5i: the session restarts first when memory is short)
  Cancelled,       // RefreshHooks::keepGoing said stop
  Busy,            // a refresh is already running
};

// Optional hooks for refresh(), called on the calling (main) task.
struct RefreshHooks {
  void* context = nullptr;
  // Polled between steps and while data streams in (every network chunk): return false to stop. Home may pump
  // its input here and cancel on a tap or Back, as the Podcasts app's update does.
  bool (*keepGoing)(void* context) = nullptr;
  // Called as each part starts (Weather, Arrivals, Reading), for a progress line.
  void (*step)(void* context, Kind kind) = nullptr;
};

// --- Functions ---------------------------------------------------------------------------------------------------

// Loads the settings, the caches and whether a key is saved, from the SD card, once (later calls return at once).
// Main task. refreshDue(), refresh() and updateLocal() call it themselves; call it early (Home's onEnter) so the
// first frame has data. Before it has run the get functions return false.
void load();

// Computes what needs no network for now: the Moon and the sky today. Cheap when nothing changed
// (it works at most every 15 minutes, and the planets' stations once they pass). The first call ever, or after
// 45 days away, searches for the planets' stations and keeps them in sky.bin: WriteInk measured a few seconds once
// on the X3 (no FPU); not yet timed on the Picco (3 ms in the simulator on a Mac).
// Main task (Home's onEnter, or each minute the screen is redrawn anyway). Returns true when it changed what the
// get functions return (version() moved). Needs a trusted clock; without one it does nothing.
bool updateLocal();

// The getters. Each copies into `out` and returns true when there is something to show; false leaves `out` at its
// defaults. Safe from any task; no I/O.
bool weather(Weather& out);
bool sun(Sun& out);
bool air(Air& out);
bool moon(Moon& out);
bool sky(Sky& out);
// stop: 0 or 1 (the second stop). True when the stop is set up and arrivals were fetched for it (count may be 0:
// none coming).
bool arrivals(int stop, Arrivals& out);
// The same, for a stop that is set up but may have nothing fetched yet: true when the stop is set up. The stop's
// name, line and directions are filled either way; the times only when out.fetched.
bool stop(int stop, Arrivals& out);
// The last refresh tried this stop (or could not get on the network at all) and did not bring its arrivals. Kept
// across the restart that ends a Wi-Fi session; false again once a fetch brings them.
bool stopFailed(int stop);
bool reading(Reading& out);
// Why reading() returns what it does now. Safe from any task; no I/O.
ReadingState readingState();
// One word for the log ("shown", "no key", "other day", ...).
const char* readingStateName(ReadingState state);
// Writes readingState() to the log with the day the saved reading is for and today's:
// "Reading <when>: saved for another day (saved for 2026-12-02, today 2026-12-03)". Main task.
void logReading(const char* when);

// Whether a kind has what it needs set up: a location (Weather, Sun, Air), a stop (Arrivals: either stop), the
// birth date, city and a key (Reading: without them there is no horoscope at all). Moon and Sky need nothing (true).
// Use it to tell "Set a city in Settings" from "Not fetched yet".
bool configured(Kind kind);
// Arrivals: whether stop 0 or 1 is set up.
bool stopConfigured(int stop);

// UTC of the last successful fetch for a kind; 0 when never (or fetched without a clock). Moon and Sky: when
// updateLocal() last computed them. Arrivals: the older of the configured stops' fetches.
uint32_t fetchedAt(Kind kind);

// True when Home should call refresh(): something is set up that needs the network, and the weather or arrivals are
// more than an hour old (or of unknown age, or for an old location or stop), or the reading is not today's yet; and
// no attempt was made in the last 10 minutes. Main task.
bool refreshDue();

// Fetches now, blocking the caller until done (a few seconds per part; Wi-Fi joins time out after 10 s per network,
// two networks at most; each request has a 20 s limit). Main task only (an Activity's loop()), never the render
// task: draw "Updating…" first (refreshing() is true meanwhile). returnTo: the net::Screen the restart comes back to
// in use, and with WifiBusy while another screen has Wi-Fi; uses an existing connection when one is up (and leaves
// it up), else joins a saved network and switches Wi-Fi off after. What was fetched replaces the old data (and its
// fetch time); a part that failed keeps its old data. The result is also kept for lastResult().
// what (7b2): a page's Update asks for its own part only (Weather: kFetchWeather; Transit: kFetchArrivals; Horoscope:
// kFetchReading; Calendar: kFetchCalendars), and its result is that part's; Home asks for kFetchAll (each part when it
// is due). Back or Home while it runs ends it at its next look (what came is kept): net::takeLeave() says so after.
// A tap made while it ran is dropped (net::quietInputAfter()).
RefreshResult refresh(uint8_t what = kFetchAll, const RefreshHooks* hooks = nullptr, uint8_t returnTo = 0);

// For the Wi-Fi session (network/NetSession.h) only. wantsNetwork(): something set up would be fetched now.
// fetchConnected(): the fetch, on the session's connection (it neither starts nor stops Wi-Fi, and never restarts).
// noteNotFetched(): the session could not get on the network (NoSavedNetwork, NoWifi, Cancelled); only the parts in
// `what` are marked.
bool wantsNetwork(uint8_t what = kFetchAll);
RefreshResult fetchConnected(uint8_t what = kFetchAll, const RefreshHooks* hooks = nullptr);
void noteNotFetched(RefreshResult why, uint8_t what = kFetchAll);

// True while refresh() runs (for the render task's "Updating…").
bool refreshing();
// The last refresh()'s result and when it was tried (UTC; 0 = not since boot, or no clock).
RefreshResult lastResult();
uint32_t lastAttemptAt();

// Changes whenever the data the get functions return may have changed (a refresh, updateLocal(), a settings
// change). Starts at 1 once load() has run; 0 before.
uint32_t version();

// Words for the tiles, translated (the same as the structs' word fields).
const char* conditionWords(Condition condition);
const char* phaseName(MoonPhase phase);
const char* signName(int sign);
const char* planetName(int planet);
// A transit's name in the UI language from its keys ("Venus trígono Luna natal"); the API's label, as
// snapshot::transitTitle writes it, when the language has no horoscope vocabulary or a key is not a known one
// (CosmosVocab.h).
void transitName(const Reading::Transit& t, char* out, size_t cap);
const char* aqiBandName(int band);
// A short line for a refresh that did not fetch everything ("Could not update"); "" for Ok.
const char* resultText(RefreshResult result);

}  // namespace cf::cosmos

#endif  // CROSSFADE_AUDIO || CF_HOST_TEST
