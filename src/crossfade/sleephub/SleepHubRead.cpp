// The tiles sleep screen's data, from what each app has saved: the clock and battery, the book read last (its
// place, chapter and cover thumbnail) or what plays, the weather and transit board of the last widget fetch, the
// calendars' events, the podcast index and today's horoscope reading. Nothing is fetched. The larger structs the
// stores copy out (a reading is about 8 KB) go to PSRAM for the moment they are read, as the Home tiles do.

#include "SleepHubData.h"
#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <Epub.h>
#include <FsHelpers.h>
#include <HalClock.h>
#include <HalGPIO.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Memory.h>
#include <esp_heap_caps.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <new>
#include <string>

#include "CrossPointSettings.h"
#include "RecentBooksStore.h"
#include "audio/AudioDevice.h"
#include "audio/AudioPlayer.h"
#include "audio/CoverArt.h"
#include "audio/PodcastLibrary.h"
#include "components/UITheme.h"
#include "crossfade/calendar/CalendarData.h"
#include "crossfade/cosmos/CosmosData.h"
#include "crossfade/home/CfCalendarTile.h"
#include "crossfade/home/CfCovers.h"
#include "crossfade/home/CfTiles.h"
#include "crossfade/home/CfWeatherParts.h"
#include "crossfade/ui/CfDates.h"
#include "crossfade/ui/CfUi.h"
#include "util/BookProgress.h"
#include "util/BookProgressCache.h"

