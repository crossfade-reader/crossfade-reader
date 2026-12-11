// Simulator only (picco-sim): the tiles sleep screen with made-up content, for screenshots. The screenshot scripts'
// "sleephub <words>" command (sim/host/src/SimShot.cpp; the named screens sim/screens/sleep-*.txt) opens it:
//   tiles | wide        the layout (tiles)
//   playing             the lead tile shows what plays            noart    ... without a picture
//   noclock             the clock's digits left out (draw(..., clock = false))
//   nobook              no book read yet
//   have=WCHTP          the tiles with data: Weather, Calendar, Horoscope, Transit, Podcasts (default WCTP; have=
//                       for none)
//   day=0..6 time=H:MM  the weekday (0 Sunday) and the time (Tuesday 14 April, 8:15)
//   h12 | h24           the clock setting (h12)
//   he                  the interface in Hebrew (right to left)
//   real                no made-up content: the device's own readers, from what the sample card holds
// Every name, title and place here is invented (the approved mock-up's own content). Not part of the firmware.

#ifdef SIMULATOR

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Memory.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

#include "CrossPointSettings.h"
#include "SleepHub.h"
#include "SleepHubData.h"
#include "activities/Activity.h"
#include "activities/ActivityManager.h"
#include "crossfade/cosmos/CosmosData.h"
#include "crossfade/home/CfWeatherParts.h"
#include "crossfade/ui/CfDates.h"

extern GfxRenderer renderer;
extern MappedInputManager mappedInputManager;

