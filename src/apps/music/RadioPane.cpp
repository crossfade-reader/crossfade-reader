#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include "RadioPane.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "apps/audioui/AudioUi.h"
#include "apps/audioui/WheelUi.h"
#include "audio/AudioPlayer.h"

namespace apps::music {

using namespace apps::audioui;
using radio::Service;

namespace {

constexpr int kRowPlain = 42;    // the Music menu's rows
constexpr int kRowStation = 57;  // two lines: six above the wheel
enum MenuItem : int { kFavourites, kPopular, kGenres, kCountries, kSearch, kNowPlaying, kMenuCount };
const char* const kMenu[kMenuCount] = {"Favorites", "Popular", "Genres", "Countries", "Search", "Now Playing"};

// A heart in a size x size box: filled, or its outline (2 px, like the interface's boxes).
// Silhouette per pixel: two round lobes (circles of radius 0.53, spanning the full width, a shallow
// V-dip between them), then curved sides running down to a point at the bottom centre. The heart is
// 1.25 times as wide as tall (22 px wide x 18 tall) and centred vertically in the box.
// The outline is the silhouette minus a copy eroded by two pixels. Units: width 2, y down, height 1.6.
// HEART_BEGIN
constexpr int kHeartMax = 40;
bool heartSilhouette(const float px, const float py) {
  constexpr float r = 0.53f, cx = 1.0f - r, cy = r, h = 1.6f;
  const float u = std::fabs(px);
  if (py < 0.0f || py > h) return false;
  if (py <= cy) {
    const float dx = u - cx, dy = py - cy;
    return dx * dx + dy * dy <= r * r;
  }
  const float t = (py - cy) / (h - cy);  // 0 at the widest point, 1 at the tip
  if (t >= 1.0f) return false;
  return u <= std::pow(1.0f - std::pow(t, 1.45f), 0.8f);
}
void heart(AppCanvas& d, const int x, const int y, const int size, const bool black, const bool outline = false) {
  if (size < 4 || size > kHeartMax) return;
  const int hh = static_cast<int>(size * 0.8f + 0.5f);  // heart height in pixels
  const int top = (size - hh) / 2;                       // vertical centring in the box
  bool in[kHeartMax][kHeartMax];
  const float k = 2.0f / size, ky = 1.6f / hh;
  for (int yy = 0; yy < hh; yy++)
    for (int xx = 0; xx < size; xx++) {
      const float px = (xx + 0.5f) * k - 1.0f, py = (yy + 0.5f) * ky;
      in[yy][xx] = heartSilhouette(px, py);
    }
  constexpr int kStroke = 2;
  for (int yy = 0; yy < hh; yy++)
    for (int xx = 0; xx < size; xx++) {
      if (!in[yy][xx]) continue;
      bool edge = false;
      if (outline) {
        for (int dy = -kStroke; dy <= kStroke && !edge; dy++)
          for (int dx = -kStroke; dx <= kStroke; dx++) {
            if (dx * dx + dy * dy > kStroke * kStroke) continue;
            const int ax = xx + dx, ay = yy + dy;
            if (ax < 0 || ay < 0 || ax >= size || ay >= hh || !in[ay][ax]) {
              edge = true;
              break;
            }
          }
        if (!edge) continue;
      }
      d.drawPixel(x + xx, y + top + yy, black);
    }
}
// HEART_END

}  // namespace

void RadioPane::drawHeart(AppCanvas& d, const int x, const int y, const int size, const bool black,
                          const bool outline) {
  heart(d, x, y, size, black, outline);
}

void RadioPane::enter() {
  failed_ = false;
  clamp();
}

bool RadioPane::stationLevel() const {
  const Level l = cur().level;
  return l == Level::Favourites || l == Level::Popular || l == Level::GenreStations || l == Level::CountryStations ||
         l == Level::Results;
}

const char* RadioPane::title() const {
  switch (cur().level) {
    case Level::Menu:
      return "Radio";
    case Level::Favourites:
      return "Favorites";
    case Level::Popular:
      return "Popular";
    case Level::Genres:
      return "Genres";
    case Level::Countries:
      return "Countries";
    case Level::GenreStations:
    case Level::CountryStations:
      return named_;
    case Level::Results:
      return query_[0] ? query_ : "Search";
  }
  return "Radio";
}

int RadioPane::count() const {
  switch (cur().level) {
    case Level::Menu:
      return kMenuCount;
    case Level::Favourites:
      return Service::get().favouriteCount();
    case Level::Genres:
      return Service::genreCount();
    case Level::Countries:
      return countries_.count();
    default:
      return list_.count();
  }
}

const radio::Station* RadioPane::stationAt(const int i) const {
  if (i < 0 || i >= count()) return nullptr;
  if (cur().level == Level::Favourites) return &Service::get().favourite(i);
  return stationLevel() ? &list_.at(i) : nullptr;
}

int RadioPane::rowHeight() const { return stationLevel() ? kRowStation : kRowPlain; }
int RadioPane::visible() const { return std::max(1, (bottom_ - top_) / rowHeight()); }

void RadioPane::clamp() {
  Frame& f = cur();
  const int n = count();
  f.cursor = std::max(0, std::min(n - 1, f.cursor));
  const int rows = visible();
  if (f.cursor < f.top) f.top = f.cursor;
  if (f.cursor >= f.top + rows) f.top = f.cursor - rows + 1;
  f.top = std::max(0, std::min(std::max(0, n - rows), f.top));
}

void RadioPane::push(const Level level) {
  if (depth_ + 1 >= static_cast<int>(sizeof(stack_) / sizeof(stack_[0]))) return;
  stack_[++depth_] = Frame{level, 0, 0};
  failed_ = false;
}

void RadioPane::move(const int delta) {
  if (busy()) return;
  cur().cursor += delta;
  clamp();
}

bool RadioPane::step(const int delta, const bool wrap) {
  if (busy()) return false;
  const int n = count();
  const int to = cf::ui::focusStep(cur().cursor, n, delta, wrap);
  if (to < 0 || to == cur().cursor) return false;
  cur().cursor = to;
  clamp();
  return true;
}

bool RadioPane::page(const int direction) {
  if (busy()) return false;
  const int rows = visible();
  Frame& f = cur();
  const int n = count();
  if (n <= 0) return false;
  const Frame was = f;
  f.top = std::max(0, std::min(std::max(0, n - rows), f.top + direction * rows));
  f.cursor = std::max(f.top, std::min(f.top + rows - 1, std::min(n - 1, f.cursor + direction * rows)));
  return f.top != was.top || f.cursor != was.cursor;
}

RadioPane::Act RadioPane::select() {
  if (busy()) return Act::None;
  Frame& f = cur();
  switch (f.level) {
    case Level::Menu:
      switch (f.cursor) {
        case kFavourites:
          push(Level::Favourites);
          return Act::None;
        case kPopular:
          push(Level::Popular);
          list_.clear();
          job_ = Job::Popular;
          jobShown_ = false;
          return Act::None;
        case kGenres:
          push(Level::Genres);
          return Act::None;
        case kCountries:
          push(Level::Countries);
          if (countries_.count() == 0) {
            job_ = Job::Countries;
            jobShown_ = false;
          }
          return Act::None;
        case kSearch:
          return Act::Keyboard;
        case kNowPlaying:
          return audio::Player::get().source() == audio::Source::Radio ? Act::NowPlaying : Act::None;
        default:
          return Act::None;
      }
    case Level::Genres: {
      const radio::Named& g = Service::genre(f.cursor);
      snprintf(named_, sizeof(named_), "%s", g.name);
      snprintf(key_, sizeof(key_), "%s", g.key);
      push(Level::GenreStations);
      list_.clear();
      job_ = Job::Genre;
      jobShown_ = false;
      return Act::None;
    }
    case Level::Countries: {
      if (f.cursor >= countries_.count()) return Act::None;
      const radio::Named& c = countries_.at(f.cursor);
      snprintf(named_, sizeof(named_), "%s", c.name);
      snprintf(key_, sizeof(key_), "%s", c.key);
      push(Level::CountryStations);
      list_.clear();
      job_ = Job::Country;
      jobShown_ = false;
      return Act::None;
    }
    default: {
      const radio::Station* s = stationAt(f.cursor);
      if (!s) return Act::None;
      const radio::Station chosen = *s;  // a copy: playing may change the favourites' order under it
      Service::get().play(chosen, f.level == Level::Favourites ? nullptr : &list_,
                          f.level == Level::Popular || f.level == Level::GenreStations || f.level == Level::CountryStations);
      return Act::NowPlaying;
    }
  }
}

RadioPane::Act RadioPane::back() {
  if (busy()) return Act::None;
  if (depth_ == 0) return Act::Leave;
  depth_--;
  failed_ = false;
  clamp();
  return Act::None;
}

bool RadioPane::cancel() {
  if (job_ == Job::None) return false;
  job_ = Job::None;
  jobShown_ = false;
  if (depth_ > 0) depth_--;
  failed_ = false;
  clamp();
  return true;
}

bool RadioPane::longPress() {
  if (busy() || !stationLevel()) return false;
  const radio::Station* s = stationAt(cur().cursor);
  if (!s) return false;
  const radio::Station chosen = *s;
  Service::get().toggleFavourite(chosen);
  clamp();
  return true;
}

bool RadioPane::toggleCurrentFavourite() {
  const radio::Station* s = Service::get().current();
  if (!s) return false;
  const radio::Station chosen = *s;
  Service::get().toggleFavourite(chosen);
  return true;
}

bool RadioPane::cursorTo(const int y) {
  if (busy() || y < top_ || y >= bottom_) return false;
  const int i = cur().top + (y - top_) / rowHeight();
  if (i >= count()) return false;
  cur().cursor = i;
  return true;
}

void RadioPane::searchFor(const char* text) {
  while (*text == ' ') text++;
  if (!*text) return;
  snprintf(query_, sizeof(query_), "%s", text);
  if (cur().level != Level::Results) push(Level::Results);
  cur().cursor = cur().top = 0;
  list_.clear();
  job_ = Job::Search;
  jobShown_ = false;
}

bool RadioPane::tick() {
  if (job_ == Job::None) return false;
  if (!jobShown_) return false;  // the frame that says so first
  Service& svc = Service::get();
  bool ok = false;
  switch (job_) {
    case Job::Popular:
      ok = svc.popular(list_);
      break;
    case Job::Genre:
      ok = svc.byGenre(key_, list_);
      break;
    case Job::Country:
      ok = svc.byCountry(key_, list_);
      break;
    case Job::Search:
      ok = svc.search(query_, list_);
      break;
    case Job::Countries:
      ok = svc.countries(countries_);
      break;
    case Job::None:
      break;
  }
  job_ = Job::None;
  failed_ = !ok;
  cur().cursor = cur().top = 0;
  return true;
}

void RadioPane::draw(AppCanvas& d, const int width, const int targetBase) {
  if (job_ != Job::None) {
    jobShown_ = true;
    textCenter(d, sansLarge(), width / 2, top_ + 114, "Loading\xE2\x80\xA6", width - 40);
    return;
  }
  clamp();
  const int n = count();
  if (n == 0) {
    const char* words = failed_ ? Service::get().lastError()
                                : cur().level == Level::Favourites ? "No favorites yet" : "No stations found";
    const Face fc = sansBody();
    d.setFace(fc.id, fc.style);
    int y = top_ + 30;
    for (const auto& l : d.wrapText(words, width - 60, 4)) {
      textCenter(d, fc, width / 2, y, l.c_str());
      y += lineHeight(d, fc);
    }
    return;
  }
  const Frame& f = cur();
  const int rows = visible();
  const int rowH = rowHeight();
  const radio::Station* playing =
      audio::Player::get().source() == audio::Source::Radio ? Service::get().current() : nullptr;
  for (int r = 0; r < rows; r++) {
    const int i = f.top + r;
    if (i >= n) break;
    const int y = top_ + r * rowH;
    const bool sel = i == f.cursor;
    if (targetBase >= 0) d.addTarget(0, y, width, rowH, targetBase + r);
    if (!stationLevel()) {
      const char* label = f.level == Level::Menu     ? kMenu[i]
                          : f.level == Level::Genres ? Service::genre(i).name
                                                     : countries_.at(i).name;
      drawListRow(d, width, y, rowH, label, sel, true);
      continue;
    }
    const radio::Station& s = *stationAt(i);
    if (sel) d.fillRect(0, y, width, rowH, true);
    // Marks at the right: the station that plays, and a favourite outside the favourites' own list.
    int right = width - 16;
    if (playing && strcmp(playing->url, s.url) == 0) {
      right -= 24;
      icon(d, Icon::Speaker, right, y + (rowH - 24) / 2, 24, !sel);
      right -= 10;
    }
    if (f.level != Level::Favourites && Service::get().favouriteIndex(s) >= 0) {
      right -= 20;
      heart(d, right, y + (rowH - 20) / 2, 20, !sel);
      right -= 10;
    }
    const Face nameFace = sel ? sansLarge() : Face{sansLarge().id, EpdFontFamily::REGULAR};
    char line[100];
    radio::stationLine(s, line, sizeof(line));
    text(d, nameFace, 16, y + 4, s.name, right - 16, !sel);
    text(d, sansSmall(), 16, y + 31, line, right - 16, !sel);
  }
}

}  // namespace apps::music

#endif  // CROSSFADE_AUDIO