namespace crossfade::sleephub {

namespace {

namespace tiles = cf::home::tiles;

template <typename T>
T* psramNew() {
  void* p = heap_caps_malloc(sizeof(T), MALLOC_CAP_SPIRAM);
  return p ? new (p) T() : nullptr;
}

template <typename T>
void psramFree(T* p) {
  if (!p) return;
  p->~T();
  free(p);
}

void copy(char* dst, const size_t cap, const char* src) { snprintf(dst, cap, "%s", src ? src : ""); }

// UTC now, or 0 without a trusted clock.
uint32_t nowUtc() { return halClock.isAvailable() ? static_cast<uint32_t>(time(nullptr)) : 0; }

void readHeader(Header& h) {
  struct tm now{};
  h.haveDate = halClock.isAvailable() && halClock.localTime(now);
  if (h.haveDate) {
    h.weekday = static_cast<uint8_t>(now.tm_wday);
    h.day = static_cast<uint8_t>(now.tm_mday);
    h.month = static_cast<uint8_t>(now.tm_mon);
    h.hour = static_cast<uint8_t>(now.tm_hour);
    h.minute = static_cast<uint8_t>(now.tm_min);
  }
  h.twelveHour = SETTINGS.clockFormat == 1;
  const uint16_t raw = powerManager.getBatteryPercentage();
  h.battery = static_cast<int8_t>(raw > 100 ? 100 : raw);
  h.charging = gpio.isUsbConnected();
  h.showPercent = SETTINGS.hideBatteryPercentage != CrossPointSettings::HIDE_ALWAYS;
}

// --- The book --------------------------------------------------------------------------------------------------

// The chapter at a book's saved place, remembered against that place (the book's metadata is opened only when the
// place has moved).
struct ChapterMemo {
  uint32_t key = 0;
  char title[sizeof(Lead::chapter)] = {};
};
ChapterMemo g_chapter;
uint32_t g_coverTried = 0;  // the book whose thumbnail was last made (or tried)

void chapterOf(const std::string& path, char* out, const size_t cap) {
  out[0] = '\0';
  if (!FsHelpers::hasReflowableBookExtension(path)) return;
  // The constructor only derives the cache path.
  auto epub = makeUniqueNoThrow<Epub>(path, "/.crosspoint");
  if (!epub) return;
  const std::string place = epub->getCachePath() + "/progress.bin";
  uint8_t data[bookprogress::kMaxPlaceBytes] = {};
  HalFile file;
  if (!Storage.exists(place.c_str()) || !Storage.openFileForRead("SLHUB", place, file)) return;
  const int size = file.read(data, sizeof(data));
  file.close();
  if (size != 4 && size != 6 && size != 10) return;
  const uint32_t key = bookprogress::fnv(data, static_cast<size_t>(size), bookprogress::pathKey(path.c_str())) | 1u;
  if (key != g_chapter.key) {
    g_chapter.key = key;
    g_chapter.title[0] = '\0';
    // The spine and the table of contents only (no CSS).
    if (epub->load(false, true)) {
      const int spine = data[0] | (data[1] << 8);
      const int toc = epub->getTocIndexForSpineIndex(spine);
      if (toc >= 0) copy(g_chapter.title, sizeof(g_chapter.title), epub->getTocItem(toc).title.c_str());
    }
  }
  copy(out, cap, g_chapter.title);
}

// The thumbnail of a book's cover at height h, as the Home carousel and the Library look for it.
std::string coverThumb(const RecentBook& book, const int h) {
  if (!book.coverBmpPath.empty()) return UITheme::getCoverThumbPath(book.coverBmpPath, h);
  return cf::home::bookThumbPath(book.path, h);
}

bool readBook(Lead& l, const ReadOptions& o) {
  const RecentBook* book = nullptr;
  for (const RecentBook& b : RECENT_BOOKS.getBooks()) {
    if (RecentBooksStore::isMissing(b)) continue;
    book = &b;
    break;
  }
  if (!book) return false;
  l.kind = Lead::Kind::Book;
  const char* title = book->title.c_str();
  if (book->title.empty()) {
    const size_t slash = book->path.find_last_of('/');
    title = book->path.c_str() + (slash == std::string::npos ? 0 : slash + 1);
  }
  copy(l.title, sizeof(l.title), title);
  copy(l.line1, sizeof(l.line1), book->author.c_str());
  const int pct = loadBookProgress(book->path);
  l.percent = static_cast<int8_t>(pct < 0 ? -1 : pct > 100 ? 100 : pct);
  chapterOf(book->path, l.chapter, sizeof(l.chapter));
  // The cover: at this tile's size, else the size Home's carousel made (made smaller when drawn).
  const int heights[2] = {o.coverH, cf::home::bookThumbH(cf::ui::homeScale().px(cf::home::kAlbumThumb))};
  for (const int h : heights) {
    const std::string p = coverThumb(*book, h);
    if (!p.empty() && Storage.exists(p.c_str())) {
      copy(l.picture, sizeof(l.picture), p.c_str());
      return true;
    }
  }
  // Made once a book (a book with no cover is not tried again each minute).
  const uint32_t key = bookprogress::pathKey(book->path.c_str());
  if (o.mayMake && book->coverBmpPath.empty() && g_coverTried != key) {
    g_coverTried = key;
    if (cf::home::makeBookThumb(book->path, o.coverH)) {
      const std::string p = coverThumb(*book, o.coverH);
      if (!p.empty() && Storage.exists(p.c_str())) copy(l.picture, sizeof(l.picture), p.c_str());
    }
  }
  return true;
}

// --- What plays --------------------------------------------------------------------------------------------------

bool readPlaying(Lead& l, const ReadOptions& o) {
  audio::Player& player = audio::Player::get();
  if (!audio::deviceSupported() || !player.active()) return false;
  // A NowPlaying is about 1 KB.
  auto* np = psramNew<audio::NowPlaying>();
  if (!np) return false;
  player.snapshot(*np);
  if (np->source == audio::Source::None || !np->title[0]) {
    psramFree(np);
    return false;
  }
  l.kind = Lead::Kind::Playing;
  copy(l.title, sizeof(l.title), np->title);
  copy(l.line1, sizeof(l.line1), np->artist);  // artist, author or show
  // Music: the album; an audiobook: its chapter; a podcast: the episode's date.
  copy(l.line2, sizeof(l.line2), np->source == audio::Source::Book ? np->chapter : np->album);
  // The art only where a thumbnail is already on the card (never made here: sound plays): this tile's size, the
  // Home carousel's, the playing sleep screen's.
  const int sides[3] = {o.artSide, cf::ui::homeScale().px(cf::home::kAlbumThumb), 408};
  for (const int side : sides) {
    if (audio::cover::thumbnail(np->cover, side, l.picture, sizeof(l.picture), false)) break;
    l.picture[0] = '\0';
  }
  psramFree(np);
  return true;
}

// --- Weather -----------------------------------------------------------------------------------------------------

bool wet(const cf::cosmos::Condition c) {
  using C = cf::cosmos::Condition;
  switch (c) {
    case C::Drizzle:
    case C::Rain:
    case C::HeavyRain:
    case C::FreezingRain:
    case C::Snow:
    case C::Showers:
    case C::SnowShowers:
    case C::Thunder:
      return true;
    default:
      return false;
  }
}

// "Rain from 4 pm": the first wet hour of the forecast's next hours (one by one for six, then every three to 18),
// when it is dry now and the forecast is less than 12 hours old.
void weatherSoon(const cf::cosmos::Weather& w, char* out, const size_t cap) {
  out[0] = '\0';
  const uint32_t now = nowUtc();
  if (now == 0 || w.asOf == 0 || now > w.asOf + 12 * 3600) return;
  constexpr int kMax = cf::cosmos::Weather::kNext + cf::cosmos::Weather::kHours;
  uint32_t start[kMax];
  bool isWet[kMax];
  int8_t localHour[kMax];
  cf::cosmos::Condition cond[kMax];
  int n = 0;
  // The start of the fetch's own hour at the weather place.
  const int64_t local = static_cast<int64_t>(w.asOf) + w.utcOffset;
  const uint32_t fetchHour = static_cast<uint32_t>(w.asOf - ((local % 3600) + 3600) % 3600);
  for (int i = 0; i < w.nextCount && n < kMax; ++i) {
    if (w.next[i].hour < 0) continue;
    start[n] = fetchHour + static_cast<uint32_t>(i + 1) * 3600;
    isWet[n] = wet(w.next[i].condition);
    localHour[n] = w.next[i].hour;
    cond[n++] = w.next[i].condition;
  }
  for (int i = 0; i < w.hourCount && n < kMax; ++i) {
    const int after = 3 * (i + 1);  // hours after the fetch's hour
    if (w.hours[i].hour < 0 || after <= w.nextCount) continue;
    start[n] = fetchHour + static_cast<uint32_t>(after) * 3600;
    isWet[n] = wet(w.hours[i].condition);
    localHour[n] = w.hours[i].hour;
    cond[n++] = w.hours[i].condition;
  }
  const int at = plan::firstWetAfter(start, isWet, n, now, wet(w.condition));
  if (at < 0) return;
  char hour[16];
  cf::home::wx::hourText(localHour[at], hour, sizeof(hour));
  snprintf(out, cap, tr(STR_CF_SLEEP_FROM_FORMAT), cf::cosmos::conditionWords(cond[at]), hour);
}

void readWeather(WeatherTile& t) {
  auto* w = psramNew<cf::cosmos::Weather>();
  if (!w) return;
  if (cf::cosmos::weather(*w)) {
    t.on = true;
    t.temperature = w->temperature;
    t.high = w->high;
    t.low = w->low;
    copy(t.words, sizeof(t.words), w->words);
    weatherSoon(*w, t.soon, sizeof(t.soon));
    for (int i = 0; i < w->dayCount && t.dayCount < 3; ++i) {
      if (w->days[i].weekday < 0) continue;
      snprintf(t.days[t.dayCount++], sizeof(t.days[0]), "%s %d\xC2\xB0", cf::home::wx::weekdayShort(w->days[i].weekday),
               w->days[i].high);
    }
  }
  psramFree(w);
}

// --- Calendar ----------------------------------------------------------------------------------------------------

int64_t minutesOf(const cf::calendar::DateTime& d) {
  return tiles::calMinutes(d.year, d.month, d.day, d.hour, d.minute);
}

void startText(const cf::calendar::Event& ev, const tiles::CalPhase phase, const bool twelve, char* out,
               const size_t cap) {
  if (phase == tiles::CalPhase::AllDay) {
    copy(out, cap, tr(STR_CAL_ALL_DAY));
  } else if (phase == tiles::CalPhase::Now) {
    copy(out, cap, tr(STR_CF_TILE_NOW));
  } else {
    plan::clockText(ev.start.hour, ev.start.minute, twelve, out, cap);
  }
}

void readCalendar(CalendarTile& t, const bool twelve) {
  cf::calendar::load();
  if (!cf::calendar::configured()) return;
  cf::calendar::DateTime today;
  if (!cf::calendar::today(today)) return;
  constexpr int kDayMax = 24;
  struct Work {
    cf::calendar::Event day[kDayMax];
  };
  auto* w = psramNew<Work>();
  if (!w) return;
  const int64_t now = minutesOf(today);
  // Today's first timed event that has not ended; failing that today's first all-day one; failing that the first
  // event of the coming week (as the Home tile picks, CfCalendarTile.h calSmallPick).
  const int days = std::min(7, cf::calendar::windowDays());
  for (int day = 0; day <= days && !t.on; ++day) {
    const int n = cf::calendar::eventsOn(day, w->day, kDayMax);
    tiles::CalPhase phase[kDayMax];
    int pick = -1;
    int allDay = -1;
    for (int i = 0; i < n; ++i) {
      const cf::calendar::Event& ev = w->day[i];
      phase[i] = day == 0      ? tiles::calPhase(ev.wholeDay, minutesOf(ev.start), minutesOf(ev.end), now)
                 : ev.wholeDay ? tiles::CalPhase::AllDay
                               : tiles::CalPhase::Ahead;
      // A longer event is listed on each of its days: on a coming day only where it starts.
      if (day > 0 && (ev.part == cf::calendar::Part::Middle || ev.part == cf::calendar::Part::Last)) {
        phase[i] = tiles::CalPhase::Ended;
      }
      if (phase[i] == tiles::CalPhase::Ended) continue;
      if (day > 0) {
        if (pick < 0) pick = i;
      } else if (phase[i] == tiles::CalPhase::AllDay) {
        if (allDay < 0) allDay = i;
      } else if (pick < 0) {
        pick = i;
      }
    }
    if (pick < 0) pick = allDay;
    if (pick < 0) continue;
    const cf::calendar::Event& ev = w->day[pick];
    t.on = true;
    if (day == 1) {
      copy(t.day, sizeof(t.day), tr(STR_CAL_TOMORROW));
    } else if (day > 1) {
      copy(t.day, sizeof(t.day), cf::dates::dayShort((ev.start.weekday + 1) % 7));  // Monday first there
    }
    startText(ev, phase[pick], twelve, t.time, sizeof(t.time));
    copy(t.title, sizeof(t.title), ev.title);
    // What follows on the same day.
    for (int i = pick + 1; i < n; ++i) {
      if (phase[i] == tiles::CalPhase::Ended) continue;
      if (t.nextCount < 2) {
        CalendarTile::Next& next = t.next[t.nextCount++];
        startText(w->day[i], phase[i], twelve, next.when, sizeof(next.when));
        copy(next.title, sizeof(next.title), w->day[i].title);
      }
      t.more++;
    }
  }
  psramFree(w);
}

// --- Transit -----------------------------------------------------------------------------------------------------

// The first stop that is set up and has departures still to come, by the clock now; their times in the device's
// own time and clock setting.
void readTransit(TransitTile& t, const bool twelve) {
  const uint32_t now = nowUtc();
  int32_t offset = 0;
  if (now == 0 || !cf::home::wx::deviceOffset(offset)) return;
  auto* a = psramNew<cf::cosmos::Arrivals>();
  if (!a) return;
  for (int stop = 0; stop < 2 && !t.on; ++stop) {
    if (!cf::cosmos::stopConfigured(stop) || !cf::cosmos::stop(stop, *a) || !a->fetched) continue;
    uint8_t left[3];
    const int n = plan::departuresLeft(a->times, a->count, now, 3, left);
    if (n <= 0) continue;
    t.on = true;
    copy(t.stop, sizeof(t.stop), a->stopName);
    copy(t.towards, sizeof(t.towards), a->towards);
    for (int i = 0; i < n; ++i) {
      TransitTile::Departure& d = t.departures[t.count++];
      const int64_t local = static_cast<int64_t>(a->times[left[i]]) + offset;
      const int minuteOfDay = static_cast<int>(((local % 86400) + 86400) % 86400 / 60);
      plan::clockText(minuteOfDay / 60, minuteOfDay % 60, twelve, d.time, sizeof(d.time));
      copy(d.line, sizeof(d.line), a->routes[left[i]][0] ? a->routes[left[i]] : a->lineLabel);
    }
  }
  psramFree(a);
}

// --- Podcasts ----------------------------------------------------------------------------------------------------

void readPodcasts(PodcastsTile& t) {
  audio::podcast::Library& lib = audio::podcast::Library::get();
  // The index is read once, as Home does for its Podcasts tile (a few hundred ms; it stays in PSRAM).
  if (!lib.loaded() && Storage.exists(audio::podcast::kFeedsFile)) lib.load();
  if (!lib.loaded()) return;
  int firstShow = -1;
  for (int i = 0; i < lib.rowCount(); ++i) {
    const audio::podcast::Row& row = lib.row(i);
    if (row.played()) continue;
    t.fresh++;
    if (row.show >= lib.showCount()) continue;
    const char* show = lib.show(row.show).rec.title;
    if (firstShow < 0) {
      firstShow = row.show;
      copy(t.title, sizeof(t.title), row.title);
      copy(t.show, sizeof(t.show), show);
      tiles::durationText(row.durationS, tr(STR_CF_TILE_MIN_FORMAT), tr(STR_CF_TILE_HOURS_FORMAT), t.length,
                          sizeof(t.length));
      continue;
    }
    // The other shows, each once, newest first.
    bool seen = row.show == firstShow;
    for (int k = 0; k < t.otherCount && !seen; ++k) seen = strcmp(t.others[k], show) == 0;
    if (!seen && t.otherCount < 2) copy(t.others[t.otherCount++], sizeof(t.others[0]), show);
  }
  t.on = t.fresh > 0 && firstShow >= 0;
}

// --- Horoscope ---------------------------------------------------------------------------------------------------

void readHoroscope(HoroscopeTile& t) {
  if (!cf::cosmos::configured(cf::cosmos::Kind::Reading)) return;
  auto* rd = psramNew<cf::cosmos::Reading>();
  if (!rd) return;
  if (cf::cosmos::reading(*rd)) {
    copy(t.sign, sizeof(t.sign), rd->sign <= 11 ? cf::cosmos::signName(rd->sign) : rd->theme);
    // The blurbs come longest first; the theme is the last resort.
    for (int i = 0; i < rd->blurbCount && t.lineCount < 3; ++i) {
      if (rd->blurbs[i][0]) copy(t.lines[t.lineCount++], sizeof(t.lines[0]), rd->blurbs[i]);
    }
    if (t.lineCount < 3 && rd->theme[0] && rd->sign <= 11) copy(t.lines[t.lineCount++], sizeof(t.lines[0]), rd->theme);
    t.on = t.sign[0] != '\0';
  }
  psramFree(rd);
}

}  // namespace

void read(Data& out, const ReadOptions& o) {
#ifdef SIMULATOR
  if (simSample(out, o)) return;
#endif
  readHeader(out.header);
  if (o.lead) {
    if (!(o.playing && readPlaying(out.lead, o))) readBook(out.lead, o);
  }
  // The widgets' saved data and the calendars' events (each loads from the card once).
  cf::cosmos::load();
  readWeather(out.weather);
  readCalendar(out.calendar, out.header.twelveHour);
  readHoroscope(out.horoscope);
  readTransit(out.transit, out.header.twelveHour);
  readPodcasts(out.podcasts);
}

}  // namespace crossfade::sleephub

#endif  // CROSSFADE_AUDIO