namespace crossfade::sleephub {

namespace {

struct Sample {
  bool on = false;
  Layout layout = Layout::Tiles;
  bool playing = false;
  bool art = true;
  bool clock = true;
  bool book = true;
  bool have[plan::kTileCount] = {true, true, false, true, true};
  int weekday = 2;
  int hour = 8;
  int minute = 15;
  bool twelveHour = true;
};
Sample g_sample;

constexpr const char* kCoverPath = "/.sleephub-sample/cover.bmp";
constexpr const char* kArtPath = "/.sleephub-sample/art.bmp";

void copy(char* dst, const size_t cap, const char* src) { snprintf(dst, cap, "%s", src ? src : ""); }

// A 24-bit BMP of w x h in the panel's four greys, from shade(x, y) (0 black .. 3 white).
template <typename Shade>
void writeBmp(const char* path, const int w, const int h, Shade shade) {
  const int rowBytes = (w * 3 + 3) / 4 * 4;
  const uint32_t dataBytes = static_cast<uint32_t>(rowBytes) * h;
  uint8_t head[54] = {'B', 'M'};
  const auto le32 = [&head](const int at, const uint32_t v) {
    for (int i = 0; i < 4; ++i) head[at + i] = static_cast<uint8_t>(v >> (8 * i));
  };
  le32(2, 54 + dataBytes);
  le32(10, 54);
  le32(14, 40);
  le32(18, static_cast<uint32_t>(w));
  le32(22, static_cast<uint32_t>(h));
  head[26] = 1;
  head[28] = 24;
  le32(34, dataBytes);
  Storage.mkdir("/.sleephub-sample");
  HalFile f;
  if (!Storage.openFileForWrite("SLHUB", path, f)) return;
  f.write(head, sizeof(head));
  std::vector<uint8_t> row(rowBytes, 0);
  static constexpr uint8_t kGrey[4] = {0, 85, 170, 255};
  for (int y = h - 1; y >= 0; --y) {
    for (int x = 0; x < w; ++x) {
      const uint8_t g = kGrey[shade(x, y) & 3];
      row[x * 3] = row[x * 3 + 1] = row[x * 3 + 2] = g;
    }
    f.write(row.data(), row.size());
  }
  f.close();
}

// A made-up cover: a dark band with a pale sun over a light field, and two bars where a title would be.
void writeCover() {
  writeBmp(kCoverPath, 148, 212, [](const int x, const int y) {
    if (x < 3 || y < 3 || x >= 145 || y >= 209) return 0;
    if (y < 92) {
      const int dx = x - 74, dy = y - 60;
      return dx * dx + dy * dy < 22 * 22 ? 2 : 1;
    }
    if ((y >= 120 && y < 134 && x >= 18 && x < 130) || (y >= 144 && y < 154 && x >= 18 && x < 96)) return 0;
    if (y >= 176 && y < 182 && x >= 18 && x < 72) return 1;
    return 3;
  });
}

// Made-up album art: rings on grey.
void writeArt() {
  writeBmp(kArtPath, 232, 232, [](const int x, const int y) {
    const int dx = x - 116, dy = y - 116;
    const int d2 = dx * dx + dy * dy;
    for (const int r : {92, 60, 28}) {
      if (d2 >= (r - 4) * (r - 4) && d2 <= r * r) return 0;
    }
    return ((x + y) & 1) ? 2 : 3;
  });
}

void hourText(const int hour, char* out, const size_t cap) { cf::home::wx::hourText(hour, out, cap); }

}  // namespace

bool simSample(Data& d, const ReadOptions& o) {
  if (!g_sample.on) return false;
  const Sample& s = g_sample;
  Header& h = d.header;
  h.haveDate = true;
  h.weekday = static_cast<uint8_t>(s.weekday);
  h.day = 14;
  h.month = 3;  // April
  h.hour = static_cast<uint8_t>(s.hour);
  h.minute = static_cast<uint8_t>(s.minute);
  h.twelveHour = s.twelveHour;
  h.battery = 78;
  h.showPercent = true;
  const bool twelve = s.twelveHour;
  if (o.lead && o.playing && s.playing) {
    Lead& l = d.lead;
    l.kind = Lead::Kind::Playing;
    copy(l.title, sizeof(l.title), "Low Tide Lanterns");
    copy(l.line1, sizeof(l.line1), "Mara Venn");
    copy(l.line2, sizeof(l.line2), "Salt Roads");
    if (s.art) {
      writeArt();
      copy(l.picture, sizeof(l.picture), kArtPath);
    }
  } else if (o.lead && s.book) {
    Lead& l = d.lead;
    l.kind = Lead::Kind::Book;
    copy(l.title, sizeof(l.title), "The Salt Clockmaker");
    copy(l.line1, sizeof(l.line1), "Piet Ekwall");
    l.percent = 66;
    copy(l.chapter, sizeof(l.chapter), "Chapter 9");
    writeCover();
    copy(l.picture, sizeof(l.picture), kCoverPath);
  }
  if (s.have[static_cast<int>(plan::Tile::Weather)]) {
    WeatherTile& t = d.weather;
    t.on = true;
    t.temperature = 48;
    t.high = 50;
    t.low = 34;
    copy(t.words, sizeof(t.words), cf::cosmos::conditionWords(cf::cosmos::Condition::Clear));
    char hour[16];
    hourText(16, hour, sizeof(hour));
    snprintf(t.soon, sizeof(t.soon), tr(STR_CF_SLEEP_FROM_FORMAT),
             cf::cosmos::conditionWords(cf::cosmos::Condition::Rain), hour);
    snprintf(t.days[0], sizeof(t.days[0]), "%s 52\xC2\xB0", cf::dates::dayShort((s.weekday + 1) % 7));
    snprintf(t.days[1], sizeof(t.days[1]), "%s 45\xC2\xB0", cf::dates::dayShort((s.weekday + 2) % 7));
    t.dayCount = 2;
  }
  if (s.have[static_cast<int>(plan::Tile::Calendar)]) {
    CalendarTile& t = d.calendar;
    t.on = true;
    plan::clockText(10, 30, twelve, t.time, sizeof(t.time));
    copy(t.title, sizeof(t.title), "Dentist");
    t.more = 2;
    plan::clockText(13, 0, twelve, t.next[0].when, sizeof(t.next[0].when));
    copy(t.next[0].title, sizeof(t.next[0].title), "Lunch");
    plan::clockText(16, 30, twelve, t.next[1].when, sizeof(t.next[1].when));
    copy(t.next[1].title, sizeof(t.next[1].title), "Call");
    t.nextCount = 2;
  }
  if (s.have[static_cast<int>(plan::Tile::Horoscope)]) {
    HoroscopeTile& t = d.horoscope;
    t.on = true;
    copy(t.sign, sizeof(t.sign), cf::cosmos::signName(11));
    copy(t.lines[0], sizeof(t.lines[0]),
         "A slow morning suits you: finish one small thing before noon, and say yes to the second invitation.");
    copy(t.lines[1], sizeof(t.lines[1]), "Finish one small thing before noon.");
    copy(t.lines[2], sizeof(t.lines[2]), "Small steps");
    t.lineCount = 3;
  }
  if (s.have[static_cast<int>(plan::Tile::Transit)]) {
    TransitTile& t = d.transit;
    t.on = true;
    copy(t.stop, sizeof(t.stop), "Quillon Quay");
    copy(t.towards, sizeof(t.towards), "Fernhollow");
    const int times[3][2] = {{8, 42}, {9, 7}, {9, 31}};
    const char* lines[3] = {"Q", "Q", "V"};
    for (int i = 0; i < 3; ++i) {
      plan::clockText(times[i][0], times[i][1], twelve, t.departures[i].time, sizeof(t.departures[i].time));
      copy(t.departures[i].line, sizeof(t.departures[i].line), lines[i]);
    }
    t.count = 3;
  }
  if (s.have[static_cast<int>(plan::Tile::Podcasts)]) {
    PodcastsTile& t = d.podcasts;
    t.on = true;
    t.fresh = 3;
    copy(t.title, sizeof(t.title), "Lanterns on the Breakwater");
    copy(t.show, sizeof(t.show), "Gullwing Hour");
    snprintf(t.length, sizeof(t.length), tr(STR_CF_TILE_MIN_FORMAT), 42);  // as the real reader writes it
    copy(t.others[0], sizeof(t.others[0]), "Saltmarsh Notes");
    t.otherCount = 1;
  }
  return true;
}

namespace {

// The sleep screen as the sleep code will show it: drawn once, refreshed in full.
class SimSleepHubActivity final : public Activity {
 public:
  SimSleepHubActivity(GfxRenderer& r, MappedInputManager& in) : Activity("SimSleepHub", r, in) {}
  void onEnter() override {
    Activity::onEnter();
    requestUpdate();
  }
  void render(RenderLock&&) override {
    draw(renderer, g_sample.layout, g_sample.playing, g_sample.clock);
    renderer.displayBuffer(HalDisplay::FULL_REFRESH);
  }
};

}  // namespace

// The "sleephub <words>" command: sets the sample from the words and opens the screen.
bool simShow(const char* words) {
  Sample s;
  s.on = true;
  char buf[256];
  copy(buf, sizeof(buf), words);
  for (char* w = strtok(buf, " \t"); w; w = strtok(nullptr, " \t")) {
    if (strcmp(w, "tiles") == 0) {
      s.layout = Layout::Tiles;
    } else if (strcmp(w, "wide") == 0) {
      s.layout = Layout::Wide;
    } else if (strcmp(w, "playing") == 0) {
      s.playing = true;
    } else if (strcmp(w, "noart") == 0) {
      s.art = false;
    } else if (strcmp(w, "noclock") == 0) {
      s.clock = false;
    } else if (strcmp(w, "nobook") == 0) {
      s.book = false;
    } else if (strcmp(w, "h12") == 0) {
      s.twelveHour = true;
    } else if (strcmp(w, "h24") == 0) {
      s.twelveHour = false;
    } else if (strncmp(w, "have=", 5) == 0) {
      static constexpr char kLetters[plan::kTileCount + 1] = "WCHTP";
      for (int i = 0; i < plan::kTileCount; ++i) s.have[i] = strchr(w + 5, kLetters[i]) != nullptr;
    } else if (strncmp(w, "day=", 4) == 0) {
      s.weekday = atoi(w + 4) % 7;
    } else if (strncmp(w, "time=", 5) == 0) {
      int hh = 0, mm = 0;
      if (sscanf(w + 5, "%d:%d", &hh, &mm) == 2) {
        s.hour = hh % 24;
        s.minute = mm % 60;
      }
    } else if (strcmp(w, "real") == 0) {
      s.on = false;  // the device's own readers, from what the card holds (a check of SleepHubRead.cpp)
    } else if (strcmp(w, "he") == 0) {
      for (int i = 0; i < static_cast<int>(Language::_COUNT); ++i) {
        if (LANGUAGE_CODES[i] && strcmp(LANGUAGE_CODES[i], "HE") == 0) I18N.setLanguage(static_cast<Language>(i));
      }
    } else {
      fprintf(stderr, "[SIMSHOT] sleephub: unknown word %s\n", w);
      return false;
    }
  }
  g_sample = s;
  SETTINGS.clockFormat = s.twelveHour ? 1 : 0;
  std::unique_ptr<Activity> screen = makeUniqueNoThrow<SimSleepHubActivity>(renderer, mappedInputManager);
  if (!screen) return false;
  activityManager.pushActivity(std::move(screen));
  return true;
}

}  // namespace crossfade::sleephub

#endif  // CROSSFADE_AUDIO

#endif  // SIMULATOR
