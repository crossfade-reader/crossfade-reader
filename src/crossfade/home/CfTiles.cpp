#include "crossfade/ui/CfDates.h"
#include "CfTiles.h"

#include "CfTileFit.h"

#if CROSSFADE_AUDIO

#include <BoardConfig.h>
#include <CalTime.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalFrontlight.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Logging.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include "CrossPointSettings.h"
#include "apps/AppWidgets.h"
#include "audio/AudioOutput.h"
#include "audio/AudioSettings.h"
#include "audio/LeAudioLink.h"
#include "audio/PodcastLibrary.h"
#include <esp_heap_caps.h>

#include <new>

#include "crossfade/calendar/CalendarData.h"
#include "crossfade/calendar/CalendarStore.h"
#include "crossfade/cosmos/CosmosData.h"
#include "crossfade/cosmos/CosmosSnapshot.h"
#include "CfCalendarTile.h"
#include "CfTilePlans.h"
#include "CfWeatherPages.h"
#include "CfWeatherParts.h"
#include "crossfade/settings/CfAudioStatus.h"
#include "crossfade/ui/CfGfx.h"
#include "crossfade/ui/CfGlyphs.h"
#include "crossfade/ui/CfUi.h"

namespace cf::home::tiles {

namespace {

constexpr const char* kDir = "/.crosspoint/crossfade";
constexpr const char* kPath = "/.crosspoint/crossfade/home-tiles.bin";
constexpr uint32_t kMagic = 0x43465431;  // "CFT1"

Layout g_layout;
bool g_updating = false;
bool g_loaded = false;

void copy(char* dst, const size_t cap, const char* src) { snprintf(dst, cap, "%s", src ? src : ""); }

}  // namespace

Layout& layout() {
  if (g_loaded) return g_layout;
  g_loaded = true;
  defaults(g_layout);
  HalFile f;
  if (!Storage.exists(kPath) || !Storage.openFileForRead("CFTILE", kPath, f)) return g_layout;
  uint32_t header[2] = {0, 0};
  Layout read;
  if (f.read(header, sizeof(header)) == sizeof(header) && header[0] == kMagic && header[1] <= kMaxEntries) {
    read.count = static_cast<uint8_t>(header[1]);
    const int bytes = static_cast<int>(sizeof(Entry) * read.count);
    if (f.read(read.e, bytes) == bytes) {
      repair(read);
      g_layout = read;
    }
  }
  f.close();
  return g_layout;
}

void save() {
  repair(g_layout);
  Storage.mkdir(kDir);
  HalFile f;
  if (!Storage.openFileForWrite("CFTILE", kPath, f)) return;
  const uint32_t header[2] = {kMagic, g_layout.count};
  f.write(header, sizeof(header));
  f.write(g_layout.e, sizeof(Entry) * g_layout.count);
  f.close();
}

const char* name(const Kind k) {
  switch (k) {
    case Kind::Books:
      return tr(STR_CF_BOOKS);
    case Kind::Music:
      return tr(STR_APP_MUSIC);
    case Kind::Audiobooks:
      return tr(STR_CF_AUDIOBOOKS);
    case Kind::Podcasts:
      return tr(STR_CF_PODCASTS);
    case Kind::More:
      return tr(STR_CF_MORE);
    case Kind::Settings:
      return tr(STR_SETTINGS_TITLE);
    case Kind::DateTime:
      return tr(STR_CF_TILE_DATE);
    case Kind::LeAudio:
      return tr(STR_CF_TILE_LE_AUDIO);
    case Kind::NewEpisodes:
      return tr(STR_CF_TILE_EPISODES);
    case Kind::FrontLight:
      return tr(STR_CF_FRONT_LIGHT);
    case Kind::Todo:
      return tr(STR_CF_TILE_TODO);
    case Kind::Focus:
      return tr(STR_CF_TILE_FOCUS);
    case Kind::Weather:
      return tr(STR_CF_TILE_WEATHER);
    case Kind::Moon:
      return tr(STR_CF_TILE_MOON);
    case Kind::Sign:
      return tr(STR_CF_TILE_SIGN);
    case Kind::Stop1:
      return tr(STR_CF_TILE_STOP1);
    case Kind::Stop2:
      return tr(STR_CF_TILE_STOP2);
    case Kind::Calendar:
      return tr(STR_CF_CALENDAR);
    case Kind::None:
      break;
  }
  return "";
}

namespace {

// --- What each widget says ---------------------------------------------------------------------------------------

void dateTime(const Entry& e, Content& c) {
  struct tm now {};
  if (!halClock.isAvailable() || !halClock.localTime(now)) {
    copy(c.label, sizeof(c.label), tr(STR_CF_TILE_DATE));
    copy(c.big, sizeof(c.big), tr(STR_CF_TILE_NO_CLOCK));
    return;
  }
  copy(c.label, sizeof(c.label), cf::dates::dayFull(now.tm_wday));
  cf::dates::dayMonth(now.tm_mday, now.tm_mon, c.big, sizeof(c.big));
  halClock.formatTime(c.small, sizeof(c.small), SETTINGS.clockFormat == 1);
  (void)e;
}

void leAudio(Content& c) {
  copy(c.label, sizeof(c.label), tr(STR_CF_TILE_LE_AUDIO));
#if CROSSFADE_AUDIO_LE
  audio::LeLinkStatus st;
  audio::LeLink* link = audio::defaultLeLink();
  if (link) link->status(st);
  const bool route = audio::Output::earbudsFor(audio::settings().output);
  const char* device = st.name[0] ? st.name : tr(STR_CF_BLUETOOTH_EARBUDS);
  switch (cf::settings::summarizeAudio(route, link ? &st : nullptr)) {
    case cf::settings::AudioSummary::EarbudsConnected:
      copy(c.big, sizeof(c.big), device);
      copy(c.small, sizeof(c.small), tr(STR_CF_CONNECTED));
      return;
    case cf::settings::AudioSummary::EarbudsLooking:
      copy(c.big, sizeof(c.big), device);
      copy(c.small, sizeof(c.small), tr(STR_CF_TILE_LOOKING));
      return;
    case cf::settings::AudioSummary::EarbudsNotConnected:
      copy(c.big, sizeof(c.big), device);
      copy(c.small, sizeof(c.small), tr(STR_CF_NOT_CONNECTED));
      return;
    case cf::settings::AudioSummary::EarbudsOff:
      copy(c.big, sizeof(c.big), tr(STR_CF_TILE_OFF));
      return;
    case cf::settings::AudioSummary::Wired:
      break;
  }
#endif
  copy(c.big, sizeof(c.big), tr(STR_AUDIO_OUTPUT_USB));
  copy(c.small, sizeof(c.small), tr(STR_CF_TILE_OUTPUT));
}

// The new (not played) episodes of the podcast index, which lists every episode newest first: how many there are,
// and the index rows of the first `max` of them. The index is only read here (audio/PodcastLibrary.h).
int newEpisodeRows(const audio::podcast::Library& lib, int* rows, const int max) {
  int fresh = 0;
  for (int i = 0; i < lib.rowCount(); ++i) {
    if (lib.row(i).played()) continue;
    if (fresh < max) rows[fresh] = i;
    fresh++;
  }
  return fresh;
}

// Podcasts: how many new episodes and the newest one's show. The Wide tile draws itself (drawPodcasts): one new
// episode a page, newest first.
void newEpisodes(const Entry& e, Content& c) {
  copy(c.label, sizeof(c.label), tr(STR_CF_PODCASTS));
  const audio::podcast::Library& lib = audio::podcast::Library::get();
  if (!lib.loaded()) {
    copy(c.big, sizeof(c.big), tr(STR_CF_TILE_OPEN_PODCASTS));
    return;
  }
  int rows[kEpisodePages];
  const int fresh = newEpisodeRows(lib, rows, kEpisodePages);
  snprintf(c.big, sizeof(c.big), tr(STR_CF_TILE_NEW_FORMAT), fresh);
  if (fresh <= 0) return;
  const int show = lib.row(rows[0]).show;
  if (show < lib.showCount()) copy(c.small, sizeof(c.small), lib.show(show).rec.title);
  if (e.size == Size::Wide) {
    c.pages = static_cast<uint8_t>(episodePages(fresh));
    c.plain = false;
  }
}

// "Tap to load", or on a reader without a touchscreen (8a) "Select to load": a press of Select is the tap there.
const char* tapLoad() { return BoardConfig::hasTouch() ? tr(STR_CF_TILE_TAP_LOAD) : tr(STR_CF_TILE_TAP_LOAD_KEYS); }

void frontLight(Content& c) {
  copy(c.label, sizeof(c.label), tr(STR_CF_FRONT_LIGHT));
  if (!Frontlight.present()) {
    copy(c.big, sizeof(c.big), tr(STR_CF_TILE_NONE));
    return;
  }
  if (Frontlight.isOn()) {
    snprintf(c.big, sizeof(c.big), tr(STR_CF_TILE_LIGHT_ON_FORMAT), static_cast<int>(Frontlight.brightness()));
    copy(c.small, sizeof(c.small), BoardConfig::hasTouch() ? tr(STR_CF_TILE_TAP_OFF) : tr(STR_CF_TILE_TAP_OFF_KEYS));
  } else {
    copy(c.big, sizeof(c.big), tr(STR_CF_TILE_OFF));
    copy(c.small, sizeof(c.small), BoardConfig::hasTouch() ? tr(STR_CF_TILE_TAP_ON) : tr(STR_CF_TILE_TAP_ON_KEYS));
  }
}

constexpr int kTodoPerPage = 5;  // rows of a Large to-do tile (R2-Todo.dc.html)

// To-do (apps/AppWidgets.h): the next task and how many more. The Large tile lists five to a page and draws
// itself (drawTodo).
void todo(const Entry& e, const int page, Content& c) {
  copy(c.label, sizeof(c.label), tr(STR_CF_TILE_TODO));
  char next[8][64];
  const int open = apps::widgets::todoOpenCount();
  const int n = apps::widgets::todoNext(next, 8);
  if (n <= 0) {
    copy(c.big, sizeof(c.big), tr(STR_CF_TILE_TODO_NONE));
    return;
  }
  if (e.size == Size::Large) {
    c.pages = static_cast<uint8_t>(n > kTodoPerPage ? 2 : 1);
    c.plain = false;
    (void)page;
    return;
  }
  copy(c.big, sizeof(c.big), next[0]);
  if (open > 1) snprintf(c.small, sizeof(c.small), tr(STR_CF_TILE_MORE_FORMAT), open - 1);
}

// The focus timer (Pomodoro): the phase, the minutes left, and what a tap does.
void focus(Content& c) {
  apps::widgets::Pomodoro p{};
  if (!apps::widgets::pomodoro(p)) {
    copy(c.label, sizeof(c.label), tr(STR_CF_TILE_FOCUS));
    copy(c.big, sizeof(c.big), tr(STR_CF_TILE_NOT_YET));
    return;
  }
  copy(c.label, sizeof(c.label),
       p.phase == apps::widgets::kFocus        ? tr(STR_PAPP_POMO_FOCUS)
       : p.phase == apps::widgets::kShortBreak ? tr(STR_PAPP_POMO_SHORT_BREAK)
                                               : tr(STR_PAPP_POMO_LONG_BREAK));
  if (p.running) {
    // Whole minutes while it runs: the tile is redrawn once a minute.
    snprintf(c.big, sizeof(c.big), tr(STR_CF_TILE_MIN_FORMAT), static_cast<int>((p.secondsLeft + 59) / 60));
  } else {
    snprintf(c.big, sizeof(c.big), "%u:%02u", static_cast<unsigned>(p.secondsLeft / 60),
             static_cast<unsigned>(p.secondsLeft % 60));
  }
}

// --- Widgets fed by cf::cosmos (CosmosData.h): weather and the rest ------------------------------------------------

// "Set up in Settings" or "No data yet": what a tile says when its getter has nothing.
void nothingYet(const cosmos::Kind kind, Content& c) {
  if (!cosmos::configured(kind)) {
    copy(c.big, sizeof(c.big), tr(STR_CF_TILE_NOT_YET));
    return;
  }
  copy(c.big, sizeof(c.big), tr(STR_CF_TILE_NO_DATA));
  // Why the last update did not bring any (no saved network, ...).
  if (cosmos::lastAttemptAt() != 0) copy(c.small, sizeof(c.small), cosmos::resultText(cosmos::lastResult()));
}

cosmos::Weather* newWeather() {
  auto* w = static_cast<cosmos::Weather*>(heap_caps_malloc(sizeof(cosmos::Weather), MALLOC_CAP_SPIRAM));
  if (w) new (w) cosmos::Weather();
  return w;
}

// Small and Wide: now, and on a second page tomorrow. Large draws itself (drawWeather): today and the five days,
// then the next hours.
void weather(const Entry& e, const int page, Content& c) {
  copy(c.label, sizeof(c.label), tr(STR_CF_TILE_WEATHER));
  cosmos::Weather* w = newWeather();
  if (!w) return;
  if (!cosmos::weather(*w)) {
    nothingYet(cosmos::Kind::Weather, c);
    free(w);
    return;
  }
  if (e.size == Size::Large) {
    c.pages = static_cast<uint8_t>(w->nextCount ? 2 : 1);
    c.plain = false;
    free(w);
    return;
  }
  cosmos::Sun sun;
  cosmos::sun(sun);
  c.pages = static_cast<uint8_t>(w->dayCount ? 2 : 1);
  if (page % c.pages == 0) {
    snprintf(c.big, sizeof(c.big), "%d\xC2\xB0 %s", w->temperature, w->words);
    snprintf(c.small, sizeof(c.small), tr(STR_CF_TILE_HIGH_LOW_FORMAT), w->high, w->low);
    if (e.size == Size::Wide && w->asOf) {
      char t[16];
      char asOf[32];
      wx::timeOfDay(w->asOf, w->utcOffset, t, sizeof(t));
      snprintf(asOf, sizeof(asOf), tr(STR_CF_TILE_AS_OF_FORMAT), t);
      strncat(c.small, asOf, sizeof(c.small) - strlen(c.small) - 1);
    }
    c.symbol = static_cast<int8_t>(glyph::wxFor(w->condition, wx::nightThen(*w, sun)));
  } else {
    // Tomorrow.
    const cosmos::Weather::Day& d = w->days[0];
    copy(c.label, sizeof(c.label), wx::weekdayShort(d.weekday));
    snprintf(c.big, sizeof(c.big), "%d\xC2\xB0 %s", d.high, cosmos::conditionWords(d.condition));
    snprintf(c.small, sizeof(c.small), tr(STR_CF_TILE_HIGH_LOW_FORMAT), d.high, d.low);
    c.symbol = static_cast<int8_t>(glyph::wxFor(d.condition, false));
  }
  free(w);
}

// "4 Dec" ("4.12." and so on: cf::dates) from a UTC time.
void dayOf(const uint32_t utc, char* out, const size_t cap) { cf::dates::utcDate(utc, out, cap, false); }

// The Moon, and on a second page the sky today. The Large tile's first page draws itself (drawMoon).
void moon(const Entry& e, const int page, Content& c) {
  copy(c.label, sizeof(c.label), tr(STR_CF_TILE_MOON));
  cosmos::Moon m;
  if (!cosmos::moon(m)) {
    nothingYet(cosmos::Kind::Moon, c);
    return;
  }
  char full[16];
  char dark[16];
  dayOf(m.nextFull, full, sizeof(full));
  dayOf(m.nextNew, dark, sizeof(dark));
  cosmos::Sky s;
  const bool haveSky = cosmos::sky(s);
  c.pages = static_cast<uint8_t>(haveSky ? 2 : 1);
  if (page % c.pages == 0) {
    copy(c.big, sizeof(c.big), m.name);
    snprintf(c.small, sizeof(c.small), tr(STR_CF_TILE_MOON_NEXT_FORMAT), full, dark);
    c.plain = e.size != Size::Large;
    return;
  }
  // The sky today: where the Moon, Mercury and Venus are, and what is retrograde.
  copy(c.label, sizeof(c.label), tr(STR_CF_TILE_SKY));
  snprintf(c.big, sizeof(c.big), tr(STR_CF_TILE_MOON_IN_FORMAT), cosmos::signName(s.moonSign));
  int n = 0;
  for (int planet = 0; planet < 16; ++planet) n += (s.retrograde >> planet) & 1;
  snprintf(c.small, sizeof(c.small), tr(STR_CF_TILE_RETRO_FORMAT), n);
  if (e.size == Size::Large) {
    snprintf(c.rows[0], sizeof(c.rows[0]), tr(STR_CF_TILE_MERCURY_FORMAT), cosmos::signName(s.mercurySign));
    snprintf(c.rows[1], sizeof(c.rows[1]), tr(STR_CF_TILE_VENUS_FORMAT), cosmos::signName(s.venusSign));
    c.nRows = 2;
    for (int planet = 0; planet < 16 && c.nRows < 4; ++planet) {
      if (!((s.retrograde >> planet) & 1)) continue;
      snprintf(c.rows[c.nRows++], sizeof(c.rows[0]), tr(STR_CF_TILE_RETRO_ONE_FORMAT), cosmos::planetName(planet));
    }
  }
}

// The Large Horoscope tile's page count as its last drawing worked it out (it depends on measured text: see
// drawHoroscope and CfTilePlans.h); 0 before the first.
uint8_t g_signPages = 0;

cosmos::Reading* newReading();

// Horoscope: today's personal reading, the only horoscope since 6c. Not set up (no key, or the birth details are
// missing): drawn as a Transit tile that is not set up (drawHoroscopeTile), and a tap opens the set-up. Set up
// without today's reading: "No data yet". With it: the sign the reading names and the shortest of its lines; the
// Wide and Large tiles draw themselves, the Large one in pages.
void sign(const Entry& e, Content& c) {
  copy(c.label, sizeof(c.label), tr(STR_CF_TILE_SIGN));
  if (!cosmos::configured(cosmos::Kind::Reading)) {
    c.plain = false;
    // The words, should the tile's own drawing not run.
    copy(c.big, sizeof(c.big), tr(STR_CF_TILE_NOT_YET));
    copy(c.small, sizeof(c.small), tr(STR_CF_TILE_SET_UP));
    return;
  }
  cosmos::Reading* rd = newReading();
  if (!rd || !cosmos::reading(*rd)) {
    free(rd);
    nothingYet(cosmos::Kind::Reading, c);
    return;
  }
  copy(c.big, sizeof(c.big), rd->sign <= 11 ? cosmos::signName(rd->sign) : rd->theme);
  for (int i = rd->blurbCount - 1; i >= 0 && !c.small[0]; --i) copy(c.small, sizeof(c.small), rd->blurbs[i]);
  c.plain = e.size == Size::Small;
  if (e.size == Size::Large) c.pages = g_signPages ? g_signPages : 3;
  free(rd);
}

cosmos::Arrivals* newArrivals() {
  auto* a = static_cast<cosmos::Arrivals*>(heap_caps_malloc(sizeof(cosmos::Arrivals), MALLOC_CAP_SPIRAM));
  if (a) new (a) cosmos::Arrivals();
  return a;
}

// The pages of a Transit tile (CfTilePlans.h): `first` 0 for Transit, 1 for Second Transit.
int transitPages(const int first, StopPage* out) {
  bool set[2] = {cosmos::stopConfigured(0), cosmos::stopConfigured(1)};
  bool other[2] = {false, false};
  cosmos::Arrivals* a = newArrivals();
  for (int i = 0; a && i < 2; ++i) other[i] = set[i] && cosmos::stop(i, *a) && a->hasOther;
  free(a);
  return stopPages(first, set, other, out);
}

// Transit and Second Transit draw themselves (drawTransit) in every state; this gives the page count. Wide: a
// sideways swipe goes to the other stop, then to each stop's other direction.
void stop(const Entry& e, const int index, const int /*page*/, Content& c) {
  copy(c.label, sizeof(c.label), index == 0 ? tr(STR_CF_TILE_STOP1) : tr(STR_CF_TILE_STOP2));
  StopPage pages[kStopPages];
  const int n = transitPages(index, pages);
  c.plain = false;
  // The words, should the tile's own drawing have no memory to work with.
  copy(c.big, sizeof(c.big), n <= 0 ? tr(STR_CF_TILE_NOT_YET) : tapLoad());
  c.pages = static_cast<uint8_t>(n > 0 && e.size == Size::Wide ? n : 1);
}

void upperInto(char* s) { upper(s, s, static_cast<int>(strlen(s)) + 1); }

// --- The Large tiles that draw themselves (R2-*.dc.html) -----------------------------------------------------------

constexpr int kPadX = 12;
constexpr int kPadY = 10;

// --- Fitting (CfTileFit.h) ----------------------------------------------------------------------------------------
// A tile's lines sit between kTop under its top edge (the head's line box; its ink starts some 4 px lower) and
// kPadY over its bottom edge, and kPadX from its sides.
constexpr int kTop = 8;

int roomH(const Placed& p) { return p.h - kTop - kPadY; }

fit::StackLine lineOf(const Face& f, const int gap = 0, const int drop = 0, const int maxStep = fit::kMaxSteps) {
  fit::StackLine l;
  for (int i = 0; i <= fit::kMaxSteps; ++i) l.height[i] = static_cast<int16_t>(lineBox(face::smaller(f, i)));
  l.gap = static_cast<uint8_t>(gap);
  l.drop = static_cast<uint8_t>(drop);
  l.maxStep = static_cast<uint8_t>(maxStep);
  return l;
}

// The face a stack line ended up in, and how many more steps its text may still take for its width.
Face faceOf(const Face& f, const fit::StackLine& l) { return face::smaller(f, l.step); }
int stepsLeft(const fit::StackLine& l) { return fit::kMaxSteps - l.step; }

// The face `s` is drawn in to fit maxW: `f`, or the next smaller ones (`steps` of them at most).
Face fitFace(const GfxRenderer& r, const Face& f, const char* s, const int maxW, const int steps = fit::kMaxSteps) {
  int widths[fit::kMaxSteps + 1];
  const int count = std::max(0, std::min(steps, fit::kMaxSteps)) + 1;
  for (int i = 0; i < count; ++i) widths[i] = textWidth(r, face::smaller(f, i), s);
  return face::smaller(f, fit::fitLine(widths, count, maxW).step);
}

// Text on the baseline `base` that keeps to maxW: in a smaller face when it is too wide, then cut with an
// ellipsis. Returns the advance drawn.
int fitText(const GfxRenderer& r, const Face& f, const int x, const int base, const char* s, const int maxW,
            const int steps = fit::kMaxSteps, const uint8_t level = kInk) {
  if (!s || !*s || maxW <= 0) return 0;
  return ui::textFrom(r, fitFace(r, f, s, maxW, steps), x, base, s, level, maxW);
}

// The tile's head line: a small upper-case label at the left, a mark at the right ("17:16 · 1/2"). Returns the y
// under it.
int largeHead(const GfxRenderer& r, const Placed& p, const char* label, const char* mark) {
  const Face lf = face::smallLabel();
  const Face mf = face::smallStrong();
  char up[64];
  copy(up, sizeof(up), label);
  upperInto(up);
  int labelW = p.w - 2 * kPadX;
  if (mark && *mark) labelW -= ui::textTo(r, mf, p.x + p.w - kPadX, baseline(mf, p.y + kPadY), mark) + 8;
  fitText(r, lf, p.x + kPadX, baseline(lf, p.y + kPadY), up, labelW, 1);
  return p.y + kPadY + lineBox(lf);
}

void rule(const GfxRenderer& r, const Placed& p, const int y) { r.fillRect(p.x + kPadX, y, p.w - 2 * kPadX, 1, true); }

// The y of the tile's last text line (17 px), and of the rule 6 px over a line that starts at `top`.
int lastLineTop(const Placed& p) { return p.y + p.h - kPadY - lineBox(face::tiny()); }

void pageMark(char* out, const size_t cap, const char* lead, const int page, const int pages) {
  if (pages > 1 && lead && *lead) {
    snprintf(out, cap, "%s \xC2\xB7 %d/%d", lead, page % pages + 1, pages);
  } else if (pages > 1) {
    snprintf(out, cap, "%d/%d", page % pages + 1, pages);
  } else {
    snprintf(out, cap, "%s", lead ? lead : "");
  }
}

// R2-Home-Weather (page 1 of 2) and R2-Weather-Hours (page 2 of 2).
bool drawWeather(const GfxRenderer& r, const Placed& p, const int page) {
  cosmos::Weather* w = newWeather();
  if (!w) return false;
  if (!cosmos::weather(*w)) {
    free(w);
    return false;
  }
  cosmos::Sun sun;
  cosmos::sun(sun);
  cosmos::Air air;
  const bool haveAir = cosmos::air(air);
  const int pages = w->nextCount ? 2 : 1;
  const int x = p.x + kPadX;
  const int innerW = p.w - 2 * kPadX;
  const Face sf = face::tiny();
  char asOf[16];
  wx::timeOfDay(w->asOf, w->utcOffset, asOf, sizeof(asOf));
  char mark[32];
  pageMark(mark, sizeof(mark), asOf, page, pages);
  char label[80];
  char items[4][40];
  const char* list[4];
  int n = 0;
  if (page % pages == 0) {
    if (w->place[0]) {
      snprintf(label, sizeof(label), "%s \xC2\xB7 %s", tr(STR_CF_TILE_WEATHER), w->place);
    } else {
      copy(label, sizeof(label), tr(STR_CF_TILE_WEATHER));
    }
    int y = largeHead(r, p, label, mark) + 4;
    // The symbol, "77° Cloudy", and today's high and low at the right.
    constexpr int kNow = 40;
    const Face bf = face::homeTitle();
    glyph::weather(r, w->condition, wx::nightThen(*w, sun), ui::mx(x, kNow), y, kNow);
    char hl[48];
    snprintf(hl, sizeof(hl), tr(STR_CF_TILE_HIGH_LOW_FORMAT), w->high, w->low);
    char now[64];
    snprintf(now, sizeof(now), "%d\xC2\xB0 %s", w->temperature, w->words);
    // A long condition ("-4° Thunderstorms") is not cut short: the high and low give way to "50° / 34°" first,
    // then the line drops to the card title's size.
    Face nf = bf;
    const int room = innerW - kNow - 10 - 10;
    if (textWidth(r, nf, now) + textWidth(r, sf, hl) > room) {
      snprintf(hl, sizeof(hl), "%d\xC2\xB0 / %d\xC2\xB0", w->high, w->low);
      if (textWidth(r, nf, now) + textWidth(r, sf, hl) > room) nf = face::cardTitle();
    }
    const int hlW = ui::textTo(r, sf, x + innerW, baseline(sf, y + (kNow - lineBox(sf)) / 2), hl);
    ui::textFrom(r, nf, x + kNow + 10, baseline(nf, y + (kNow - lineBox(nf)) / 2), now, kInk, room - hlW);
    y += kNow + 6;
    // The days: the weekday, its symbol, the high (strong) and the low, in equal columns. 6q: each pair was centred
    // in a fifth of the row whatever its width, and at Medium in °F the pairs ran into each other ("52° 36°56° 45°").
    // Now they sit beside each other where they fit, closer, the high over the low, or fewer days (wxpages::fitDays).
    if (w->dayCount) {
      rule(r, p, y);
      y += 1 + 6;
      const Face df = face::caption();
      constexpr int kDays = 5;  // the five days after today, as before 7b3 (the forecast now holds nine)
      const int count = std::min<int>(w->dayCount, kDays);
      char hi[kDays][12];
      char lo[kDays][12];
      int hiW[kDays];
      int loW[kDays];
      for (int i = 0; i < count; ++i) {
        snprintf(hi[i], sizeof(hi[i]), "%d\xC2\xB0", w->days[i].high);
        snprintf(lo[i], sizeof(lo[i]), "%d\xC2\xB0", w->days[i].low);
        hiW[i] = textWidth(r, df, hi[i]);
        loW[i] = textWidth(r, sf, lo[i]);
      }
      const int space = textWidth(r, sf, " ");
      // The height the days have, down to the foot's rule; at the larger text sizes the lines take more of it and
      // the symbols give way (from 28 px down to kMinSymbol; under that the days go without them). The high over
      // the low takes one more line, only where a symbol of kStackSymbol still fits beside it.
      constexpr int kMaxSymbol = 28;
      constexpr int kMinSymbol = 16;
      constexpr int kStackSymbol = 20;
      const int avail = lastLineTop(p) - 7 - 2 - y;
      const int fixedH = lineBox(df) + 1 + 1 + lineBox(df);  // the weekday, the gaps, the high
      const bool stackFits = avail - fixedH - lineBox(sf) >= kStackSymbol;
      // A column keeps a space clear at each side, so that one day's low never runs into the next day's high.
      const wxpages::DaysFit fit =
          wxpages::fitDays(hiW, loW, count, innerW, space, std::max(2, space / 2), std::max(6, 2 * space), stackFits);
      int symbol = std::min(kMaxSymbol, avail - fixedH - (fit.stacked ? lineBox(sf) : 0));
      if (symbol < kMinSymbol) symbol = 0;
      const int colW = innerW / std::max(1, fit.days);
      for (int i = 0; i < fit.days; ++i) {
        const cosmos::Weather::Day& d = w->days[i];
        // Right to left the days run from the right: the first day in the rightmost column.
        const int cx = x + (cf::rtl() ? fit.days - 1 - i : i) * colW + colW / 2;
        int yy = y;
        textCenter(r, df, cx, baseline(df, yy), wx::weekdayShort(d.weekday), kInk, colW - 2);
        yy += lineBox(df) + 1;
        if (symbol > 0) glyph::weather(r, d.condition, false, cx - symbol / 2, yy, symbol);
        yy += symbol + 1;
        if (fit.stacked) {
          textCenter(r, df, cx, baseline(df, yy), hi[i], kInk, colW - 2);
          textCenter(r, sf, cx, baseline(sf, yy + lineBox(df)), lo[i], kInk, colW - 2);
        } else {
          const int left = cx - (hiW[i] + fit.gap + loW[i]) / 2;
          text(r, df, left, baseline(df, yy), hi[i]);
          text(r, sf, left + hiW[i] + fit.gap, baseline(sf, yy), lo[i]);
        }
      }
    }
    // The last line: sunrise, sunset, the UV peak, and the way to the weather page.
    if (sun.sunrise >= 0) {
      char t[16];
      wx::clockText(sun.sunrise, false, t, sizeof(t));
      snprintf(items[n], sizeof(items[n]), tr(STR_CF_WX_SUNRISE_FORMAT), t);
      n++;
    }
    if (sun.sunset >= 0) {
      char t[16];
      wx::clockText(sun.sunset, false, t, sizeof(t));
      snprintf(items[n], sizeof(items[n]), tr(STR_CF_WX_SUNSET_FORMAT), t);
      n++;
    }
    if (haveAir && air.uvPeakTenths >= 0) {
      snprintf(items[n], sizeof(items[n]), tr(STR_CF_WX_UV_FORMAT), (air.uvPeakTenths + 5) / 10);
      n++;
    }
    copy(items[n], sizeof(items[n]), tr(STR_CF_SEE_MORE));
    n++;
    for (int i = 0; i < n; ++i) list[i] = items[i];
    const int top = lastLineTop(p);
    rule(r, p, top - 7);
    wx::spread(r, x, baseline(sf, top), innerW, list, n, n - 1);
    free(w);
    return true;
  }
  // The next hours.
  snprintf(label, sizeof(label), "%s \xC2\xB7 %s", tr(STR_CF_TILE_WEATHER), tr(STR_CF_WX_NEXT_HOURS));
  const int y = largeHead(r, p, label, mark) + 8;
  wx::hours(r, x, y, innerW, *w, sun);
  // Feels like, humidity, the air; under them the day in one line, when the forecast gave one.
  snprintf(items[n], sizeof(items[n]), tr(STR_CF_WX_FEELS_FORMAT), w->feelsLike);
  n++;
  if (w->humidity >= 0) {
    snprintf(items[n], sizeof(items[n]), tr(STR_CF_WX_HUMIDITY_FORMAT), static_cast<int>(w->humidity));
    n++;
  }
  if (haveAir && air.aqi >= 0) {
    // The band's word where it is a short one ("Good", "Moderate", "Unhealthy"), else the number.
    if (strlen(air.bandWords) <= 10) {
      snprintf(items[n], sizeof(items[n]), tr(STR_CF_WX_AIR_FORMAT), air.bandWords);
    } else {
      snprintf(items[n], sizeof(items[n]), tr(STR_CF_WX_AQI_FORMAT), static_cast<int>(air.aqi));
    }
    n++;
  }
  for (int i = 0; i < n; ++i) list[i] = items[i];
  // The summary is a sentence of clauses ("Sunny and warm, breezy after 2 pm, clear tonight."): as many of them as
  // fit the one line.
  char summary[160];
  copy(summary, sizeof(summary), w->summary);
  while (summary[0] && textWidth(r, sf, summary) > innerW) {
    char* comma = strrchr(summary, ',');
    if (!comma) {
      summary[0] = 0;
      break;
    }
    comma[0] = '.';
    comma[1] = 0;
  }
  int top = lastLineTop(p);
  if (summary[0]) {
    ui::textFrom(r, sf, x, baseline(sf, top), summary);
    top -= lineBox(sf) + 4;
  }
  rule(r, p, top - 7);
  wx::spread(r, x, baseline(sf, top), innerW, list, n);
  free(w);
  return true;
}

// The Wide Podcasts tile: "PODCASTS · 12 NEW" and the page mark, one new episode's title on up to two lines, and
// under it its show, day and length.
bool drawPodcasts(const GfxRenderer& r, const Placed& p, const int page) {
  const audio::podcast::Library& lib = audio::podcast::Library::get();
  if (!lib.loaded()) return false;
  int rows[kEpisodePages];
  const int fresh = newEpisodeRows(lib, rows, kEpisodePages);
  if (fresh <= 0) return false;
  const int pages = episodePages(fresh);
  const audio::podcast::Row& row = lib.row(rows[page % pages]);
  const int x = p.x + kPadX;
  const int innerW = p.w - 2 * kPadX;
  // The head, as the other widgets': the label at the left, the page at the right.
  const Face lf = face::label();
  char count[24];
  snprintf(count, sizeof(count), tr(STR_CF_TILE_NEW_FORMAT), fresh);
  char label[64];
  snprintf(label, sizeof(label), "%s \xC2\xB7 %s", tr(STR_CF_PODCASTS), count);
  upperInto(label);
  int labelW = innerW;
  if (pages > 1) {
    char mark[12];
    snprintf(mark, sizeof(mark), "%d/%d", page % pages + 1, pages);
    labelW -= ui::textTo(r, lf, x + innerW, baseline(lf, p.y + kTop), mark) + 8;
  }
  fitText(r, lf, x, baseline(lf, p.y + kTop), label, labelW, 1);
  // The title: up to two close-set semibold lines between the head and the last line (one at the Large text size).
  const Face tf = face::bodyStrong();
  const Face sf = face::tiny();
  const int top = p.y + kTop + lineBox(lf);
  const int metaTop = p.y + p.h - kPadY - lineBox(sf);
  const int step = tf.cssPx + 2;
  const int lines = std::max(1, std::min(2, (metaTop - top) / step));
  paragraph(r, tf, x, baseline(tf, top + (step - lineBox(tf)) / 2), innerW, step, row.title, lines);
  char day[48] = {};
  if (row.published > 0) dayOf(static_cast<uint32_t>(row.published), day, sizeof(day));
  char length[24];
  durationText(row.durationS, tr(STR_CF_TILE_MIN_FORMAT), tr(STR_CF_TILE_HOURS_FORMAT), length, sizeof(length));
  char meta[160];
  joinParts(row.show < lib.showCount() ? lib.show(row.show).rec.title : "", day, length, meta, sizeof(meta));
  ui::textFrom(r, sf, x, baseline(sf, metaTop), meta, kInk, innerW);
  return true;
}

// R2-Todo: five rows, a tick box and the task each.
bool drawTodo(const GfxRenderer& r, const Placed& p, const int page) {
  char next[8][64];
  const int open = apps::widgets::todoOpenCount();
  const int n = apps::widgets::todoNext(next, 8);
  if (n <= 0) return false;
  const int pages = n > kTodoPerPage ? 2 : 1;
  char label[48];
  snprintf(label, sizeof(label), tr(STR_CF_TODO_OPEN_LABEL_FORMAT), open);
  char mark[16];
  pageMark(mark, sizeof(mark), "", page, pages);
  int y = largeHead(r, p, label, mark) + 6;
  const Face rf = face::bodyStrong();
  constexpr int kBox = 20;
  const int rowH = std::max(31, lineBox(rf) + 4);
  const int x = p.x + kPadX;
  for (int i = (page % pages) * kTodoPerPage, shown = 0; i < n && shown < kTodoPerPage; ++i, ++shown) {
    if (y + rowH > p.y + p.h - 4) break;
    frame(r, ui::mx(x, kBox), y + (rowH - kBox) / 2, kBox, kBox, 2);
    ui::textFrom(r, rf, x + kBox + 10, baseline(rf, y + (rowH - lineBox(rf)) / 2), next[i], kInk,
                 p.w - 2 * kPadX - kBox - 10);
    y += rowH;
  }
  return true;
}

// Whole days from `now` to `then`, by the calendar (UTC days).
int daysUntil(const uint32_t now, const uint32_t then) {
  return then > now ? static_cast<int>(then / 86400 - now / 86400) : 0;
}

// R2-Moon: the disc, the phase, how much is lit and the days to the next full or new moon; the next three phases;
// the Moon's and the Sun's signs. (The times the Moon rises and sets are not computed on the device: no such line.)
bool drawMoon(const GfxRenderer& r, const Placed& p, const int page, const int pages) {
  cosmos::Moon m;
  if (!cosmos::moon(m)) return false;
  cosmos::Sky sky;
  const bool haveSky = cosmos::sky(sky);
  char mark[16];
  pageMark(mark, sizeof(mark), "", page, pages);
  const int head = largeHead(r, p, tr(STR_CF_TILE_MOON), mark) + 6;
  const int x = p.x + kPadX;
  const int innerW = p.w - 2 * kPadX;
  const Face sf = face::tiny();
  const Face bf = face::cardTitle();
  constexpr int kDisc = 92;
  const bool waxing = m.phase == cosmos::MoonPhase::New || m.phase == cosmos::MoonPhase::WaxingCrescent ||
                      m.phase == cosmos::MoonPhase::FirstQuarter || m.phase == cosmos::MoonPhase::WaxingGibbous;
  glyph::moonDisc(r, ui::mx(x, kDisc), head, kDisc, m.illumination, waxing);
  // Beside the disc, centred on it: the phase's name and one line under it.
  char line[80];
  snprintf(line, sizeof(line), tr(STR_CF_TILE_MOON_LIT_FORMAT), static_cast<int>(m.illumination));
  const bool fullNext = m.nextFull && (!m.nextNew || m.nextFull < m.nextNew);
  const uint32_t nextAt = fullNext ? m.nextFull : m.nextNew;
  if (nextAt && m.at) {
    const int days = daysUntil(m.at, nextAt);
    char in[40];
    if (days <= 0) {
      copy(in, sizeof(in), fullNext ? tr(STR_CF_MOON_FULL_TODAY) : tr(STR_CF_MOON_NEW_TODAY));
    } else if (days == 1) {
      copy(in, sizeof(in), fullNext ? tr(STR_CF_MOON_FULL_TOMORROW) : tr(STR_CF_MOON_NEW_TOMORROW));
    } else {
      snprintf(in, sizeof(in), fullNext ? tr(STR_CF_MOON_FULL_IN_FORMAT) : tr(STR_CF_MOON_NEW_IN_FORMAT), days);
    }
    const size_t at = strlen(line);
    snprintf(line + at, sizeof(line) - at, " \xC2\xB7 %s", in);
  }
  const int tx = x + kDisc + 14;
  const int block = lineBox(bf) + 2 + lineBox(sf);
  int y = head + (kDisc - block) / 2;
  ui::textFrom(r, bf, tx, baseline(bf, y), m.name, kInk, innerW - kDisc - 14);
  y += lineBox(bf) + 2;
  ui::textFrom(r, sf, tx, baseline(sf, y), line, kInk, innerW - kDisc - 14);
  // The next three of the four phases, soonest first: the name strong, then the day.
  struct Phase {
    uint32_t at;
    const char* name;
  };
  Phase phases[4] = {{m.nextNew, tr(STR_CF_MOON_SHORT_NEW)},
                     {m.nextFirstQuarter, tr(STR_CF_MOON_SHORT_FIRST)},
                     {m.nextFull, tr(STR_CF_MOON_SHORT_FULL)},
                     {m.nextLastQuarter, tr(STR_CF_MOON_SHORT_LAST)}};
  std::sort(phases, phases + 4, [](const Phase& a, const Phase& b) {
    return (a.at ? a.at : UINT32_MAX) < (b.at ? b.at : UINT32_MAX);
  });
  int count = 0;
  while (count < 3 && phases[count].at) count++;
  int top = lastLineTop(p);
  if (haveSky) {
    char moonIn[40];
    char sunIn[40];
    snprintf(moonIn, sizeof(moonIn), tr(STR_CF_TILE_MOON_IN_FORMAT), cosmos::signName(sky.moonSign));
    snprintf(sunIn, sizeof(sunIn), tr(STR_CF_SUN_IN_FORMAT), cosmos::signName(sky.sunSign));
    snprintf(line, sizeof(line), "%s \xC2\xB7 %s", moonIn, sunIn);
    ui::textFrom(r, sf, x, baseline(sf, top), line, kInk, innerW);
    top -= lineBox(sf) + 4;
  }
  if (count) {
    rule(r, p, top - 7);
    const Face nf = face::caption();
    const int space = textWidth(r, sf, " ");
    int widths[3] = {};
    char days[3][16];
    int total = 0;
    for (int i = 0; i < count; ++i) {
      dayOf(phases[i].at, days[i], sizeof(days[i]));
      widths[i] = textWidth(r, nf, phases[i].name) + space + textWidth(r, sf, days[i]);
      total += widths[i];
    }
    const int gap = count > 1 ? (innerW - total) / (count - 1) : 0;
    int at = x;
    for (int i = 0; i < count; ++i) {
      const int px = count > 1 && i + 1 == count ? x + innerW - widths[i] : at;
      const int nw = text(r, nf, px, baseline(nf, top), phases[i].name);
      text(r, sf, px + nw + space, baseline(sf, top), days[i]);
      at += widths[i] + gap;
    }
  }
  return true;
}

cosmos::Reading* newReading() {
  auto* rd = static_cast<cosmos::Reading*>(heap_caps_malloc(sizeof(cosmos::Reading), MALLOC_CAP_SPIRAM));
  if (rd) new (rd) cosmos::Reading();
  return rd;
}

// "WED 2 DEC": the day a reading is for (its date, "2026-12-02"); "" when the date does not read.
void readingDay(const cosmos::Reading& rd, char* day, const size_t cap) {
  day[0] = '\0';
  int y = 0, m = 0, d = 0;
  if (sscanf(rd.date, "%d-%d-%d", &y, &m, &d) != 3 || m < 1 || m > 12 || d < 1 || d > 31) return;
  struct tm tmv {};
  tmv.tm_year = y - 1900;
  tmv.tm_mon = m - 1;
  tmv.tm_mday = d;
  tmv.tm_hour = 12;
  tmv.tm_isdst = -1;
  if (mktime(&tmv) == static_cast<time_t>(-1)) return;  // (sets the weekday)
  char date[24];
  cf::dates::dayMonth(tmv.tm_mday, tmv.tm_mon, date, sizeof(date), true);
  snprintf(day, cap, "%s %s", cf::dates::dayShort(tmv.tm_wday), date);
  // "Wed  2 Dec" -> "Wed 2 Dec"
  for (char* q = day; *q; ++q) {
    if (q[0] == ' ' && q[1] == ' ') memmove(q, q + 1, strlen(q));
  }
  upperInto(day);
}

// The day's line for a tile: the longest of the reading's blurbs that fits `lines` lines of `w` (they come longest
// first); else the shortest, cut to fit; else its theme.
const char* dayLine(const GfxRenderer& r, const Face& f, const int w, const int lines, const cosmos::Reading& rd) {
  const char* shortest = rd.theme;
  for (int i = 0; i < rd.blurbCount; ++i) {
    if (!rd.blurbs[i][0]) continue;
    shortest = rd.blurbs[i];
    if (static_cast<int>(r.wrappedText(f.id, rd.blurbs[i], w, lines + 1, f.style).size()) <= lines) return rd.blurbs[i];
  }
  return shortest;
}

StrId scoreName(const int i) {
  static const StrId kNames[5] = {StrId::STR_CF_SCORE_OVERALL, StrId::STR_CF_SCORE_LOVE, StrId::STR_CF_SCORE_CAREER,
                                  StrId::STR_CF_SCORE_MONEY, StrId::STR_CF_SCORE_HEALTH};
  return kNames[i < 0 || i > 4 ? 0 : i];
}

void percentText(const int value, char* out, const size_t cap) {
  if (value < 0) {
    copy(out, cap, "\xE2\x80\x93");
  } else {
    snprintf(out, cap, "%d%%", value);
  }
}

// The Wide Horoscope tile with today's reading: the sign's symbol at the left; beside it "HOROSCOPE" and the day,
// the sign's name and the day's line on up to two lines. (A reading that names no sign: no symbol, its theme in
// place of the name.) False without today's reading.
bool drawHoroscopeWide(const GfxRenderer& r, const Placed& p) {
  cosmos::Reading* rd = newReading();
  if (!rd || !cosmos::reading(*rd)) {
    free(rd);
    return false;
  }
  const bool symbol = rd->sign <= 11;
  constexpr int kSign = 56;
  const int x = p.x + kPadX;
  const int innerW = p.w - 2 * kPadX;
  if (symbol) glyph::zodiac(r, rd->sign, ui::mx(x, kSign), p.y + (p.h - kSign) / 2, kSign);
  const int tx = symbol ? x + kSign + 14 : x;
  const int tw = symbol ? innerW - kSign - 14 : innerW;
  const Face lf = face::label();
  const Face bf = face::cardTitle();
  const Face nf = face::tiny();
  char label[40];
  copy(label, sizeof(label), tr(STR_CF_TILE_SIGN));
  upperInto(label);
  char day[64] = {};
  readingDay(*rd, day, sizeof(day));
  const int dayW = ui::textTo(r, face::smallStrong(), x + innerW, baseline(lf, p.y + kTop), day);
  fitText(r, lf, tx, baseline(lf, p.y + kTop), label, tw - dayW - 8, 1);
  // The head, the sign's name and at least one line of the day under it, inside the tile's margins.
  fit::StackLine st[3] = {lineOf(lf, 0, 0, 1), lineOf(bf, 1), lineOf(nf)};
  fit::layoutStack(st, 3, roomH(p));
  const Face bf2 = faceOf(bf, st[1]);
  const Face nf2 = faceOf(nf, st[2]);
  fitText(r, bf2, tx, baseline(bf2, p.y + kTop + st[1].top), symbol ? cosmos::signName(rd->sign) : rd->theme, tw,
          stepsLeft(st[1]));
  const int y = p.y + kTop + st[2].top;
  // As many lines as the tile has room for under the name.
  const int step = lineBox(nf2) + 1;
  const int lines = std::max(1, std::min(2, (p.y + p.h - kPadY - y + 1) / step));
  // Beside the symbol, mirrored with it (right to left the box is left of the symbol).
  paragraph(r, nf2, ui::mx(tx, tw), baseline(nf2, y), tw, step, dayLine(r, nf2, tw, lines, *rd), lines);
  free(rd);
  return true;
}

// The Large Horoscope tile (R2-Horoscope) with today's reading, in pages (CfTilePlans.h signPlan): the symbol, the
// day's line and the overall score; more of the reading; the five scores. A reading short enough to sit over the
// five scores in a row takes two: the reading and the scores, then the day's transits with their strengths. Every
// page ends with the Moon's sign and the way to the Horoscope page. False without today's reading.
bool drawHoroscope(const GfxRenderer& r, const Placed& p, const int page) {
  cosmos::Reading* rd = newReading();
  if (!rd || !cosmos::reading(*rd)) {
    free(rd);
    return false;
  }
  const bool symbol = rd->sign <= 11;
  const int x = p.x + kPadX;
  const int innerW = p.w - 2 * kPadX;
  constexpr int kSign = 56;
  const Face tf = face::body();
  const Face sf = face::tiny();
  const Face vf = face::bodyStrong();
  const int kStrip = lineBox(sf) + lineBox(vf);  // the five scores in a row: each a name over its number
  const int top = lastLineTop(p);
  const int y = p.y + kPadY + lineBox(face::smallLabel()) + 8;  // under the head
  const int bottom = top - 7 - 6;                               // over the foot's rule
  const int textX = symbol ? x + kSign + 14 : x;
  const int textW = symbol ? innerW - kSign - 14 : innerW;
  // The whole reading: its paragraph, or its longest blurb when the summary made none.
  const char* whole = rd->paragraph[0] ? rd->paragraph : rd->blurbCount ? rd->blurbs[0] : "";
  // It is set across the tile in the smaller text face; measured so, it either fits over the row of five scores
  // (two pages) or gets a page of its own (three).
  const Face pf = face::note();
  const int pstep = (pf.cssPx * 135 + 50) / 100;
  const int paraTop = baseline(pf, y - 2 + (pstep - lineBox(pf)) / 2);
  const int roomLines = (bottom + 6 - y - kStrip - 4) / pstep;
  const int wholeLines = *whole ? static_cast<int>(r.wrappedText(pf.id, whole, innerW, 40, pf.style).size()) : 0;
  const SignPlan plan = signPlan(wholeLines, roomLines, rd->transitCount);
  g_signPages = plan.pages;
  const int pg = page % plan.pages;

  char label[64];
  if (symbol) {
    snprintf(label, sizeof(label), "%s \xC2\xB7 %s", tr(STR_CF_TILE_SIGN), cosmos::signName(rd->sign));
  } else {
    copy(label, sizeof(label), tr(STR_CF_TILE_SIGN));
  }
  char day[64] = {};
  readingDay(*rd, day, sizeof(day));
  char mark[40];
  pageMark(mark, sizeof(mark), day, pg, plan.pages);
  largeHead(r, p, label, mark);
  // The foot.
  rule(r, p, top - 7);
  cosmos::Sky sky;
  if (cosmos::sky(sky)) {
    char moonIn[40];
    snprintf(moonIn, sizeof(moonIn), tr(STR_CF_TILE_MOON_IN_FORMAT), cosmos::signName(sky.moonSign));
    ui::textFrom(r, sf, x, baseline(sf, top), moonIn);
  }
  ui::textTo(r, face::caption(), x + innerW, baseline(sf, top), tr(STR_CF_READ_ALL));

  char number[8];
  if (plan.compact && pg == 0) {
    // The whole reading across the tile; under it the five scores in a row. (No symbol here: beside it the text
    // would not fit, and the head names the sign.)
    paragraph(r, pf, x, paraTop, innerW, pstep, whole, std::max(1, roomLines));
    const int sy = bottom + 6 - kStrip;
    const int colW = innerW / 5;
    for (int i = 0; i < 5; ++i) {
      const int cx = x + i * colW;
      ui::textFrom(r, sf, cx, baseline(sf, sy), I18N.get(scoreName(i)), kInk, colW - 10);
      percentText(rd->scores[i], number, sizeof(number));
      ui::textFrom(r, vf, cx, baseline(vf, sy + lineBox(sf)), number);
    }
  } else if (plan.compact) {
    // The day's transits: the name and its strength; with three or fewer, why each is part of the day.
    const bool why = rd->transitCount <= 3;
    const int rowH = lineBox(tf) + 6 + (why ? lineBox(sf) + 6 : 0);
    int ty = y;
    for (int i = 0; i < rd->transitCount && ty + rowH <= bottom + 6; ++i) {
      const cosmos::Reading::Transit& t = rd->transits[i];
      char title[80];
      cosmos::transitName(t, title, sizeof(title));
      percentText(t.score, number, sizeof(number));
      const int nw = textWidth(r, vf, "100%");
      ui::textTo(r, vf, x + innerW, baseline(vf, ty), number);
      ui::textFrom(r, face::bodyMedium(), x, baseline(tf, ty), title, kInk, innerW - nw - 12);
      if (why && t.why[0]) ui::textFrom(r, sf, x, baseline(sf, ty + lineBox(tf) + 2), t.why, kInk, innerW);
      ty += rowH;
    }
  } else if (pg == 0) {
    // The symbol, the day's line, and under them the overall score.
    if (symbol) glyph::zodiac(r, rd->sign, ui::mx(x, kSign), y, kSign);
    const Face df = face::rowValue();
    const int dstep = (df.cssPx * 13 + 5) / 10;
    const int lines = std::max(1, std::min(3, (bottom - y - 38) / dstep));
    // Its box beside the symbol, mirrored with it (right to left the symbol is at the right: the box is left of it).
    paragraph(r, df, ui::mx(textX, textW), baseline(df, y + (dstep - lineBox(df)) / 2), textW, dstep,
              dayLine(r, df, textW, lines, *rd), lines);
    const Face of = face::cardTitle();
    const Face nf = face::bodyMedium();
    const int oy = bottom - lineBox(of);
    percentText(rd->scores[0], number, sizeof(number));
    // Right to left (as the Horoscope page's score card) the name at the right, the number at the left; the meter
    // between them still fills from its left end.
    const int nw = ui::textTo(r, of, x + innerW, baseline(of, oy), number);
    const int lw = ui::textFrom(r, nf, x, baseline(nf, oy + (lineBox(of) - lineBox(nf)) / 2), I18N.get(scoreName(0)));
    const int mw = innerW - lw - 12 - nw - 12;
    if (rd->scores[0] >= 0) meter(r, ui::mx(x + lw + 12, mw), oy + lineBox(of) / 2 - 2, mw, rd->scores[0]);
  } else if (pg == 1) {
    // More of the reading: its paragraph across the tile.
    paragraph(r, pf, x, paraTop, innerW, pstep, whole, std::max(1, (bottom + 4 - y) / pstep));
  } else {
    // The five scores: the name, a meter, the number. Right to left the names at the right and the numbers at the
    // left; the meters between them still fill from their left ends.
    const int rowH = std::min(27, (bottom + 4 - y) / 5);
    int nameW = 0;
    for (int i = 0; i < 5; ++i) nameW = std::max(nameW, textWidth(r, tf, I18N.get(scoreName(i))));
    const int nw = textWidth(r, vf, "100%");
    const int mw = innerW - nameW - 14 - nw - 12;
    for (int i = 0; i < 5; ++i) {
      const int ry = y - 2 + i * rowH;
      const int mid = ry + rowH / 2;
      ui::textFrom(r, i == 0 ? vf : tf, x, baseline(tf, mid - lineBox(tf) / 2), I18N.get(scoreName(i)));
      percentText(rd->scores[i], number, sizeof(number));
      ui::textTo(r, vf, x + innerW, baseline(vf, mid - lineBox(vf) / 2), number);
      if (rd->scores[i] >= 0) meter(r, ui::mx(x + nameW + 14, mw), mid - 2, mw, rd->scores[i]);
    }
  }
  free(rd);
  return true;
}

// One arrival as the tile writes it: "Now", "3 min"; with CF_PREVIEW_TRANSIT=clock in the simulator, its time of
// day ("3:31").
void arrivalText(const Upcoming& up, const int i, const int32_t offset, char* out, const size_t cap) {
#ifdef SIMULATOR
  static const bool clock = getenv("CF_PREVIEW_TRANSIT") && strcmp(getenv("CF_PREVIEW_TRANSIT"), "clock") == 0;
  if (clock) {
    const int64_t local = static_cast<int64_t>(up.at[i]) + offset;
    wx::clockText(static_cast<int>(((local % 86400) + 86400) % 86400 / 60), false, out, cap);
    return;
  }
#endif
  (void)offset;
  // 6d: two hours or more ahead (the first train of the morning, seen at night): its clock time, as the Transit page
  // writes it; "311 min" says little. Without a clock the minutes stay.
  int32_t local = 0;
  if (up.minutes[i] >= 120 && wx::deviceOffset(local)) {
    wx::timeOfDay(up.at[i], local, out, cap);
    if (out[0]) return;
  }
  if (up.minutes[i] <= 0) {
    copy(out, cap, tr(STR_CF_TILE_NOW));
  } else {
    snprintf(out, cap, tr(STR_CF_TILE_MIN_FORMAT), static_cast<int>(up.minutes[i]));
  }
}

// The stop's name with its line's mark after it, in `maxW` from x: a London line's whole name where it fits beside
// the whole stop name, else its three letters; a name still too long is the part that is shortened. markTop and
// markH place the mark against the line of text.
void stopNameAndMark(const GfxRenderer& r, const Face& asked, const int x, const int base, const char* name,
                     const glyph::LineMark& mark, const int markTop, const int markH, const int maxW,
                     const int steps = 0) {
  constexpr int kGap = 7;
  // In this order: the whole name beside the line's whole mark; beside its short mark; in a smaller face beside
  // the short mark (`steps` of them at most); then the name is the part that is shortened.
  bool full = true;
  int markW = glyph::lineMarkWidth(r, mark, markH, true);
  Face f = asked;
  if (markW > 0 && textWidth(r, f, name) + kGap + markW > maxW) {
    full = false;
    markW = glyph::lineMarkWidth(r, mark, markH, false);
    f = fitFace(r, asked, name, maxW - kGap - markW, steps);
  } else if (markW <= 0) {
    f = fitFace(r, asked, name, maxW, steps);
  }
  const int nameW = textWidth(r, f, name);
  // A shortened name ends a little past its room (the dots): leave it that much more.
  const int room = markW > 0 ? maxW - kGap - markW - (nameW + kGap + markW > maxW ? 4 : 0) : maxW;
  ui::textFrom(r, f, x, base, name, kInk, room > 0 ? room : 1);
  // After the name; after a shortened name, at the end of its room.
  if (markW > 0) glyph::lineMark(r, mark, ui::mx(x + std::min(nameW, room) + kGap, markW), markTop, markH, full);
}

// A Horoscope tile that is not set up: its name, "Not set up", and where a tap leads ("Set up ›"). Small and Wide as
// a Transit tile that is not set up (drawTransit; Transit-TileStates.dc.html), Large as the Calendar tile's.
void drawNotSetUp(const GfxRenderer& r, const Placed& p, const Size size, const char* title) {
  const int x = p.x + kPadX;
  const int innerW = p.w - 2 * kPadX;
  if (size == Size::Large) {
    const int y = largeHead(r, p, title, "") + 10;
    const Face bf = face::homeTitle();
    const Face sf = face::caption();
    const int subTop = p.y + p.h - kPadY - lineBox(sf);
    // The large words keep clear of the last line at every text size.
    int steps = 0;
    while (steps < fit::kMaxSteps && y + lineBox(face::smaller(bf, steps)) > subTop) ++steps;
    const Face bf2 = face::smaller(bf, steps);
    fitText(r, bf2, x, baseline(bf2, y), tr(STR_CF_TILE_NOT_YET), innerW, fit::kMaxSteps - steps);
    ui::textFrom(r, sf, x, baseline(sf, subTop), tr(STR_CF_TILE_SET_UP), kInk, innerW);
    return;
  }
  const bool wide = size == Size::Wide;
  char label[40];
  copy(label, sizeof(label), title);
  upperInto(label);
  const Face lf = face::label();
  const Face mid = wide ? face::rowTitle() : face::cardTitle();
  const Face last = wide ? face::homeTitle() : face::caption();
  fit::StackLine st[3] = {lineOf(lf, 0, 0, 1), lineOf(mid, wide ? 3 : 2), lineOf(last, wide ? 3 : 0)};
  fit::layoutStack(st, 3, roomH(p));
  const Face f0 = faceOf(lf, st[0]), f1 = faceOf(mid, st[1]), f2 = faceOf(last, st[2]);
  fitText(r, f0, x, baseline(f0, p.y + kTop + st[0].top), label, innerW, stepsLeft(st[0]));
  fitText(r, f1, x, baseline(f1, p.y + kTop + st[1].top), tr(STR_CF_TILE_NOT_YET), innerW, stepsLeft(st[1]));
  fitText(r, f2, x, baseline(f2, p.y + kTop + st[2].top), tr(STR_CF_TILE_SET_UP), innerW, stepsLeft(st[2]));
}

// Every Horoscope tile: not set up, as a Transit tile that is not set up; Wide and Large with today's reading, their
// own drawing. False: the plain widget (Small with the reading; "No data yet").
bool drawHoroscopeTile(const GfxRenderer& r, const Placed& p, const Entry& e, const int page) {
  if (!cosmos::configured(cosmos::Kind::Reading)) {
    drawNotSetUp(r, p, e.size, name(e.kind));
    return true;
  }
  if (e.size == Size::Wide) return drawHoroscopeWide(r, p);
  if (e.size == Size::Large) return drawHoroscope(r, p, page);
  return false;
}

// The Transit tiles in each of their states (Transit-TileStates.dc.html; CfTilePlans.h's StopState). Wide: "TRANSIT"
// with the status and the page at the right; the stop's name and its line's mark, the line and direction at the
// right; then the next three arrivals, large, or what a tap does. Small: the stop and its line's mark; the next
// arrival or what a tap does; the direction or the status.
bool drawTransit(const GfxRenderer& r, const Placed& p, const Entry& e, const int page) {
  const int first = e.kind == Kind::Stop2 ? 1 : 0;
  StopPage pages[kStopPages];
  const int n = transitPages(first, pages);
  const bool wide = e.size == Size::Wide;
  const int x = p.x + kPadX;
  const int innerW = p.w - 2 * kPadX;
  const Face lf = face::label();
  const Face sf = face::tiny();
  const Face bf = face::cardTitle();
  const Face nf = face::rowTitle();
  const Face tf = face::homeTitle();
  char label[40];
  copy(label, sizeof(label), name(e.kind));
  upperInto(label);
  if (n <= 0) {
    // Not set up: a tap opens Home widgets (CfHomeActivity::tapTile).
    const Face af = face::caption();
    const Face& mid = wide ? nf : bf;
    const Face& last = wide ? tf : af;
    fit::StackLine st[3] = {lineOf(lf, 0, 0, 1), lineOf(mid, wide ? 3 : 2), lineOf(last, wide ? 3 : 0)};
    fit::layoutStack(st, 3, roomH(p));
    const Face f0 = faceOf(lf, st[0]), f1 = faceOf(mid, st[1]), f2 = faceOf(last, st[2]);
    fitText(r, f0, x, baseline(f0, p.y + kTop + st[0].top), label, innerW, stepsLeft(st[0]));
    fitText(r, f1, x, baseline(f1, p.y + kTop + st[1].top), tr(STR_CF_TILE_NOT_YET), innerW, stepsLeft(st[1]));
    fitText(r, f2, x, baseline(f2, p.y + kTop + st[2].top), tr(STR_CF_TILE_SET_UP), innerW, stepsLeft(st[2]));
    return true;
  }
  const int shown = wide ? n : 1;
  const StopPage sp = pages[page % shown];
  cosmos::Arrivals* a = newArrivals();
  if (!a) return false;
  if (!cosmos::stop(sp.stop, *a)) {
    free(a);
    return false;
  }
  const uint32_t* times = sp.other ? a->otherTimes : a->times;
  const char (*routes)[12] = sp.other ? a->otherRoutes : a->routes;
  const int count = sp.other ? a->otherCount : a->count;
  // Minutes from now; without a clock, from the feed's own time.
  const uint32_t now = halClock.isAvailable() ? static_cast<uint32_t>(time(nullptr)) : a->serverTime;
  Upcoming up;
  upcoming(times, count, now, wide ? 3 : 1, up);
  const bool failed = cosmos::stopFailed(sp.stop);
  bool updating = g_updating;
#ifdef SIMULATOR
  // CF_PREVIEW_UPDATING=1: the tile as it is while a fetch runs (a shot cannot be taken during one).
  static const bool previewUpdating = getenv("CF_PREVIEW_UPDATING") != nullptr;
  updating = updating || previewUpdating;
#endif
  const StopState state = stopState(true, updating, a->fetched, failed, up.state);
  int32_t offset = 0;
  const bool haveOffset = wx::deviceOffset(offset);
  // The status: when the arrivals were fetched, or that the last fetch did not bring them.
  char status[48] = {};
  if (state == StopState::Failed || (state == StopState::Fresh && failed)) {
    copy(status, sizeof(status), tr(STR_COSMOS_RESULT_FAILED));
  } else if ((state == StopState::Fresh || state == StopState::Passed) && a->asOf && haveOffset) {
    char t[16];
    wx::timeOfDay(a->asOf, offset, t, sizeof(t));
    snprintf(status, sizeof(status), tr(STR_CF_UPDATED_FORMAT), t);
  }
  // What a tap does, where the tile has no arrivals to show.
  const char* action = "";
  switch (state) {
    case StopState::NeverFetched:
      action = tapLoad();
      break;
    case StopState::Passed:
      // 6d: an answer that came with nothing for this line and direction (the 6c run: 6 trains, all the other way)
      // is said as such under its time; "Tap to refresh" is for arrivals that have all gone by.
      action = noneSoon(count, failed) ? tr(STR_CF_TILE_NO_ARRIVALS)
               : BoardConfig::hasTouch()  ? tr(STR_CF_TILE_TAP_REFRESH)
                                          : tr(STR_CF_TILE_TAP_REFRESH_KEYS);
      break;
    case StopState::Updating:
      action = tr(STR_CF_TILE_UPDATING);
      break;
    case StopState::Failed:
      action = tr(STR_TAP_TO_RETRY);
      break;
    default:
      break;
  }
  // A stop whose fetched arrivals are no use says so in the log, once per fetch: which, and why.
  if (a->fetched && up.state != ArrivalState::Live) {
    static uint32_t logged[2][2] = {};
    uint32_t& mark = logged[sp.stop][sp.other ? 1 : 0];
    const uint32_t key = a->asOf * 2 + (up.state == ArrivalState::Passed ? 1 : 0) + 1;
    if (mark != key) {
      mark = key;
      if (up.state == ArrivalState::Passed) {
        LOG_INF("CFTILE", "Stop %d (%s, %s): the %d arrivals fetched %u s ago have all passed (the last %u s ago): tap to refresh",
                sp.stop + 1, a->stopName, sp.other ? a->otherTowards : a->towards, count,
                static_cast<unsigned>(now > a->asOf ? now - a->asOf : 0),
                static_cast<unsigned>(now > times[count - 1] ? now - times[count - 1] : 0));
      } else {
        LOG_INF("CFTILE", "Stop %d (%s, %s): the fetch kept no arrivals for it (see the COSMOS line of that fetch)",
                sp.stop + 1, a->stopName, sp.other ? a->otherTowards : a->towards);
      }
    }
  }
  // The line beside the direction: London's as its feed names it ("Victoria"), every other system's as the stop
  // was set up (the subway's letter, a railroad's branch).
  const bool london = a->markStyle == 3;
  char line[16];
  if (london) {
    lineName(a->line, count > 0 ? routes[0] : "", line, sizeof(line));
  } else {
    copy(line, sizeof(line), a->lineLabel);
  }
  const char* towards = sp.other ? a->otherTowards : a->towards;
  char dir[40];
  directionText(london || boundWord(towards), towards, tr(STR_CF_TILE_TO_FORMAT), dir, sizeof(dir));
  char where[64];
  joinParts(line, dir, "", where, sizeof(where));
  // The line's mark: every system has one (the plain bar with the line's code where none is designed).
  const char* feedRoute = up.count > 0 ? routes[up.index[0]] : count > 0 ? routes[0] : "";
  const glyph::LineMark mark = a->markStyle == 4 ? glyph::lineMark(4, a->mark[0] ? a->mark : a->line, feedRoute)
                                                 : glyph::lineMark(a->markStyle, a->line, feedRoute);
  if (!wide) {
    // Small: the stop and its line's mark; the next arrival or the action; the direction or the status.
    copy(label, sizeof(label), a->stopName);
    upperInto(label);
    constexpr int kMarkH = 17;
    // The direction or the status is the line a Small tile can do without.
    fit::StackLine st[3] = {lineOf(lf, 0, 0, 1), lineOf(bf, 2), lineOf(sf, 0, 1)};
    fit::layoutStack(st, 3, roomH(p));
    const Face lf2 = faceOf(lf, st[0]), bf2 = faceOf(bf, st[1]), sf2 = faceOf(sf, st[2]);
    stopNameAndMark(r, lf2, x, baseline(lf2, p.y + kTop), label, mark, p.y + kTop, kMarkH, innerW, stepsLeft(st[0]));
    char next[24];
    char big[48];
    const char* under = where;
    if (state == StopState::Fresh) {
      arrivalText(up, 0, offset, next, sizeof(next));
      joinParts(line, next, "", big, sizeof(big));
      if (textWidth(r, face::smaller(bf2, stepsLeft(st[1])), big) <= innerW) {
        under = dir;
      } else {
        copy(big, sizeof(big), next);
      }
      if (failed) under = status;
    } else {
      copy(big, sizeof(big), action);
      if ((state == StopState::Passed || state == StopState::Failed) && status[0]) under = status;
    }
    fitText(r, bf2, x, baseline(bf2, p.y + kTop + st[1].top), big, innerW, stepsLeft(st[1]));
    if (!st[2].dropped) fitText(r, sf2, x, baseline(sf2, p.y + kTop + st[2].top), under, innerW, stepsLeft(st[2]));
    free(a);
    return true;
  }
  // Wide. The head: the tile's name, and at the right the status and the page.
  // Three lines in the tile's height: each is as large as the text size asks where that fits, else smaller.
  fit::StackLine st[3] = {lineOf(lf, 0, 0, 1), lineOf(nf, 3), lineOf(tf, 3)};
  fit::layoutStack(st, 3, roomH(p));
  const Face lf2 = faceOf(lf, st[0]), nf2 = faceOf(nf, st[1]), tf2 = faceOf(tf, st[2]);
  char head[64];
  pageMark(head, sizeof(head), status, page, shown);
  int labelW = innerW;
  const Face hf = face::smaller(face::smallStrong(), st[0].step);
  if (head[0]) labelW -= ui::textTo(r, hf, x + innerW, baseline(lf2, p.y + kTop), head, kInk, innerW * 2 / 3) + 8;
  fitText(r, lf2, x, baseline(lf2, p.y + kTop), label, labelW, stepsLeft(st[0]));
  // The stop with its line's mark, and at the right its line and direction.
  const Face wf = face::small();
  int y = p.y + kTop + st[1].top;
  constexpr int kMarkH = 22;
  // The station's name comes first: the line and direction have what the whole name and its mark leave, a third
  // of the row at the least (and, as before, a little over half at the most).
  const int nameW = textWidth(r, nf2, a->stopName) + 7 + glyph::lineMarkWidth(r, mark, kMarkH, false);
  const int whereRoom = std::clamp(innerW - nameW - 12, innerW / 3, innerW / 2 + 30);
  const int whereW = ui::textTo(r, wf, x + innerW, baseline(nf2, y), where, kInk, whereRoom);
  stopNameAndMark(r, nf2, x, baseline(nf2, y), a->stopName, mark, y + (lineBox(nf2) - kMarkH) / 2 + 1, kMarkH,
                  innerW - whereW - 12);
  y = p.y + kTop + st[2].top;
  // The arrivals, large; or what a tap does.
  const int base = baseline(tf2, y);
  if (state != StopState::Fresh) {
    fitText(r, tf2, x, base, action, innerW, stepsLeft(st[2]));
  } else {
    // As many of the three as fit whole: the last ones are the ones to go.
    constexpr int kBetween = 28;
    int tx = x;
    for (int i = 0; i < up.count; ++i) {
      char t[24];
      arrivalText(up, i, offset, t, sizeof(t));
      if (i > 0 && tx + textWidth(r, tf2, t) > x + innerW) break;
      tx += ui::textFrom(r, tf2, tx, base, t, kInk, x + innerW - tx) + kBetween;
    }
  }
  free(a);
  return true;
}

// --- The Calendar tile (CalTile-*.dc.html; CfCalendarTile.h) -------------------------------------------------------
// The events come from cf::calendar as they were last fetched; the tile never fetches by itself. Ended events drop
// off as the clock passes, one in progress says "Now".

constexpr int kCalDayMax = 24;   // events read for one day
constexpr int kCalItems = 16;    // events a Small or Wide tile chooses from
constexpr int kCalNextMax = 6;   // rows of the next day under a Large tile's own day
constexpr int kCalLargePages = 3;  // today, tomorrow, the day after

struct CalItem {
  calendar::Event ev;
  CalSlot slot;
};

// Everything the tile works with, in one PSRAM block.
struct CalWork {
  calendar::Event day[kCalDayMax];
  calendar::Event next[kCalNextMax];
  CalItem items[kCalItems];
  int count = 0;
  calendar::DateTime today;
  bool haveToday = false;
  int64_t now = 0;
  CalState state = CalState::NotSetUp;
  bool failed = false;
  bool stale = false;  // the events were fetched a day ago or longer
  calendar::DateTime fetchedAt;
  int32_t ageMinutes = 0;
  int calendars = 0;
  char names[160] = {};
};

CalWork* newCalWork() {
  auto* w = static_cast<CalWork*>(heap_caps_malloc(sizeof(CalWork), MALLOC_CAP_SPIRAM));
  if (w) new (w) CalWork();
  return w;
}

int64_t calMinutesOf(const calendar::DateTime& d) { return calMinutes(d.year, d.month, d.day, d.hour, d.minute); }

const char* calDayName(const int weekday) {
  static const StrId kIds[7] = {StrId::STR_CAL_DAY_1, StrId::STR_CAL_DAY_2, StrId::STR_CAL_DAY_3, StrId::STR_CAL_DAY_4,
                                StrId::STR_CAL_DAY_5, StrId::STR_CAL_DAY_6, StrId::STR_CAL_DAY_7};
  return weekday >= 0 && weekday <= 6 ? I18N.get(kIds[weekday]) : "";
}

// "Thu 3 Dec" ("Do 3.12." and so on: cf::dates): the day `ahead` days after `from`.
void calDateText(const calendar::DateTime& from, const int ahead, char* out, const size_t cap) {
  const int32_t day = cal::daysFromCivil(from.year, from.month, from.day) + ahead;
  int y, m, d;
  cal::civilFromDays(day, y, m, d);
  char date[24];
  cf::dates::dayMonth(d, m - 1, date, sizeof(date), true);
  snprintf(out, cap, "%s %s", calDayName(cal::weekdayOf(day)), date);
}

CalWords calWords() {
  CalWords words;
  words.now = tr(STR_CF_TILE_NOW);
  words.allDay = tr(STR_CAL_ALL_DAY);
  words.tomorrow = tr(STR_CAL_TOMORROW);
  return words;
}

// The events still to come, in the calendar's order: today's all-day ones and the next four others (what a Wide
// tile pages through; a Small tile's one event is among them).
void calGather(CalWork& w) {
  w.count = 0;
  w.haveToday = calendar::today(w.today);
  if (!w.haveToday) return;
  w.now = calMinutesOf(w.today);
  const int days = calendar::windowDays();
  int others = 0;
  for (int day = 0; day <= days && day < 255 && w.count < kCalItems && others < kCalWideTimed; ++day) {
    const int n = calendar::eventsOn(day, w.day, kCalDayMax);
    for (int i = 0; i < n && w.count < kCalItems && others < kCalWideTimed; ++i) {
      const calendar::Event& ev = w.day[i];
      // A longer event is listed on each of its days: here once, on today or on its own first day.
      if (day > 0 && (ev.part == calendar::Part::Middle || ev.part == calendar::Part::Last)) continue;
      const CalPhase phase = calPhase(ev.wholeDay, calMinutesOf(ev.start), calMinutesOf(ev.end), w.now);
      if (phase == CalPhase::Ended) continue;
      CalItem& item = w.items[w.count++];
      item.ev = ev;
      item.slot.day = static_cast<uint8_t>(day);
      item.slot.phase = phase;
      if (day != 0 || phase != CalPhase::AllDay) ++others;
    }
  }
}

// The tile's state, after calGather().
void calStatus(CalWork& w) {
  w.calendars = calendar::enabledCalendars(w.names, sizeof(w.names));
  bool updating = g_updating || calendar::fetching();
#ifdef SIMULATOR
  // CF_PREVIEW_UPDATING=1: the tile as it is while a fetch runs (a shot cannot be taken during one).
  static const bool previewUpdating = getenv("CF_PREVIEW_UPDATING") != nullptr;
  updating = updating || previewUpdating;
#endif
  const bool fetched = calendar::lastFetch(w.fetchedAt, w.ageMinutes);
  const calendar::FetchResult result = calendar::lastResult();
  w.failed = result == calendar::FetchResult::Failed || result == calendar::FetchResult::NoClock ||
             result == calendar::FetchResult::LowMemory;
  // A card whose calendars are all switched off has nothing to load: Settings > Calendars is the way on.
  w.state = calState(calendar::configured() && w.calendars > 0, updating, fetched, w.failed, w.count > 0);
  w.stale = fetched && w.ageMinutes >= 24 * 60;
}

CalWork* calRead() {
  CalWork* w = newCalWork();
  if (!w) return nullptr;
  calGather(*w);
  calStatus(*w);
  return w;
}

// The head's right side: the day ("THU 3 DEC"; `ahead` days after today), or in its place that the last fetch
// failed, or when the events were fetched once that is a day ago ("Updated Tue"; after a week "Updated 24 Nov").
void calHeadStatus(const CalWork& w, const int ahead, char* out, const size_t cap) {
  out[0] = '\0';
  if (w.state == CalState::NotSetUp) return;
  if (w.state != CalState::Updating && w.failed) {
    copy(out, cap, tr(STR_COSMOS_RESULT_FAILED));
  } else if (w.state != CalState::Updating && w.stale) {
    char when[24];
    if (w.ageMinutes >= 7 * 24 * 60) {
      cf::dates::dayMonth(w.fetchedAt.day, w.fetchedAt.month - 1, when, sizeof(when), true);
    } else {
      copy(when, sizeof(when), calDayName(w.fetchedAt.weekday));
    }
    snprintf(out, cap, tr(STR_CF_UPDATED_FORMAT), when);
  } else if (w.haveToday) {
    calDateText(w.today, ahead, out, cap);
    upperInto(out);
  }
}

// "4 calendars"
void calCountText(const int n, char* out, const size_t cap) {
  if (n == 1) {
    copy(out, cap, tr(STR_CF_TILE_CAL_ONE));
  } else {
    snprintf(out, cap, tr(STR_CF_TILE_CAL_COUNT_FORMAT), n);
  }
}

// What the tile says in place of events: the large words (what a tap does, where it does something).
const char* calCue(const CalState state) {
  switch (state) {
    case CalState::NotSetUp:
      return tr(STR_CF_TILE_NOT_YET);
    case CalState::Updating:
      return tr(STR_CF_TILE_UPDATING);
    case CalState::Failed:
      return tr(STR_TAP_TO_RETRY);
    case CalState::NeverFetched:
      return tapLoad();
    case CalState::Nothing:
      return tr(STR_CF_TILE_CAL_NOTHING_COMING);
    case CalState::Events:
      break;
  }
  return "";
}

void calTimes(const calendar::Event& ev, char* start, const size_t startCap, char* end, const size_t endCap) {
  calendar::store::formatTime(ev.start.hour, ev.start.minute, start, startCap);
  calendar::store::formatTime(ev.end.hour, ev.end.minute, end, endCap);
  // An event with no length has one time.
  if (calMinutesOf(ev.end) <= calMinutesOf(ev.start)) end[0] = '\0';
}

// Small: "CALENDAR" (or when the events were fetched); the next event's time, large; its title. In the other
// states what a tap does, large, and one small line.
void drawCalendarSmall(const GfxRenderer& r, const Placed& p, const CalWork& w) {
  const int x = p.x + kPadX;
  const int innerW = p.w - 2 * kPadX;
  const Face lf = face::label();
  const Face bf = face::cardTitle();
  char label[48];
  copy(label, sizeof(label), tr(STR_CF_CALENDAR));
  char big[64] = {};
  char sub[96] = {};
  bool strong = false;
  switch (w.state) {
    case CalState::NotSetUp:
      copy(big, sizeof(big), tr(STR_CF_TILE_NOT_YET));
      copy(sub, sizeof(sub), tr(STR_CF_TILE_SET_UP));
      strong = true;
      break;
    case CalState::Failed:
      copy(big, sizeof(big), calCue(w.state));
      copy(sub, sizeof(sub), tr(STR_COSMOS_RESULT_FAILED));
      break;
    case CalState::Nothing:
      copy(big, sizeof(big), tr(STR_CF_TILE_CAL_NOTHING));
      copy(sub, sizeof(sub), tr(STR_CF_TILE_CAL_COMING_UP));
      break;
    case CalState::Updating:
    case CalState::NeverFetched:
      copy(big, sizeof(big), calCue(w.state));
      calCountText(w.calendars, sub, sizeof(sub));
      break;
    case CalState::Events: {
      CalSlot slots[kCalItems];
      for (int i = 0; i < w.count; ++i) slots[i] = w.items[i].slot;
      const int pick = calSmallPick(slots, w.count);
      if (pick < 0) break;
      const CalItem& item = w.items[pick];
      char start[16];
      calendar::store::formatTime(item.ev.start.hour, item.ev.start.minute, start, sizeof(start));
      calSmallWhen(item.slot, start, calDayName(item.ev.start.weekday), calWords(), big, sizeof(big));
      copy(sub, sizeof(sub), item.ev.title);
      break;
    }
  }
  // With events on the tile, the head is where it says that they are old or that the last fetch failed.
  if (w.state == CalState::Events || w.state == CalState::Nothing) {
    if (w.failed || w.stale) calHeadStatus(w, 0, label, sizeof(label));
  }
  upperInto(label);
  const Face sf = strong ? face::caption() : face::tiny();
  fit::StackLine st[3] = {lineOf(lf, 0, 0, 1), lineOf(bf, 2), lineOf(sf)};
  fit::layoutStack(st, 3, roomH(p));
  const Face lf2 = faceOf(lf, st[0]), bf2 = faceOf(bf, st[1]), sf2 = faceOf(sf, st[2]);
  fitText(r, lf2, x, baseline(lf2, p.y + kTop + st[0].top), label, innerW, stepsLeft(st[0]));
  fitText(r, bf2, x, baseline(bf2, p.y + kTop + st[1].top), big, innerW, stepsLeft(st[1]));
  fitText(r, sf2, x, baseline(sf2, p.y + kTop + st[2].top), sub, innerW, stepsLeft(st[2]));
}

// The Wide tile's head: "CALENDAR" at the left; at the right the day, or the status, and the page.
void calWideHead(const GfxRenderer& r, const Placed& p, const fit::StackLine& line, const char* status, const int page,
                 const int pages) {
  const int x = p.x + kPadX;
  const int innerW = p.w - 2 * kPadX;
  const Face lf = faceOf(face::label(), line);
  const Face hf = face::smaller(face::smallStrong(), line.step);
  char label[40];
  copy(label, sizeof(label), tr(STR_CF_CALENDAR));
  upperInto(label);
  char head[64];
  pageMark(head, sizeof(head), status, page, pages);
  int labelW = innerW;
  const int base = baseline(lf, p.y + kTop + line.top);
  if (head[0]) labelW -= ui::textTo(r, hf, x + innerW, base, head, kInk, innerW * 2 / 3) + 8;
  fitText(r, lf, x, base, label, labelW, stepsLeft(line));
}

// Wide: one event a page. Its title on up to two lines, and under it when it is and which calendar it is from. In
// the other states what a tap does, large, over the calendars' names.
void drawCalendarWide(const GfxRenderer& r, const Placed& p, const CalWork& w, const int page) {
  const int x = p.x + kPadX;
  const int innerW = p.w - 2 * kPadX;
  const Face lf = face::label();
  const Face tf = face::rowLabel();
  const Face cf = face::homeTitle();
  const Face mf = face::small();
  char status[48];
  calHeadStatus(w, 0, status, sizeof(status));
  if (w.state == CalState::NotSetUp) {
    // As a Transit tile that is not set up: the name, "Not set up", and what a tap leads to.
    fit::StackLine st[3] = {lineOf(lf, 0, 0, 1), lineOf(tf, 3), lineOf(cf, 3)};
    fit::layoutStack(st, 3, roomH(p));
    const Face f1 = faceOf(tf, st[1]), f2 = faceOf(cf, st[2]);
    calWideHead(r, p, st[0], "", 0, 1);
    fitText(r, f1, x, baseline(f1, p.y + kTop + st[1].top), tr(STR_CF_TILE_NOT_YET), innerW, stepsLeft(st[1]));
    fitText(r, f2, x, baseline(f2, p.y + kTop + st[2].top), tr(STR_CF_TILE_SET_UP), innerW, stepsLeft(st[2]));
    return;
  }
  if (w.state != CalState::Events) {
    // The calendars' names are the line the tile can do without.
    fit::StackLine st[3] = {lineOf(lf, 0, 0, 1), lineOf(cf, 3), lineOf(mf, 0, 1)};
    fit::layoutStack(st, 3, roomH(p));
    const Face f1 = faceOf(cf, st[1]), f2 = faceOf(mf, st[2]);
    calWideHead(r, p, st[0], status, 0, 1);
    fitText(r, f1, x, baseline(f1, p.y + kTop + st[1].top), calCue(w.state), innerW, stepsLeft(st[1]));
    if (!st[2].dropped) {
      // On the tile's last line, as an event's own last line is.
      ui::textFrom(r, f2, x, baseline(f2, p.y + p.h - kPadY - lineBox(f2)), w.names, kGrey, innerW);
    }
    return;
  }
  CalSlot slots[kCalItems];
  for (int i = 0; i < w.count; ++i) slots[i] = w.items[i].slot;
  uint8_t order[kCalWidePages];
  const int pages = calWidePages(slots, w.count, order);
  if (pages <= 0) return;
  const CalItem& item = w.items[order[page % pages]];
  char start[16];
  char end[16];
  calTimes(item.ev, start, sizeof(start), end, sizeof(end));
  char date[24];
  calDateText(w.today, item.slot.day, date, sizeof(date));
  char meta[160];
  calWideWhen(item.slot, start, end, date, item.ev.calendar, calWords(), meta, sizeof(meta));
  // One line of title where it fits whole; else two lines, in the face that leaves the last line its place.
  fit::StackLine one[3] = {lineOf(lf, 0, 0, 1), lineOf(tf, 2), lineOf(mf)};
  fit::layoutStack(one, 3, roomH(p));
  const Face t1 = faceOf(tf, one[1]);
  const int metaTop = p.y + p.h - kPadY - lineBox(mf);
  if (textWidth(r, t1, item.ev.title) <= innerW) {
    calWideHead(r, p, one[0], status, page, pages);
    ui::textFrom(r, t1, x, baseline(t1, p.y + kTop + one[1].top), item.ev.title, kInk, innerW);
  } else {
    fit::StackLine two[4] = {lineOf(lf, 0, 0, 1), lineOf(tf, 1), lineOf(tf, 0, 1), lineOf(mf)};
    fit::layoutStack(two, 4, roomH(p));
    calWideHead(r, p, two[0], status, page, pages);
    const Face t2 = face::smaller(tf, two[2].dropped ? two[1].step : std::max(two[1].step, two[2].step));
    paragraph(r, t2, x, baseline(t2, p.y + kTop + two[1].top), innerW, lineBox(t2), item.ev.title,
              two[2].dropped ? 1 : 2);
  }
  ui::textFrom(r, mf, x, baseline(mf, metaTop), meta, kInk, innerW);
}

// One row of the Large tile's agenda: when, the title, and at the right the calendar's name.
struct CalRow {
  char when[24] = {};
  bool chip = false;  // "All day": white on black
  const calendar::Event* ev = nullptr;
};

void calRowOf(const calendar::Event& ev, const bool now, CalRow& row) {
  row = CalRow{};
  row.ev = &ev;
  if (ev.wholeDay) {
    copy(row.when, sizeof(row.when), tr(STR_CAL_ALL_DAY));
    row.chip = true;
  } else if (now) {
    copy(row.when, sizeof(row.when), tr(STR_CF_TILE_NOW));
  } else if (ev.part == calendar::Part::Last) {
    char end[16];
    calendar::store::formatTime(ev.end.hour, ev.end.minute, end, sizeof(end));
    snprintf(row.when, sizeof(row.when), tr(STR_CAL_UNTIL), end);
  } else {
    calendar::store::formatTime(ev.start.hour, ev.start.minute, row.when, sizeof(row.when));
  }
}

constexpr int kCalChipPad = 6;
constexpr int kCalColumnGap = 10;

int calWhenWidth(const GfxRenderer& r, const CalRow& row) {
  return row.chip ? textWidth(r, face::smallStrong(), row.when) + 2 * kCalChipPad : textWidth(r, face::tiny(), row.when);
}

void drawCalRow(const GfxRenderer& r, const int x, const int y, const int rowH, const int innerW, const int whenW,
                const CalRow& row) {
  const Face wf = face::tiny();
  const Face tf = face::caption();
  const Face nf = face::small();
  const int base = baseline(tf, y + (rowH - lineBox(tf)) / 2);
  if (row.chip) {
    const Face chipFace = face::smallStrong();
    const int chipH = lineBox(chipFace) + 2;
    const int chipY = y + (rowH - chipH) / 2;
    fill(r, x, chipY, textWidth(r, chipFace, row.when) + 2 * kCalChipPad, chipH, kInk);
    textWhite(r, chipFace, x + kCalChipPad, baseline(chipFace, chipY + 1), row.when);
  } else {
    ui::textFrom(r, wf, x, base, row.when, kInk, whenW);
  }
  const int tagMax = innerW / 4;
  const int tagW = std::min(textWidth(r, nf, row.ev->calendar), tagMax);
  ui::textTo(r, nf, x + innerW, base, row.ev->calendar, kGrey, tagMax);
  const int titleX = x + whenW + kCalColumnGap;
  ui::textFrom(r, tf, titleX, base, row.ev->title, kInk, x + innerW - tagW - (tagW ? kCalColumnGap : 0) - titleX);
}

// Large: the agenda of one day a page (today, tomorrow, the day after), and under it the start of the next day that
// has events. In the other states what a tap does, large, and the calendars' names on the last line.
void drawCalendarLarge(const GfxRenderer& r, const Placed& p, CalWork& w, const int page) {
  const int x = p.x + kPadX;
  const int innerW = p.w - 2 * kPadX;
  char status[48];
  if (w.state != CalState::Events) {
    calHeadStatus(w, 0, status, sizeof(status));
    const int y = largeHead(r, p, tr(STR_CF_CALENDAR), status) + 10;
    const Face bf = face::homeTitle();
    const bool setUp = w.state == CalState::NotSetUp;
    const Face sf = setUp ? face::caption() : face::tiny();
    const int subTop = p.y + p.h - kPadY - lineBox(sf);
    // The large words keep clear of the last line at every text size.
    int steps = 0;
    while (steps < fit::kMaxSteps && y + lineBox(face::smaller(bf, steps)) > subTop) ++steps;
    const Face bf2 = face::smaller(bf, steps);
    fitText(r, bf2, x, baseline(bf2, y), calCue(w.state), innerW, fit::kMaxSteps - steps);
    ui::textFrom(r, sf, x, baseline(sf, subTop), setUp ? tr(STR_CF_TILE_SET_UP) : w.names, setUp ? kInk : kGrey,
                 innerW);
    return;
  }
  const int day = page % kCalLargePages;
  calHeadStatus(w, day, status, sizeof(status));
  char mark[64];
  pageMark(mark, sizeof(mark), status, page, kCalLargePages);
  char label[64];
  if (day == 0) {
    snprintf(label, sizeof(label), "%s \xC2\xB7 %s", tr(STR_CF_CALENDAR), tr(STR_CAL_TODAY));
  } else if (day == 1) {
    snprintf(label, sizeof(label), "%s \xC2\xB7 %s", tr(STR_CF_CALENDAR), tr(STR_CAL_TOMORROW));
  } else {
    copy(label, sizeof(label), tr(STR_CF_CALENDAR));
  }
  const int top = largeHead(r, p, label, mark) + 6;
  // The day's events; of today's, the ones that have not ended.
  CalRow rows[kCalDayMax];
  int count = 0;
  const int n = calendar::eventsOn(day, w.day, kCalDayMax);
  for (int i = 0; i < n; ++i) {
    const calendar::Event& ev = w.day[i];
    CalPhase phase = CalPhase::Ahead;
    if (day == 0) phase = calPhase(ev.wholeDay, calMinutesOf(ev.start), calMinutesOf(ev.end), w.now);
    if (phase == CalPhase::Ended) continue;
    calRowOf(ev, phase == CalPhase::Now, rows[count++]);
  }
  // The next day that has events.
  CalRow nextRows[kCalNextMax];
  int nextCount = 0;
  int nextDay = 0;
  const int days = calendar::windowDays();
  for (int d = day + 1; d <= days && nextCount == 0; ++d) {
    nextCount = calendar::eventsOn(d, w.next, kCalNextMax);
    nextDay = d;
  }
  for (int i = 0; i < nextCount; ++i) calRowOf(w.next[i], false, nextRows[i]);

  const Face hf = face::smallLabel();
  const int rowH = lineBox(face::caption()) + 5;
  const int headingH = 6 + 1 + 5 + lineBox(hf);
  const CalAgenda plan = calAgenda(p.y + p.h - kPadY - top, rowH, headingH, count, nextCount);
  // One column for every time on the page.
  int whenW = 0;
  for (int i = 0; i < plan.rows && i < count; ++i) whenW = std::max(whenW, calWhenWidth(r, rows[i]));
  for (int i = 0; i < plan.nextRows; ++i) whenW = std::max(whenW, calWhenWidth(r, nextRows[i]));
  whenW = std::min(whenW, innerW / 3);
  int y = top;
  if (count == 0 && plan.rows > 0) {
    const Face nf = face::bodyStrong();
    fitText(r, nf, x, baseline(nf, y + (rowH - lineBox(nf)) / 2), day == 0 ? tr(STR_CF_TILE_CAL_NOTHING_TODAY) : tr(STR_CF_TILE_CAL_NO_EVENTS),
            innerW);
    y += rowH;
  }
  for (int i = 0; i < plan.rows && i < count; ++i) {
    drawCalRow(r, x, y, rowH, innerW, whenW, rows[i]);
    y += rowH;
  }
  if (!plan.heading) return;
  rule(r, p, y + 6);
  char heading[32];
  if (nextDay == 1) {
    copy(heading, sizeof(heading), tr(STR_CAL_TOMORROW));
  } else {
    calDateText(w.today, nextDay, heading, sizeof(heading));
  }
  upperInto(heading);
  ui::textFrom(r, hf, x, baseline(hf, y + 6 + 1 + 5), heading, kInk, innerW);
  y += headingH;
  for (int i = 0; i < plan.nextRows; ++i) {
    drawCalRow(r, x, y, rowH, innerW, whenW, nextRows[i]);
    y += rowH;
  }
}

bool drawCalendar(const GfxRenderer& r, const Placed& p, const Entry& e, const int page) {
  CalWork* w = calRead();
  if (!w) return false;
  if (e.size == Size::Large) {
    drawCalendarLarge(r, p, *w, page);
  } else if (e.size == Size::Wide) {
    drawCalendarWide(r, p, *w, page);
  } else {
    drawCalendarSmall(r, p, *w);
  }
  free(w);
  return true;
}

// The Calendar tile draws itself in every state (drawCalendar); this gives the page count: a Wide tile's events,
// a Large tile's three days.
void calendarTile(const Entry& e, Content& c) {
  copy(c.label, sizeof(c.label), tr(STR_CF_CALENDAR));
  c.plain = false;
  CalWork* w = calRead();
  // The words, should the tile's own drawing have no memory to work with.
  copy(c.big, sizeof(c.big), w ? calCue(w->state) : "");
  if (w && w->state == CalState::Events) {
    if (e.size == Size::Large) {
      c.pages = kCalLargePages;
    } else if (e.size == Size::Wide) {
      CalSlot slots[kCalItems];
      for (int i = 0; i < w->count; ++i) slots[i] = w->items[i].slot;
      uint8_t order[kCalWidePages];
      c.pages = static_cast<uint8_t>(std::max(1, calWidePages(slots, w->count, order)));
    }
  }
  free(w);
}

glyph::Section sectionSign(const Kind k) {
  switch (k) {
    case Kind::Music:
      return glyph::Section::Music;
    case Kind::Audiobooks:
      return glyph::Section::Audiobooks;
    case Kind::Podcasts:
      return glyph::Section::Podcasts;
    case Kind::More:
      return glyph::Section::More;
    case Kind::Settings:
      return glyph::Section::Settings;
    default:
      return glyph::Section::Books;
  }
}

}  // namespace

bool podcastShowAt(const int page, char* folder, const size_t cap) {
  const audio::podcast::Library& lib = audio::podcast::Library::get();
  if (!lib.loaded() || cap == 0) return false;
  int rows[kEpisodePages];
  const int fresh = newEpisodeRows(lib, rows, kEpisodePages);
  if (fresh <= 0) return false;
  const audio::podcast::Row& row = lib.row(rows[page % episodePages(fresh)]);
  if (row.show >= lib.showCount()) return false;
  snprintf(folder, cap, "%s", lib.show(row.show).folder);
  return folder[0] != 0;
}

CalendarTap calendarTap(const Entry& e, const int page, int& day) {
  day = 0;
  CalWork* w = calRead();
  if (!w) return CalendarTap::Open;
  CalendarTap tap = CalendarTap::Open;
  if (w->state == CalState::NotSetUp) {
    tap = CalendarTap::SetUp;
  } else if (calTapFetches(w->state)) {
    tap = CalendarTap::Fetch;
  } else if (w->state == CalState::Events) {
    // The day the tile shows: the event's on Small and Wide, the page's on Large.
    CalSlot slots[kCalItems];
    for (int i = 0; i < w->count; ++i) slots[i] = w->items[i].slot;
    if (e.size == Size::Large) {
      day = page % kCalLargePages;
    } else if (e.size == Size::Wide) {
      uint8_t order[kCalWidePages];
      const int pages = calWidePages(slots, w->count, order);
      if (pages > 0) day = slots[order[page % pages]].day;
    } else {
      const int pick = calSmallPick(slots, w->count);
      if (pick >= 0) day = slots[pick].day;
    }
  }
  free(w);
  return tap;
}

void content(const Entry& e, const int page, Content& c) {
  c = Content{};
  switch (e.kind) {
    case Kind::Calendar:
      calendarTile(e, c);
      break;
    case Kind::DateTime:
      dateTime(e, c);
      break;
    case Kind::LeAudio:
      leAudio(c);
      break;
    case Kind::NewEpisodes:
      newEpisodes(e, c);
      break;
    case Kind::FrontLight:
      frontLight(c);
      break;
    case Kind::Todo:
      todo(e, page, c);
      break;
    case Kind::Focus:
      focus(c);
      break;
    case Kind::Weather:
      weather(e, page, c);
      break;
    case Kind::Moon:
      moon(e, page, c);
      break;
    case Kind::Sign:
      sign(e, c);
      break;
    case Kind::Stop1:
    case Kind::Stop2:
      stop(e, e.kind == Kind::Stop2 ? 1 : 0, page, c);
      break;
    default:
      copy(c.label, sizeof(c.label), name(e.kind));
      break;
  }
  if (g_updating && needsWifi(e.kind) && e.kind != Kind::Weather) {
    copy(c.small, sizeof(c.small), tr(STR_CF_TILE_UPDATING));
    c.nRows = 0;
  }
}

void setUpdating(const bool on) { g_updating = on; }

bool stopTileSetUp(const Kind k) { return cosmos::stopConfigured(k == Kind::Stop2 ? 1 : 0); }

void draw(const GfxRenderer& r, const Placed& p, const Entry& e, const Content& c, const int page) {
  r.fillRect(p.x, p.y, p.w, p.h, false);
  frame(r, p.x, p.y, p.w, p.h, 2);
  const int padX = kPadX;
  const int innerW = p.w - 2 * padX;
  // Right to left the tile keeps its place and mirrors inside its frame.
  const ui::MirrorSpan span(p.x, p.w);
  if (isSection(e.kind)) {
    // A section: its name, large, at the top left; its sign, solid, at the bottom right. In taller tiles (a larger
    // screen's Home) the sign and the margins grow with the tile: 55 px and 14 / 12 in 118 px tiles.
    const int sign = 46 * p.cellH / kTileH;
    const int sx = kPadX * p.cellH / kTileH;
    const int sy = kPadY * p.cellH / kTileH;
    const Face f = face::cardTitle();
    fitText(r, f, p.x + sx, baseline(f, p.y + sy), c.label, p.w - 2 * sx);
    glyph::section(r, sectionSign(e.kind), ui::mx(p.x + p.w - sx - sign, sign), p.y + p.h - sy - sign, sign);
    return;
  }
  if (e.kind == Kind::NewEpisodes && e.size == Size::Wide && !c.plain && drawPodcasts(r, p, page)) return;
  if (e.kind == Kind::Sign && !c.plain && drawHoroscopeTile(r, p, e, page)) return;
  if ((e.kind == Kind::Stop1 || e.kind == Kind::Stop2) && !c.plain && drawTransit(r, p, e, page)) return;
  if (e.kind == Kind::Calendar && drawCalendar(r, p, e, page)) return;
  if (e.size == Size::Large && !c.plain) {
    bool drawn = false;
    switch (e.kind) {
      case Kind::Weather:
        drawn = drawWeather(r, p, page);
        break;
      case Kind::Todo:
        drawn = drawTodo(r, p, page);
        break;
      case Kind::Moon:
        drawn = drawMoon(r, p, page, c.pages);
        break;
      default:
        break;
    }
    if (drawn) return;
  }
  // A widget: a small upper-case label (and the page mark), one large line, one small line.
  const Face lf = face::label();
  const Face bf = face::cardTitle();
  const Face sf = face::tiny();
  char label[40];
  copy(label, sizeof(label), c.label);
  upperInto(label);
  // The three lines inside the tile's margins; the small line is the one a tile can do without.
  const bool hasSmall = c.small[0] != 0;
  fit::StackLine st[3] = {lineOf(lf, 0, 0, 1), lineOf(bf, 2), lineOf(sf, 0, 1)};
  fit::layoutStack(st, hasSmall ? 3 : 2, e.size == Size::Large ? p.cellH - kTop - kPadY : roomH(p));
  const Face lf2 = faceOf(lf, st[0]), bf2 = faceOf(bf, st[1]), sf2 = faceOf(sf, st[2]);
  int labelW = innerW;
  if (c.pages > 1) {
    char mark[12];
    snprintf(mark, sizeof(mark), "%d/%d", page % c.pages + 1, static_cast<int>(c.pages));
    labelW -= ui::textTo(r, lf2, p.x + p.w - padX, baseline(lf2, p.y + kTop), mark) + 8;
  }
  fitText(r, lf2, p.x + padX, baseline(lf2, p.y + kTop), label, labelW, stepsLeft(st[0]));
  int y = p.y + kTop + st[1].top;
  // The weather's symbol goes before the large line where the line still fits whole beside it.
  constexpr int kSymbol = 28;
  int bigX = p.x + padX;
  int bigW = innerW;
  if (c.symbol >= 0 && textWidth(r, face::smaller(bf2, stepsLeft(st[1])), c.big) + kSymbol + 8 <= innerW) {
    glyph::weather(r, static_cast<glyph::Wx>(c.symbol), ui::mx(bigX, kSymbol), y + (lineBox(bf2) - kSymbol) / 2,
                   kSymbol);
    bigX += kSymbol + 8;
    bigW -= kSymbol + 8;
  }
  fitText(r, bf2, bigX, baseline(bf2, y), c.big, bigW, stepsLeft(st[1]));
  y += lineBox(bf2);
  if (hasSmall && !st[2].dropped) {
    y = p.y + kTop + st[2].top;
    fitText(r, sf2, p.x + padX, baseline(sf2, y), c.small, innerW, stepsLeft(st[2]));
  }
  if (e.size != Size::Large || !c.nRows) return;
  // A Large widget's plain lines under the two (the sky today).
  y += lineBox(sf) + 6;
  const Face rf = face::note();
  const int step = lineBox(rf) + 4;
  for (int i = 0; i < c.nRows && y + lineBox(rf) <= p.y + p.h - kPadY; ++i) {
    ui::textFrom(r, rf, p.x + padX, baseline(rf, y), c.rows[i], kInk, innerW);
    y += step;
  }
}

bool tapWidget(const Kind k) {
  if (k == Kind::Focus) {
    apps::widgets::pomodoroToggle();
    return true;
  }
  if (k != Kind::FrontLight || !Frontlight.present()) return false;
  const bool on = !Frontlight.isOn();
  Frontlight.setOn(on);
  SETTINGS.frontlightOn = on ? 1 : 0;
  SETTINGS.saveToFile();
  return true;
}

}  // namespace cf::home::tiles

#endif  // CROSSFADE_AUDIO
